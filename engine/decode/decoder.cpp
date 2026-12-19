// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "decode/decoder.h"
#include "decode/meaning.h"

#include "decode/packet_kind.h"

#include <QDateTime>
#include <QHash>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>

namespace sdrint::decode {

namespace {
constexpr int kMaxLog = 500;
constexpr int kMaxText = 600;
constexpr qint64 kLockMs = 3000;     // voice stays locked this long after the last good frame
constexpr qint64 kShowMs = 8000;     // a detection stays on screen

qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

QByteArray toPcm(const std::vector<float>& x, float gain)
{
    QByteArray b(qsizetype(x.size() * 2), Qt::Uninitialized);
    auto* p = reinterpret_cast<int16_t*>(b.data());
    for (size_t i = 0; i < x.size(); ++i)
        p[i] = int16_t(std::clamp(x[i] * gain, -1.f, 1.f) * 32767.f);
    return b;
}
} // namespace

bool inIsmBand(double hz)
{
    return (hz >= 300e6 && hz <= 350e6) || (hz >= 387e6 && hz <= 440e6) || (hz >= 863e6 && hz <= 870e6) || (hz >= 902e6 && hz <= 928e6);
}

// ------------------------------------------------------------ signal processing

void Dsp::reset(const TapBlock& b)
{
    m_freq = b.freqHz;
    m_wfm = b.wfm;
    const double fs = TapBlock::kNarrowRate;
    auto rep = [this](const QString& p, const QString& t) { emit report(m_freq, p, t); };
    m_nbLp.configure(dsp::designLowpass(65, 6500, fs), 1);    // 12.5 kHz digital voice
    m_sharpLp.configure(dsp::designLowpass(65, 3300, fs), 1);
    m_sharpDisc.configure(fs, 6000);
    m_rsSharp.configure(fs, 48000, 9000);
    m_afc = dsp::Nco();
    m_afcSum = m_afcPrev = dsp::cf();
    m_dataLp.configure(dsp::designLowpass(65, 8500, fs), 1);  // pagers, packet radio
    m_nbDisc.configure(fs, 6000);
    m_dataDisc.configure(fs, 6000);
    m_aisDisc.configure(fs, 2400);
    m_wideDisc.configure(TapBlock::kWideRate, 75000);
    m_rs48.configure(fs, 48000, 9000);
    m_rs22.configure(fs, 22050, 8000);
    m_rsAm.configure(fs, 22050, 8000);
    m_ais.configure(fs, rep);
    m_acars.configure(22050, rep);
    m_mdc.configure(22050, rep);
    m_m17.configure(rep);
    m_pocsag[0].configure(22050, 512, rep);
    m_pocsag[1].configure(22050, 1200, rep);
    m_pocsag[2].configure(22050, 2400, rep);
    m_flex.configure(fs, rep);
    m_eas.configure(22050, rep);
    m_dtmf.configure(22050, rep);
    m_fms.configure(22050, rep);
    m_packet96.configure(fs, [this](const QByteArray& raw) { emit packet(m_freq, raw); });
    aprs::AprsChainConfig pc;
    pc.audioOnlyRate = 22050;
    m_packet.configure(pc);
    m_packet.setFrameCallback([this](const aprs::Ax25Frame&, const QByteArray& raw, int) { emit packet(m_freq, raw); });
    m_sub.configure(22050, rep);
    m_rds.configure(TapBlock::kWideRate, rep);
    m_sensors.configure(TapBlock::kWideRate, b.freqHz, rep);
    m_second.clear();
    m_am = 0;
}

void Dsp::process(const TapPtr& b)
{
    if (b->freqHz != m_freq || b->wfm != m_wfm)
        reset(*b);
    if (!b->wide.empty() && !b->wfm)
        m_sensors.process(b->wide.data(), b->wide.size());
    if (b->wfm) {
        m_f.resize(b->wide.size());
        m_wideDisc.process(b->wide.data(), b->wide.size(), m_f.data());
        m_rds.process(m_f.data(), m_f.size());
        return;
    }
    const size_t n = b->narrow.size();
    m_c.resize(n);
    m_f.resize(n);

    // digital voice
    m_nbLp.process(b->narrow.data(), n, m_c.data());
    m_nbDisc.process(m_c.data(), n, m_f.data());
    m_out.clear();
    m_rs48.process(m_f.data(), n, m_out);
    emit discriminator48(toPcm(m_out, 1.0f));
    const std::vector<float> wide48 = m_out;

    // The frequency error: the mean turn from sample to sample over about a
    // second. Strong moments count most, so fading does not disturb it.
    dsp::cf turn;
    for (size_t i = 0; i < n; ++i) {
        turn += m_c[i] * std::conj(m_afcPrev);
        m_afcPrev = m_c[i];
    }
    m_afcSum = m_afcSum * 0.98f + turn;
    const double error = std::clamp(double(std::arg(m_afcSum)) * TapBlock::kNarrowRate / (2 * M_PI), -1500.0, 1500.0);
    m_afc.setFrequency(-error, TapBlock::kNarrowRate);
    m_afc.mix(b->narrow.data(), m_c.data(), n);
    m_sharpLp.process(m_c.data(), n, m_c.data());
    m_sharpDisc.process(m_c.data(), n, m_f.data());
    m_out.clear();
    m_rsSharp.process(m_f.data(), n, m_out);
    emit narrow48(toPcm(m_out, 1.0f));
    m_out = wide48;
    if (m_voiceOnly.load(std::memory_order_relaxed)) {
        m_second.clear();
        return;
    }
    m_m17.process(m_out.data(), m_out.size());
    if (b->open) {
        m_second.insert(m_second.end(), m_out.begin(), m_out.end());
        if (m_second.size() >= 48000) {
            emit baud(m_freq, estimateBaud(m_second, 48000));
            m_second.clear();
        }
    }

    // data and tones
    m_dataLp.process(b->narrow.data(), n, m_c.data());
    m_dataDisc.process(m_c.data(), n, m_f.data());
    m_flex.process(m_f.data(), n);
    m_packet96.process(m_f.data(), n);
    m_out.clear();
    m_rs22.process(m_f.data(), n, m_out);
    for (Pocsag& p : m_pocsag)
        p.process(m_out.data(), m_out.size());
    m_eas.process(m_out.data(), m_out.size());
    m_dtmf.process(m_out.data(), m_out.size());
    m_fms.process(m_out.data(), m_out.size());
    m_mdc.process(m_out.data(), m_out.size());
    m_packet.processAudio(m_out.data(), m_out.size());
    m_sub.process(m_out.data(), m_out.size());

    if (m_freq > 156e6 && m_freq < 163e6) {
        m_aisDisc.process(b->narrow.data(), n, m_f.data());
        m_ais.process(m_f.data(), n);
    }
    if (m_freq > 118e6 && m_freq < 137.1e6) {
        for (size_t i = 0; i < n; ++i) {
            const float a = std::abs(m_c[i]);
            m_am += 0.0005f * (a - m_am);
            m_f[i] = (a - m_am) / (m_am + 1e-6f);
        }
        m_out.clear();
        m_rsAm.process(m_f.data(), n, m_out);
        m_acars.process(m_out.data(), m_out.size());
    }
}

// ------------------------------------------------------------ dsd-fme's log

VoiceLine parseVoiceLine(const QString& line)
{
    static const QRegularExpression sync(QStringLiteral("Sync: +[+-]?\\s*(P25p1|P25p2|DMR|NXDN48|NXDN96|IDAS D|JPN DCR|DSTAR|YSF|M17|dPMR|EDACS|PV_C|PV|X2-TDMA)"));
    static const QHash<QString, QString> names{
        {QStringLiteral("P25p1"), QStringLiteral("P25 Phase 1")}, {QStringLiteral("P25p2"), QStringLiteral("P25 Phase 2")},
        {QStringLiteral("DSTAR"), QStringLiteral("D-STAR")}, {QStringLiteral("YSF"), QStringLiteral("Yaesu System Fusion")},
        {QStringLiteral("IDAS D"), QStringLiteral("NXDN (IDAS)")}, {QStringLiteral("JPN DCR"), QStringLiteral("NXDN (DCR)")},
        {QStringLiteral("PV"), QStringLiteral("ProVoice")}, {QStringLiteral("PV_C"), QStringLiteral("ProVoice")}};
    struct Field { const char* name; QRegularExpression re; };
    static const QList<Field> fields{
        {"Color code", QRegularExpression(QStringLiteral("Color Code=(\\d+)"))},
        {"NAC", QRegularExpression(QStringLiteral("NAC[:= \\[]*(?:0x)?([0-9A-F]{3})\\b"))},
        {"RAN", QRegularExpression(QStringLiteral("\\bRAN[:= ]+(\\d+)"))},
        {"Channel code", QRegularExpression(QStringLiteral("Channel Code=(\\d+)"))},
        {"To", QRegularExpression(QStringLiteral("\\b(?:TGT|TG|DST)(?:=|: ?)([A-Za-z0-9*/-]+)"))},
        {"From", QRegularExpression(QStringLiteral("\\b(?:SRC|Src)(?:=|: ?)([A-Za-z0-9*/-]+)"))},
        {"Key ID", QRegularExpression(QStringLiteral("(?:KEY|Key) ID[;:]? (?:0x)?([0-9A-F]{2,4})"))},
    };
    static const QRegularExpression alg(QStringLiteral("ALG(?: ID)?: (?:0x)?([0-9A-F]{2})"));
    static const QRegularExpression enc(QStringLiteral("Encrypted|Encryption|Scrambler|\\bENC;|Cipher"));
    static const QHash<QString, QString> algs{
        {QStringLiteral("81"), QStringLiteral("DES-OFB")}, {QStringLiteral("84"), QStringLiteral("AES-256")}, {QStringLiteral("89"), QStringLiteral("AES-128")},
        {QStringLiteral("AA"), QStringLiteral("ADP (RC4)")}, {QStringLiteral("83"), QStringLiteral("Triple DES")}, {QStringLiteral("21"), QStringLiteral("RC4")},
        {QStringLiteral("22"), QStringLiteral("DES")}, {QStringLiteral("24"), QStringLiteral("AES-128")}, {QStringLiteral("25"), QStringLiteral("AES-256")}};
    VoiceLine v;
    if (const auto m = sync.match(line); m.hasMatch())
        v.protocol = names.value(m.captured(1), m.captured(1));
    const bool err = line.contains(QLatin1String("ERR"));
    if (err)
        return v;   // failed a check: not to be trusted
    v.good = v.protocol == QLatin1String("dPMR") ? false : !v.protocol.isEmpty();
    static const QRegularExpression dpmr(QStringLiteral("^ ?TG=\\S+ Src=\\S+ Channel Code="));
    if (dpmr.match(line).hasMatch()) {
        v.protocol = QStringLiteral("dPMR");
        v.good = true;
    }
    for (const Field& f : fields)
        if (const auto m = f.re.match(line); m.hasMatch() && m.captured(1) != QLatin1String("**********"))
            v.meta.append({QString::fromLatin1(f.name), m.captured(1)});
    if (const auto m = alg.match(line); m.hasMatch()) {
        const QString a = m.captured(1);
        if (a == QLatin1String("80") || a == QLatin1String("00")) {
            v.clear = true;
            v.meta.removeIf([](const QPair<QString, QString>& p) { return p.first == QLatin1String("Key ID"); });
        } else {
            v.encrypted = true;
            v.meta.append({QStringLiteral("Cipher"), algs.value(a, QStringLiteral("0x") + a)});
        }
    } else if (enc.match(line).hasMatch() && !line.contains(QLatin1String("Encryption Command"))) {
        v.encrypted = true;
    }
    return v;
}

bool isTrunkable(const QString& p)
{
    return p == QLatin1String("P25 Phase 1") || p == QLatin1String("DMR") || p.startsWith(QLatin1String("NXDN")) || p == QLatin1String("EDACS");
}

int channelMark(const QString& line)
{
    static const QRegularExpression p25(QStringLiteral("Sync:.*P25p1.*\\bTSBK\\b"));
    static const QRegularExpression edacs(QStringLiteral("Sync: +[+-]EDACS\\b"));   // calls are ProVoice or analog
    static const QRegularExpression nxdn(QStringLiteral("\\bRCCH\\b"));
    static const QRegularExpression calls(QStringLiteral("\\bLDU[12]\\b|\\bRTCH2?\\b"));
    if (line.contains(QLatin1String("ERR")))
        return 0;
    // DMR Tier III and Connect Plus: checked messages that only control channels send
    if (line.contains(QLatin1String("C_ALOHA_SYS_PARMS")) || line.contains(QLatin1String("Connect Plus Control Channel")))
        return 4;
    if (calls.match(line).hasMatch())
        return -1;
    return p25.match(line).hasMatch() || edacs.match(line).hasMatch() || nxdn.match(line).hasMatch() ? 1 : 0;
}

// ------------------------------------------------------------ Decoder

QJsonObject Decoder::Entry::json() const
{
    QJsonObject o{{QStringLiteral("id"), double(id)}, {QStringLiteral("t"), double(ms)}, {QStringLiteral("f"), freqHz},
            {QStringLiteral("p"), proto}, {QStringLiteral("x"), text}, {QStringLiteral("n"), count},
            {QStringLiteral("k"), kind}, {QStringLiteral("s"), plain}};
    if (call.freqHz) {
        o[QStringLiteral("g")] = double(call.freqHz);   // where the conversation is
        o[QStringLiteral("slot")] = call.slot;
        o[QStringLiteral("u")] = double(lastMs);
    }
    return o;
}

void Decoder::setP25System(const QString& sys)
{
    if (sys.isEmpty() || sys == m_trunk.system())
        return;
    m_trunk.setSystem(sys);
    if (m_on)
        updatePhase2();
}

bool Decoder::encryptedNow() const { return m_on && m_encAt && nowMs() - m_encAt < kShowMs; }

int Decoder::baud() const { return m_on && m_baud && nowMs() - m_baudAt < 5000 ? m_baud : 0; }

Decoder::Decoder(QObject* parent) : QObject(parent)
{
    m_gpsTimer.setSingleShot(true);
    m_gpsTimer.setInterval(300);
    connect(&m_gpsTimer, &QTimer::timeout, this, [this] { located(m_gps.flush(nowMs())); });
    qRegisterMetaType<TapPtr>();
    qRegisterMetaType<P25Grant>();
    m_flush.setInterval(200);
    connect(&m_flush, &QTimer::timeout, this, [this] {
        if (m_changed.isEmpty())
            return;
        QJsonArray a;
        for (const Entry& e : std::as_const(m_log))
            if (m_changed.contains(e.id))
                a.append(e.json());
        m_changed.clear();
        emit entries(a);
    });
}

Decoder::~Decoder() { stop(); }

void Decoder::start()
{
    if (m_on)
        return;
    m_on = true;
    forget();
    m_freq = 0;

    m_dsp = new Dsp;
    m_dsp->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_dsp, &QObject::deleteLater);
    connect(this, &Decoder::toDsp, m_dsp, &Dsp::process);
    connect(m_dsp, &Dsp::discriminator48, this, [this](const QByteArray& d) { write('d', d); });
    connect(m_dsp, &Dsp::narrow48, this, [this](const QByteArray& d) { write('n', d); });
    connect(m_dsp, &Dsp::report, this, [this](double f, const QString& p, const QString& t) {
        if (!m_on || f != m_freq)
            return;
        const bool code = p == QLatin1String("CTCSS") || p == QLatin1String("DCS");
        if (code && (m_baud || (nowMs() - m_protoAt < kShowMs && m_kind != QLatin1String("tone"))))
            return;   // a data signal imitates it, and do not hide what else was found
        detected(p, code || p == QLatin1String("DTMF") ? QStringLiteral("tone") : QStringLiteral("data"));
        add(p, t);
        if (p != QLatin1String("AIS"))
            return;
        static const QRegularExpression ship(QStringLiteral("MMSI (\\d{9}).*?(-?\\d+\\.\\d{5}), (-?\\d+\\.\\d{5})"));
        static const QRegularExpression knots(QStringLiteral("([\\d.]+) kn")), course(QStringLiteral("course (\\d+)"));
        if (const auto m = ship.match(t); m.hasMatch() && std::abs(m.captured(2).toDouble()) <= 90) {
            Event e;
            e.tsMs = nowMs();
            e.source = kSourceRadio;
            e.name = m.captured(1);
            e.sourceId = QStringLiteral("AIS ") + e.name;
            e.lat = m.captured(2).toDouble();
            e.lon = m.captured(3).toDouble();
            if (const auto k = knots.match(t); k.hasMatch())
                e.speedKmh = k.captured(1).toDouble() * 1.852;
            if (const auto c = course.match(t); c.hasMatch())
                e.headingDeg = c.captured(1).toDouble();
            e.freqMhz = f / 1e6;
            e.summary = QStringLiteral("Ship ") + t;
            e.payload[QStringLiteral("protocol")] = p;
            emit position(e);
        }
    });
    connect(m_dsp, &Dsp::packet, this, [this](double f, const QByteArray& ax25) {
        if (m_on && f == m_freq)
            onPacket(ax25);
    });
    connect(m_dsp, &Dsp::baud, this, [this](double f, int b) {
        if (f == m_freq) {
            m_baud = b;
            m_baudAt = nowMs();
        }
    });
    m_thread.start();

