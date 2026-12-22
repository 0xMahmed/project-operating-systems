// client_gui.cpp  -  PART A : the chat CLIENT with a GUI (sockets + threads)
//
//   Thread 1 (main)     : runs the GUI event loop (Fl::run)
//   Thread 2 (receiver) : lives inside ChatClient, blocks on recv(),
//                         and pushes every received line into the window.
//
// Build:  see Makefile            Run: ./socket_client [host] [port] [name]
#include <FL/Fl.H>
#include <FL/fl_ask.H>

#include <cstdlib>
#include <string>

#include "../common/chat_window.hpp"
#include "chat_client.hpp"

int main(int argc, char** argv) {
    Fl::lock();                    // REQUIRED once, in the main thread, to enable Fl::awake()
    Fl::scheme("gtk+");

    // ---- 1) ask the user for the connection details (or take them from argv)
    std::string host = (argc > 1) ? argv[1] : "";
    std::string port_text = (argc > 2) ? argv[2] : "";
    std::string name = (argc > 3) ? argv[3] : "";

    // fl_input() returns a pointer to an internal buffer -> copy it immediately.
    if (host.empty()) {
        const char* s = fl_input("Server IP address or hostname:", "127.0.0.1");
        if (!s) return 0;
        host = s;
    }
    if (port_text.empty()) {
        const char* s = fl_input("Server port:", "5000");
        if (!s) return 0;
        port_text = s;
    }
    if (name.empty()) {
        const char* s = fl_input("Choose your username:", "");
        if (!s) return 0;
        name = s;
    }
    int port = std::atoi(port_text.c_str());

    // ---- 2) build the window and connect the network callbacks to it
    ChatWindow win("Socket Chat - " + name);
    ChatClient client;

    client.set_on_line([&win](const std::string& line) { win.append(line); });   // receiver thread
    client.set_on_closed([&win]() { win.append("*** Disconnected from the server ***"); });

    win.on_send = [&](const std::string& text) {                                  // GUI thread
        if (!client.send_line(text)) win.append("*** Message NOT sent (not connected) ***");
    };

    // ---- 3) connect + login
    std::string error;
    if (!client.connect_to(host, port, name, error)) {
        fl_alert("Could not connect:\n%s", error.c_str());
        return 1;
    }

    // We are in the GUI thread here, so we can write to the window directly
    // (this also guarantees these two lines appear before anything received).
    win.append_in_gui_thread("Connected to " + host + ":" + std::to_string(port) + " as " + name);
    win.append_in_gui_thread("Commands:  /w <user> <message>   /users   /quit");
    win.show();
    win.focus_input();

    int rc = Fl::run();            // GUI loop; returns when the window is closed
    client.disconnect();           // stop the receiver thread, close the socket
    return rc;
}
