// server.cpp  -  PART A (Sockets + Multithreading) : the chat SERVER
//
// How it works
//   * The main thread creates a TCP listening socket and loops on accept().
//   * For every connected client we start ONE NEW THREAD (thread-per-client)
//     that reads that client's messages and forwards them to everybody.
//   * All threads share the table  "username -> socket"  (g_clients).
//     That table is a *critical section*, so it is protected by a std::mutex.
//
// Protocol (one text line per message, '\n' terminated)
//   client -> server :  NAME <username>      first line (login)
//                       <text>               public message
//                       /w <user> <text>     private message
//                       /users               who is online?
//                       /quit                leave
//   server -> client :  OK  |  ERR <reason>  answer to login
//                       any other line       ready-to-display text
//
// Build:  g++ -std=c++17 -pthread server.cpp -o socket_server
// Run  :  ./socket_server [port]        (default port = 5000)

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "net_utils.hpp"

// ---------------------------------------------------------------- shared state
static std::mutex                 g_mutex;            // protects g_clients AND every send()
static std::map<std::string, int> g_clients;          // username -> socket fd
static std::atomic<bool>          g_running{true};
static std::atomic<int>           g_active_threads{0};
static int                        g_listen_fd = -1;

// ---------------------------------------------------------------- helpers
static std::string now_hhmm() {
    std::time_t t = std::time(nullptr);
    std::tm tm_buf{};
    localtime_r(&t, &tm_buf);                 // thread-safe version of localtime()
    char buf[8];
    std::strftime(buf, sizeof(buf), "%H:%M", &tm_buf);
    return buf;
}

static bool valid_name(const std::string& n) {
    if (n.empty() || n.size() > 20) return false;
    for (char c : n)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) return false;
    return true;
}

static void set_socket_timeout(int fd, int option, int seconds) {
    timeval tv{};
    tv.tv_sec = seconds;                      // 0 = no timeout
    setsockopt(fd, SOL_SOCKET, option, &tv, sizeof(tv));
}

// RULE: every function ending in _locked must be called while holding g_mutex.
// (Two threads must never send() to the same socket at the same time.)
static void send_line_locked(int fd, const std::string& line) { send_all(fd, line + "\n"); }

static void broadcast_locked(const std::string& line) {
    for (const auto& [name, fd] : g_clients) send_line_locked(fd, line);
}

// Decrements the thread counter automatically when the handler returns.
struct ThreadCounterGuard {
    ~ThreadCounterGuard() { --g_active_threads; }
};

// ---------------------------------------------------------------- one thread per client
static void handle_client(int fd, std::string peer) {
    ThreadCounterGuard guard;
    LineReader reader(fd);
    std::string line, name;

    // ---- 1) login handshake (client must send "NAME <username>" within 10 s)
    set_socket_timeout(fd, SO_RCVTIMEO, 10);
    if (!reader.read_line(line) || line.rfind("NAME ", 0) != 0) {
        send_all(fd, "ERR Expected: NAME <username>\n");
        close(fd);
        return;
    }
    name = line.substr(5);
    if (!valid_name(name)) {
        send_all(fd, "ERR Invalid name (use 1-20 letters, digits, _ or -)\n");
        close(fd);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(g_mutex);            // ---- critical section
        if (g_clients.count(name)) {
            send_all(fd, "ERR That name is already taken\n");
            close(fd);
            return;
        }
        g_clients[name] = fd;
        send_line_locked(fd, "OK");
        broadcast_locked("* " + name + " joined the chat");
    }
    set_socket_timeout(fd, SO_RCVTIMEO, 0);                   // now wait for messages forever
    set_socket_timeout(fd, SO_SNDTIMEO, 3);                   // never block on a dead client
    std::cout << "[+] " << name << " connected from " << peer << std::endl;

    // ---- 2) main loop: read a line, act on it
    while (reader.read_line(line)) {
        if (line.empty()) continue;
        if (line == "/quit") break;

        std::lock_guard<std::mutex> lock(g_mutex);            // ---- critical section
        if (line == "/users") {
            std::string list = "* Online users:";
            for (const auto& [n, f] : g_clients) list += " " + n;
            send_line_locked(fd, list);
        } else if (line.rfind("/w ", 0) == 0) {
            std::string rest = line.substr(3);
            size_t sp = rest.find(' ');
            if (sp == std::string::npos) {
                send_line_locked(fd, "* Usage: /w <user> <message>");
                continue;
            }
            std::string target = rest.substr(0, sp), text = rest.substr(sp + 1);
            auto it = g_clients.find(target);
            if (it == g_clients.end()) {
                send_line_locked(fd, "* No such user: " + target);
            } else {
                std::string t = now_hhmm();
                send_line_locked(it->second, "[" + t + "] (private) " + name + ": " + text);
                send_line_locked(fd,         "[" + t + "] (private to " + target + "): " + text);
            }
        } else {
            broadcast_locked("[" + now_hhmm() + "] " + name + ": " + line);
        }
    }

    // ---- 3) client left (or the connection broke): clean up
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_clients.erase(name);
        broadcast_locked("* " + name + " left the chat");
    }
    close(fd);
    std::cout << "[-] " << name << " disconnected" << std::endl;
}

// ---------------------------------------------------------------- main
static void on_signal(int) { g_running = false; }

int main(int argc, char** argv) {
    int port = (argc > 1) ? std::atoi(argv[1]) : 5000;
    if (port <= 0 || port > 65535) {
        std::cerr << "Usage: " << argv[0] << " [port]\n";
        return 1;
    }

    // Ctrl+C sets g_running=false. sa_flags=0 (no SA_RESTART) makes accept()
    // return with EINTR so the loop can notice and stop.
    struct sigaction sa{};
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);

    // socket() -> bind() -> listen() -> accept()
    g_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (g_listen_fd < 0) { perror("socket"); return 1; }

    int yes = 1;
    setsockopt(g_listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));   // allow quick restart

    sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);        // accept connections from ANY machine
    addr.sin_port        = htons(static_cast<uint16_t>(port));

    if (bind(g_listen_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        perror("bind");
        return 1;
    }
    if (listen(g_listen_fd, 16) < 0) { perror("listen"); return 1; }
    std::cout << "Chat server listening on port " << port << "  (Ctrl+C to stop)" << std::endl;

    while (g_running) {
        sockaddr_in cli{};
        socklen_t   len = sizeof(cli);
        int fd = accept(g_listen_fd, reinterpret_cast<sockaddr*>(&cli), &len);
        if (fd < 0) {
            if (errno == EINTR) continue;            // interrupted by Ctrl+C -> re-check g_running
            perror("accept");
            break;
        }
        char ip[INET_ADDRSTRLEN] = {0};
        inet_ntop(AF_INET, &cli.sin_addr, ip, sizeof(ip));
        std::string peer = std::string(ip) + ":" + std::to_string(ntohs(cli.sin_port));

        ++g_active_threads;                          // count BEFORE starting the thread
        std::thread(handle_client, fd, peer).detach();
    }

    // ---- graceful shutdown: tell clients, wake their threads, wait for them
    std::cout << "\nShutting down..." << std::endl;
    close(g_listen_fd);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        broadcast_locked("* Server is shutting down");
        for (const auto& [name, fd] : g_clients) shutdown(fd, SHUT_RDWR);   // unblocks their recv()
    }
    for (int i = 0; i < 30 && g_active_threads > 0; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    return 0;
}
