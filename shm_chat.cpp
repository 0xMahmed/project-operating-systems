// shm_chat.cpp  -  PART B (Shared Memory + Semaphores): the chat core
//
// OS concepts used here
//   * POSIX shared memory : shm_open + ftruncate + mmap  -> same bytes in many processes
//   * Semaphores          : sem_init(pshared=1) stored INSIDE the shared memory
//   * Producer-Consumer   : each mailbox is a bounded buffer protected by the
//                           classic 3 semaphores  empty / full / mutex
//   * Critical section    : the user table is protected by `table_mutex`
//   * Named semaphore     : sem_open("/os_chat_lock") serialises join/leave
//
// Lock order (always the same -> no deadlock):
//        init_lock  ->  table_mutex  ->  mailbox.empty  ->  mailbox.mutex
#include "shm_chat.hpp"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cctype>
#include <cstring>
#include <ctime>

// ------------------------------------------------------------------ shared layout
namespace {
constexpr const char* SHM_NAME   = "/os_chat_shm";     // appears as /dev/shm/os_chat_shm
constexpr const char* LOCK_NAME  = "/os_chat_lock";    // appears as /dev/shm/sem.os_chat_lock
constexpr int MAX_USERS  = 8;      // at most 8 chat windows at the same time
constexpr int QUEUE_SIZE = 16;     // messages a mailbox can hold
constexpr int NAME_LEN   = 24;
constexpr int TEXT_LEN   = 256;

enum Kind { PUBLIC_MSG = 0, PRIVATE_MSG = 1, SYSTEM_MSG = 2 };
}  // namespace

// NOTE: no pointers inside shared memory! Each process maps it at a DIFFERENT
// address, so everything is stored as plain values / array indexes.
struct Message {
    int    kind;
    char   from[NAME_LEN];
    char   text[TEXT_LEN];
    time_t time;
};

struct Mailbox {
    int     active;           // 1 = a user owns this slot
    pid_t   pid;              // owner process (used to detect crashed users)
    char    name[NAME_LEN];
    sem_t   empty;            // counts FREE slots   (starts at QUEUE_SIZE)
    sem_t   full;             // counts WAITING messages (starts at 0)
    sem_t   mutex;            // protects head / tail  (binary semaphore)
    int     head;             // next message to read  (consumer)
    int     tail;             // next free position    (producers)
    Message queue[QUEUE_SIZE];
};

struct SharedRoom {
    sem_t   table_mutex;      // protects the `active` flags and names
    Mailbox box[MAX_USERS];
};

// ------------------------------------------------------------------ helpers
namespace {

void sem_wait_retry(sem_t* s) {                    // sem_wait that survives signals
    while (sem_wait(s) == -1 && errno == EINTR) {}
}

bool sem_wait_ms(sem_t* s, int ms) {               // wait at most `ms` milliseconds
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);            // sem_timedwait wants an ABSOLUTE time
    ts.tv_sec  += ms / 1000;
    ts.tv_nsec += (ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec += 1; ts.tv_nsec -= 1000000000L; }
    for (;;) {
        if (sem_timedwait(s, &ts) == 0) return true;
        if (errno == EINTR) continue;
        return false;                              // ETIMEDOUT
    }
}

bool valid_name(const std::string& n) {
    if (n.empty() || n.size() > 20) return false;
    for (char c : n)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) return false;
    return true;
}

void copy_str(char* dst, size_t cap, const std::string& src) {   // truncating, always NUL-terminated
    std::strncpy(dst, src.c_str(), cap - 1);
    dst[cap - 1] = '\0';
}

int count_active(SharedRoom* room) {
    int n = 0;
    for (const Mailbox& b : room->box) n += b.active ? 1 : 0;
    return n;
}

// PRODUCER: put one message into mailbox `b`.  Caller must hold table_mutex
// (so the mailbox cannot be removed/re-used while we write to it).
bool deliver(Mailbox& b, int kind, const std::string& from, const std::string& text) {
    if (!sem_wait_ms(&b.empty, 200)) return false;      // 1) wait for a free slot (mailbox full -> give up)

    Message m{};
    m.kind = kind;
    copy_str(m.from, sizeof(m.from), from);
    copy_str(m.text, sizeof(m.text), text);
    m.time = std::time(nullptr);

    sem_wait_retry(&b.mutex);                           // 2) enter critical section
    b.queue[b.tail] = m;
    b.tail = (b.tail + 1) % QUEUE_SIZE;
    sem_post(&b.mutex);                                 // 3) leave critical section

    sem_post(&b.full);                                  // 4) tell the consumer: one more message
    return true;
}

