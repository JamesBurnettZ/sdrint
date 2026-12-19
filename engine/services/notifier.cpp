// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "services/notifier.h"

#include "core/geo.h"
#include "engine.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace sdrint::services {

bool isValidNtfyTopic(const QString& topic)
{
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9_-]{1,64}$"));
    return re.match(topic).hasMatch();
}

bool isValidNtfyServer(const QString& url)
{
    const QUrl u(url, QUrl::StrictMode);
    return u.isValid() && (u.scheme() == QLatin1String("https") || u.scheme() == QLatin1String("http"))
           && !u.host().isEmpty() && u.query().isEmpty() && u.fragment().isEmpty() && u.userInfo().isEmpty()
           && !url.endsWith(QLatin1Char('/'));
}

Notifier::Notifier(Engine* engine, QObject* parent)
    : QObject(parent), m_engine(engine), m_nam(new QNetworkAccessManager(this))
{
    connect(engine, &Engine::eventDecoded, this, &Notifier::onEvent);
    m_pending.setSingleShot(true);
    connect(&m_pending, &QTimer::timeout, this, &Notifier::maybeAlert);
}

void Notifier::onEvent(const Event& e)
{
    const AppSettings& s = m_engine->settings;
    if (!s.ntfyEnabled || s.ntfyTopic.isEmpty())
        return;
    if (e.source != QLatin1String("adsb"))
        return;
    if (!e.payload.value(QStringLiteral("military")).toBool())
        return;
    const bool heli = e.payload.value(QStringLiteral("rotorcraft")).toBool();
    if (heli ? !s.ntfyMilHelicopters : !s.ntfyMilAircraft)
        return;

    Seen& a = m_seen[e.sourceId];
    if (!a.firstMs)
        a.firstMs = QDateTime::currentMSecsSinceEpoch();
    a.lastMs = e.tsMs;
    a.icao = e.sourceId;
    if (!e.name.isEmpty())
        a.name = e.name;
    else if (a.name.isEmpty())
        a.name = e.sourceId;
    a.helicopter = heli;
    a.reason = e.payload.value(QStringLiteral("military_reason")).toString();
    if (const QString t = e.payload.value(QStringLiteral("aircraft")).toString(); !t.isEmpty())
        a.aircraft = t;
    if (e.altitudeM)
        a.altitudeFt = *e.altitudeM / 0.3048;
    if (e.speedKmh)
        a.speedKt = *e.speedKmh / 1.852;
    if (e.hasPosition() && s.homeLat && s.homeLon)
        a.distanceMi = geo::distanceMiles(*s.homeLat, *s.homeLon, *e.lat, *e.lon);
    maybeAlert();
}

void Notifier::maybeAlert()
{
    const AppSettings& s = m_engine->settings;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    // forget aircraft not heard for a while
    for (auto it = m_seen.begin(); it != m_seen.end();)
        it = now - it->lastMs > kForgetMs ? m_seen.erase(it) : std::next(it);
    for (auto it = m_reported.begin(); it != m_reported.end();) {
        const auto seen = m_seen.constFind(it.key());
        it = seen == m_seen.cend() ? m_reported.erase(it) : std::next(it);
    }

    QList<const Seen*> recent;
    bool anyNew = false;
    qint64 settleAt = 0;   // when the next still-settling aircraft may count
    for (const Seen& a : std::as_const(m_seen)) {
        if (now - a.lastMs > kWindowMs || (a.helicopter ? !s.ntfyMilHelicopters : !s.ntfyMilAircraft))
            continue;
        const bool reported = m_reported.contains(a.icao);
        if (!reported && a.name == a.icao && now - a.firstMs < kSettleMs) {   // no callsign yet: wait a little
            settleAt = settleAt ? std::min(settleAt, a.firstMs + kSettleMs) : a.firstMs + kSettleMs;
            continue;
        }
        recent << &a;
        anyNew = anyNew || !reported;
    }
    if (settleAt && !m_pending.isActive())
        m_pending.start(int(settleAt - now) + 50);
    if (!anyNew || recent.size() < std::max(1, s.ntfyMinCount))
        return;
    if (now - m_lastAlertMs < kMinIntervalMs) {   // hold it back, then send everything at once
        if (!m_pending.isActive())
            m_pending.start(int(kMinIntervalMs - (now - m_lastAlertMs)) + 50);
        return;
    }

    std::sort(recent.begin(), recent.end(), [](const Seen* x, const Seen* y) { return x->lastMs > y->lastMs; });
    int helis = 0;
    QStringList lines;
    for (const Seen* a : recent) {
        helis += a->helicopter;
        QStringList parts{(m_reported.contains(a->icao) ? QString() : QStringLiteral("NEW ")) + a->name};
        parts << (a->helicopter ? QStringLiteral("helicopter") : QStringLiteral("aircraft"));
        if (!a->aircraft.isEmpty())
            parts << a->aircraft;
        if (a->altitudeFt)
            parts << QStringLiteral("%1 ft").arg(std::lround(*a->altitudeFt));
        if (a->speedKt)
            parts << QStringLiteral("%1 kt").arg(std::lround(*a->speedKt));
        if (a->distanceMi)
            parts << QStringLiteral("%1 mi away").arg(*a->distanceMi, 0, 'f', 0);
        lines << parts.join(QStringLiteral(" · "));
        if (!a->reason.isEmpty())
            lines << QStringLiteral("   ") + a->reason;
    }
    const int n = int(recent.size());
    // "aircraft" is its own plural
    const QString what = helis == n ? (n == 1 ? QStringLiteral("military helicopter") : QStringLiteral("military helicopters"))
                         : helis == 0 ? QStringLiteral("military aircraft")
                                      : QStringLiteral("military aircraft and helicopters");
    const QString title = n == 1 ? QStringLiteral("sdrint: %1 heard").arg(what)
                                 : QStringLiteral("sdrint: %1 %2 heard in the last 10 min").arg(n).arg(what);
    send((m_engine->options.simulate ? QStringLiteral("[SIMULATED] ") : QString()) + title, lines.join(QLatin1Char('\n')),
         {helis == n ? QStringLiteral("helicopter") : QStringLiteral("airplane"), QStringLiteral("rotating_light")}, 4);
    for (const Seen* a : recent)
        m_reported.insert(a->icao, a->lastMs);
    m_lastAlertMs = now;
    ++m_alerts;
}

