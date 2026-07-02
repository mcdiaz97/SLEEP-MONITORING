// sleep_monitor_engine.cpp
// ---------------------------------------------------------------------------
// See sleep_monitor_engine.h for the public interface. This file contains
// the full audio pipeline: PortAudio capture, WAV writing, FFT-based
// spectral analysis, autocorrelation-based periodicity estimation, and the
// weighted-score snore/noise classifier.
//
// DETECTION NOTE (classifier tuning):
//   Real microphones (especially laptop/webcam/phone mics) often roll off
//   low frequencies and behave differently from one another, so a strict
//   "all thresholds must pass" rule tends to misclassify real snores as
//   noise. This engine uses a weighted scoring system instead: several
//   independent features (low-band energy ratio, spectral centroid,
//   periodicity/harmonicity, duration, zero-crossing rate) each contribute
//   a partial score between 0 and 1, and the event is classified as a
//   snore if the combined weighted score passes SNORE_SCORE_THRESHOLD.
//   Every event is logged with its full feature breakdown to
//   detection_log.csv inside the session folder, so if the classifier still
//   gets it wrong for a given voice/microphone, the log can be inspected to
//   see which feature is off and the corresponding constant below can be
//   adjusted.
// ---------------------------------------------------------------------------
#include "sleep_monitor_engine.h"

#include <portaudio.h>

#include <algorithm>
#include <chrono>
#include <complex>
#include <cstdint>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <vector>

namespace fs = std::filesystem;

namespace {

// =============================================================================
// CONFIGURATION (tune according to your microphone and environment)
// =============================================================================
namespace cfg {
constexpr int SAMPLE_RATE = 44100;                // Hz
constexpr int CHANNELS = 1;                       // mono
constexpr unsigned long FRAMES_PER_BUFFER = 1024;  // ~23 ms at 44.1kHz

constexpr double CALIBRATION_SECONDS = 10.0;   // initial background calibration length
constexpr double ENERGY_THRESHOLD_MULT = 2.5;  // threshold = background_noise * this factor
constexpr double MIN_ABS_THRESHOLD = 0.004;    // minimum absolute RMS threshold (avoids a
                                                // ridiculously low threshold in very quiet
                                                // rooms)

constexpr double HANGOVER_SECONDS = 0.6;     // sustained silence needed to close an event
constexpr double PRE_ROLL_SECONDS = 0.3;     // audio kept before the trigger point
constexpr double MIN_EVENT_DURATION = 0.25;  // shorter events are discarded (clicks, etc.)
constexpr double MAX_EVENT_DURATION = 8.0;   // forced maximum length of a single event

// --- Snore classification features & weights -----------------------------
constexpr double SNORE_LOWBAND_MIN_HZ = 20.0;
constexpr double SNORE_LOWBAND_MAX_HZ = 500.0;
constexpr double SNORE_LOWBAND_TARGET_RATIO = 0.40;

constexpr double SNORE_CENTROID_MAX_HZ = 900.0;
constexpr double SNORE_ZCR_MAX_HZ = 600.0;

constexpr double SNORE_PERIODICITY_MIN_HZ = 50.0;
constexpr double SNORE_PERIODICITY_MAX_HZ = 500.0;

constexpr double SNORE_MIN_DURATION_S = 0.3;
constexpr double SNORE_MAX_DURATION_S = 6.0;

constexpr double W_LOWBAND = 0.30;
constexpr double W_CENTROID = 0.15;
constexpr double W_PERIODICITY = 0.35;
constexpr double W_DURATION = 0.10;
constexpr double W_ZCR = 0.10;

constexpr double SNORE_SCORE_THRESHOLD = 0.50;

constexpr size_t FFT_FRAME_SIZE = 2048;  // must be a power of 2
constexpr size_t FFT_HOP_SIZE = 1024;    // 50% overlap
}  // namespace cfg

// =============================================================================
// TIME UTILITIES
// =============================================================================
std::string sessionDateString() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tm, "%Y-%m-%d_%H-%M-%S");
    return oss.str();
}

std::string eventTimestampString() {
    auto now = std::chrono::system_clock::now();
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  now.time_since_epoch()) %
              1000;
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tm, "%H-%M-%S") << "-" << std::setfill('0')
        << std::setw(3) << ms.count();
    return oss.str();
}

