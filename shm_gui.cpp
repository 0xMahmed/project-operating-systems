// shm_gui.cpp  -  PART B : the chat PROGRAM with a GUI (shared memory + semaphores)
//
// Start this program several times (one process per user) on the SAME machine:
//     ./shm_chat alice        ./shm_chat bob        ./shm_chat carol
//
//   Thread 1 (main)     : the GUI event loop
//   Thread 2 (consumer) : inside ShmChat, sleeps on a semaphore and wakes up
//                         whenever another process puts a message in our mailbox.
#include <FL/Fl.H>
#include <FL/fl_ask.H>

#include <ctime>
#include <string>

#include "../common/chat_window.hpp"
#include "shm_chat.hpp"

static std::string now_hhmm() {
    std::time_t t = std::time(nullptr);
    std::tm tm_buf{};
    localtime_r(&t, &tm_buf);
    char buf[8];
    std::strftime(buf, sizeof(buf), "%H:%M", &tm_buf);
    return buf;
}

// Called in the GUI thread every time the user presses Enter / Send.
static void handle_input(ShmChat& chat, ChatWindow& win, const std::string& text) {
    std::string error;

    if (text == "/quit") {
        win.hide();                                    // makes Fl::run() return
    } else if (text == "/users") {
        std::string list = "* Online users:";
        for (const std::string& u : chat.online_users()) list += " " + u;
        win.append_in_gui_thread(list);
    } else if (text.rfind("/w ", 0) == 0) {
        std::string rest = text.substr(3);
        size_t sp = rest.find(' ');
        if (sp == std::string::npos) {
            win.append_in_gui_thread("* Usage: /w <user> <message>");
            return;
        }
        std::string to = rest.substr(0, sp), msg = rest.substr(sp + 1);
        if (chat.send_private(to, msg, error))
            win.append_in_gui_thread("[" + now_hhmm() + "] (private to " + to + "): " + msg);
        else
            win.append_in_gui_thread("* " + error);
    } else {
        if (chat.send_public(text, error))
            win.append_in_gui_thread("[" + now_hhmm() + "] " + chat.name() + ": " + text);
        else
            win.append_in_gui_thread("* " + error);
    }
}

int main(int argc, char** argv) {
    Fl::lock();                      // REQUIRED once, in the main thread, to enable Fl::awake()
    Fl::scheme("gtk+");

    std::string name = (argc > 1) ? argv[1] : "";
    if (name.empty()) {
        const char* s = fl_input("Choose your username:", "");
        if (!s) return 0;
        name = s;
    }

    ChatWindow win("Shared-Memory Chat - " + name);
    ShmChat chat;

    // Messages written by other processes arrive in the consumer thread.
    chat.set_on_message([&win](const std::string& line) { win.append(line); });
    win.on_send = [&](const std::string& text) { handle_input(chat, win, text); };

    std::string error;
    if (!chat.join(name, error)) {
        fl_alert("Could not join the chat:\n%s", error.c_str());
        return 1;
    }

    win.append_in_gui_thread("You joined as '" + name + "' (shared memory + semaphores)");
    win.append_in_gui_thread("Commands:  /w <user> <message>   /users   /quit");
    win.show();
    win.focus_input();

    int rc = Fl::run();              // GUI loop; returns when the window is closed
    chat.leave();                    // stop thread, unregister, last user removes the memory
    return rc;
}