std::string format_message(const Message& m) {
    if (m.kind == SYSTEM_MSG) return std::string("* ") + m.text;
    std::tm tm_buf{};
    localtime_r(&m.time, &tm_buf);
    char t[8];
    std::strftime(t, sizeof(t), "%H:%M", &tm_buf);
    std::string line = std::string("[") + t + "] ";
    if (m.kind == PRIVATE_MSG) line += "(private) ";
    return line + m.from + ": " + m.text;
}

}  // namespace

// ------------------------------------------------------------------ ShmChat
ShmChat::~ShmChat() { leave(); }

void ShmChat::notify_others_locked(const std::string& text) {
    for (Mailbox& b : room_->box)
        if (b.active && &b != box_) deliver(b, SYSTEM_MSG, "", text);
}

bool ShmChat::join(const std::string& name, std::string& error) {
    if (room_) { error = "Already joined"; return false; }
    if (!valid_name(name)) { error = "Invalid name (use 1-20 letters, digits, _ or -)"; return false; }

    // ---- 1) global lock (named semaphore) so two processes never create/delete the memory at once
    init_lock_ = sem_open(LOCK_NAME, O_CREAT, 0666, 1);
    if (init_lock_ == SEM_FAILED) {
        init_lock_ = nullptr;
        error = std::string("sem_open failed: ") + std::strerror(errno);
        return false;
    }
    if (!sem_wait_ms(init_lock_, 5000)) {
        sem_close(init_lock_);
        init_lock_ = nullptr;
        error = "Timed out waiting for the global lock.\n"
                "If no chat window is open, delete the leftovers with:\n"
                "rm -f /dev/shm/sem.os_chat_lock /dev/shm/os_chat_shm";
        return false;
    }

    // Undo everything and report an error (used for every failure below).
    auto fail = [&](const std::string& msg) {
        error = msg;
        if (room_) {
            if (count_active(room_) == 0) shm_unlink(SHM_NAME);   // nobody uses it -> remove it
            munmap(room_, sizeof(SharedRoom));
            room_ = nullptr;
        }
        sem_post(init_lock_);
        sem_close(init_lock_);
        init_lock_ = nullptr;
        return false;
    };

    // ---- 2) create (first user) or open (everybody else) the shared memory
    int fd = shm_open(SHM_NAME, O_CREAT | O_RDWR, 0666);
    if (fd < 0) return fail(std::string("shm_open failed: ") + std::strerror(errno));

    struct stat st{};
    if (fstat(fd, &st) < 0) { close(fd); return fail("fstat failed"); }
    const bool creator = (st.st_size == 0);                      // brand-new object -> we initialise it

    if (creator && ftruncate(fd, sizeof(SharedRoom)) < 0) {      // set its size (zero-filled)
        close(fd);
        shm_unlink(SHM_NAME);
        return fail(std::string("ftruncate failed: ") + std::strerror(errno));
    }
    if (!creator && st.st_size != static_cast<off_t>(sizeof(SharedRoom))) {
        close(fd);
        return fail("Old shared memory layout found. Delete it with:  rm -f /dev/shm/os_chat_shm");
    }

    void* p = mmap(nullptr, sizeof(SharedRoom), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);                                                   // the mapping stays valid
    if (p == MAP_FAILED) return fail(std::string("mmap failed: ") + std::strerror(errno));
    room_ = static_cast<SharedRoom*>(p);

    if (creator) sem_init(&room_->table_mutex, /*pshared=*/1, /*value=*/1);

    // ---- 3) register ourselves in the user table (critical section)
    sem_wait_retry(&room_->table_mutex);

    for (Mailbox& b : room_->box)                                // forget users whose process crashed
        if (b.active && kill(b.pid, 0) == -1 && errno == ESRCH) b.active = 0;

    int  slot = -1;
    bool name_taken = false;
    for (int i = 0; i < MAX_USERS; ++i) {
        const Mailbox& b = room_->box[i];
        if (b.active) { if (name == b.name) name_taken = true; }
        else if (slot < 0) slot = i;
    }
    if (name_taken || slot < 0) {
        sem_post(&room_->table_mutex);
        return fail(name_taken ? "That name is already in use" : "The chat room is full (max 8 users)");
    }

    Mailbox& b = room_->box[slot];
    sem_init(&b.empty, 1, QUEUE_SIZE);        // all slots free
    sem_init(&b.full,  1, 0);                 // no messages yet
    sem_init(&b.mutex, 1, 1);                 // unlocked
    b.head = b.tail = 0;
    b.pid = getpid();
    copy_str(b.name, sizeof(b.name), name);
    b.active = 1;

    box_  = &b;
    name_ = name;
    notify_others_locked(name + " joined the chat");
    sem_post(&room_->table_mutex);
    sem_post(init_lock_);

    // ---- 4) start the consumer thread
    running_  = true;
    receiver_ = std::thread(&ShmChat::receiver_loop, this);
    return true;
}