    // One decoder for each group of modes. No key is ever given to them, and
    // encrypted voice stays muted.
    struct Mode { char mode; int channels; int need; char input = 'd'; };
    // The most usual systems also get a decoder that looks for nothing else: it
    // locks on to a weak, fading signal sooner.
    static const Mode modes[] = {{'1', 1, 3, 'n'},   // P25
                                 {'s', 2, 3, 'n'},   // DMR
                                 {'a', 2, 3},        // P25, DMR, D-STAR, YSF, X2-TDMA
                                 {'i', 1, 8},        // NXDN 4800
                                 {'n', 1, 8},        // NXDN 9600
                                 {'m', 1, 2},        // dPMR
                                 {'z', 1, 10},       // M17
                                 {'h', 1, 3},        // EDACS, ProVoice
                                 {'2', 2, 3}};       // P25 Phase 2 (TDMA): another symbol rate
    for (const Mode& m : modes) {
        if (m_profile == Profile::P25 && m.mode != '1' && m.mode != '2')
            continue;
        auto t = std::make_unique<Tool>();
        t->options.mode = m.mode;
        t->channels = m.channels;
        // a followed call is P25 by its grant: its first good frame counts,
        // so the start of the call is not lost
        t->need = m_profile == Profile::P25 ? 1 : m.need;
        t->input = m.input;
        if (m.mode == '2')
            m_phase2 = t.get();
        m_tools.push_back(std::move(t));
    }
    updatePhase2();
    for (auto& t : m_tools)
        if (!t->voice)
            launch(t.get());
    m_up.configure(8000, 32000, 3700);
    m_flush.start();
}