// =============================================================================
// .WAV FILE WRITING (16-bit PCM, mono)
// =============================================================================
bool writeWavFile(const std::string& path, const std::vector<float>& samples,
                   int sampleRate) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;

    const int16_t numChannels = 1;
    const int16_t bitsPerSample = 16;
    const int32_t byteRate = sampleRate * numChannels * bitsPerSample / 8;
    const int16_t blockAlign = numChannels * bitsPerSample / 8;
    const int32_t dataSize = static_cast<int32_t>(samples.size() * sizeof(int16_t));
    const int32_t chunkSize = 36 + dataSize;
    const int32_t subchunk1Size = 16;
    const int16_t audioFormat = 1;  // PCM

    f.write("RIFF", 4);
    f.write(reinterpret_cast<const char*>(&chunkSize), 4);
    f.write("WAVE", 4);
    f.write("fmt ", 4);
    f.write(reinterpret_cast<const char*>(&subchunk1Size), 4);
    f.write(reinterpret_cast<const char*>(&audioFormat), 2);
    f.write(reinterpret_cast<const char*>(&numChannels), 2);
    f.write(reinterpret_cast<const char*>(&sampleRate), 4);
    f.write(reinterpret_cast<const char*>(&byteRate), 4);
    f.write(reinterpret_cast<const char*>(&blockAlign), 2);
    f.write(reinterpret_cast<const char*>(&bitsPerSample), 2);
    f.write("data", 4);
    f.write(reinterpret_cast<const char*>(&dataSize), 4);

    for (float s : samples) {
        float clamped = std::max(-1.0f, std::min(1.0f, s));
        int16_t val = static_cast<int16_t>(clamped * 32767.0f);
        f.write(reinterpret_cast<const char*>(&val), 2);
    }
    return f.good();
}

