# sdrint

sdrint is a **desktop signals intelligence tool for RTL-SDR dongles** on
Linux and Windows (and macOS). It finds radio signals, works out what they
are, and decodes them:

- **Sweep** a range: every signal that a decoder could verify is listed with its
  protocol, width, modulation and how often it is on the air. (Voice without a
  squelch code, such as airband, cannot be verified: type its frequency in.)
- **LoRa tab**: 2 MHz of a LoRa band at once, with a live spectrum and
  waterfall, steps of 1.8 MHz up and down the band (◀ ▶ or Ctrl+Left/Right), or
  a click in the spectrum to centre there. Every transmission is found at any
  setting and gets a decoder of its own, which reads it by its sync word:
  Meshtastic (headers, and messages on the public default key, the simple keys
  and your own), MeshCore node adverts, LoRaWAN (device address, frame counter
  and port; DevEUI and JoinEUI of join requests; the payload stays encrypted),
  and anything else as text or bytes. Tables of the transmitters, the channels
  heard (decoded or not) and the packets.
- **LoRa in a sweep**: with *Look for LoRa* ticked, every sweep step in the 433,
  868 and 902–928 MHz bands is searched for LoRa chirps at any spreading factor
  (7–12) and bandwidth (62.5–500 kHz), also below the noise floor (down to about
  −3 dB SNR at SF7 and −12 dB at SF12). A chirp is LoRa and nothing else, so what
  is found is listed as verified at once, with its settings and the network it
  most likely is by its channel (Meshtastic and its preset, MeshCore, LoRaWAN
  uplink or downlink), and goes to Contacts. Short packets on a busy band are
  caught over time: each step is listened to for 60 ms of every pass.
- **Type in a frequency** on the Tuner tab: it is received, identified and decoded.
- **Digital voice**: P25 Phase 1 and 2 (and following the calls of a trunked
  system), DMR, NXDN, D-STAR, System Fusion, dPMR, M17, X2-TDMA, EDACS/ProVoice
  (AMBE+2 voice, see *Voice codecs* below)
- **Data**: POCSAG and FLEX pagers, AIS, ACARS, packet radio, EAS alerts,
  MDC-1200, RDS, 433/915 MHz sensors
- **APRS, ADS-B, UAT (978 MHz), Meshtastic and MeshCore** with positions on an
  offline map, and **VDL Mode 2** (the ACARS messages of airliners, up to 8
  channels on one dongle)
- **Analog**: NBFM, FM broadcast, AM

It is **receive only**, keeps everything in a local SQLite database and
**works completely offline**. Encrypted signals are not decrypted: encrypted
voice stays muted, and only what is sent in the clear is shown. Laws on
listening to pagers and other private messages differ by country; check yours.

## Screenshots

![Following the calls of a P25 trunked system](docs/screenshots/p25-trunking.png)
*A P25 control channel, its talkgroups, and the calls followed on a second dongle.*

![ADS-B aircraft in the log and on the map](docs/screenshots/adsb-log-map.png)
*ADS-B aircraft in the log and on the map.*

![APRS stations on the offline map](docs/screenshots/aprs.png)
*APRS stations on the offline map, with aircraft from a second dongle.*

## The window

The window has two columns; drag the divider between them. On the right is the
**map** (offline), always in view: stations, aircraft, nodes and radios that
sent their position. **Offline** is the built-in map; **OpenMap** loads
OpenStreetMap with streets from the internet (their server then sees which area
you look at). On the left are the tabs:

