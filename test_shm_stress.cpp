// test_shm_stress.cpp  -  automatic test for Part B (no GUI needed)
//
// Forks N real processes. Each one joins the chat, waits until everybody is
// there, then sends M messages as fast as it can. Every process must receive
// exactly (N-1)*M messages, and the messages of each sender must arrive in order.
//
//   g++ -std=c++17 -pthread tests/test_shm_stress.cpp shm_chat/shm_chat.cpp -I shm_chat -o test_shm -lrt
//   ./test_shm
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "shm_chat.hpp"

static const int N = 4;      // processes
static const int M = 300;    // messages per process

static int child(int id) {
    std::string me = "user" + std::to_string(id);
    ShmChat chat;

    std::mutex mu;
    std::map<std::string, int> last_seq;     // sender -> last sequence number seen
    std::atomic<int> received{0};
    std::atomic<int> out_of_order{0};

    chat.set_on_message([&](const std::string& line) {
        // public line looks like:  [HH:MM] userX: seq-17
        size_t colon = line.find("]");
        size_t seq_pos = line.find(": seq-");
        if (colon == std::string::npos || seq_pos == std::string::npos) return;   // system message
        std::string sender = line.substr(colon + 2, seq_pos - (colon + 2));
        int seq = std::stoi(line.substr(seq_pos + 6));
        std::lock_guard<std::mutex> lock(mu);
        if (last_seq.count(sender) && seq != last_seq[sender] + 1) ++out_of_order;
        last_seq[sender] = seq;
        ++received;
    });

    std::string error;
    if (!chat.join(me, error)) { std::printf("%s: join failed: %s\n", me.c_str(), error.c_str()); return 2; }

    // wait until all N processes are inside
    for (int i = 0; i < 100 && static_cast<int>(chat.online_users().size()) < N; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

    int send_failures = 0;
    for (int i = 0; i < M; ++i)
        if (!chat.send_public("seq-" + std::to_string(i), error)) ++send_failures;

    // wait for everything to arrive
    const int expected = (N - 1) * M;
    for (int i = 0; i < 100 && received < expected; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

    bool ok = (received == expected) && out_of_order == 0 && send_failures == 0;
    std::printf("%s: received %d/%d, out-of-order %d, send failures %d  -> %s\n",
                me.c_str(), received.load(), expected, out_of_order.load(), send_failures,
                ok ? "OK" : "FAIL");
    std::fflush(stdout);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));   // let the others finish reading
    chat.leave();
    return ok ? 0 : 1;
}

int main() {
    pid_t pids[N];
    for (int i = 0; i < N; ++i) {
        pids[i] = fork();
        if (pids[i] == 0) _exit(child(i));
    }
    int failures = 0;
    for (int i = 0; i < N; ++i) {
        int status = 0;
        waitpid(pids[i], &status, 0);
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) ++failures;
    }
    std::printf(failures == 0 ? "\nALL %d PROCESSES PASSED\n" : "\n%d PROCESS(ES) FAILED\n",
                failures == 0 ? N : failures);
    return failures == 0 ? 0 : 1;
}
