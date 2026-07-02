# Sleep Monitor

A standalone desktop application that listens to a microphone overnight,
detects sound events, tells snoring apart from other room noise using
spectral analysis, and saves each event as a timestamped `.wav` file sorted
into `Snores/` and `Noises/` folders.

![platform](https://img.shields.io/badge/platform-Linux%20%7C%20macOS-blue)
![language](https://img.shields.io/badge/language-C%2B%2B17-blue)
![license](https://img.shields.io/badge/license-MIT-green)

See [`docs/ONE_PAGE_DESCRIPTION.md`](docs/ONE_PAGE_DESCRIPTION.md) for a
one-page summary of the project.

## Features

- **Live microphone monitoring** with automatic background-noise
  calibration at startup (no manual threshold tuning required to get
  going).
- **Event detection**: starts recording when the input level rises above
  the calibrated threshold, with a pre-roll margin so the onset of a sound
  is never cut off, and closes the event after a period of sustained
  silence.
- **Spectral + time-domain classification**: each event is analyzed with a
  windowed FFT (low-frequency energy ratio, spectral centroid,
  zero-crossing rate) plus an autocorrelation-based periodicity /
  harmonicity estimate, combined into a weighted score to decide whether it
  is a snore or another kind of noise.
- **Desktop GUI** (FLTK): Start/Stop button, live input-level meter, running
  snore/noise counters, and a live log of every detected event.
- **Session-based storage**: every run creates a
  `session_<date>_<time>/` folder containing `Snores/`, `Noises/`, and a
  `detection_log.csv` with the full feature breakdown of every event
  (useful for tuning the classifier to your own microphone).

## Repository layout

```
sleep-monitor/
├── src/
│   ├── sleep_monitor_engine.h    Public interface of the audio/analysis engine
│   ├── sleep_monitor_engine.cpp  Capture, FFT, classification, event loop
│   └── main.cpp                  FLTK desktop GUI
├── scripts/
│   ├── build_linux.sh            Installs dependencies and builds (Debian/Ubuntu)
│   └── build_macos.sh            Installs dependencies and builds (Homebrew)
├── docs/
│   └── ONE_PAGE_DESCRIPTION.md   One-page project description
├── CMakeLists.txt
├── LICENSE
└── README.md
```

The engine (`sleep_monitor_engine.*`) has no GUI dependency: it exposes
`start()` / `stop()` and a small set of callbacks (log lines, status,
input level, snore/noise counts), so it could equally be driven by a
different UI or a test harness.

## Requirements

- CMake ≥ 3.16
- A C++17 compiler (GCC, Clang or AppleClang)
- [PortAudio](http://www.portaudio.com/) (microphone capture)
- [FLTK](https://www.fltk.org/) 1.3+ (desktop GUI toolkit)

## Building

### Linux (Debian/Ubuntu)

```bash
./scripts/build_linux.sh
./build/sleep_monitor
```

This installs `portaudio19-dev` and `libfltk1.3-dev` via `apt`, then
configures and builds with CMake. For other distributions, install the
equivalent PortAudio and FLTK development packages and build manually (see
below).

### macOS

```bash
./scripts/build_macos.sh
./build/sleep_monitor
```

This installs `portaudio` and `fltk` via [Homebrew](https://brew.sh), then
configures and builds with CMake.

### Manual build (any platform with the dependencies already installed)

```bash
mkdir build && cd build
cmake -DCMAKE_BUILD_TYPE=Release ..
cmake --build . -j
./sleep_monitor
```

## Using the application

1. Launch `sleep_monitor` and place the microphone near where you sleep.
2. Click **Start Monitoring**. The app calibrates the room's background
   noise for about 10 seconds — stay quiet during this step.
3. Once calibration finishes, the status changes to **Monitoring** and the
   app starts listening continuously. Every detected sound event is logged
   live in the window and saved as a `.wav` file in the session folder
   (printed under "Session:" in the window, and in the on-screen log).
4. Click **Stop** (or close the window) to end the session. A summary of
   how many snores and other noises were detected is printed at the end of
   the log.
5. Open the session folder (e.g. `session_2026-07-02_23-10-05/`) to find:
   - `Snores/Snore_<time>.wav` — events classified as snoring
   - `Noises/Noise_<time>.wav` — events classified as other noise
   - `detection_log.csv` — full feature breakdown of every event

## Tuning the classifier for your microphone

Different microphones (laptop, USB, phone) have different frequency
responses, so the default thresholds in `src/sleep_monitor_engine.cpp`
(inside the `cfg` namespace) may need adjusting:

1. Run a short test session and let it capture a few real snores and a few
   other noises.
2. Open `detection_log.csv` from that session in a spreadsheet.
3. Compare the feature columns (`low_band_ratio`, `spectral_centroid_hz`,
   `periodicity`, `total_score`) between events you know are snores and
   events you know are not.
4. Adjust the corresponding constants in `cfg` (e.g.
   `SNORE_LOWBAND_TARGET_RATIO`, `SNORE_CENTROID_MAX_HZ`,
   `SNORE_SCORE_THRESHOLD`) and rebuild.

## License

Released under the [MIT License](LICENSE).
