// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Push notifications through ntfy (https://ntfy.sh, or the user's own ntfy
// server): an alert when military aircraft and/or military helicopters are
// heard.
// Settings: AppSettings::ntfy*.
//
// An alert goes out when at least ntfyMinCount military aircraft of the
// chosen kinds were heard within the last 10 minutes and at least one of them
// has not been reported yet. Each aircraft is reported once, and again only
// after it has not been heard for an hour. At most one alert per minute; the
// alert lists every aircraft that counts.
#pragma once

#include "core/event.h"

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QTimer>

class QNetworkAccessManager;

namespace sdrint {
class Engine;
}

namespace sdrint::services {

// ntfy topic names: letters, digits, '-' and '_' (1..64)
bool isValidNtfyTopic(const QString& topic);
// http(s)://host[:port][/path], without a trailing slash
bool isValidNtfyServer(const QString& url);

class Notifier : public QObject {
    Q_OBJECT
public:
    explicit Notifier(Engine* engine, QObject* parent = nullptr);

    // Sends a test message with the saved settings. Returns false (with
    // *error) when ntfy is not set up.
    bool sendTest(QString* error);
    // {"last": {"ok", "message", "time"}, "alerts": n}
    QJsonObject status() const;

    static constexpr qint64 kWindowMs = 10 * 60 * 1000;     // "seen recently"
    static constexpr qint64 kForgetMs = 60 * 60 * 1000;     // report again after an hour away
    static constexpr qint64 kMinIntervalMs = 60 * 1000;     // at most one alert a minute
    // A new aircraft counts once its callsign is known (it comes with the
    // emitter category, so helicopters are recognised too), or after this long.
    static constexpr qint64 kSettleMs = 30 * 1000;

private:
    struct Seen {
        qint64 firstMs = 0;
        qint64 lastMs = 0;
        QString name;        // callsign or ICAO address
        QString icao;
        QString aircraft;    // make / model, if known
        QString reason;      // why it counts as military
        bool helicopter = false;
        std::optional<double> altitudeFt, speedKt, distanceMi;
    };

    void onEvent(const Event& e);
    void maybeAlert();
    void send(const QString& title, const QString& message, const QStringList& tags, int priority);

    Engine* m_engine;
    QNetworkAccessManager* m_nam;
    QHash<QString, Seen> m_seen;        // ICAO -> latest
    QHash<QString, qint64> m_reported;  // ICAO -> when last heard while reported
    QTimer m_pending;                   // alert held back by the one-a-minute limit
    qint64 m_lastAlertMs = 0;
    int m_alerts = 0;
    bool m_lastOk = false;
    QString m_lastMessage;
    QDateTime m_lastTime;
};

} // namespace sdrint::services
