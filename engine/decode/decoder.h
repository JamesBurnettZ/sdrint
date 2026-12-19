// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The decoders of one signal. Its channel is fed to every
// decoder at once; the one that finds valid frames tells what the signal is:
//  - voice.h: digital voice, P25, DMR, NXDN, D-STAR, YSF, ... (dsd-fme)
//  - data_decoders.h: pagers, EAS alerts, DTMF, FMS, 9600 baud packet radio
//  - rtl433.h: sensors and remotes in the ISM bands (rtl_433)
//  - native_decoders.h: AIS, ACARS, RDS, MDC-1200, CTCSS, DCS
// All of them are part of sdrint: no other program is run.
// Nothing is decrypted: no key is ever given to a decoder, encrypted voice
// stays muted, and only the metadata sent in the clear is shown.
#pragma once

#include "decode/data_decoders.h"
#include "decode/meaning.h"
#include "decode/native_decoders.h"
#include "decode/p25_trunk.h"
#include "decode/radio_gps.h"
#include "decode/rtl433.h"
#include "decode/voice.h"
#include "aprs/aprs_chain.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QThread>
#include <QTimer>
#include <atomic>
#include <memory>

namespace sdrint::decode {

// About 20 ms of one channel, from the Tuner's receiver.
struct TapBlock {
    static constexpr double kNarrowRate = 64000;
    static constexpr double kWideRate = 256000;
    double freqHz = 0;
    bool wfm = false;
    bool open = false;                // squelch
    std::vector<dsp::cf> narrow;      // NBFM: +-12 kHz at 64 kHz
    std::vector<dsp::cf> wide;        // WFM, or ISM bands: 256 kHz
};
using TapPtr = std::shared_ptr<const TapBlock>;

bool inIsmBand(double hz);   // where sensors are looked for

// The signal processing, on its own thread.
class Dsp : public QObject {
    Q_OBJECT
public:
    // A voice system has been recognised: pagers, packet radio and tones are
    // not looked for meanwhile. Any thread.
    void setVoiceOnly(bool on) { m_voiceOnly.store(on, std::memory_order_relaxed); }

public slots:
    void process(const sdrint::decode::TapPtr& b);

signals:
    void discriminator48(const QByteArray& pcm);   // for the voice decoders
    // The same for P25 and DMR: frequency error removed, and no wider than the
    // signal itself, which decodes several times as many frames of a weak one.
    void narrow48(const QByteArray& pcm);
    void report(double freqHz, const QString& proto, const QString& text);
    void baud(double freqHz, int symbolsPerSecond);
    void packet(double freqHz, const QByteArray& ax25);

private:
    void reset(const TapBlock& b);
    double m_freq = 0;
    bool m_wfm = false;
    dsp::FirDecimator m_nbLp, m_dataLp, m_sharpLp;
    dsp::Nco m_afc;
    dsp::cf m_afcSum, m_afcPrev;
    dsp::FmDiscriminator m_sharpDisc;
    Resampler m_rsSharp;
    dsp::FmDiscriminator m_nbDisc, m_dataDisc, m_aisDisc, m_wideDisc;
    Resampler m_rs48, m_rs22, m_rsAm;
    Ais m_ais;
    Acars m_acars;
    Mdc1200 m_mdc;
    M17Packet m_m17;
    std::array<Pocsag, 3> m_pocsag;
    Flex m_flex;
    Eas m_eas;
    Dtmf m_dtmf;
    Fms m_fms;
    Packet9600 m_packet96;
    Rtl433 m_sensors;
    aprs::AprsChain m_packet;
    Subtone m_sub;
    Rds m_rds;
    std::vector<dsp::cf> m_c;
    std::vector<float> m_f, m_out, m_second;
    float m_am = 0;
    std::atomic<bool> m_voiceOnly{false};
};

// What one line of dsd-fme's log says.
struct VoiceLine {
    bool good = false;          // a valid frame: counts towards a detection
    QString protocol;           // empty: a continuation line
    bool encrypted = false;
    bool clear = false;         // says explicitly that it is not encrypted
    QList<QPair<QString, QString>> meta;
};
VoiceLine parseVoiceLine(const QString& line);

// What a channel of a trunked system is for, going by what is sent on it.
enum class ChannelUse { Unknown, Control, Traffic };
bool isTrunkable(const QString& protocol);   // systems whose control channels can be told
// How much a line of dsd-fme's log speaks for a control channel (above 0) or
// for one that carries calls (below 0). A single line proves nothing: control
// messages are sent on other channels too, now and then.
int channelMark(const QString& line);

class Decoder : public QObject {
    Q_OBJECT
public:
    explicit Decoder(QObject* parent = nullptr);
    ~Decoder() override;

    void start();
    void stop();
    void clear();
    bool running() const { return m_on; }
    bool voiceLocked() const;             // a digital voice system is being received
    bool muteAnalogue() const;            // it was until lately: its modem noise is not played
    qint64 usefulAt() const { return std::max(m_usefulAt, m_talkAt); }   // last speech, position, message, ... here; 0: none
    bool verified() const;                // recognised beyond doubt: several intact frames
    bool digital() const;                 // the signal is recognised
    ChannelUse channelUse() const { return m_use; }
    double frequency() const { return m_freq; }
    QJsonObject statusJson() const;
    QJsonArray log() const;

