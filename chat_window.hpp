// chat_window.hpp  -  the simple GUI used by BOTH chat systems (FLTK library)
//
//   +----------------------------------+
//   |  message history (read-only)     |
//   |                                  |
//   +----------------------------------+
//   | [ type a message...   ] [ Send ] |
//   +----------------------------------+
//
// THREADS + GUI:  GUI toolkits are NOT thread-safe: only the main thread may
// touch widgets.  Our network / shared-memory code receives messages in a
// *different* thread, so it calls append(), which uses Fl::awake() to ask the
// main thread to do the real work.  (main() must call Fl::lock() once first.)
#pragma once

#include <FL/Fl.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Text_Buffer.H>
#include <FL/Fl_Text_Display.H>
#include <FL/Fl_Window.H>

#include <functional>
#include <memory>
#include <string>

class ChatWindow : public Fl_Window {
public:
    // Called (in the GUI thread) when the user presses Enter or the Send button.
    std::function<void(const std::string&)> on_send;

    explicit ChatWindow(const std::string& title)
        : Fl_Window(520, 460), title_(title) {
        label(title_.c_str());

        display_ = new Fl_Text_Display(10, 10, 500, 390);
        buffer_  = new Fl_Text_Buffer();
        display_->buffer(buffer_);
        display_->wrap_mode(Fl_Text_Display::WRAP_AT_BOUNDS, 0);

        input_ = new Fl_Input(10, 410, 420, 36);
        input_->when(FL_WHEN_ENTER_KEY_ALWAYS);          // callback on Enter
        input_->callback(&ChatWindow::send_cb, this);

        send_button_ = new Fl_Button(440, 410, 70, 36, "Send");
        send_button_->callback(&ChatWindow::send_cb, this);
        end();
    }

    ~ChatWindow() override {
        display_->buffer(nullptr);   // detach first, otherwise the display crashes
        delete buffer_;              // when it is destroyed after the buffer
    }

    // Safe to call from ANY thread.
    void append(const std::string& line) {
        struct Job { ChatWindow* win; std::string text; };
        Fl::awake(
            [](void* p) {                               // runs later, in the GUI thread
                std::unique_ptr<Job> job(static_cast<Job*>(p));
                job->win->append_in_gui_thread(job->text);
            },
            new Job{this, line});
    }

    // Only the GUI thread may call this directly.
    void append_in_gui_thread(const std::string& line) {
        buffer_->append(line.c_str());
        buffer_->append("\n");
        display_->insert_position(buffer_->length());
        display_->show_insert_position();                // auto-scroll to the newest line
    }

    void focus_input() { Fl::focus(input_); }

    // Do not let the Escape key close the whole application by accident.
    int handle(int event) override {
        if (event == FL_SHORTCUT && Fl::event_key() == FL_Escape) return 1;
        return Fl_Window::handle(event);
    }

private:
    static void send_cb(Fl_Widget*, void* self) {
        auto* w = static_cast<ChatWindow*>(self);
        std::string text = w->input_->value();
        // trim spaces
        size_t b = text.find_first_not_of(" \t");
        size_t e = text.find_last_not_of(" \t");
        if (b == std::string::npos) return;
        text = text.substr(b, e - b + 1);
        w->input_->value("");
        if (w->on_send) w->on_send(text);
        Fl::focus(w->input_);
    }

    std::string      title_;
    Fl_Text_Display* display_;
    Fl_Text_Buffer*  buffer_;
    Fl_Input*        input_;
    Fl_Button*       send_button_;
};
