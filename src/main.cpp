// main.cpp
// ---------------------------------------------------------------------------
// Desktop GUI for the sleep monitor, built with FLTK (a small, dependency
// light, cross-platform GUI toolkit available on Linux and macOS through
// the system package manager).
//
// The audio/analysis engine (SleepMonitorEngine) runs on its own background
// thread and never touches any GUI widget directly. Its callbacks only push
// data into a small mutex-protected SharedState struct. A timer on the main
// (GUI) thread polls that state ~7 times per second and updates the
// widgets. This keeps all FLTK calls on the main thread, which is required
// by the toolkit, without needing FLTK's more complex Fl::lock() threading
// model.
// ---------------------------------------------------------------------------
#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Progress.H>
#include <FL/Fl_Text_Buffer.H>
#include <FL/Fl_Text_Display.H>
#include <FL/Fl_Window.H>
#include <FL/fl_ask.H>

#include <deque>
#include <mutex>
#include <sstream>
#include <string>

#include "sleep_monitor_engine.h"

namespace {

// Data shared between the engine's background thread (writer) and the GUI
// timer on the main thread (reader). All access must go through mutex_.
struct SharedState {
    std::mutex mutex;
    std::deque<std::string> pendingLogLines;
    std::string status = "Stopped";
    bool statusChanged = false;
    double level = 0.0;
    int snores = 0;
    int noises = 0;
    bool countsChanged = false;
};

SharedState g_state;

}  // namespace

class SleepMonitorWindow : public Fl_Window {
public:
    SleepMonitorWindow(int w, int h, const char* title) : Fl_Window(w, h, title) {
        statusBox_ = new Fl_Box(20, 15, w - 40, 25, "Status: Stopped");
        statusBox_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        statusBox_->labelfont(FL_BOLD);

        new Fl_Box(20, 50, 80, 20, "Level:");
        levelBar_ = new Fl_Progress(100, 50, w - 220, 20);
        levelBar_->minimum(0.0f);
        levelBar_->maximum(0.2f);  // rough visual scale for typical mic RMS values
        levelBar_->color(FL_BACKGROUND2_COLOR, FL_GREEN);

        countsBox_ = new Fl_Box(20, 80, w - 40, 20, "Snores: 0    Noises: 0");
        countsBox_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

        sessionBox_ = new Fl_Box(20, 105, w - 40, 40, "Session: (not started)");
        sessionBox_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);

        startBtn_ = new Fl_Button(20, 155, 140, 30, "Start Monitoring");
        startBtn_->callback(startCallback, this);

        stopBtn_ = new Fl_Button(170, 155, 100, 30, "Stop");
        stopBtn_->callback(stopCallback, this);
        stopBtn_->deactivate();

        buffer_ = new Fl_Text_Buffer();
        logDisplay_ = new Fl_Text_Display(20, 195, w - 40, h - 215);
        logDisplay_->buffer(buffer_);
        logDisplay_->textfont(FL_COURIER);
        logDisplay_->textsize(12);

        end();
        resizable(logDisplay_);

        engine_.setLogCallback([](const std::string& msg) {
            std::lock_guard<std::mutex> lock(g_state.mutex);
            g_state.pendingLogLines.push_back(msg);
        });
        engine_.setStatusCallback([](const std::string& s) {
            std::lock_guard<std::mutex> lock(g_state.mutex);
            g_state.status = s;
            g_state.statusChanged = true;
        });
        engine_.setLevelCallback([](double rms) {
            std::lock_guard<std::mutex> lock(g_state.mutex);
            g_state.level = rms;
        });
        engine_.setCountsCallback([](int snores, int noises) {
            std::lock_guard<std::mutex> lock(g_state.mutex);
            g_state.snores = snores;
            g_state.noises = noises;
            g_state.countsChanged = true;
        });