| Tab | What it shows |
|---|---|
| **Sweep** | The sweep and the list of what it found and verified (only that: frequencies tuned on the Tuner or a tab are not in it). Double-click a hit to open it; *Clear* empties the list (shown *Ignored*, it forgets what was learned as noise). *Mark all as known* makes later finds stand out as new; *Learn my noise* ignores what the dongle itself produces. |
| **Tuner** | Type in a frequency and *Tune*: its spectrum, waterfall, sound and decoders right there, as in a frequency's own tab. *Open in a tab* gives it a tab of its own. |
| **Data** | Start / Stop for APRS, ADS-B, UAT, VDL2, MeshCore, Meshtastic and the 433 MHz sensors, each with the dongle to use, its packet count and a small live spectrum. Receivers on the same dongle take turns, on this computer or through remote-sdr. Below them, every decoded packet, call and message, with search, pause, clear and export to CSV or JSON Lines. |
| **Scanlist** | Your own list of frequencies and ranges, and a scan that goes over it and stops where somebody talks (below). While it scans, a bar under the frequency shows every channel scanned and its level, the squelch as a dashed line, the channels being looked at lit up and the one it stopped at marked; hover a bar for its frequency. |
| **Contacts** | One list of everybody heard, whatever the protocol: stations, aircraft, nodes, sensors, digital radios, and analog channels where somebody talked (the frequency is the source when the protocol is not known). Only what has something to it: a position, weather, a message, a sensor reading, somebody talking; a packet that says nothing (encrypted, routing, bare telemetry) is kept on the Data tab but makes no contact. From the sweep, only positions, weather, messages, sensors and talk. Double-click one for everything about it as plain text you can copy; right-click to see only its packets. *Analog Voice* lists each transmission heard on the Tuner, a frequency's tab, the scanlist or the sweep (at least a second of open squelch): when, where, how long, how strong, and the CTCSS / DCS code. Whether somebody spoke is told from the audio: speech rises and falls with its syllables and pauses, a carrier held open, a tone or noise stays level. Those are listed as *Carrier only* and make no contact. *Heard in* is the map's time window: changing one changes the other. |
| *a tab per signal* | Spectrum and waterfall (click to tune, Ctrl+click for a new tab, wheel to zoom where the mouse is), sound, recording, and the views that suit the signal: calls, talkgroups and radios for voice systems, messages, sensors, or the list of transmissions. |

The mouse works the same way in the spectrum of the APRS, Meshtastic and MeshCore
tabs. A click there changes the receiver's frequency in Settings too, and *Back
to …* returns to the one before. In the US band, Meshtastic goes to the nearest
of its channels. ADS-B can be zoomed, but is always on 1090 MHz.

**Control channels** of trunked systems are marked *Control* in the list once what
they send proves it: P25 (Phase 1 control channels, which Phase 2 systems use
too), DMR Tier III and Connect Plus, NXDN and EDACS. The *Control* filter shows
only those. Nothing in an analog net tells its net control station apart:
right-click it and choose *Mark as control*.

**Scanlist:** type in a frequency (`462.5625`) or a range (`462.55-462.725`), or
add all channels of **FRS**, **GMRS**, **GMRS Input** (what radios send to the
repeaters) or **CB** with one button. FRS and GMRS share their 22 frequencies, so
these are listed once, with both names. *Start scan* goes over the ticked lines,
plays what it finds and goes on when it has been quiet for a few seconds. *Hold*
stays on a frequency, *Skip* passes over it until the scan is started again. Unlike
a sweep, a scan needs no proof of what a signal is: it stops at anything above
the squelch, analog voice included.

The dot on a signal's tab: green = something is on the air now, teal =
listening, grey = waiting for a dongle.

## One dongle or several

A dongle takes in about 2 MHz at a time, so **one dongle receives and decodes
any number of signals at once if they lie within about 1.6 MHz**. Beyond that:

- With **one dongle**, the signal in front (and whatever fits beside it) is on
  air and the others take turns. **Take turns** (*Settings → Dongles…*, 6 s by
  default) applies to whatever shares a dongle, here or on a remote receiver:
  the Data tab's receivers among themselves, and open frequencies among
  themselves. An open frequency (the Tuner, its tab) always goes first: the
  receivers on its dongle pause until it is closed. Off: what has the dongle
  keeps it and the others wait. A sweep and listening
  exclude each other: the one you asked for last goes ahead.
- **A sweep uses every free dongle**: one goes over the range again and again
  (the orange line), and the others verify what it finds (green boxes), from a
  queue. *Sweep with* picks the dongle that sweeps and *Verify with* the one or
  more that verify. A sweep uses **only the dongles you pick**, even if others are
  free, and takes them if they are in use. With *Sweep with* picked and *Verify
  with* on *Automatic*, that one dongle does both in turn.
- **The dongle drop-down** beside *Start sweep* and in every tab shows the dongle
  in use and switches to another. *Automatic* takes any that is free.
- With **more dongles**, signals far apart, a sweep, and the control channel
  and the voice channel of a trunked system each get their own.
- **Following P25 calls with a second dongle**: tick *Follow calls* on the control
  channel's tab and pick a *Dongle for the calls* below it. The control channel
  stays on its own dongle, and the other one goes from call to call. It is kept
  for that until *Follow calls* is unticked or *Automatic* is picked.
- APRS, ADS-B, ... use a dongle too. A signal takes a free dongle first; if
  there is none, the receiver is paused and goes back on air afterwards.

## Dongles on other computers