    // Phase 2 carries two calls at once: which one to play on hz. 0: both.
    void setSlot(double hz, int slot);
    // Before start(): which decoders to run. Voice channels of a P25 system are
    // known to be P25, so the others would only cost CPU time.
    enum class Profile { All, P25 };
    void setProfile(Profile p) { m_profile = p; }
    QString p25System() const { return m_trunk.system(); }
    void setP25System(const QString& s);   // learned from the control channel
    QString protocol() const { return m_proto; }
    QString kind() const { return m_kind; }              // voice, data or tone
    bool encryptedNow() const;
    qint64 talkAt() const { return m_talkAt; }
    // The voice channel said the transmission is over (in the time slot set
    // with setSlot); 0: not since it was tuned.
    qint64 endedAt() const { return m_endAt; }

    // Everything the voice decoders said, as they said it, and sdrint's notes
    // (note()), the latest last; for people to read or copy.
    struct RawLine {
        qint64 ms = 0;
        QString text;
    };
    const QList<RawLine>& rawLog() const { return m_raw; }
    static constexpr qsizetype kRawLines = 20000;   // the latest are kept
    void note(const QString& text);   // a line "sdrint: ..." in it
    qint64 digitalAt() const { return m_digitalAt; }
    int baud() const;

public slots:
    void feed(const sdrint::decode::TapPtr& b);

signals:
    void toDsp(const sdrint::decode::TapPtr& b);
    void entries(const QJsonArray& newOrUpdated);
    void position(const sdrint::Event& e);  // for the map and the station list
    void heard(const sdrint::Event& e);     // a call, message, ... for the log
    void granted(const sdrint::decode::P25Grant& g);   // a control channel announced a call
    void audio(const QByteArray& pcm32k);   // decoded voice

private:
    struct Tool {
        Voice::Options options;
        char input = 'd';        // d: 48 kHz, n: 48 kHz narrow
        int channels = 1;        // of its audio
        int need = 3;            // good frames in 2 s before it counts
        std::unique_ptr<Voice> voice;
        QByteArray textBuf;
        QByteArray pcmBuf;
        QString lastProto, goodProto, lockProto;
        int lane = 0;            // Phase 2: the time slot the last line is about
        QList<qint64> goodAt;
        QStringList held;        // lines waiting for confirmation
        qint64 lockedUntil = 0;
        bool endNext = false;    // Phase 2: MAC_END_PTT, and the next line says which slot
    };
    struct Entry {
        quint64 id;
        qint64 ms;
        double freqHz;
        QString proto, text;
        int count;
        QString kind, plain;     // what it means (decode/meaning.h); empty: technical
        P25Grant call = {};      // kind "call": a conversation on another frequency
        qint64 lastMs = 0;       // and when it was last announced (ms: when it began)
        QJsonObject json() const;
    };

    void launch(Tool* t);
    Tool* toolOf(quint64 voice) const;
    void write(char input, const QByteArray& data);
    void onVoiceText(Tool* t, const QByteArray& data);
    void voiceLine(Tool* t, const QString& line);
    void onVoiceAudio(Tool* t, const QByteArray& data);
    void add(const QString& proto, const QString& text);
    void detected(const QString& proto, const QString& kind);
    void onPacket(const QByteArray& ax25);
    void grant(const QString& proto, const P25Grant& g);
    void encrypted(const QString& proto);
    void updatePhase2();
    void noteEnd(Tool* t, const QString& line);
    void gpsLine(Tool* t, const QString& text);
    void located(const std::optional<Event>& e);
    void forget();   // a new frequency

    bool solid() const;
    void logEvent(const QString& proto, const Meaning& m, const QString& text);

    Profile m_profile = Profile::All;
    bool m_on = false;
    double m_freq = 0;
    QThread m_thread;
    Dsp* m_dsp = nullptr;
    std::vector<std::unique_ptr<Tool>> m_tools;
    Tool* m_phase2 = nullptr;     // its options depend on what is received
    P25Trunk m_trunk;
    double m_slotHz = 0;
    int m_slot = 0;
    Tool* m_owner = nullptr;      // the voice decoder being heard
    QList<Entry> m_log;
    QList<RawLine> m_raw;
    quint64 m_nextId = 1;
    QList<quint64> m_changed;
    QTimer m_flush;
    QString m_proto, m_kind;
    int m_protoCount = 0;         // times m_proto was recognised in a row
    QString m_voiceProto;         // the voice system recognised on this frequency
    qint64 m_protoAt = 0;
    qint64 m_endAt = 0;
    qint64 m_talkAt = 0, m_digitalAt = 0;   // last decoded speech, last good voice-system frame
    qint64 m_usefulAt = 0;
    qint64 m_encAt = 0;
    QList<QPair<QString, QString>> m_meta;
    int m_baud = 0;
    qint64 m_baudAt = 0;
    QList<QPair<qint64, bool>> m_frames;   // lately received frames, and whether they were intact
    ChannelUse m_use = ChannelUse::Unknown;
    QList<QPair<qint64, int>> m_marks;     // of the last seconds
    Resampler m_up;
    RadioGps m_gps;
    QTimer m_gpsTimer;
};

} // namespace sdrint::decode

Q_DECLARE_METATYPE(sdrint::decode::TapPtr)