void Decoder::launch(Tool* t)
{
    t->voice = std::make_unique<Voice>(t->options);
    connect(t->voice.get(), &Voice::text, this, [this](quint64 id, const QByteArray& d) {
        if (Tool* from = toolOf(id))
            onVoiceText(from, d);
    });
    connect(t->voice.get(), &Voice::audio, this, [this](quint64 id, const QByteArray& d) {
        if (Tool* from = toolOf(id))
            onVoiceAudio(from, d);
    });
}

Decoder::Tool* Decoder::toolOf(quint64 voice) const
{
    for (const auto& t : m_tools)
        if (t->voice && t->voice->id() == voice)
            return t.get();
    return nullptr;   // it has been stopped meanwhile
}

void Decoder::stop()
{
    if (!m_on)
        return;
    m_on = false;
    m_flush.stop();
    disconnect(this, &Decoder::toDsp, nullptr, nullptr);
    m_thread.quit();
    m_thread.wait();
    m_dsp = nullptr;
    for (auto& t : m_tools)
        if (t->voice)
            t->voice->stop();   // all of them first, so there is only one wait
    m_tools.clear();
    m_phase2 = nullptr;
    forget();
}

void Decoder::clear()
{
    m_log.clear();
    m_changed.clear();
}

void Decoder::forget()
{
    m_owner = nullptr;
    m_proto.clear();
    m_protoCount = 0;
    m_voiceProto.clear();
    m_kind.clear();
    m_meta.clear();
    m_protoAt = m_encAt = m_baudAt = m_talkAt = m_digitalAt = m_usefulAt = m_endAt = 0;
    m_baud = 0;
    m_use = ChannelUse::Unknown;
    m_marks.clear();
    m_frames.clear();
    for (auto& t : m_tools) {
        t->goodAt.clear();
        t->held.clear();
        t->lockedUntil = 0;
        t->endNext = false;
    }
}

