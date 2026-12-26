// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "core/settings.h"

#include "core/secret.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <utility>

namespace sdrint {

namespace {
// "aprs/iconColor"; military aircraft: "adsb/milIconColor"
QString iconKey(const char* src, const char* what)
{
    if (qstrcmp(src, "adsbmil") == 0)
        return QStringLiteral("adsb/milIcon%1").arg(QLatin1String(what));
    return QStringLiteral("%1/icon%2").arg(QLatin1String(src), QLatin1String(what));
}

std::optional<double> optDouble(const QVariant& v)
{
    if (!v.isValid() || v.toString().trimmed().isEmpty())
        return std::nullopt;
    bool ok = false;
    const double d = v.toDouble(&ok);
    return ok ? std::optional<double>(d) : std::nullopt;
}
} // namespace

bool isIconColor(const QString& s)
{
    if (s.size() != 7 || s.at(0) != QLatin1Char('#'))
        return false;
    for (int i = 1; i < 7; ++i)
        if (!isxdigit(s.at(i).toLatin1()))
            return false;
    return true;
}

bool AppSettings::isMeshcoreBandwidth(double hz)
{
    for (double b : {62500.0, 125000.0, 250000.0, 500000.0})
        if (std::abs(hz - b) < 1)
            return true;
    return false;
}

const QStringList& AppSettings::radioSources()
{
    static const QStringList s{kSourceMeshcore, kSourceIsm, kSourceUat, kSourceVdl2};
    return s;
}

AppSettings::Radio AppSettings::defaultRadio(const QString& source)
{
    Radio r;
    if (source == kSourceMeshcore) {
        r.freqsHz = {910.525e6};   // US/Canada recommended preset
        r.icon = {QStringLiteral("#3fd2ff"), 1.3};
    } else if (source == kSourceIsm) {
        r.freqsHz = {433.92e6};
        r.icon = {QStringLiteral("#f0a030"), 1.0};
    } else if (source == kSourceUat) {
        r.freqsHz = {978e6};
        r.icon = {QStringLiteral("#ffb000"), 1.0};   // not used: they are aircraft
    } else if (source == kSourceVdl2) {
        // the common signalling channel first, then the others used in the US and Europe
        r.freqsHz = {136.975e6, 136.650e6, 136.700e6, 136.725e6, 136.775e6, 136.800e6, 136.825e6, 136.875e6};
        r.icon = {QStringLiteral("#ffb000"), 1.0};
    }
    return r;
}

QHash<QString, AppSettings::Radio> AppSettings::defaultRadios()
{
    QHash<QString, Radio> h;
    for (const QString& src : radioSources())
        h.insert(src, defaultRadio(src));
    return h;
}

QString AppSettings::radioFreqError(const QString& source, const QList<double>& f)
{
    if (f.isEmpty())
        return QStringLiteral("choose at least one frequency");
    for (double hz : f)
        if (!(hz >= 24e6 && hz <= 1766e6))
            return QStringLiteral("frequencies must be between 24 and 1766 MHz");
    if (source == kSourceVdl2) {   // several channels, on one dongle
        const auto [lo, hi] = std::minmax_element(f.begin(), f.end());
        if (f.size() > 8)
            return QStringLiteral("at most 8 channels");
        if (*hi - *lo > 800e3)
            return QStringLiteral("the channels must be within 800 kHz of each other");
        return {};
    }
    if (f.size() != 1)
        return QStringLiteral("one frequency only");
    return {};
}

AppSettings::MapIcon* AppSettings::mapIcon(const QString& source)
{
    if (radioSources().contains(source))
        return &radio(source).icon;
    return const_cast<MapIcon*>(std::as_const(*this).mapIcon(source));
}

const AppSettings::MapIcon* AppSettings::mapIcon(const QString& source) const
{
    if (source == QLatin1String("aprs"))
        return &aprsIcon;
    if (source == QLatin1String("adsb"))
        return &adsbIcon;
    if (source == QLatin1String("mesh"))
        return &meshIcon;
    if (source == QLatin1String("adsbmil"))
        return &adsbMilIcon;
    if (radioSources().contains(source)) {
        const auto it = radios.constFind(source);
        if (it != radios.cend())
            return &it->icon;
    }
    return nullptr;
}

void AppSettings::load(QSettings& s)
{
    const AppSettings d;
    aprsDeviceId = s.value(QStringLiteral("aprs/deviceId")).toString();
    adsbDeviceId = s.value(QStringLiteral("adsb/deviceId")).toString();
    aprsFreqHz = s.value(QStringLiteral("aprs/freqHz"), d.aprsFreqHz).toDouble();
    aprsOffsetHz = s.value(QStringLiteral("aprs/offsetHz"), d.aprsOffsetHz).toDouble();
    aprsGainTenths = s.value(QStringLiteral("aprs/gainTenths"), d.aprsGainTenths).toInt();
    adsbGainTenths = s.value(QStringLiteral("adsb/gainTenths"), d.adsbGainTenths).toInt();
    aprsPpm = s.value(QStringLiteral("aprs/ppm"), 0).toInt();
    adsbPpm = s.value(QStringLiteral("adsb/ppm"), 0).toInt();
    meshDeviceId = s.value(QStringLiteral("mesh/deviceId")).toString();
    meshPreset = s.value(QStringLiteral("mesh/preset"), d.meshPreset).toString();
    meshFreqHz = s.value(QStringLiteral("mesh/freqHz"), d.meshFreqHz).toDouble();
    meshGainTenths = s.value(QStringLiteral("mesh/gainTenths"), d.meshGainTenths).toInt();
    meshPpm = s.value(QStringLiteral("mesh/ppm"), 0).toInt();
    loraCenterHz = s.value(QStringLiteral("lora/centerHz"), d.loraCenterHz).toDouble();
    if (loraCenterHz < 24e6 || loraCenterHz > 1766e6)
        loraCenterHz = d.loraCenterHz;
    loraDeviceId = s.value(QStringLiteral("lora/deviceId")).toString();
    loraGainTenths = s.value(QStringLiteral("lora/gainTenths"), d.loraGainTenths).toInt();
    loraPpm = s.value(QStringLiteral("lora/ppm"), 0).toInt();
    meshDecodePublic = s.value(QStringLiteral("mesh/decodePublic"), true).toBool();
    meshChannels.clear();
    for (const QString& stored : s.value(QStringLiteral("mesh/channels")).toStringList()) {
        const int bar = int(stored.lastIndexOf(QLatin1Char('|')));
        if (bar < 0)
            continue;
        const QString key = unprotectSecret(stored.mid(bar + 1));
        if (!key.isEmpty())
            meshChannels << stored.left(bar) + QLatin1Char('|') + key;
    }
    if (meshFreqHz < 24e6 || meshFreqHz > 1766e6)
        meshFreqHz = d.meshFreqHz;
    for (const char* src : {"aprs", "adsb", "mesh", "adsbmil"}) {
        MapIcon* icon = mapIcon(QLatin1String(src));
        const QString color = s.value(iconKey(src, "Color")).toString();
        if (isIconColor(color))
            icon->color = color.toLower();
        bool ok = false;
        const double size = s.value(iconKey(src, "Size")).toDouble(&ok);
        if (ok && size >= kMinIconSize && size <= kMaxIconSize)
            icon->size = size;
    }
    radios.clear();
    for (const QString& src : radioSources()) {
        Radio r = defaultRadio(src);
        r.deviceId = s.value(src + QStringLiteral("/deviceId")).toString();
        r.gainTenths = s.value(src + QStringLiteral("/gainTenths"), -1).toInt();
        r.ppm = std::clamp(s.value(src + QStringLiteral("/ppm"), 0).toInt(), -200, 200);
        QList<double> f;
        for (const QString& x : s.value(src + QStringLiteral("/freqsMHz")).toString().split(QLatin1Char(','), Qt::SkipEmptyParts))
            f << std::round(x.toDouble() * 1e6);
        if (!f.isEmpty() && radioFreqError(src, f).isEmpty())
            r.freqsHz = f;
        const QString color = s.value(src + QStringLiteral("/iconColor")).toString();
        if (isIconColor(color))
            r.icon.color = color.toLower();
        bool ok = false;
        const double size = s.value(src + QStringLiteral("/iconSize")).toDouble(&ok);
        if (ok && size >= kMinIconSize && size <= kMaxIconSize)
            r.icon.size = size;
        radios.insert(src, r);
    }
    meshcoreSf = s.value(QStringLiteral("meshcore/sf"), d.meshcoreSf).toInt();
    if (meshcoreSf < 7 || meshcoreSf > 12)
        meshcoreSf = d.meshcoreSf;
    meshcoreBwHz = s.value(QStringLiteral("meshcore/bandwidthHz"), d.meshcoreBwHz).toDouble();
    if (!isMeshcoreBandwidth(meshcoreBwHz))
        meshcoreBwHz = d.meshcoreBwHz;
    homeLat = optDouble(s.value(QStringLiteral("home/lat")));
    homeLon = optDouble(s.value(QStringLiteral("home/lon")));
    resumeLastMode = s.value(QStringLiteral("general/resumeLastMode"), false).toBool();
    alternateSec = std::clamp(s.value(QStringLiteral("general/alternateSeconds"), d.alternateSec).toInt(), 0, 600);
    if (!s.value(QStringLiteral("general/turnsDefault6"), false).toBool() && alternateSec == 20)
        alternateSec = d.alternateSec;   // the old default: the new one
    if (alternateSec > 0)
        alternateSec = std::max(alternateSec, 5);
    staleEnabled = s.value(QStringLiteral("general/staleEnabled"), false).toBool();
    aprsStaleSec = std::clamp(s.value(QStringLiteral("aprs/staleSeconds"), 0).toInt(), 0, 7 * 86400);
    adsbStaleSec = std::clamp(s.value(QStringLiteral("adsb/staleSeconds"), 0).toInt(), 0, 7 * 86400);
    meshStaleSec = std::clamp(s.value(QStringLiteral("mesh/staleSeconds"), 0).toInt(), 0, 7 * 86400);
    lastMode = s.value(QStringLiteral("general/lastMode")).toStringList();
    theme = s.value(QStringLiteral("general/theme"), d.theme).toString();
    autoScale = s.value(QStringLiteral("waterfall/autoScale"), true).toBool();
    minDb = s.value(QStringLiteral("waterfall/minDb"), d.minDb).toDouble();
    maxDb = s.value(QStringLiteral("waterfall/maxDb"), d.maxDb).toDouble();
    rowsPerSecond = s.value(QStringLiteral("waterfall/rowsPerSecond"), d.rowsPerSecond).toInt();
    fftSize = s.value(QStringLiteral("waterfall/fftSize"), d.fftSize).toInt();
    showWaterfall = s.value(QStringLiteral("waterfall/show"), true).toBool();
    mapHasView = s.contains(QStringLiteral("map/zoom"));
    mapCenterLat = std::clamp(s.value(QStringLiteral("map/centerLat"), d.mapCenterLat).toDouble(), -85.0, 85.0);
    mapCenterLon = std::clamp(s.value(QStringLiteral("map/centerLon"), d.mapCenterLon).toDouble(), -180.0, 180.0);
    mapZoom = std::clamp(s.value(QStringLiteral("map/zoom"), d.mapZoom).toDouble(), 1.5, 18.0);
    mapOnline = s.value(QStringLiteral("map/online"), false).toBool();
    mapWindowMin = std::max(0, s.value(QStringLiteral("map/windowMinutes"), d.mapWindowMin).toInt());
    mapHiddenLayers = s.value(QStringLiteral("map/hiddenLayers")).toStringList();
    mapHiddenSources = s.value(QStringLiteral("map/hiddenSources")).toStringList();
    mapPins = s.value(QStringLiteral("map/pins")).toStringList();
    remotes.clear();
    for (const QString& r : s.value(QStringLiteral("remote/sdrs")).toStringList())   // "address|password"
        remotes.append({r.section(QLatin1Char('|'), 0, 0), unprotectSecret(r.section(QLatin1Char('|'), 1))});
    ntfyEnabled = s.value(QStringLiteral("ntfy/enabled"), false).toBool();
    ntfyServer = s.value(QStringLiteral("ntfy/server"), d.ntfyServer).toString();
    ntfyTopic = s.value(QStringLiteral("ntfy/topic")).toString();
    ntfyToken = unprotectSecret(s.value(QStringLiteral("apikeys/ntfyToken")).toString());
    ntfyMilAircraft = s.value(QStringLiteral("ntfy/militaryAircraft"), true).toBool();
    ntfyMilHelicopters = s.value(QStringLiteral("ntfy/militaryHelicopters"), true).toBool();
    ntfyMinCount = std::clamp(s.value(QStringLiteral("ntfy/minCount"), 1).toInt(), 1, 50);
    if (aprsFreqHz < 24e6 || aprsFreqHz > 1766e6)
        aprsFreqHz = d.aprsFreqHz;
    if (rowsPerSecond != 10 && rowsPerSecond != 20 && rowsPerSecond != 40)
        rowsPerSecond = 20;
    if (fftSize != 512 && fftSize != 1024 && fftSize != 2048)
        fftSize = 1024;
}

void AppSettings::save(QSettings& s) const
{
    s.setValue(QStringLiteral("aprs/deviceId"), aprsDeviceId);
    s.setValue(QStringLiteral("adsb/deviceId"), adsbDeviceId);
    s.setValue(QStringLiteral("aprs/freqHz"), aprsFreqHz);
    s.setValue(QStringLiteral("aprs/offsetHz"), aprsOffsetHz);
    s.setValue(QStringLiteral("aprs/gainTenths"), aprsGainTenths);
    s.setValue(QStringLiteral("adsb/gainTenths"), adsbGainTenths);
    s.setValue(QStringLiteral("aprs/ppm"), aprsPpm);
    s.setValue(QStringLiteral("adsb/ppm"), adsbPpm);
    s.setValue(QStringLiteral("mesh/deviceId"), meshDeviceId);
    s.setValue(QStringLiteral("mesh/preset"), meshPreset);
    s.setValue(QStringLiteral("mesh/freqHz"), meshFreqHz);
    s.setValue(QStringLiteral("mesh/gainTenths"), meshGainTenths);
    s.setValue(QStringLiteral("mesh/ppm"), meshPpm);
    s.setValue(QStringLiteral("lora/centerHz"), loraCenterHz);
    s.setValue(QStringLiteral("lora/deviceId"), loraDeviceId);
    s.setValue(QStringLiteral("lora/gainTenths"), loraGainTenths);
    s.setValue(QStringLiteral("lora/ppm"), loraPpm);
    s.setValue(QStringLiteral("mesh/decodePublic"), meshDecodePublic);
    QStringList storedChannels;
    for (const QString& c : meshChannels) {
        const int bar = int(c.lastIndexOf(QLatin1Char('|')));
        if (bar >= 0)
            storedChannels << c.left(bar) + QLatin1Char('|') + protectSecret(c.mid(bar + 1));
    }
    s.setValue(QStringLiteral("mesh/channels"), storedChannels);
    for (const char* src : {"aprs", "adsb", "mesh", "adsbmil"}) {
        const MapIcon* icon = mapIcon(QLatin1String(src));
        s.setValue(iconKey(src, "Color"), icon->color);
        s.setValue(iconKey(src, "Size"), icon->size);
    }
    for (const QString& src : radioSources()) {
        const Radio r = radio(src);
        s.setValue(src + QStringLiteral("/deviceId"), r.deviceId);
        s.setValue(src + QStringLiteral("/gainTenths"), r.gainTenths);
        s.setValue(src + QStringLiteral("/ppm"), r.ppm);
        QStringList f;
        for (double hz : r.freqsHz)
            f << QString::number(hz / 1e6, 'f', 4);
        s.setValue(src + QStringLiteral("/freqsMHz"), f.join(QLatin1Char(',')));
        s.setValue(src + QStringLiteral("/iconColor"), r.icon.color);
        s.setValue(src + QStringLiteral("/iconSize"), r.icon.size);
    }
    s.setValue(QStringLiteral("meshcore/sf"), meshcoreSf);
    s.setValue(QStringLiteral("meshcore/bandwidthHz"), meshcoreBwHz);
    s.setValue(QStringLiteral("home/lat"), homeLat ? QVariant(*homeLat) : QVariant(QString()));
    s.setValue(QStringLiteral("home/lon"), homeLon ? QVariant(*homeLon) : QVariant(QString()));
    s.setValue(QStringLiteral("general/resumeLastMode"), resumeLastMode);
    s.setValue(QStringLiteral("general/alternateSeconds"), alternateSec);
    s.setValue(QStringLiteral("general/turnsDefault6"), true);
    s.setValue(QStringLiteral("general/staleEnabled"), staleEnabled);
    s.setValue(QStringLiteral("aprs/staleSeconds"), aprsStaleSec);
    s.setValue(QStringLiteral("adsb/staleSeconds"), adsbStaleSec);
    s.setValue(QStringLiteral("mesh/staleSeconds"), meshStaleSec);
    s.setValue(QStringLiteral("general/lastMode"), lastMode);
    s.setValue(QStringLiteral("general/theme"), theme);
    s.setValue(QStringLiteral("waterfall/autoScale"), autoScale);
    s.setValue(QStringLiteral("waterfall/minDb"), minDb);
    s.setValue(QStringLiteral("waterfall/maxDb"), maxDb);
    s.setValue(QStringLiteral("waterfall/rowsPerSecond"), rowsPerSecond);
    s.setValue(QStringLiteral("waterfall/fftSize"), fftSize);
    s.setValue(QStringLiteral("waterfall/show"), showWaterfall);
    if (mapHasView) {
        s.setValue(QStringLiteral("map/centerLat"), mapCenterLat);
        s.setValue(QStringLiteral("map/centerLon"), mapCenterLon);
        s.setValue(QStringLiteral("map/zoom"), mapZoom);
    }
    s.setValue(QStringLiteral("map/windowMinutes"), mapWindowMin);
    s.setValue(QStringLiteral("map/online"), mapOnline);
    s.setValue(QStringLiteral("map/hiddenLayers"), mapHiddenLayers);
    s.setValue(QStringLiteral("map/hiddenSources"), mapHiddenSources);
    s.setValue(QStringLiteral("map/pins"), mapPins);
    QStringList sdrs;
    for (const Remote& r : remotes)
        sdrs << r.address + QLatin1Char('|') + (r.password.isEmpty() ? QString() : protectSecret(r.password));
    s.setValue(QStringLiteral("remote/sdrs"), sdrs);
    s.setValue(QStringLiteral("ntfy/enabled"), ntfyEnabled);
    s.setValue(QStringLiteral("ntfy/server"), ntfyServer);
    s.setValue(QStringLiteral("ntfy/topic"), ntfyTopic);
    s.setValue(QStringLiteral("apikeys/ntfyToken"), protectSecret(ntfyToken));
    s.setValue(QStringLiteral("ntfy/militaryAircraft"), ntfyMilAircraft);
    s.setValue(QStringLiteral("ntfy/militaryHelicopters"), ntfyMilHelicopters);
    s.setValue(QStringLiteral("ntfy/minCount"), ntfyMinCount);
}

StaleTimeouts AppSettings::staleTimeouts() const
{
    return {{QStringLiteral("aprs"), effectiveAprsStaleSec()},
            {QStringLiteral("adsb"), effectiveAdsbStaleSec()},
            {QStringLiteral("mesh"), effectiveMeshStaleSec()}};
}

} // namespace sdrint