// CONSUMER thread: sleeps on `full` until a message arrives, then takes it out.
void ShmChat::receiver_loop() {
    for (;;) {
        if (sem_wait(&box_->full) == -1) {                // 1) sleep until a message exists
            if (errno == EINTR) continue;
            break;
        }
        if (!running_) break;                             //    (leave() wakes us up on purpose)

        sem_wait_retry(&box_->mutex);                     // 2) enter critical section
        Message m = box_->queue[box_->head];
        box_->head = (box_->head + 1) % QUEUE_SIZE;
        sem_post(&box_->mutex);                           // 3) leave critical section

        sem_post(&box_->empty);                           // 4) one more free slot for producers

        if (on_message_) on_message_(format_message(m));
    }
}

void ShmChat::leave() {
    if (!room_) return;

    // ---- 1) stop the consumer thread: flag it, wake it, wait for it
    running_ = false;
    sem_post(&box_->full);
    if (receiver_.joinable()) receiver_.join();

    // ---- 2) unregister (under the global lock so the "last user deletes memory" step is safe)
    const bool have_lock = sem_wait_ms(init_lock_, 5000);

    sem_wait_retry(&room_->table_mutex);
    notify_others_locked(name_ + " left the chat");
    box_->active = 0;
    sem_destroy(&box_->empty);
    sem_destroy(&box_->full);
    sem_destroy(&box_->mutex);
    sem_post(&room_->table_mutex);

    if (count_active(room_) == 0) shm_unlink(SHM_NAME);          // last one out removes the memory

    // ---- 3) detach
    munmap(room_, sizeof(SharedRoom));
    room_ = nullptr;
    box_  = nullptr;
    if (have_lock) sem_post(init_lock_);
    sem_close(init_lock_);
    init_lock_ = nullptr;
}

bool ShmChat::send_public(const std::string& text, std::string& error) {
    if (!room_) { error = "Not joined"; return false; }
    int dropped = 0;

    sem_wait_retry(&room_->table_mutex);                         // nobody can join/leave while we send
    for (Mailbox& b : room_->box) {
        if (!b.active || &b == box_) continue;
        if (!deliver(b, PUBLIC_MSG, name_, text)) ++dropped;
    }
    sem_post(&room_->table_mutex);

    if (dropped > 0) {
        error = std::to_string(dropped) + " user(s) did not receive it (their mailbox is full)";
        return false;
    }
    return true;
}

bool ShmChat::send_private(const std::string& to, const std::string& text, std::string& error) {
    if (!room_) { error = "Not joined"; return false; }
    bool found = false, ok = false;

    sem_wait_retry(&room_->table_mutex);
    for (Mailbox& b : room_->box) {
        if (b.active && &b != box_ && to == b.name) {
            found = true;
            ok = deliver(b, PRIVATE_MSG, name_, text);
            break;
        }
    }
    sem_post(&room_->table_mutex);

    if (!found) { error = "No such user: " + to; return false; }
    if (!ok)    { error = to + "'s mailbox is full"; return false; }
    return true;
}

std::vector<std::string> ShmChat::online_users() {
    std::vector<std::string> users;
    if (!room_) return users;
    sem_wait_retry(&room_->table_mutex);
    for (const Mailbox& b : room_->box)
        if (b.active) users.emplace_back(b.name);
    sem_post(&room_->table_mutex);
    return users;
}
