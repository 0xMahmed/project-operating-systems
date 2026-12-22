// shm_chat.hpp  -  PART B (Shared Memory + Synchronization): chat core, NO GUI code
//
// Several *processes* (one per user) run on the same machine and talk through a
// block of POSIX shared memory.  Semaphores keep them from corrupting it.
//
//        process "alice"            process "bob"
//        +--------------+          +--------------+
//        | GUI + thread |          | GUI + thread |
//        +------+-------+          +------+-------+
//               |      mmap()  shared memory  |
//        +------v-----------------------------v-------+
//        |  /dev/shm/os_chat_shm                      |
//        |   mailbox[alice] : ring buffer + 3 sems    |
//        |   mailbox[bob]   : ring buffer + 3 sems    |
//        +--------------------------------------------+
//
// Every user owns a MAILBOX (a bounded ring buffer).  To send a message we are
// the PRODUCER and write into the receiver's mailbox; the receiver's thread is
// the CONSUMER and sleeps on a semaphore until something arrives (no busy waiting).
#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include <semaphore.h>

struct SharedRoom;   // defined in shm_chat.cpp (the GUI does not need to know its layout)
struct Mailbox;

class ShmChat {
public:
    using MessageHandler = std::function<void(const std::string&)>;

    ShmChat() = default;
    ~ShmChat();
    ShmChat(const ShmChat&)            = delete;
    ShmChat& operator=(const ShmChat&) = delete;

    // Called from the receiver thread for every message that arrives. Set BEFORE join().
    void set_on_message(MessageHandler h) { on_message_ = std::move(h); }

    bool join(const std::string& name, std::string& error);       // attach + register + start thread
    void leave();                                                 // unregister + detach (idempotent)

    bool send_public(const std::string& text, std::string& error);                       // to everybody else
    bool send_private(const std::string& to, const std::string& text, std::string& error);
    std::vector<std::string> online_users();

    const std::string& name() const { return name_; }

private:
    void receiver_loop();
    void notify_others_locked(const std::string& text);           // system message, table lock held

    SharedRoom*       room_ = nullptr;     // pointer into the shared memory
    Mailbox*          box_  = nullptr;     // MY mailbox inside it
    sem_t*            init_lock_ = nullptr;   // named semaphore: serialises join/leave
    std::string       name_;
    std::thread       receiver_;
    std::atomic<bool> running_{false};
    MessageHandler    on_message_;
};
