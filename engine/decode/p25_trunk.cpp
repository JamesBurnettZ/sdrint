// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "decode/p25_trunk.h"

#include <QRegularExpression>
#include <QStringList>

namespace sdrint::decode {

void P25Grant::merge(const P25Grant& o)
{
    if (o.source)
        source = o.source;
    encrypted |= o.encrypted;
    emergency |= o.emergency;
}

QString P25Grant::text() const
{
    QStringList s{(unit ? QStringLiteral("Radio %1") : QStringLiteral("Talkgroup %1")).arg(target)};
    if (source)
        s << QStringLiteral("from radio %1").arg(source);
    s << (slot ? QStringLiteral("TDMA slot %1").arg(slot) : QStringLiteral("FDMA"));
    if (emergency)
        s << QStringLiteral("EMERGENCY");
    if (encrypted)
        s << QStringLiteral("🔒 encrypted");
    return s.join(QStringLiteral(" · "));
}

void P25Trunk::tune(double hz)
{
    const qint64 f = qint64(hz);
    m_id = -1;
    m_site = f;
    if (m_sites.contains(f))
        return;
    for (auto it = m_voice.cbegin(); it != m_voice.cend(); ++it)
        if (std::abs(it.key() - f) <= 3000)
            m_site = it.value();
}

QString P25Trunk::system() const
{
    const auto it = m_sites.constFind(m_site);
    return it != m_sites.cend() && !it->system.isEmpty() ? it->system : m_lastSystem;
}

bool P25Trunk::locate(int channel, P25Grant& g) const
{
    const auto it = m_sites.constFind(m_site);
    if (it == m_sites.cend() || channel == 0xFFFF)
        return false;
    const Channels& c = it->ids[channel >> 12];
    if (!c.base || !c.spacing)
        return false;
    const int n = channel & 0xFFF;
    g.freqHz = c.base + n / c.perCarrier * c.spacing;
    g.slot = c.perCarrier > 1 ? n % c.perCarrier + 1 : 0;
    return g.freqHz >= 24000000 && g.freqHz <= 1766000000;
}

QList<P25Grant> P25Trunk::line(const QString& l)
{
    static const QRegularExpression id(QStringLiteral("Channel Identifier \\[([0-9A-F])\\] (?:BW|Channel Type \\[([0-9A-F])\\])"));
    static const QRegularExpression base(QStringLiteral("Channel Spacing \\[([0-9A-F]+)\\] Base Frequency \\[[0-9A-F]+\\] \\[(\\d+)\\]"));
    static const QRegularExpression net(QStringLiteral("WACN \\[([0-9A-F]{5})\\] SYSID \\[([0-9A-F]{3})\\] NAC \\[([0-9A-F]{3})\\]"));
    // group calls: the ways the various grants and updates are logged
    static const QRegularExpression svc(QStringLiteral("(?:SVC|RES/P) \\[([0-9A-F]{2})\\]"));
    static const QRegularExpression group(QStringLiteral("\\b(?:CHAN(?:-T|\\d)?|Channel \\d) \\[([0-9A-F]{4})\\](?: CHAN-R \\[[0-9A-F]+\\])? (?:Group(?: \\d)?|SG) \\[(\\d+)\\](?:\\[[0-9A-F]+\\])?(?: Source \\[(\\d+)\\])?"));
    static const QRegularExpression onVoice(QStringLiteral("\\bCh: ([0-9A-F]{4}) TG: (\\d+);"));
    static const QRegularExpression regroup(QStringLiteral("\\(LCGRGU\\) SG: (\\d+); CH: ([0-9A-F]{4});"));
    static const QRegularExpression unit(QStringLiteral("\\bCHAN(?:-T)?: ([0-9A-F]{4});.*?\\bSRC: (\\d+); TGT: (\\d+);"));
    if (l.contains(QLatin1String("ERR")))
        return {};
    if (const auto m = id.match(l); m.hasMatch()) {
        static constexpr int kSlots[16] = {1, 1, 1, 2, 4, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2};   // by channel type
        m_id = m.captured(1).toInt(nullptr, 16);
        m_idSlots = m.captured(2).isEmpty() ? 1 : kSlots[m.captured(2).toInt(nullptr, 16)];
    }
    if (const auto m = base.match(l); m.hasMatch()) {
        if (m_id >= 0)
            site().ids[m_id] = {m.captured(2).toLongLong(), m.captured(1).toLongLong(nullptr, 16) * 125, m_idSlots};
        m_id = -1;
        return {};
    }
    if (const auto m = net.match(l); m.hasMatch()) {
        const QString s = m.captured(1) + m.captured(2) + m.captured(3);
        if (m.captured(1) != QLatin1String("00000") && m.captured(2) != QLatin1String("000") && m.captured(3) != QLatin1String("000"))
            m_lastSystem = site().system = s;
        return {};
    }
    QList<P25Grant> out;
    const auto add = [&](const QString& channel, const QString& target, const QString& source, P25Grant g) {
        g.target = target.toUInt();
        g.source = source.toUInt();
        if (!g.target || !locate(channel.toInt(nullptr, 16), g))
            return;
        for (P25Grant& o : out)   // an update with one call repeats it
            if (o.sameCall(g))
                return;
        if (g.freqHz != m_site)
            m_voice[g.freqHz] = m_site;
        out.append(g);
    };
    P25Grant g;
    if (const auto m = svc.match(l); m.hasMatch()) {
        const int bits = m.captured(1).toInt(nullptr, 16);
        g.emergency = bits & 0x80;
        g.encrypted = bits & 0x40;
    }
    g.encrypted |= l.contains(QLatin1String("Encrypted"));
    for (auto it = group.globalMatch(l); it.hasNext();) {
        const auto m = it.next();
        add(m.captured(1), m.captured(2), m.captured(3), g);
    }
    for (auto it = onVoice.globalMatch(l); it.hasNext();) {
        const auto m = it.next();
        add(m.captured(1), m.captured(2), {}, g);
    }
    if (const auto m = regroup.match(l); m.hasMatch()) {
        g.encrypted = l.contains(QLatin1String("ENC;"));
        add(m.captured(2), m.captured(1), {}, g);
    }
    if (const auto m = unit.match(l); m.hasMatch()) {
        if (const auto s = QRegularExpression(QStringLiteral("SVC: ([0-9A-F]{2});")).match(l); s.hasMatch()) {
            const int bits = s.captured(1).toInt(nullptr, 16);
            g.emergency = bits & 0x80;
            g.encrypted = bits & 0x40;
        }
        g.unit = true;
        add(m.captured(1), m.captured(3), m.captured(2), g);
    }
    static const QRegularExpression phone(QStringLiteral("\\bCHAN: ([0-9A-F]{4}); Timer: .*Target: (\\d+);"));
    if (const auto m = phone.match(l); m.hasMatch()) {
        g.unit = true;
        add(m.captured(1), m.captured(2), {}, g);
    }
    return out;
}

} // namespace sdrint::decode
