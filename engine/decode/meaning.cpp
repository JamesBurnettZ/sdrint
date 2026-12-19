// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "decode/meaning.h"

#include "decode/decoder.h"

#include <QRegularExpression>

namespace sdrint::decode {

namespace {

// The log shows padding as _ and unprintable bytes as -; binary data read as
// text is mostly that.
QString readable(QString s)
{
    static const QRegularExpression padding(QStringLiteral("^[_\\s-]+|[_\\s-]+$"));
    s.remove(padding);
    qsizetype letters = 0, good = 0;
    for (const QChar c : s) {
        letters += c.isLetter();
        good += c.isLetterOrNumber() || c.isSpace() || QStringLiteral(".,!?'\":;/@()").contains(c);
    }
    return letters >= 2 && good * 10 >= s.size() * 8 ? s : QString();
}

Meaning voiceSystem(const QString& protocol, const QString& line)
{
    static const QRegularExpression m17(QStringLiteral("^\\S+ to \\S+ · "));
    static const QRegularExpression text(QStringLiteral("\\bText: (.+)$"));
    static const QRegularExpression alias(QStringLiteral("\\b(?:Talker )?Alias: (.+)$"));
    static const QRegularExpression p25(QStringLiteral("Group \\[?(\\d+)\\]?.*Source \\[?(\\d+)\\]?"));
    static const QRegularExpression data(QStringLiteral("MNIS|LRRP|LOCN|TMS|ARS|Data|DATA|\\bIP:|Port:|Response|Regroup|Patch|Preamble"));
    static const QRegularExpression unknown(QStringLiteral("^0*$"));
    if (protocol == QLatin1String("M17") && m17.match(line).hasMatch())
        return {QStringLiteral("text"), line};
    if (line == QLatin1String("Voice here is encrypted"))
        return {QStringLiteral("voice"), line};
    if (line.contains(QLatin1String("ERR")) || line.contains(QLatin1String("Encoded")))
        return {};
    if (const auto m = text.match(line); m.hasMatch()) {
        const QString t = readable(m.captured(1));
        return t.isEmpty() ? Meaning{} : Meaning{QStringLiteral("text"), t};
    }
    if (const auto m = alias.match(line); m.hasMatch()) {
        const QString t = readable(m.captured(1));
        return t.isEmpty() ? Meaning{} : Meaning{QStringLiteral("id"), QStringLiteral("Talker is ") + t};
    }
    static const QRegularExpression elsewhere(QStringLiteral("\\bCHAN(?:-T|\\d)?[: ]|^Channel \\d \\["));   // calls on other channels: see P25Trunk
    if (data.match(line).hasMatch() || elsewhere.match(line).hasMatch())
        return {};
    QString from, to;
    const VoiceLine v = parseVoiceLine(line);
    for (const auto& f : v.meta) {
        if (f.first == QLatin1String("From"))
            from = f.second;
        else if (f.first == QLatin1String("To"))
            to = f.second;
    }
    if (const auto m = p25.match(line); m.hasMatch()) {
        to = m.captured(1);
        from = m.captured(2);
    }
    if (from.isEmpty() || to.isEmpty() || unknown.match(to).hasMatch())
        return {};
    QString t = unknown.match(from).hasMatch() ? QStringLiteral("Call to ") + to : QStringLiteral("%1 calling %2").arg(from, to);
    if (line.contains(QLatin1String("Emergency")))
        t += QStringLiteral(" · EMERGENCY");
    if (v.encrypted)
        t += QStringLiteral(" · encrypted");
    return {QStringLiteral("voice"), t};
}

} // namespace

Meaning meaning(const QString& protocol, const QString& line)
{
    const auto is = [&](const char* p) { return protocol.startsWith(QLatin1String(p)); };
    if (is("GPS"))
        return {QStringLiteral("gps"), line};
    for (const char* p : {"P25", "DMR", "NXDN", "D-STAR", "Yaesu", "M17", "dPMR", "EDACS", "ProVoice", "X2-TDMA"})
        if (is(p))
            return voiceSystem(protocol, line);

    if (is("POCSAG") || is("FLEX")) {
        static const QRegularExpression pocsag(QStringLiteral("Address:\\s*(\\d+).*?(?:Alpha|Skyper|Numeric):\\s*(.+)$"));
        static const QRegularExpression flex(QStringLiteral("\\|0*(\\d+)[^|]*\\|(?:ALN|NUM)\\|(.+)$"));
        auto m = pocsag.match(line);
        if (!m.hasMatch())
            m = flex.match(line);
        return m.hasMatch() ? Meaning{QStringLiteral("text"), QStringLiteral("Page to %1: %2").arg(m.captured(1), m.captured(2).trimmed())} : Meaning{};
    }
    if (is("EAS"))
        return {QStringLiteral("weather"), QStringLiteral("Alert: ") + line};
    if (is("MDC-1200"))
        return {QStringLiteral("id"), line.section(QStringLiteral(" · raw"), 0, 0)};
    if (is("CTCSS") || is("DCS") || is("DTMF") || is("FMSFSK"))
        return {QStringLiteral("id"), line};
    if (is("ACARS"))
        return {QStringLiteral("text"), line};
    if (is("AIS")) {
        static const QRegularExpression pos(QStringLiteral("-?\\d+\\.\\d{5}, -?\\d+\\.\\d{5}"));
        return {pos.match(line).hasMatch() ? QStringLiteral("gps") : QStringLiteral("id"), line};
    }
    if (is("RDS")) {
        if (line.startsWith(QLatin1String("text:")))
            return {QStringLiteral("text"), line.mid(5).trimmed()};
        return line.startsWith(QLatin1String("name:")) ? Meaning{QStringLiteral("id"), line} : Meaning{};
    }
    if (is("AFSK") || is("HAPN") || is("FSK9600")) {
        if (line.startsWith(QLatin1String("fm ")))
            return {};
        const QString t = readable(line);
        return t.isEmpty() ? Meaning{} : Meaning{QStringLiteral("text"), t};
    }
    // packet radio: "type · from ..."
    for (const char* p : {"APRS", "NET/ROM", "TCP/IP", "Winlink", "BBS", "FlexNet", "ROSE", "TexNet", "AppleTalk", "Packet"}) {
        if (protocol != QLatin1String(p))
            continue;
        static const QRegularExpression chatter(QStringLiteral("connect|^ICMP|^TCP|^UDP|^ARP|^IP|^compressed|^data$|session data|node traffic|acknowledge|routing|route|control|poll|reject|supervis"), QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression place(QStringLiteral("position|object|item|digipeater|gateway|mic-e"), QRegularExpression::CaseInsensitiveOption);
        const QString type = line.section(QStringLiteral(" · "), 0, 0);
        if (type.contains(QLatin1String("weather"), Qt::CaseInsensitive) || line.contains(QLatin1String("$ULTW")))
            return {QStringLiteral("weather"), line};
        if (place.match(type).hasMatch())
            return {QStringLiteral("gps"), line};
        if (type.contains(QLatin1String("telemetry"), Qt::CaseInsensitive))
            return {QStringLiteral("sensor"), line};
        return chatter.match(type).hasMatch() ? Meaning{} : Meaning{QStringLiteral("text"), line};
    }
    // rtl_433: weather stations and other sensors, "name=value ..."
    static const QRegularExpression radioData(QStringLiteral("\\b(?:mic|mod|freq\\d?|rssi|snr|noise|raw_msg|codes|data|rows)=\\S*\\s*"));
    static const QRegularExpression wx(QStringLiteral("temperature|humidity|wind_|rain_|pressure_hPa|\\buv"));
    QString t = line;
    t.remove(radioData);
    return {wx.match(t).hasMatch() ? QStringLiteral("weather") : QStringLiteral("sensor"), protocol + QStringLiteral(": ") + t.trimmed()};
}

} // namespace sdrint::decode
