// chat_client.hpp  -  PART A (client side, NO GUI code here)
//
// ChatClient hides all the socket + thread work from the GUI:
//     connect_to()  : open the TCP connection and log in
//     send_line()   : send one message to the server
//     receiver thread : a second thread that blocks on recv() and calls
//                       on_line(...) every time the server sends a line
//     disconnect()  : stop the thread and close the socket
//
// WHY a separate thread?  recv() blocks.  If the GUI thread called it, the
// window would freeze until somebody sends something.
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "net_utils.hpp"

class ChatClient {
public:
    using LineHandler   = std::function<void(const std::string&)>;
    using ClosedHandler = std::function<void()>;

    ChatClient() = default;
    ~ChatClient();
    ChatClient(const ChatClient&)            = delete;
    ChatClient& operator=(const ChatClient&) = delete;

    // Set these BEFORE connect_to(). They are called from the receiver thread.
    void set_on_line(LineHandler h)     { on_line_   = std::move(h); }
    void set_on_closed(ClosedHandler h) { on_closed_ = std::move(h); }

    // Returns true on success. On failure `error` explains why.
    bool connect_to(const std::string& host, int port, const std::string& name, std::string& error);
    bool send_line(const std::string& text);   // thread-safe
    void disconnect();                         // safe to call more than once

private:
    void receiver_loop();

    int                          fd_ = -1;
    std::unique_ptr<LineReader>  reader_;
    std::thread                  receiver_;
    std::atomic<bool>            connected_{false};
    std::mutex                   send_mutex_;   // two threads must not send() at once
    LineHandler                  on_line_;
    ClosedHandler                on_closed_;
};
