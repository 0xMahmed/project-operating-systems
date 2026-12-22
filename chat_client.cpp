// chat_client.cpp  -  PART A (client side): sockets + the receiver thread
#include "chat_client.hpp"

#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cstring>

ChatClient::~ChatClient() { disconnect(); }

bool ChatClient::connect_to(const std::string& host, int port,
                            const std::string& name, std::string& error) {
    if (connected_) { error = "Already connected"; return false; }

    // 1) Turn "192.168.1.20" or "myserver.local" into a socket address.
    addrinfo hints{}, *res = nullptr;
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    int rc = getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res);
    if (rc != 0) {
        error = std::string("Cannot resolve host: ") + gai_strerror(rc);
        return false;
    }

    // 2) socket() + connect()  (5 second timeout so a wrong IP does not hang for minutes)
    int fd = -1;
    std::string last_error = "no address found";
    for (addrinfo* p = res; p != nullptr; p = p->ai_next) {
        fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) { last_error = std::strerror(errno); continue; }
        timeval tv{};
        tv.tv_sec = 5;
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));   // also limits connect()
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));   // limits the login answer
        if (connect(fd, p->ai_addr, p->ai_addrlen) == 0) break;
        last_error = std::strerror(errno);
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) { error = "Cannot connect: " + last_error; return false; }

    // 3) Login: send "NAME <username>" and wait for "OK" or "ERR <reason>".
    auto reader = std::make_unique<LineReader>(fd);
    std::string reply;
    if (!send_all(fd, "NAME " + name + "\n") || !reader->read_line(reply)) {
        error = "The server did not answer";
        close(fd);
        return false;
    }
    if (reply != "OK") {
        error = (reply.rfind("ERR ", 0) == 0) ? reply.substr(4) : reply;
        close(fd);
        return false;
    }

    // 4) From now on recv() may wait forever (until a message arrives).
    timeval none{};                                                   // 0 = no timeout
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &none, sizeof(none));

    fd_        = fd;
    reader_    = std::move(reader);       // keeps any bytes already received after "OK"
    connected_ = true;
    receiver_  = std::thread(&ChatClient::receiver_loop, this);   // start the 2nd thread
    return true;
}

bool ChatClient::send_line(const std::string& text) {
    if (!connected_) return false;
    std::string clean = text;
    for (char& c : clean)
        if (c == '\n' || c == '\r') c = ' ';          // the protocol is one line per message
    std::lock_guard<std::mutex> lock(send_mutex_);
    return send_all(fd_, clean + "\n");
}

// Runs in the receiver thread: block on recv(), hand every line to the GUI.
void ChatClient::receiver_loop() {
    std::string line;
    while (reader_->read_line(line)) {
        if (on_line_) on_line_(line);
    }
    // read_line() failed: either disconnect() was called (connected_ is already false),
    // or the server closed the connection / crashed.
    if (connected_.exchange(false) && on_closed_) on_closed_();
}

void ChatClient::disconnect() {
    connected_ = false;
    if (fd_ >= 0) shutdown(fd_, SHUT_RDWR);           // wakes up the thread blocked in recv()
    if (receiver_.joinable()) receiver_.join();       // wait until the thread has finished
    if (fd_ >= 0) { close(fd_); fd_ = -1; }
    reader_.reset();
}