void Decoder::feed(const TapPtr& b)
{
    if (!m_on)
        return;
    if (b->freqHz != m_freq) {
        located(m_gps.flush(nowMs()));
        m_gps.reset();
        m_freq = b->freqHz;
        forget();
        m_trunk.tune(m_freq);
        updatePhase2();
    }
    m_dsp->setVoiceOnly(voiceLocked() && solid() && m_owner && m_owner->lockProto != QLatin1String("M17"));
    emit toDsp(b);
}

void Decoder::write(char input, const QByteArray& data)
{
    // a voice system that has been recognised does not turn into another: the
    // other voice decoders (and their CPU time) are not needed meanwhile
    // (only if it is certain: a false lock on noise must not keep out the real one)
    const bool locked = voiceLocked() && solid();
    for (auto& t : m_tools)
        if (t->input == input && !(locked && t.get() != m_owner && t.get() != m_phase2) && t->voice)
            t->voice->write(data);
}

bool Decoder::voiceLocked() const
{
    return m_on && m_owner && nowMs() < m_owner->lockedUntil;
}

bool Decoder::muteAnalogue() const
{
    return m_on && m_digitalAt && nowMs() - m_digitalAt < 30000;
}

void Decoder::onVoiceText(Tool* t, const QByteArray& data)
{
    t->textBuf += data;
    t->textBuf.replace('\r', '\n');
    for (qsizetype at; (at = t->textBuf.indexOf('\n')) >= 0;) {
        const QString line = QString::fromUtf8(t->textBuf.left(at));
        t->textBuf.remove(0, at + 1);
        voiceLine(t, line);
    }
    if (t->textBuf.size() > 8192)
        t->textBuf.clear();
}