bool Notifier::sendTest(QString* error)
{
    const AppSettings& s = m_engine->settings;
    if (!isValidNtfyServer(s.ntfyServer) || !isValidNtfyTopic(s.ntfyTopic)) {
        *error = QStringLiteral("set the ntfy server and topic first (and save)");
        return false;
    }
    send(QStringLiteral("sdrint test notification"),
         QStringLiteral("Notifications work. You will get an alert when %1 military %2 heard within 10 minutes.")
             .arg(s.ntfyMinCount == 1 ? QStringLiteral("a") : QString::number(s.ntfyMinCount))
             .arg(s.ntfyMinCount == 1 ? QStringLiteral("aircraft is") : QStringLiteral("aircraft are")),
         {QStringLiteral("white_check_mark")}, 3);
    return true;
}

void Notifier::send(const QString& title, const QString& message, const QStringList& tags, int priority)
{
    const AppSettings& s = m_engine->settings;
    if (!isValidNtfyServer(s.ntfyServer) || !isValidNtfyTopic(s.ntfyTopic)) {
        m_lastOk = false;
        m_lastMessage = QStringLiteral("not sent: invalid ntfy server or topic");
        m_lastTime = QDateTime::currentDateTimeUtc();
        return;
    }
    // JSON publishing (POST to the server root): safe for any characters in the title
    QNetworkRequest req{QUrl(s.ntfyServer)};
    req.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
    req.setHeader(QNetworkRequest::UserAgentHeader, QByteArrayLiteral("sdrint"));
    req.setTransferTimeout(30000);
    if (!s.ntfyToken.isEmpty())
        req.setRawHeader("Authorization", "Bearer " + s.ntfyToken.toUtf8());
    QJsonArray tagList;
    for (const QString& t : tags)
        tagList.append(t);
    const QJsonObject body{{QStringLiteral("topic"), s.ntfyTopic}, {QStringLiteral("title"), title},
                           {QStringLiteral("message"), message}, {QStringLiteral("tags"), tagList},
                           {QStringLiteral("priority"), priority}};
    QNetworkReply* r = m_nam->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(r, &QNetworkReply::finished, this, [this, r, title] {
        r->deleteLater();
        const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        m_lastOk = r->error() == QNetworkReply::NoError && status / 100 == 2;
        if (m_lastOk) {
            m_lastMessage = QStringLiteral("sent \"%1\"").arg(title);
        } else {
            QString detail = QJsonDocument::fromJson(r->readAll()).object().value(QStringLiteral("error")).toString();
            if (detail.isEmpty())
                detail = status ? QStringLiteral("HTTP %1").arg(status) : r->errorString();
            m_lastMessage = QStringLiteral("not sent: %1").arg(detail);
        }
        m_lastTime = QDateTime::currentDateTimeUtc();
    });
}

QJsonObject Notifier::status() const
{
    QJsonObject o{{QStringLiteral("alerts"), m_alerts}};
    if (m_lastTime.isValid())
        o.insert(QStringLiteral("last"), QJsonObject{{QStringLiteral("ok"), m_lastOk},
                                                     {QStringLiteral("message"), m_lastMessage},
                                                     {QStringLiteral("time"), m_lastTime.toString(Qt::ISODate)}});
    return o;
}

} // namespace sdrint::services