`remote-sdr` lends the dongles of one computer to sdrint on another. They then
appear among sdrint's own and are used in the same way: tuned, swept, given to a
tab. sdrint can use both kinds at once.

<img src="docs/screenshots/dongles.png" alt="The Dongles window with a dongle plugged in and one from another computer" width="420">

1. On the computer with the dongle, start `remote-sdr` (`remote-sdr.exe` on
   Windows; a dongle there needs its driver as described below). To have it run
   always:
   - Windows, in a terminal opened as administrator:
     `remote-sdr --install --password something-long` (`--uninstall` removes it)
   - Linux: `sudo systemctl enable --now remote-sdr`
2. In sdrint, open *Settings → Dongles…*, press *Add* under *Remote receivers*, type the name or
   IP address of that computer, and *OK*.

The dongle is only opened while sdrint receives from it, and one sdrint at a time
has it. The samples are sent as they are: 5 Mbit/s for a narrow receiver and up
to 40 Mbit/s for a wide one, so use a cable or good Wi-Fi.

Options are `--port` (47800), `--password`, `--bind` and `--name`, or the same
in the settings file, one per line as `password=...`: `/etc/remote-sdr.conf` on
Linux (keep it from others with `sudo chown root:plugdev /etc/remote-sdr.conf;
sudo chmod 640 /etc/remote-sdr.conf`), `C:\ProgramData\remote-sdr\remote-sdr.conf`
on Windows. Without a password, everyone who can reach the computer can use its
dongles. The password itself is not sent, but nothing is encrypted: over the
internet, use a VPN.

For a computer without a desktop, such as a Raspberry Pi, build only this
program: `cmake -S . -B build -DSDRINT_REMOTE_ONLY=ON` needs no more of Qt than
`qt6-base-dev`.

## Decoders

Everything is inside sdrint: it needs no other program and starts none.
### Voice codecs

DMR, NXDN, dPMR, Yaesu System Fusion, X2-TDMA and P25 Phase 2 use the AMBE+2
voice codec, which may be covered by patents where you live. sdrint does not
include it: their calls, talkgroups, radio IDs and positions are shown, but
the voice is silent. *Settings → Voice codecs* downloads the decoder's source
code from the separate [cmbe](https://github.com/JamesBurnettZ/cmbe) repository
(release 0.10.0), or takes a copy you have,
and compiles it on your computer with sdrint's own small language, SCL (see
[docs/scl.md](docs/scl.md)). Check the patent situation where you live first.
P25 Phase 1, ProVoice and D-STAR voice need nothing.