namespace {
constexpr qsizetype kRawLines = Decoder::kRawLines;

void addRaw(QList<Decoder::RawLine>& log, QString text)
{
    static const QRegularExpression colour(QStringLiteral("\\x1B\\[[0-9;]*[A-Za-z]"));   // the terminal's
    text.remove(colour);
    if (text.trimmed().isEmpty())
        return;
    log.append({QDateTime::currentMSecsSinceEpoch(), text});
    if (log.size() > kRawLines)
        log.remove(0, log.size() - kRawLines);
}
} // namespace

void Decoder::note(const QString& text)
{
    addRaw(m_raw, QStringLiteral("sdrint: ") + text);
}

void Decoder::voiceLine(Tool* t, const QString& raw)
{
    if (!raw.contains(QLatin1String("no sync")))
        addRaw(m_raw, QStringLiteral("[-f%1] ").arg(QLatin1Char(t->options.mode)) + raw);
    static const QRegularExpression stamp(QStringLiteral("^\\d\\d:\\d\\d:\\d\\d "));
    QString line = raw;
    static const QRegularExpression counter(QStringLiteral(" (LC: \\d/6|FN: [0-9A-F]{4}\\b|Ve: [0-9.]+;)"));   // M17's frame counters
    line.remove(stamp);
    if (line.contains(QLatin1String("+M17")))
        line.remove(counter);
    if (line.trimmed().isEmpty() || line.contains(QLatin1String("no sync")))
        return;
    noteEnd(t, line);
    const VoiceLine v = parseVoiceLine(line);
    if (!v.protocol.isEmpty())
        t->lastProto = v.protocol;
    else if (t->lastProto.isEmpty())
        return;   // the start-up text
    const qint64 now = nowMs();
    if (v.good) {
        if (!v.protocol.isEmpty() && v.protocol != t->goodProto) {   // they have to agree
            t->goodProto = v.protocol;
            t->goodAt.clear();
        }
        t->goodAt.append(now);
        while (!t->goodAt.isEmpty() && now - t->goodAt.first() > 2000)
            t->goodAt.removeFirst();
        // Some systems are recognised by a sync word alone, which noise imitates
        // now and then; and a channel hardly ever changes to another system.
        int need = t->need;
        if (t->lastProto == QLatin1String("Yaesu System Fusion") || t->lastProto == QLatin1String("D-STAR") || t->lastProto == QLatin1String("X2-TDMA"))
            need = std::max(need, 8);
        if (!m_voiceProto.isEmpty() && m_voiceProto.section(QLatin1Char(' '), 0, 0) != t->lastProto.section(QLatin1Char(' '), 0, 0))
            need = std::max(need, 12);
        if (t->lockProto != t->lastProto && now < t->lockedUntil && t->goodAt.size() < need)
            return;
        if (t->goodAt.size() >= need || now < t->lockedUntil) {
            t->lockProto = t->lastProto;
            if (m_owner == t && solid())   // certain
                m_voiceProto = t->lastProto;
            // the first decoder to lock keeps the channel until it loses it, or
            // another system shows up more often
            auto recent = [now](const Tool* o) { return std::count_if(o->goodAt.begin(), o->goodAt.end(), [now](qint64 at) { return now - at <= 2000; }); };
            if (!m_owner || m_owner == t || now >= m_owner->lockedUntil || (!solid() && t->lastProto != m_owner->lockProto && t->goodAt.size() > recent(m_owner))) {
                if (m_owner != t) {
                    m_meta.clear();
                    m_frames.clear();
                }
                m_owner = t;
            }
            if (m_owner == t)
                t->lockedUntil = now + kLockMs, m_digitalAt = now;
        }
    }
    if (m_owner == t) {   // how much of it arrives intact
        const bool bad = line.contains(QLatin1String("ERR")) || line.contains(QLatin1String("CRC Error"));
        if (line.contains(QLatin1String("Sync:")) || (v.good && !bad))
            m_frames.append({now, !bad});
        else if (bad && !m_frames.isEmpty())   // the rest of the last frame
            m_frames.last().second = false;
        while (!m_frames.isEmpty() && (now - m_frames.first().first > 10000 || m_frames.size() > 1000))
            m_frames.removeFirst();
    }
    const QString text = line.trimmed();
    if (m_owner != t || now >= t->lockedUntil) {
        t->held.append(text);   // shown if the next frames confirm it
        if (t->held.size() > 20)
            t->held.removeFirst();
        return;
    }
    detected(t->lastProto, QStringLiteral("voice"));
    if (const int mark = channelMark(line)) {   // a control channel sends nothing but control messages, all the time
        m_marks.append({now, mark});
        int control = 0, calls = 0;
        m_marks.removeIf([now](const QPair<qint64, int>& m) { return now - m.first > 10000; });
        for (const auto& m : std::as_const(m_marks))
            (m.second > 0 ? control : calls) += std::abs(m.second);
        if (control >= 12 && calls * 4 <= control)
            m_use = ChannelUse::Control;
        else if (calls >= 12 && control * 4 <= calls)
            m_use = ChannelUse::Traffic;
    }
    // about calls on other channels, or in the other time slot of this one
    static const QRegularExpression elsewhere(QStringLiteral("Channel Grant|\\bCHAN|^ *Channel \\d \\[|\\bCh: |\\bSG: |LCGRGU"));
    static const QRegularExpression lane(QStringLiteral("\\b[VL]CH ([01])\\b"));
    if (const auto m = lane.match(line); m.hasMatch())
        t->lane = m.captured(1).toInt() + 1;
    const bool otherSlot = t == m_phase2 && m_slot && m_freq == m_slotHz && t->lane && t->lane != m_slot;
    if (v.clear && !otherSlot)
        m_encAt = 0;
    else if (v.encrypted && !elsewhere.match(line).hasMatch() && !otherSlot)
        encrypted(t->lastProto);
    for (const auto& f : v.meta) {
        auto it = std::find_if(m_meta.begin(), m_meta.end(), [&](const auto& x) { return x.first == f.first; });
        if (it == m_meta.end())
            m_meta.append(f);
        else
            it->second = f.second;
    }
    for (const QString& h : std::as_const(t->held))
        gpsLine(t, h);
    t->held.clear();
    gpsLine(t, text);
}

