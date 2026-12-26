// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include "core/event.h"

#include <QHash>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <optional>

namespace sdrint {

// "#rrggbb" (the only colour form the map icons accept).
bool isIconColor(const QString& s);

// All user settings with their defaults, stored with QSettings.
struct AppSettings {
    // collectors
    QString aprsDeviceId;
    QString adsbDeviceId;
    double aprsFreqHz = 144.390e6;
    double aprsOffsetHz = 100000;
    int aprsGainTenths = -1;        // -1 = automatic
    int adsbGainTenths = -1;
    int aprsPpm = 0;
    int adsbPpm = 0;
    QString meshDeviceId;
    QString meshPreset = QStringLiteral("LongFast");
    double meshFreqHz = 906.875e6;  // US default LongFast slot
    int meshGainTenths = -1;
    int meshPpm = 0;
    bool meshDecodePublic = true;   // decrypt the public default channel (published key)
    QStringList meshChannels;       // the user's own channels: "name|base64 key" (kept encrypted on disk)
    // the LoRa tab: the 2 MHz it listens to (its centre), and with which dongle
    double loraCenterHz = 906.5e6;
    QString loraDeviceId;
    int loraGainTenths = -1;
    int loraPpm = 0;
    std::optional<double> homeLat;
    std::optional<double> homeLon;

    // dongles on other computers (remote-sdr): "host" or "host:port", and its
    // password (stored encrypted)
    struct Remote {
        QString address;
        QString password;
    };
    QList<Remote> remotes;

    // general
    bool resumeLastMode = false;
    int alternateSec = 6;           // "Take turns": receivers sharing a dongle, and open signals that do not fit, this long each; 0: the one on it keeps it
    // Remove a station / aircraft from the Live Feed and Entities tables after
    // this many seconds without an update (0 = never). Stored events are kept.
    bool staleEnabled = false;      // master switch for the two timers below
    int aprsStaleSec = 0;
    int adsbStaleSec = 0;
    int meshStaleSec = 0;
    QStringList lastMode;           // sources that were running at exit
    QString theme = QStringLiteral("system");   // system (follow the OS), dark, light

    // spectrum and waterfall
    bool autoScale = true;
    double minDb = -110;
    double maxDb = -20;
    int rowsPerSecond = 20;
    int fftSize = 1024;
    bool showWaterfall = true;

    // map icons, one per source: colour "#rrggbb" and size (1 = the original
    // aircraft icon; kMinIconSize .. kMaxIconSize)
    struct MapIcon {
        QString color;
        double size = 1.3;
    };
    static constexpr double kMinIconSize = 0.5;
    static constexpr double kMaxIconSize = 3.0;
    MapIcon aprsIcon{QStringLiteral("#ffffff"), 1.3};   // walkie-talkie
    MapIcon adsbIcon{QStringLiteral("#ffb547"), 1.3};   // aircraft
    MapIcon adsbMilIcon{QStringLiteral("#ff4d4d"), 1.3};   // military aircraft (jet)
    MapIcon meshIcon{QStringLiteral("#ff3fb4"), 1.3};   // mesh nodes
    // The newer receivers share one set of settings each (core/event.h):
    // meshcore.
    struct Radio {
        QString deviceId;
        int gainTenths = -1;        // -1 = automatic
        int ppm = 0;
        QList<double> freqsHz;      // monitored frequencies (see radioFreqError)
        MapIcon icon;
    };
    static const QStringList& radioSources();
    static Radio defaultRadio(const QString& source);
    static QHash<QString, Radio> defaultRadios();
    QHash<QString, Radio> radios = defaultRadios();   // one entry per source in radioSources()
    Radio& radio(const QString& source)
    {
        auto it = radios.find(source);
        if (it == radios.end())
            it = radios.insert(source, defaultRadio(source));
        return *it;
    }
    const Radio radio(const QString& source) const { return radios.value(source, defaultRadio(source)); }
    // Empty when the frequency list suits the source, else the reason.
    static QString radioFreqError(const QString& source, const QList<double>& freqsHz);
    // MeshCore modem (the frequency is radio("meshcore").freqsHz); the
    // coding rate is read from each packet's header.
    int meshcoreSf = 7;
    double meshcoreBwHz = 62500;
    static bool isMeshcoreBandwidth(double hz);   // 62.5, 125, 250 or 500 kHz

    // "aprs", "adsb", "mesh", "adsbmil" (military aircraft), "meshcore"
    MapIcon* mapIcon(const QString& source);
    const MapIcon* mapIcon(const QString& source) const;

    // map
    bool mapHasView = false;        // false: start on home (or the continental US)
    double mapCenterLat = 39.5;
    double mapCenterLon = -98.35;
    double mapZoom = 4;
    int mapWindowMin = 60;          // markers seen in the last N minutes (0 = all)
    bool mapOnline = false;         // OpenStreetMap instead of the built-in map (needs internet)
    QStringList mapHiddenLayers;    // interstates, usroutes, highways, places, states, labels, trails
    QStringList mapHiddenSources;   // aprs, adsb, mesh, meshcore, pins
    QStringList mapPins;            // "lat|lon|icon|label"

    // ntfy push notifications (services/notifier.h)
    bool ntfyEnabled = false;
    QString ntfyServer = QStringLiteral("https://ntfy.sh");
    QString ntfyTopic;              // the user's topic ("discussion key")
    QString ntfyToken;              // optional access token (stored encrypted, see core/secret.h)
    bool ntfyMilAircraft = true;    // alert on military aeroplanes
    bool ntfyMilHelicopters = true; // alert on military helicopters
    int ntfyMinCount = 1;           // ... when at least this many are seen within 10 minutes

    void load(QSettings& s);
    void save(QSettings& s) const;
    // timeouts actually in force (0 when the timers are switched off)
    int effectiveAprsStaleSec() const { return staleEnabled ? aprsStaleSec : 0; }
    int effectiveAdsbStaleSec() const { return staleEnabled ? adsbStaleSec : 0; }
    int effectiveMeshStaleSec() const { return staleEnabled ? meshStaleSec : 0; }
    // source -> timeout in force, for the tables
    StaleTimeouts staleTimeouts() const;
};

} // namespace sdrint