Digital voice is decoded by [dsd-fme](https://github.com/lwvmobile/dsd-fme)
with mbelib and codec2, sensors and remotes by
[rtl_433](https://github.com/merbanan/rtl_433), and the dongles are driven by
librtlsdr and libusb. Their source is in `third_party/` and they are compiled
into sdrint; `THIRD_PARTY_NOTICES` names their authors and licenses. The other
decoders are sdrint's own.

**Themes:** *View → Theme* or Settings: **System** (follows the operating
system's dark/light setting, and changes with it), **Dark** or **Light**.

## Install

Download the package for your system from the
[Releases](../../releases) page, or build it yourself (below).

### Windows

Unzip `sdrint-<version>-windows-x64.zip` and run `sdrint.exe`. It is a single
file with everything inside. `remote-sdr.exe` is only for lending dongles to
another computer (above); the other files are only to read.

RTL-SDR dongles need the **WinUSB driver** once: run
[Zadig](https://zadig.akeo.ie/), choose *Options → List All Devices*, select
*Bulk-In, Interface (Interface 0)* (or *RTL2838UHIDIR*), pick **WinUSB** and
press *Replace Driver*. Every RTL-SDR program on Windows needs this.

### macOS

Open `sdrint-<version>-macos-arm64.dmg` (macOS 12 or newer, Apple Silicon) and drag sdrint to Applications. The first
time, right-click the app and choose *Open* (the build is not notarised).
No driver is needed.

### Linux

Install the package for your distribution from the Releases page:

```
sudo apt install ./sdrint_<version>_debian13_amd64.deb       # Debian 13
sudo apt install ./sdrint_<version>_ubuntu24.04_amd64.deb    # Ubuntu 24.04 and newer
sudo dnf install ./sdrint-<version>-1.fc41.x86_64.rpm        # Fedora
```

The package also sets up the dongles, so they work right away without a
reboot or re-plugging:

- a **udev rule** (`/usr/lib/udev/rules.d/60-sdrint-rtlsdr.rules`) that gives
  RTL-SDR dongles to the user logged in at the desktop and to group
  `plugdev` (created if the distribution has none);
- a **blacklist for the DVB-T TV driver** (`/usr/lib/modprobe.d/sdrint-blacklist-dvb.conf`),
  which would otherwise grab the dongles; it is unloaded right away if it can be.

Built from source instead? Install the two files by hand once:

```
sudo install -m 644 packaging/linux/60-sdrint-rtlsdr.rules /etc/udev/rules.d/
sudo install -m 644 packaging/linux/sdrint-blacklist-dvb.conf /etc/modprobe.d/
sudo udevadm control --reload-rules && sudo udevadm trigger --subsystem-match=usb --action=add
sudo modprobe -r rtl2832_sdr dvb_usb_rtl28xxu rtl2832
```

## SDR detection and problems

sdrint looks for dongles every two seconds, so a dongle can be plugged in or
out at any time. Each new dongle is opened once to check it; the result is
shown in a banner, the status bar and *Settings → Dongles…*.

| Shown | Meaning and fix |
|---|---|
| **No SDR found** | Nothing RTL-SDR-like is on the USB bus. Try another port, cable or a powered hub. On Windows, install the WinUSB driver with Zadig (above). |
| **permission denied** | Linux: the udev rule is missing (built from source?). Install it as shown above; no re-plug needed. |
| **in use by another program** | `rtl_tcp`, `rtl_433`, `dump1090`, SDR#, SDR++, gqrx, ... has it open. Close that program or give it another dongle. |
| **DVB-T kernel driver** | Linux: the TV driver holds the dongle and could not be detached. Re-plug it, or blacklist `dvb_usb_rtl28xxu`. |
| **no supported tuner chip answered** | A faulty dongle, too little USB power (use a powered hub), or a stick with a tuner librtlsdr does not know. Supported are the R820T, R820T2, R860, R828D, E4000, FC0012, FC0013 and FC2580. |
| **does not respond** | USB trouble. Re-plug it, or try another port, cable or hub. |
| **too slow** (warning) | Connected at USB 1.1 speed. Use a USB 2.0/3 port. |
| **not supported** | A HackRF, Airspy, SDRplay, LimeSDR, PlutoSDR, USRP, bladeRF or FUNcube: listed so you know it was seen, but sdrint works with RTL-SDR (RTL2832U) dongles only. |

A receiver whose dongle fails while running shows the error in its tab and
offers **Resume** when the dongle is back.

No dongle? `sdrint --simulate` (optionally `--dongles 2`) runs with
simulated stations, aircraft, mesh nodes and dongles.

## Data folder

Settings (`sdrint.ini`), the database (`sdrint.sqlite`), the hit list
(`hits.json`), radio settings (`radio.json`) and the optional downloads are kept in:

| | |
|---|---|
| Linux | `~/.local/share/sdrint` |
| Windows | `%LOCALAPPDATA%\sdrint` |
| macOS | `~/Library/Application Support/sdrint` |

`--data-dir <folder>` uses another folder. A file named `portable.txt` next
to the executable keeps everything in the executable's folder (portable
mode, e.g. on a USB stick).

## Online extras (optional)

All off by default; sdrint never goes online on its own.

- **OpenMap:** OpenStreetMap instead of the built-in map. Tiles seen are kept
  for a week in the data folder.
- **ntfy alerts:** a push notification (via [ntfy](https://ntfy.sh) or your
  own ntfy server) when military aircraft or helicopters are heard.
- **Worldwide aircraft database:** about 650,000 civil and military aircraft
  from every country (registration, ICAO type, operator, military flag), from
  [ADS-B Exchange](https://www.adsbexchange.com/data/) (or the
  [tar1090-db](https://github.com/wiedehopf/tar1090-db) copy). About 16 MB is
  downloaded once; after that it works offline. On a computer without
  internet, download `basic-ac-db.json.gz` elsewhere and use **Settings →
  Aircraft database → Import from file**. Its terms do not allow it to be
  shipped with sdrint; it is for personal, non-commercial use.
- **Airports update:** the current [OurAirports](https://ourairports.com/data/)
  data. A copy is built in, so the airport layers work without it.

Owners who are private persons are not stored from any source; companies,
organisations and governments are.

## Building

Requirements: CMake 3.21+, a C++17 compiler, **Qt 6.4 or newer** (Core, Gui,
Widgets, Network, Sql, Multimedia; release builds use Qt 6.8 LTS), OpenSSL
(libcrypto) and zlib. The decoders,
librtlsdr and libusb are included in `third_party/` and built automatically. The build works offline.

On Qt 6.4 (Ubuntu 24.04, Debian 12) everything works, but the *System*
theme cannot ask the OS for its dark/light setting and guesses it from the
desktop palette at start-up instead.

**Debian / Ubuntu**

```
sudo apt install build-essential cmake ninja-build qt6-base-dev qt6-multimedia-dev \
     libqt6sql6-sqlite libssl-dev zlib1g-dev
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build
./build/app/sdrint --simulate
```

**The Debian 13 package:** `packaging/linux/build-deb.sh` builds it in a clean
Debian 13 container (needs docker) and puts it in `dist/`.

**Fedora:** `sudo dnf install cmake ninja-build gcc-c++ qt6-qtbase-devel qt6-qtmultimedia-devel openssl-devel zlib-devel`

**Windows:** built with MinGW-w64 (dsd-fme needs GCC or Clang), on Linux:
`packaging/windows/cross-build.sh` names what it needs, builds the program and
packs it. `packaging/windows/build-static-qt.sh` first builds the static Qt that
makes `sdrint.exe` a single file.

**macOS** (Homebrew; the release build uses a static OpenSSL from vcpkg
instead, so that it runs on macOS 12):

```
brew install cmake ninja qt openssl@3
cmake -S . -B build -G Ninja -DOPENSSL_ROOT_DIR=$(brew --prefix openssl@3)
cmake --build build
open build/app/sdrint.app
```

GitHub Actions (`.github/workflows/build.yml`) builds and tests Debian 13,
Ubuntu 24.04 (Qt 6.4), Fedora, Windows and macOS and makes the packages. A
Linux package can also be made locally: configure with
`-DCMAKE_INSTALL_PREFIX=/usr`, build, then `cd build && cpack -G DEB` (or
`-G RPM`).

### Versions and releases

The version comes from git tags (`cmake/SdrintVersion.cmake`); nothing in
the source needs editing for a release. Tag and push:

```
git tag v1.2.3
git push origin v1.2.3
```

GitHub Actions then builds everything as version 1.2.3 (the app, the
Windows version resource, the macOS bundle, the package names) and publishes
a GitHub release with all packages and their SHA-256 checksums. A tag with a
suffix (`v1.3.0-rc1`) makes a pre-release. Builds between tags are numbered
after the latest tag (`1.2.3+5.gabc1234`); before the first tag they are
0.2.0. `-DSDRINT_VERSION=1.2.3` sets the version by hand.

## Command-line options

| Option | |
|---|---|
| `--simulate` | simulated stations, aircraft, nodes and dongles (no hardware) |
| `--dongles <n>` | number of simulated dongles (with `--simulate`) |
| `--data-dir <dir>` | where settings and the database are kept |
| `--tune <list>` | open these frequencies in MHz, e.g. `--tune 460.45,460.175` |
| `--sweep <range>` | sweep this range in MHz, e.g. `--sweep 450-470` |
| `--page <page>` | open a page at start (`sweep`, `tuner`, `data`, `scanlist`, `contacts`, `settings`, `aprs`, `adsb`, `mesh`, `meshcore`) |
| `--theme <theme>` | `system`, `dark`, `black` or `light` for this run |
| `--make-airports <dir>` | maintainers: convert OurAirports' `airports.csv` and `runways.csv` in `<dir>` to `airports.json`, then copy it to `resources/airports/` |

## How it is built

```
app/         the desktop application (Qt Widgets): window, hits, signal and
             receiver tabs, spectrum and map widgets, sound
engine/      the SDRInt receive engine: DSP, decoders, dongles (detection and
             checks in engine/device), collectors, database, simulator, base
             map, signals and sweeps (engine/radio, engine/decode), and the optional online services (engine/services)
remote/      remote-sdr, which lends dongles to sdrint on other computers
tests/       engine tests (Qt Test), run against the simulator
tools/       sdrint-probe: the signal engine on the command line
packaging/   Linux desktop file and udev rule, Windows icon and version
             resource, macOS Info.plist, icon and vcpkg triplet
cmake/       the version, from git tags
resources/   built-in data: base map, FAA registry, airports, icons
third_party/ dsd-fme, mbelib, codec2, rtl_433, librtlsdr and libusb, compiled
             into sdrint; see THIRD_PARTY_SOURCES
```

## License

GPL-3.0-or-later. Third-party code and data: see `THIRD_PARTY_NOTICES`.
