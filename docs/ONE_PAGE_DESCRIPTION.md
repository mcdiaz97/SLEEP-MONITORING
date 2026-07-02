# Sleep Monitor — One-Page Description

## What it is

Sleep Monitor is a standalone desktop application (Linux and macOS) that
uses a computer's microphone to monitor a person's sleep overnight. It
listens continuously, detects discrete sound events, distinguishes snoring
from other ambient noise using digital signal processing, and archives
every event as a labeled, timestamped audio file for later review.

## Problem it addresses

Manually reviewing a full night of raw audio to find snoring episodes is
impractical. Sleep Monitor automates this: it only keeps the parts of the
night where something audible happened, and it pre-sorts those moments
into "likely snoring" versus "other noise", so a user (or a clinician)
can go straight to the relevant clips instead of listening to hours of
silence.

## How it works

1. **Capture** — PortAudio streams mono audio from the default microphone
   at 44.1 kHz.
2. **Calibration** — At startup, the program measures the room's ambient
   noise level (RMS) for ~10 seconds to set an adaptive detection
   threshold, instead of relying on a fixed, environment-specific value.
3. **Event detection** — When the input level exceeds the threshold, the
   program starts recording a sound event (with a short pre-roll so the
   onset is not lost) and closes it after a period of sustained silence.
4. **Spectral & temporal analysis** — Each event is analyzed with a
   windowed FFT (Cooley-Tukey, Hamming-windowed, 50% overlap) to compute
   its low-frequency energy ratio, spectral centroid, dominant frequency
   and zero-crossing rate, plus a normalized-autocorrelation periodicity
   score that captures the harmonic, quasi-periodic structure typical of
   vibrating airway tissue during snoring.
5. **Classification** — The five features above are combined into a
   weighted score (0–1). Events scoring above a configurable threshold are
   classified as snoring; the rest are classified as other noise. Every
   event's full feature breakdown is written to a CSV log so the
   thresholds can be tuned to a specific microphone or user.
6. **Storage** — Each run creates a `session_<date>_<time>/` folder with
   `Snores/` and `Noises/` subfolders containing the classified `.wav`
   files, plus `detection_log.csv`.

## Interface

A lightweight FLTK-based GUI provides Start/Stop controls, a live input
level meter, running snore/noise counters, the current session folder
path, and a scrolling log of every detected event — all without requiring
the user to touch a terminal.

## Technology

C++17, [PortAudio](http://www.portaudio.com/) for cross-platform audio
capture, a hand-written FFT and WAV writer (no external DSP/audio-format
dependencies), and [FLTK](https://www.fltk.org/) for the desktop UI.
Built with CMake; ships with one-command build scripts for Debian/Ubuntu
and macOS (Homebrew).

## Limitations & possible future work

- Classification thresholds are heuristic and tuned by inspecting logged
  feature values rather than a trained statistical/ML model; a labeled
  dataset could allow replacing the weighted score with a trained
  classifier (e.g. logistic regression or a small neural network) for
  higher accuracy.
- Currently supports a single audio input device (the system default).
- Windows support is not included in this release (PortAudio and FLTK
  both support Windows, so porting is a build-configuration effort rather
  than a code rewrite).
- No respiration-rate or sleep-stage estimation is performed; the scope is
  limited to detecting and classifying discrete audible events.