// 1200 baud packet radio. The route is left out of the line, so the copies that
// digipeaters repeat only count up; it is in the packet's details (Live).
void Decoder::onPacket(const QByteArray& ax25)
{
    const auto f = aprs::parseAx25(ax25);
    static const QRegularExpression call(QStringLiteral("(?=.*\\d)(?=.*[A-Z])"));
    if (!f || !call.match(f->src.call).hasMatch())
        return;   // damaged
    PacketKind k = packetKind(*f, nowMs(), m_freq / 1e6);
    detected(k.protocol, QStringLiteral("data"));
    if (m_proto == k.protocol)
        m_meta = {{QStringLiteral("From"), f->source()}, {QStringLiteral("To"), f->destination()}, {QStringLiteral("Type"), k.type}};
    QString text = k.type + QStringLiteral(" · ") + f->source();
    if (k.protocol != QLatin1String("APRS"))   // there it only says which software sent it
        text += QStringLiteral(" to ") + f->destination();
    if (!k.text.isEmpty())
        text += QStringLiteral(" · ") + k.text;
    add(k.protocol, text);
    if (k.event)
        emit position(*k.event);
}

// Logs a line, and follows the positions in it.
void Decoder::gpsLine(Tool* t, const QString& text)
{
    if (text.contains(QLatin1String("ERR")))
        return;
    add(t->lastProto, text);
    if (t->lastProto.startsWith(QLatin1String("P25"))) {
        const QString was = m_trunk.system();
        for (const P25Grant& g : m_trunk.line(text))
            grant(t->lastProto, g);
        if (t == m_phase2 ? was.isEmpty() : m_trunk.system() != was)
            updatePhase2();
    }
    QString from;
    for (const auto& f : std::as_const(m_meta))
        if (f.first == QLatin1String("From"))
            from = f.second;
    located(m_gps.line(text, t->lastProto, from, nowMs()));
    if (m_gps.pending())
        m_gpsTimer.start();
}

// A conversation announced on a control channel: one line for each, kept up to
// date until it is over.
void Decoder::grant(const QString& proto, const P25Grant& g)
{
    const qint64 now = nowMs();
    if (std::abs(double(g.freqHz) - m_freq) < 3000)
        return;   // the one being heard
    Entry* e = nullptr;
    for (qsizetype i = m_log.size() - 1; i >= 0 && !e; --i)
        if (m_log[i].call.freqHz && m_log[i].freqHz == m_freq && m_log[i].call.sameCall(g) && now - m_log[i].lastMs < 10000)
            e = &m_log[i];
    emit granted(g);
    if (!e) {
        m_log.append(Entry{m_nextId++, now, m_freq, proto, {}, 0, QStringLiteral("call"), {}, g, now});
        e = &m_log.last();
        if (m_log.size() > kMaxLog) {
            m_log.removeFirst();
            e = &m_log.last();
        }
    }
    ++e->count;
    e->lastMs = now;
    e->call.merge(g);
    e->plain = e->call.text();
    e->text = QStringLiteral("Voice channel grant · %1 MHz · %2").arg(double(g.freqHz) / 1e6, 0, 'f', 4).arg(e->plain);
    if (!e->call.encrypted)
        m_usefulAt = now;
    if (!m_changed.contains(e->id))
        m_changed.append(e->id);
}

