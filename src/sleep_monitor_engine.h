// sleep_monitor_engine.h
// ---------------------------------------------------------------------------
// Core sleep-monitoring engine: microphone capture, event detection,
// spectral analysis and snore/noise classification. This class has no UI
// dependency of any kind -- it can be driven from a GUI, a CLI, or a test
// harness. All communication towards the outside world happens through the
// callbacks below, which are invoked from a background thread, so any
// callback that touches UI state must marshal the data to the UI thread
// itself (do not call UI toolkit functions directly from these callbacks).
// ---------------------------------------------------------------------------
#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

class SleepMonitorEngine {
public:
    // Called with a human-readable log line every time something worth
    // reporting happens (calibration info, a detected event, warnings...).
    using LogCallback = std::function<void(const std::string&)>;
    // Called whenever the high-level state changes, e.g. "Calibrating",
    // "Monitoring", "Stopped", "Error".
    using StatusCallback = std::function<void(const std::string&)>;
    // Called continuously with the current input RMS level, useful for a
    // live level meter.
    using LevelCallback = std::function<void(double)>;
    // Called whenever the snore/noise counters change: (snoreCount, noiseCount).
    using CountsCallback = std::function<void(int, int)>;

    SleepMonitorEngine();
    ~SleepMonitorEngine();

    SleepMonitorEngine(const SleepMonitorEngine&) = delete;
    SleepMonitorEngine& operator=(const SleepMonitorEngine&) = delete;

    // These setters must be called before start() (they are not
    // thread-safe against a running background thread).
    void setLogCallback(LogCallback cb);
    void setStatusCallback(StatusCallback cb);
    void setLevelCallback(LevelCallback cb);
    void setCountsCallback(CountsCallback cb);

    // Creates a new "session_<date>" folder, opens the microphone and starts
    // a background thread that calibrates the background noise and then
    // continuously monitors, detects and classifies sound events. Returns
    // false if a session is already running.
    bool start();

    // Requests the background thread to stop, finalizes any event currently
    // being recorded, closes the audio device and blocks until the thread
    // has fully exited. Safe to call even if start() was never called or
    // the engine already stopped by itself.
    void stop();

    bool isRunning() const;

    // Absolute path of the current (or most recent) session folder, or an
    // empty string if no session has started yet. Thread-safe.
    std::string sessionFolderPath() const;

private:
    void run();  // background thread entry point

    void log(const std::string& msg);
    void setStatus(const std::string& status);
    void reportLevel(double rms);
    void reportCounts();
    void setSessionPathStr(const std::string& path);

    std::thread worker_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopRequested_{false};

    std::atomic<int> snoreCount_{0};
    std::atomic<int> noiseCount_{0};

    mutable std::mutex sessionPathMutex_;
    std::string sessionPathStr_;

    LogCallback logCb_;
    StatusCallback statusCb_;
    LevelCallback levelCb_;
    CountsCallback countsCb_;
};