// =============================================================================
// FFT (Cooley-Tukey, radix-2, iterative). Size must be a power of 2.
// =============================================================================
void fft(std::vector<std::complex<double>>& a) {
    const size_t n = a.size();
    if (n <= 1) return;

    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }

    for (size_t len = 2; len <= n; len <<= 1) {
        double ang = -2.0 * M_PI / static_cast<double>(len);
        std::complex<double> wlen(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (size_t j = 0; j < len / 2; ++j) {
                std::complex<double> u = a[i + j];
                std::complex<double> v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
}

// =============================================================================
// SPECTRAL ANALYSIS AND CLASSIFICATION (SNORE vs. NOISE)
// =============================================================================
struct SpectralFeatures {
    double lowBandRatio = 0.0;
    double spectralCentroid = 0.0;
    double dominantFreq = 0.0;
    double zeroCrossingRate = 0.0;
    double periodicity = 0.0;
};

struct ClassificationResult {
    bool isSnore = false;
    double score = 0.0;
    double sLowBand = 0.0;
    double sCentroid = 0.0;
    double sPeriodicity = 0.0;
    double sDuration = 0.0;
    double sZcr = 0.0;
};

double computeRms(const float* data, size_t n) {
    if (n == 0) return 0.0;
    double sum = 0.0;
    for (size_t i = 0; i < n; ++i) {
        double v = data[i];
        sum += v * v;
    }
    return std::sqrt(sum / static_cast<double>(n));
}

double computePeriodicityScore(const std::vector<float>& samples, int sampleRate) {
    if (samples.size() < 512) return 0.0;

    const size_t winLen = std::min(samples.size(), cfg::FFT_FRAME_SIZE);
    size_t hop = std::max<size_t>(1, winLen / 2);

    size_t bestStart = 0;
    double bestRms = -1.0;
    if (samples.size() <= winLen) {
        bestStart = 0;
    } else {
        for (size_t start = 0; start + winLen <= samples.size(); start += hop) {
            double rms = computeRms(&samples[start], winLen);
            if (rms > bestRms) {
                bestRms = rms;
                bestStart = start;
            }
        }
    }

    const size_t actualLen = std::min(winLen, samples.size() - bestStart);
    if (actualLen < 512) return 0.0;

    const float* seg = &samples[bestStart];

    size_t lagMin = std::max<size_t>(
        1, static_cast<size_t>(sampleRate / cfg::SNORE_PERIODICITY_MAX_HZ));
    size_t lagMax = std::min(
        actualLen / 2, static_cast<size_t>(sampleRate / cfg::SNORE_PERIODICITY_MIN_HZ));
    if (lagMax <= lagMin) return 0.0;

    double bestAcf = 0.0;
    for (size_t lag = lagMin; lag <= lagMax; ++lag) {
        size_t n = actualLen - lag;
        if (n < 32) break;

        double num = 0.0, energyBase = 0.0, energyLag = 0.0;
        for (size_t i = 0; i < n; ++i) {
            double a = seg[i];
            double b = seg[i + lag];
            num += a * b;
            energyBase += a * a;
            energyLag += b * b;
        }
        if (energyBase < 1e-9 || energyLag < 1e-9) continue;

        double acf = num / std::sqrt(energyBase * energyLag);
        if (acf > bestAcf) bestAcf = acf;
    }

    return std::clamp(bestAcf, 0.0, 1.0);
}

SpectralFeatures analyzeEvent(const std::vector<float>& samples, int sampleRate) {
    SpectralFeatures result;
    const size_t n = samples.size();
    if (n < 256) return result;

    static std::vector<double> window;
    if (window.size() != cfg::FFT_FRAME_SIZE) {
        window.resize(cfg::FFT_FRAME_SIZE);
        for (size_t i = 0; i < cfg::FFT_FRAME_SIZE; ++i) {
            window[i] = 0.54 - 0.46 * std::cos(2.0 * M_PI * i /
                                                 (cfg::FFT_FRAME_SIZE - 1));
        }
    }

    size_t numFrames = 0;
    double sumLowRatio = 0.0;
    double sumCentroid = 0.0;
    double sumDominant = 0.0;

    for (size_t start = 0; start < n; start += cfg::FFT_HOP_SIZE) {
        std::vector<std::complex<double>> buf(cfg::FFT_FRAME_SIZE, {0.0, 0.0});
        size_t avail = std::min(cfg::FFT_FRAME_SIZE, n - start);
        if (avail < cfg::FFT_FRAME_SIZE / 4) break;

        for (size_t i = 0; i < avail; ++i) {
            buf[i] = samples[start + i] * window[i];
        }

        fft(buf);

        const size_t half = cfg::FFT_FRAME_SIZE / 2;
        double lowEnergy = 0.0, totalEnergy = 0.0;
        double centroidNum = 0.0, centroidDen = 0.0;
        double maxMag = -1.0, domFreq = 0.0;

        for (size_t k = 1; k < half; ++k) {
            double mag = std::abs(buf[k]);
            double freq = static_cast<double>(k) * sampleRate / cfg::FFT_FRAME_SIZE;
            double energy = mag * mag;

            totalEnergy += energy;
            if (freq >= cfg::SNORE_LOWBAND_MIN_HZ && freq <= cfg::SNORE_LOWBAND_MAX_HZ) {
                lowEnergy += energy;
            }
            centroidNum += freq * mag;
            centroidDen += mag;
            if (mag > maxMag) {
                maxMag = mag;
                domFreq = freq;
            }
        }

        if (totalEnergy < 1e-12) continue;

        sumLowRatio += lowEnergy / totalEnergy;
        sumCentroid += (centroidDen > 1e-12 ? centroidNum / centroidDen : 0.0);
        sumDominant += domFreq;
        ++numFrames;

        if (start + cfg::FFT_FRAME_SIZE >= n) break;
    }

    if (numFrames == 0) return result;

    result.lowBandRatio = sumLowRatio / numFrames;
    result.spectralCentroid = sumCentroid / numFrames;
    result.dominantFreq = sumDominant / numFrames;

    size_t crossings = 0;
    for (size_t i = 1; i < n; ++i) {
        bool prevPos = samples[i - 1] >= 0.0f;
        bool curPos = samples[i] >= 0.0f;
        if (prevPos != curPos) ++crossings;
    }
    result.zeroCrossingRate =
        static_cast<double>(crossings) / n * sampleRate / 2.0;

    result.periodicity = computePeriodicityScore(samples, sampleRate);

    return result;
}

ClassificationResult classifySound(const SpectralFeatures& f, double durationSec) {
    ClassificationResult r;

    r.sLowBand = std::clamp(f.lowBandRatio / cfg::SNORE_LOWBAND_TARGET_RATIO, 0.0, 1.0);
    r.sCentroid = std::clamp(
        (cfg::SNORE_CENTROID_MAX_HZ - f.spectralCentroid) / cfg::SNORE_CENTROID_MAX_HZ,
        0.0, 1.0);
    r.sPeriodicity = std::clamp(f.periodicity, 0.0, 1.0);
    r.sZcr = std::clamp(
        (cfg::SNORE_ZCR_MAX_HZ - f.zeroCrossingRate) / cfg::SNORE_ZCR_MAX_HZ, 0.0, 1.0);

    bool durationInRange = durationSec >= cfg::SNORE_MIN_DURATION_S &&
                            durationSec <= cfg::SNORE_MAX_DURATION_S;
    r.sDuration = durationInRange ? 1.0 : 0.0;

    r.score = cfg::W_LOWBAND * r.sLowBand + cfg::W_CENTROID * r.sCentroid +
              cfg::W_PERIODICITY * r.sPeriodicity + cfg::W_DURATION * r.sDuration +
              cfg::W_ZCR * r.sZcr;

    r.isSnore = r.score >= cfg::SNORE_SCORE_THRESHOLD;
    return r;
}

}  // namespace

// =============================================================================
// SleepMonitorEngine implementation
// =============================================================================
SleepMonitorEngine::SleepMonitorEngine() = default;

SleepMonitorEngine::~SleepMonitorEngine() {
    if (running_) stop();
}

void SleepMonitorEngine::setLogCallback(LogCallback cb) { logCb_ = std::move(cb); }
void SleepMonitorEngine::setStatusCallback(StatusCallback cb) { statusCb_ = std::move(cb); }
void SleepMonitorEngine::setLevelCallback(LevelCallback cb) { levelCb_ = std::move(cb); }
void SleepMonitorEngine::setCountsCallback(CountsCallback cb) { countsCb_ = std::move(cb); }

void SleepMonitorEngine::log(const std::string& msg) {
    if (logCb_) logCb_(msg);
}
void SleepMonitorEngine::setStatus(const std::string& status) {
    if (statusCb_) statusCb_(status);
}
void SleepMonitorEngine::reportLevel(double rms) {
    if (levelCb_) levelCb_(rms);
}
void SleepMonitorEngine::reportCounts() {
    if (countsCb_) countsCb_(snoreCount_.load(), noiseCount_.load());
}
void SleepMonitorEngine::setSessionPathStr(const std::string& path) {
    std::lock_guard<std::mutex> lock(sessionPathMutex_);
    sessionPathStr_ = path;
}

std::string SleepMonitorEngine::sessionFolderPath() const {
    std::lock_guard<std::mutex> lock(sessionPathMutex_);
    return sessionPathStr_;
}

bool SleepMonitorEngine::isRunning() const { return running_.load(); }

bool SleepMonitorEngine::start() {
    if (running_.load()) return false;
    running_ = true;
    stopRequested_ = false;
    worker_ = std::thread(&SleepMonitorEngine::run, this);
    return true;
}

void SleepMonitorEngine::stop() {
    if (!running_.load()) return;
    stopRequested_ = true;
    if (worker_.joinable()) worker_.join();
}

void SleepMonitorEngine::run() {
    // --- 1. Create the session folder and the Snores/Noises subfolders ---
    fs::path sessionPath("session_" + sessionDateString());
    fs::path snoresPath = sessionPath / "Snores";
    fs::path noisesPath = sessionPath / "Noises";

    std::error_code ec;
    fs::create_directories(snoresPath, ec);
    if (ec) {
        log("Could not create folder " + snoresPath.string() + ": " + ec.message());
        setStatus("Error");
        running_ = false;
        return;
    }
    fs::create_directories(noisesPath, ec);
    if (ec) {
        log("Could not create folder " + noisesPath.string() + ": " + ec.message());
        setStatus("Error");
        running_ = false;
        return;
    }

    setSessionPathStr(fs::absolute(sessionPath).string());
    log("Session folder created at: " + fs::absolute(sessionPath).string());

    fs::path logPath = sessionPath / "detection_log.csv";
    std::ofstream logFile(logPath, std::ios::out);
    bool logAvailable = static_cast<bool>(logFile);
    if (logAvailable) {
        logFile << "timestamp,classification,duration_s,low_band_ratio,"
                    "spectral_centroid_hz,dominant_freq_hz,zero_crossing_rate_hz,"
                    "periodicity,score_lowband,score_centroid,score_periodicity,"
                    "score_duration,score_zcr,total_score,file\n";
        log("Detection log: " + fs::absolute(logPath).string());
    } else {
        log("Warning: could not create detection log at " + logPath.string());
    }

    snoreCount_ = 0;
    noiseCount_ = 0;
    reportCounts();

    // --- 2. Initialize PortAudio and open the input stream ---
    setStatus("Initializing audio");
    PaError err = Pa_Initialize();
    if (err != paNoError) {
        log(std::string("Error initializing PortAudio: ") + Pa_GetErrorText(err));
        setStatus("Error");
        running_ = false;
        return;
    }

    PaStream* stream = nullptr;
    err = Pa_OpenDefaultStream(&stream, cfg::CHANNELS, /*outputChannels=*/0, paFloat32,
                                cfg::SAMPLE_RATE, cfg::FRAMES_PER_BUFFER,
                                /*streamCallback=*/nullptr, /*userData=*/nullptr);
    if (err != paNoError) {
        log(std::string("Error opening the audio stream: ") + Pa_GetErrorText(err));
        Pa_Terminate();
        setStatus("Error");
        running_ = false;
        return;
    }

    err = Pa_StartStream(stream);
    if (err != paNoError) {
        log(std::string("Error starting the audio stream: ") + Pa_GetErrorText(err));
        Pa_CloseStream(stream);
        Pa_Terminate();
        setStatus("Error");
        running_ = false;
        return;
    }

    // --- 3. Background noise calibration ---
    setStatus("Calibrating background noise");
    log("Microphone active. Calibrating background noise for " +
        std::to_string(static_cast<int>(cfg::CALIBRATION_SECONDS)) + " s...");
    log("(Please stay quiet during calibration)");

    std::vector<float> buffer(cfg::FRAMES_PER_BUFFER);
    double calibSum = 0.0;
    int calibCount = 0;
    int calibBuffers = static_cast<int>(cfg::CALIBRATION_SECONDS * cfg::SAMPLE_RATE /
                                         cfg::FRAMES_PER_BUFFER);

    for (int i = 0; i < calibBuffers && !stopRequested_; ++i) {
        err = Pa_ReadStream(stream, buffer.data(), cfg::FRAMES_PER_BUFFER);
        if (err != paNoError && err != paInputOverflowed) {
            log(std::string("Read warning during calibration: ") + Pa_GetErrorText(err));
        }
        double rms = computeRms(buffer.data(), buffer.size());
        calibSum += rms;
        ++calibCount;
        reportLevel(rms);
    }

    double noiseFloor = calibCount > 0 ? calibSum / calibCount : cfg::MIN_ABS_THRESHOLD;
    double threshold = std::max(noiseFloor * cfg::ENERGY_THRESHOLD_MULT,
                                 cfg::MIN_ABS_THRESHOLD);

    std::ostringstream calibMsg;
    calibMsg << "Estimated background noise (RMS): " << noiseFloor
              << "  |  Detection threshold (RMS): " << threshold;
    log(calibMsg.str());

    if (stopRequested_) {
        Pa_StopStream(stream);
        Pa_CloseStream(stream);
        Pa_Terminate();
        if (logAvailable) logFile.close();
        setStatus("Stopped");
        running_ = false;
        return;
    }

    setStatus("Monitoring");
    log("Monitoring started.");

    // --- 4. Main loop: event detection + analysis + saving ---
    const size_t preRollSamples =
        static_cast<size_t>(cfg::PRE_ROLL_SECONDS * cfg::SAMPLE_RATE);
    std::deque<float> preRoll;

    bool recording = false;
    std::vector<float> eventBuffer;
    double silenceAccum = 0.0;
    const double bufferDurationSec =
        static_cast<double>(cfg::FRAMES_PER_BUFFER) / cfg::SAMPLE_RATE;

    auto finalizeEvent = [&]() {
        double durationSec = static_cast<double>(eventBuffer.size()) / cfg::SAMPLE_RATE;
        if (durationSec < cfg::MIN_EVENT_DURATION) {
            eventBuffer.clear();
            return;
        }

        SpectralFeatures feats = analyzeEvent(eventBuffer, cfg::SAMPLE_RATE);
        ClassificationResult cls = classifySound(feats, durationSec);

        std::string ts = eventTimestampString();
        std::ostringstream fname;
        fname << (cls.isSnore ? "Snore_" : "Noise_") << ts << ".wav";
        fs::path outPath = (cls.isSnore ? snoresPath : noisesPath) / fname.str();

        bool saved = writeWavFile(outPath.string(), eventBuffer, cfg::SAMPLE_RATE);
        if (saved) {
            if (cls.isSnore) {
                snoreCount_.fetch_add(1);
            } else {
                noiseCount_.fetch_add(1);
            }
            reportCounts();

            std::ostringstream line;
            line << "[" << ts << "] " << (cls.isSnore ? "SNORE" : "Noise")
                 << " detected (duration=" << std::fixed << std::setprecision(2)
                 << durationSec << "s, lowBand=" << std::setprecision(2)
                 << feats.lowBandRatio << ", centroid=" << std::setprecision(0)
                 << feats.spectralCentroid << "Hz, periodicity="
                 << std::setprecision(2) << feats.periodicity
                 << ", zcr=" << std::setprecision(0) << feats.zeroCrossingRate
                 << "Hz, score=" << std::setprecision(2) << cls.score << ") -> "
                 << outPath.filename().string();
            log(line.str());
        } else {
            log("Error saving file: " + outPath.string());
        }

        if (logAvailable) {
            logFile << ts << "," << (cls.isSnore ? "Snore" : "Noise") << ","
                     << durationSec << "," << feats.lowBandRatio << ","
                     << feats.spectralCentroid << "," << feats.dominantFreq << ","
                     << feats.zeroCrossingRate << "," << feats.periodicity << ","
                     << cls.sLowBand << "," << cls.sCentroid << "," << cls.sPeriodicity
                     << "," << cls.sDuration << "," << cls.sZcr << "," << cls.score
                     << "," << (saved ? outPath.string() : "") << "\n";
            logFile.flush();
        }

        eventBuffer.clear();
    };

    while (!stopRequested_) {
        err = Pa_ReadStream(stream, buffer.data(), cfg::FRAMES_PER_BUFFER);
        if (err != paNoError && err != paInputOverflowed) {
            log(std::string("Read warning: ") + Pa_GetErrorText(err));
        }

        for (float s : buffer) {
            preRoll.push_back(s);
            if (preRoll.size() > preRollSamples) preRoll.pop_front();
        }

        double rms = computeRms(buffer.data(), buffer.size());
        reportLevel(rms);

        if (!recording) {
            if (rms > threshold) {
                recording = true;
                silenceAccum = 0.0;
                eventBuffer.assign(preRoll.begin(), preRoll.end());
                eventBuffer.insert(eventBuffer.end(), buffer.begin(), buffer.end());
            }
        } else {
            eventBuffer.insert(eventBuffer.end(), buffer.begin(), buffer.end());

            if (rms > threshold) {
                silenceAccum = 0.0;
            } else {
                silenceAccum += bufferDurationSec;
            }

            double durSoFar = static_cast<double>(eventBuffer.size()) / cfg::SAMPLE_RATE;
            if (silenceAccum >= cfg::HANGOVER_SECONDS ||
                durSoFar >= cfg::MAX_EVENT_DURATION) {
                finalizeEvent();
                recording = false;
            }
        }
    }

    if (recording && !eventBuffer.empty()) {
        finalizeEvent();
    }

    // --- 5. Shutdown and session summary ---
    log("Stopping monitoring...");
    Pa_StopStream(stream);
    Pa_CloseStream(stream);
    Pa_Terminate();
    if (logAvailable) logFile.close();

    log("Session summary:");
    log("  Snores detected: " + std::to_string(snoreCount_.load()) + " (folder: " +
        snoresPath.string() + ")");
    log("  Other noises detected: " + std::to_string(noiseCount_.load()) +
        " (folder: " + noisesPath.string() + ")");
    log("Session finished. Full folder: " + fs::absolute(sessionPath).string());

    setStatus("Stopped");
    running_ = false;
}