// The channel being received carries encrypted voice: say so.
void Decoder::encrypted(const QString& proto)
{
    const qint64 now = nowMs();
    if (!m_encAt || now - m_encAt > kShowMs)
        add(proto, QStringLiteral("Voice here is encrypted"));
    m_encAt = now;
    for (Entry& e : m_log) {   // and on the line of the call that led here
        if (e.call.freqHz != qint64(m_freq) || e.call.encrypted || now - e.lastMs > 60000 || (e.call.slot && e.call.slot != m_slot))
            continue;
        e.call.encrypted = true;
        e.plain = e.call.text();
        if (!m_changed.contains(e.id))
            m_changed.append(e.id);
    }
}

void Decoder::setSlot(double hz, int slot)
{
    m_slotHz = hz;
    m_slot = slot == 1 || slot == 2 ? slot : 0;
    if (m_on && m_freq == hz)
        updatePhase2();
}

// The Phase 2 decoder is started with the system's identity, which its voice
// channels do not always repeat, and the time slot to play.
void Decoder::updatePhase2()
{
    if (!m_phase2)
        return;
    Voice::Options o;
    o.mode = '2';
    o.p25System = m_trunk.system().toULongLong(nullptr, 16);
    if (!m_phase2->voice || !(o == m_phase2->options)) {
        m_phase2->options = o;
        m_phase2->textBuf.clear();
        m_phase2->pcmBuf.clear();
        m_phase2->lastProto.clear();
        launch(m_phase2);
    }
    // a new time slot does not start it afresh: it is told while it runs
    m_phase2->voice->setSlot(m_slot && m_freq == m_slotHz ? m_slot : 0);
}

// The end of a transmission, said on the voice channel: Phase 1 sends a
// terminator (TDU, TDULC); Phase 2 says MAC_END_PTT, and on the next line
// which time slot it is about ("VCH 0 -" is slot 1).
void Decoder::noteEnd(Tool* t, const QString& line)
{
    static const QRegularExpression vch(QStringLiteral("\\bVCH ([01]) - "));
    static const QRegularExpression tdu(QStringLiteral("\\bTDU(LC)?\\b"));
    if (line.contains(QLatin1String("MAC_END_PTT"))) {
        t->endNext = true;
        return;
    }
    if (t->endNext) {
        t->endNext = false;
        if (const auto m = vch.match(line); m.hasMatch()) {
            const int slot = m.captured(1).toInt() + 1;
            if (!m_slot || m_freq != m_slotHz || slot == m_slot)
                m_endAt = nowMs();
        }
        return;
    }
    if (t->options.mode == '1' && tdu.match(line).hasMatch())
        m_endAt = nowMs();
}

void Decoder::located(const std::optional<Event>& e)
{
    if (!e)
        return;
    Event out = *e;
    out.freqMhz = m_freq / 1e6;
    add(QStringLiteral("GPS"), QStringLiteral("%1 · %2, %3").arg(out.summary).arg(*out.lat, 0, 'f', 5).arg(*out.lon, 0, 'f', 5));
    emit position(out);
}

void Decoder::onVoiceAudio(Tool* t, const QByteArray& data)
{
    if (m_owner != t || nowMs() >= t->lockedUntil) {
        // keep the frame alignment
        const qsizetype frame = 2 * t->channels;
        t->pcmBuf = (t->pcmBuf + data).right((t->pcmBuf.size() + data.size()) % frame);
        return;
    }
    t->pcmBuf += data;
    const qsizetype frame = 2 * t->channels, n = t->pcmBuf.size() / frame;
    std::vector<float> in(static_cast<size_t>(n)), out;
    const auto* p = reinterpret_cast<const int16_t*>(t->pcmBuf.constData());
    for (qsizetype i = 0; i < n; ++i) {
        float s = 0;
        for (int c = 0; c < t->channels; ++c)   // both time slots are mixed
            if (c == 0 || p[i * t->channels + c] != p[i * t->channels])   // one call alone is on both channels
                s += float(p[i * t->channels + c]) / 32768.f;
        in[size_t(i)] = s;
    }
    t->pcmBuf.remove(0, n * frame);
    m_up.process(in.data(), in.size(), out);
    if (!out.empty()) {
        m_talkAt = nowMs();
        emit audio(toPcm(out, 1.0f));
    }
}

void Decoder::detected(const QString& proto, const QString& kind)
{
    // data decoders do not override a voice signal that is being followed
    if (kind != QLatin1String("voice") && voiceLocked())
        return;
    m_protoCount = proto == m_proto ? m_protoCount + 1 : 1;
    m_proto = proto;
    m_kind = kind;
    m_protoAt = nowMs();
    if (kind != QLatin1String("voice"))
        m_meta.clear();
}