        Fl::add_timeout(0.15, timerCallback, this);
    }

    ~SleepMonitorWindow() override {
        Fl::remove_timeout(timerCallback, this);
        if (engine_.isRunning()) engine_.stop();
    }

    // Called from the window's close callback (clicking the X button).
    void requestClose() {
        if (engine_.isRunning()) {
            appendLog("Stopping monitoring before exit...");
            engine_.stop();
        }
    }

private:
    static void startCallback(Fl_Widget*, void* data) {
        static_cast<SleepMonitorWindow*>(data)->onStart();
    }
    static void stopCallback(Fl_Widget*, void* data) {
        static_cast<SleepMonitorWindow*>(data)->onStop();
    }
    static void timerCallback(void* data) {
        auto* self = static_cast<SleepMonitorWindow*>(data);
        self->onTimer();
        Fl::repeat_timeout(0.15, timerCallback, data);
    }

    void onStart() {
        if (engine_.isRunning()) return;
        buffer_->text("");
        if (!engine_.start()) {
            fl_alert("Could not start monitoring. Check that a microphone is connected.");
            return;
        }
        startBtn_->deactivate();
        stopBtn_->activate();
    }

    void onStop() {
        if (!engine_.isRunning()) return;
        stopBtn_->deactivate();
        engine_.stop();
        startBtn_->activate();
    }

    void appendLog(const std::string& line) {
        buffer_->append((line + "\n").c_str());
        logDisplay_->scroll(buffer_->count_lines(0, buffer_->length()), 0);
    }

    void onTimer() {
        std::deque<std::string> lines;
        std::string status;
        bool statusChanged = false;
        double level = 0.0;
        int snores = 0, noises = 0;
        bool countsChanged = false;

        {
            std::lock_guard<std::mutex> lock(g_state.mutex);
            std::swap(lines, g_state.pendingLogLines);
            status = g_state.status;
            statusChanged = g_state.statusChanged;
            g_state.statusChanged = false;
            level = g_state.level;
            snores = g_state.snores;
            noises = g_state.noises;
            countsChanged = g_state.countsChanged;
            g_state.countsChanged = false;
        }

        for (const auto& line : lines) appendLog(line);

        if (statusChanged) {
            std::string text = "Status: " + status;
            statusBox_->copy_label(text.c_str());
        }

        levelBar_->value(static_cast<float>(level));

        if (countsChanged) {
            std::ostringstream oss;
            oss << "Snores: " << snores << "    Noises: " << noises;
            countsBox_->copy_label(oss.str().c_str());
        }

        std::string sessionPath = engine_.sessionFolderPath();
        if (!sessionPath.empty()) {
            std::string text = "Session: " + sessionPath;
            sessionBox_->copy_label(text.c_str());
        }

        // If the engine stopped on its own (e.g. audio device error), make
        // sure the buttons reflect the actual state.
        if (!engine_.isRunning() && stopBtn_->active()) {
            stopBtn_->deactivate();
            startBtn_->activate();
        }
    }

    Fl_Box* statusBox_ = nullptr;
    Fl_Progress* levelBar_ = nullptr;
    Fl_Box* countsBox_ = nullptr;
    Fl_Box* sessionBox_ = nullptr;
    Fl_Button* startBtn_ = nullptr;
    Fl_Button* stopBtn_ = nullptr;
    Fl_Text_Buffer* buffer_ = nullptr;
    Fl_Text_Display* logDisplay_ = nullptr;

    SleepMonitorEngine engine_;
};

namespace {
void windowCloseCallback(Fl_Widget* w, void*) {
    auto* win = static_cast<SleepMonitorWindow*>(w);
    win->requestClose();
    win->hide();
}
}  // namespace

int main(int argc, char** argv) {
    Fl::visual(FL_DOUBLE | FL_INDEX);

    auto* window = new SleepMonitorWindow(720, 520, "Sleep Monitor");
    window->callback(windowCloseCallback);
    window->show(argc, argv);

    return Fl::run();
}
