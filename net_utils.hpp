// net_utils.hpp  -  small helpers shared by the socket server and client.
//
// TCP is a *byte stream*: one send() on one side may arrive as several recv()
// calls on the other side (or several send()s may arrive glued together).
// So we define a simple text protocol: every message is ONE LINE ending in '\n',
// and LineReader re-assembles complete lines from whatever recv() gives us.
#pragma once

#include <sys/socket.h>
#include <cerrno>
#include <string>

// Send the whole string (send() may write only part of it).
inline bool send_all(int fd, const std::string& data) {
    size_t sent = 0;
    while (sent < data.size()) {
        // MSG_NOSIGNAL: do not kill the process with SIGPIPE if the peer is gone.
        ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

// Reads complete '\n'-terminated lines from a socket.
class LineReader {
public:
    explicit LineReader(int fd) : fd_(fd) {}

    // Blocks until one full line is available.
    // Returns false when the peer closed the connection or an error happened.
    bool read_line(std::string& out) {
        for (;;) {
            size_t pos = buf_.find('\n');
            if (pos != std::string::npos) {
                out = buf_.substr(0, pos);
                buf_.erase(0, pos + 1);
                if (!out.empty() && out.back() == '\r') out.pop_back();
                return true;
            }
            char tmp[1024];
            ssize_t n = ::recv(fd_, tmp, sizeof(tmp), 0);
            if (n > 0) {
                buf_.append(tmp, static_cast<size_t>(n));
                if (buf_.size() > kMaxLine) return false;   // protect against a flooding peer
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else {
                return false;                                // 0 = closed, <0 = error
            }
        }
    }

private:
    static constexpr size_t kMaxLine = 8192;
    int fd_;
    std::string buf_;
};