// Lines that repeat (frame headers do, many times a second) only count up.
void Decoder::add(const QString& proto, const QString& full)
{
    QString text = full.left(kMaxText);
    for (QChar& c : text)
        if (!c.isPrint())
            c = QLatin1Char('.');
    const qint64 now = nowMs();
    quint64 id = 0;
    const Meaning mean = meaning(proto, text);
    if (!mean.kind.isEmpty() && !mean.text.endsWith(QLatin1String("encrypted")) && proto != QLatin1String("CTCSS")
        && proto != QLatin1String("DCS") && proto != QLatin1String("RDS"))
        m_usefulAt = now;
    const bool call = mean.kind == QLatin1String("voice");   // both slots and every frame of it announce a call
    for (qsizetype i = m_log.size() - 1, n = 0; i >= 0 && n < 60; --i, ++n) {
        Entry& e = m_log[i];
        if ((e.text == text || (call && e.plain == mean.text)) && e.proto == proto && e.freqHz == m_freq && now - e.ms < 30000) {
            ++e.count;
            e.ms = now;
            id = e.id;
            break;
        }
    }
    if (!id) {
        id = m_nextId++;
        m_log.append(Entry{id, now, m_freq, proto, text, 1, mean.kind, mean.text});
        logEvent(proto, mean, text);
        if (m_log.size() > kMaxLog) {
            // technical lines come by the hundred: they go first
            const auto technical = [](const Entry& e) { return e.kind.isEmpty(); };
            const bool many = std::count_if(m_log.cbegin(), m_log.cend(), technical) > kMaxLog / 2;
            m_log.erase(many ? std::find_if(m_log.begin(), m_log.end(), technical) : m_log.begin());
        }
    }
    if (!m_changed.contains(id))
        m_changed.append(id);
}

// What is worth keeping goes to the log as an event (positions go there by
// themselves; squelch codes and station names say nothing new each time).
void Decoder::logEvent(const QString& proto, const Meaning& m, const QString& text)
{
    if (m.kind.isEmpty() || m.kind == QLatin1String("gps") || proto == QLatin1String("CTCSS") || proto == QLatin1String("DCS")
        || proto == QLatin1String("RDS"))
        return;
    Event e;
    e.tsMs = nowMs();
    e.source = kSourceRadio;
    e.freqMhz = m_freq / 1e6;
    static const QRegularExpression call(QStringLiteral("^(\\S+) calling "));
    if (const auto c = call.match(m.text); c.hasMatch())
        e.sourceId = QStringLiteral("%1 %2").arg(proto.section(QLatin1Char(' '), 0, 0), c.captured(1));
    else
        e.sourceId = QStringLiteral("%1 %2").arg(proto).arg(m_freq / 1e6, 0, 'f', 4);
    e.name = e.sourceId;
    e.summary = m.text;
    e.payload = {{QStringLiteral("protocol"), proto}, {QStringLiteral("kind"), m.kind}, {QStringLiteral("text"), text}};
    emit heard(e);
}

QJsonArray Decoder::log() const
{
    QJsonArray a;
    for (const Entry& e : m_log)
        a.append(e.json());
    return a;
}

// The voice system being received sends frame after intact frame.
bool Decoder::solid() const
{
    const qint64 now = nowMs();
    int frames = 0, intact = 0;
    for (const auto& f : m_frames) {
        if (now - f.first <= 10000) {
            ++frames;
            intact += f.second;
        }
    }
    return intact >= 8 && intact * 2 >= frames;
}

// Noise imitates a sync word or a short page now and then, but not many in a row.
bool Decoder::verified() const
{
    if (!digital())
        return false;
    if (m_kind == QLatin1String("voice"))
        return solid();
    return m_protoCount >= (m_proto.startsWith(QLatin1String("POCSAG")) ? 2 : 1);
}

bool Decoder::digital() const
{
    return m_on && !m_proto.isEmpty() && m_kind != QLatin1String("tone") && nowMs() - m_protoAt < kShowMs;
}

QJsonObject Decoder::statusJson() const
{
    QJsonObject o{{QStringLiteral("on"), m_on}};
    if (!m_on)
        return o;
    const qint64 now = nowMs();
    o[QStringLiteral("freqHz")] = m_freq;
    if (!m_proto.isEmpty()) {
        o[QStringLiteral("protocol")] = m_proto;
        o[QStringLiteral("kind")] = m_kind;
        o[QStringLiteral("ageMs")] = double(now - m_protoAt);
        o[QStringLiteral("live")] = now - m_protoAt < kShowMs;
        o[QStringLiteral("encrypted")] = m_encAt && now - m_encAt < kShowMs;
        o[QStringLiteral("voice")] = voiceLocked();
        o[QStringLiteral("control")] = m_use == ChannelUse::Control;
        o[QStringLiteral("talking")] = m_talkAt && now - m_talkAt < 800;
        QJsonArray meta;
        for (const auto& f : m_meta)
            meta.append(QJsonArray{f.first, f.second});
        o[QStringLiteral("meta")] = meta;
    }
    int frames = 0, intact = 0;
    for (const auto& f : m_frames) {
        if (now - f.first <= 10000) {
            ++frames;
            intact += f.second;
        }
    }
    if (frames >= 5)
        o[QStringLiteral("quality")] = qRound(100.0 * intact / frames);
    if (m_slot && m_freq == m_slotHz)
        o[QStringLiteral("slot")] = m_slot;
    if (m_baud && now - m_baudAt < 5000)
        o[QStringLiteral("baud")] = m_baud;
    return o;
}

} // namespace sdrint::decode
