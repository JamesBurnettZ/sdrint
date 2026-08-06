# SDR Scanner

[![Build and Test](https://github.com/JamesBurnettNET/SDR-Scanner/actions/workflows/build.yml/badge.svg)](https://github.com/JamesBurnettNET/SDR-Scanner/actions/workflows/build.yml)
[![Release](https://github.com/JamesBurnettNET/SDR-Scanner/actions/workflows/release.yml/badge.svg)](https://github.com/JamesBurnettNET/SDR-Scanner/actions/workflows/release.yml)
[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)

A traditional analog-style radio scanner, built on an RTL-SDR (or compatible)
USB dongle instead of dedicated scanner hardware. Pure Java/Swing — no
external DSP framework, no system Java install required (each release ships
its own vendored JDK). Originally a Qt/C++ app; rewritten in Java following
the patterns of [**sdrtrunk**](https://github.com/DSheirer/sdrtrunk) (GPLv3),
whose usb4java-based RTL2832/R820T tuner layer this project adapts.

![SDR Scanner screenshot](screenshots/screenshot-1.png)

Works with any RTL2832U-based dongle with an **R820T, R820T2, or R828D**
tuner chip — the overwhelming majority of RTL-SDR dongles in the wild,
including plain RTL-SDR (V3/V4) and the Nooelec NESDR family. Only one
device is used at a time, by design.

## Features

- **Grouped scanning.** Frequencies within 2.4MHz of each other are captured
  together in a single wideband tune, and checked for squelch break
  *simultaneously* via a per-channel digital mixer/filter/decimator chain —
  much faster than physically retuning the dongle for every entry in the
  list, since one capture can cover many channels at once.
- **FM / NFM / AM**, with per-frequency squelch — either live auto-squelch
  (which self-adjusts: tightens if it detects chatter/static breaking
  through, loosens during long quiet stretches to try to catch weaker
  signals) or a fixed value from a one-shot **Auto Tune** noise-floor
  measurement.
- **Mains-hum notch filter** — cascaded 50/60Hz (+ harmonics) notch applied
  to demodulated audio, for hum coupled in electrically via USB power/ground
  rather than part of the received signal.
- **Explore mode** — sweep between two frequencies at a custom step, reusing
  the same grouped capture engine.
- **Scanner-style LCD readout** and a live **dBFS signal strip chart**, both
  decoupled from the scan/demod thread (their own repaint timers) so a busy
  display never slows down actual scanning. Toggle either on/off from the
  View menu.
- **Activity log** — one row per completed transmission (time, frequency,
  label, duration), across *every* channel in the currently-tuned capture
  group, not just whichever one is on screen.
- The frequency table **highlights the active row** during a live call, and
  supports Select All / Deselect All.
- **Detect / Connect / Disconnect** device flow: auto-detects on launch;
  Detect reappears any time you're disconnected, so swapping to a different
  SDR is just Disconnect → Detect → pick from the list → Connect.
- Frequency list persists automatically (JSON, autoloads on startup), plus
  CSV/JSON export and JSON import.

## Installing

Pre-built, self-contained packages (vendored Java runtime included — nothing
to install first) are published on the
[Releases page](https://github.com/JamesBurnettNET/SDR-Scanner/releases)
for every tagged version (`v*.*.*`):

| Platform | Package |
| --- | --- |
| Linux x86_64 | `sdr-scanner-<version>-linux-x86_64.zip` |
| Linux ARM64 (Raspberry Pi) | `sdr-scanner-<version>-linux-aarch64.zip` |
| macOS Apple Silicon | `sdr-scanner-<version>-osx-aarch64.zip` |
| Windows x86_64 | `sdr-scanner-<version>-windows-x86_64.zip` |

Unzip anywhere and run `start.sh` (Linux/macOS) or `start.bat` (Windows) —
each zip bundles its own Java runtime, so there's nothing else to install.
On Windows, each RTL-SDR dongle still needs a one-time WinUSB driver bind
via [Zadig](https://zadig.akeo.ie/).

### RTL-SDR USB access (Linux)

Same as any other RTL-SDR tool: you may need udev rules / `plugdev` group
membership for non-root USB access, and the kernel's competing DVB driver
(`dvb_usb_rtl28xxu`) blacklisted if it grabs the device first.

## Building from source

Requires only a JDK (the Gradle toolchain plugin auto-provisions a Bellsoft
Liberica JDK 21 if one isn't already available):

```bash
./gradlew run          # launch the app
./gradlew test          # unit tests
./gradlew build          # build + test
```

### Building a release package locally

`./gradlew runtimeZipCurrent`-style local iteration uses whatever JDK is
running Gradle. For an actual distributable release image (downloads a
Bellsoft Liberica JDK for the target platform, jlinks a self-contained
runtime, and adds `start.sh`/`start.bat`):

```bash
./gradlew runtimeZipLinuxX64      # Linux x86_64
./gradlew runtimeZipLinuxArm64    # Linux ARM64 (Raspberry Pi)
./gradlew runtimeZipMacosArm64    # macOS Apple Silicon
./gradlew runtimeZipWindowsX64    # Windows x86_64
```

Each produces a zip under `build/release/`. These are deliberately kept as
separate Gradle tasks/invocations rather than one task targeting all 4
platforms at once — the `org.beryx.runtime` plugin doesn't reliably support
mixing a Windows target with non-Windows targets in the same invocation.

## Architecture notes

- **Grouping**: frequencies are greedily clustered into capture groups
  spanning at most ~2MHz (leaving margin inside the RTL-SDR's 2.4Msps
  capture window for filter roll-off), each tuned once and checked for
  activity on every member frequency from the same capture.
- **Channelizer**: per-channel complex NCO mixer + two-stage FIR
  decimation (2.4Msps → 240kHz → 48kHz), independent of RF offset within
  the group.
- **USB/tuner access**: talks to the RTL2832U and R820T/R820T2/R828D tuner
  chips directly over USB via [usb4java](https://github.com/usb4java)
  (adapted from sdrtrunk's tuner layer) — no `librtlsdr` C library
  dependency, so nothing needs to be installed or vendored per-platform for
  device access.
- **Threading**: the device's USB event-pump thread drives the scan engine's
  per-block callback directly (asynchronous, non-blocking `startStreaming`);
  group-switch retunes are dispatched to a small dedicated executor rather
  than issued inline, to avoid a synchronous USB control transfer
  re-entering the same thread that's actively dispatching USB transfer
  callbacks. The LCD and signal chart poll a lock-free snapshot
  (`AtomicReference`) on their own fixed-rate Swing timers, fully decoupled
  from the scan thread.

## Credits & acknowledgments

- [**sdrtrunk**](https://github.com/DSheirer/sdrtrunk) (GPLv3) — this
  project's USB/RTL2832/R820T tuner access layer and vendored-JDK release
  packaging approach (`org.beryx.runtime` + downloaded Bellsoft Liberica
  JDKs) are adapted directly from sdrtrunk's build.

## License

GPLv3 — see [LICENSE](LICENSE).
