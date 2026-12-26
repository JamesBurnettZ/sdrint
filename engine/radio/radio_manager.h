// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Shares the dongles out among the open signals and the sweep (UI thread).
//
// One dongle takes in about 1.6 MHz at a time, so signals that lie close
// together are received by the same dongle, all at once. Signals too far apart
// go to further dongles while there are any; with too few, the one in front
// (and whatever fits beside it) is on air and the others wait, or take turns.
// A sweep uses every dongle nothing else needs: one goes over the range again
// and again, and the others verify what it finds, from a queue. With a single
// dongle it does both in turn. If there is none to spare, the sweep and the
// signals exclude each other and what the user asked for last wins.
//
// The user can give a signal a dongle of their choice, and the sweep one or
// more, which are then the only ones it uses; without one (or while it is
// unplugged) any will do. The calls of a trunked system can
// have a dongle of their own: it is kept open between calls, so that following
// one only takes a retune, and the control channel stays where it is.
//
// A scan goes over the scanlist with one dongle and stops where somebody talks,
// until it is quiet there. For the sharing it counts as one more signal, or
// goes first when it was asked for last. It and the signal in front are not
// heard at the same time.
//
// Dongles not used by the APRS, ADS-B, ... receivers are taken first. If there
// is none, those receivers are paused and put back on air afterwards.
#pragma once

#include "radio/hits.h"
#include "radio/scanlist.h"
#include "radio/speech.h"
#include "radio/wide_receiver.h"

#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QTimer>

namespace sdrint {
class MonitorController;
}

namespace sdrint::radio {

struct SweepConfig {
    QList<QPair<double, double>> ranges;   // Hz
    double thresholdDb = 10;
    int dwellMs = 60;          // per step
    bool continuous = true;
    bool identify = true;      // listen to what was found and decode it
    int identifySec = 15;      // at first; longer for what looks promising
    bool learn = false;        // one pass; everything found is ignored from then on
    bool lora = true;          // look for LoRa in the 433, 868 and 915 MHz bands
    QJsonObject toJson() const;
    static SweepConfig fromJson(const QJsonObject& o);
};

class RadioManager : public QObject {
    Q_OBJECT
public:
    enum class State { Live, Starting, Waiting, Sweeping, Yielded, NoDongle, Error };
    struct Status {
        State state = State::NoDongle;
        QString text;            // for people
        QString device;          // id
        VfoState vfo;
    };
    struct Config {
        QString deviceId;        // preferred dongle; empty: any
        int gainTenths = -1;     // -1: automatic
        QHash<QString, int> ppm; // by dongle
        double squelchDb = 6;
        int turnsSec = 0;        // signals that do not fit take turns this long; 0: they wait
        QJsonObject toJson() const;
        static Config fromJson(const QJsonObject& o);
    };
    struct FollowInfo {
        bool on = false;
        bool active = false;
        bool received = false;   // the call has a dongle
        bool shared = false;     // the dongle chosen for the calls also has the control channel
        QString device;          // the one it has
        decode::P25Grant call;   // the latest one, also when it is over; no frequency: none yet
        int quality = -1;       // percent of it received intact; -1: not known
        QString protocol;        // what the call was decoded as; empty: not yet
        int calls = 0;
    };

    RadioManager(device::DeviceArbiter* arbiter, MonitorController* controller, dsp::SpectrumBus* bus,
                 QObject* parent = nullptr);
    ~RadioManager() override;

    void load(const QString& dir);   // radio.json and hits.json
    void save() const;
    void shutdown();
    HitList* hits() const { return m_hits; }
    Config config() const { return m_cfg; }
    // Settings' "Take turns" (0: off): open signals too far apart for the
    // dongles there are. A receiver never takes turns with them: an open
    // signal has its dongle, the receivers on it wait until it is closed.
    void setTurnSeconds(int s);
    void setConfig(const Config& c);

    // signals
    quint64 open(double hz, Mode mode);
    void close(quint64 id);
    bool has(quint64 id) const { return m_sigs.contains(id); }
    QList<quint64> openSignals() const { return m_order; }
    void focus(quint64 id);          // the one in front: heard, and on air before the others
    quint64 focused() const { return m_focus; }
    void listen(quint64 id);         // wants it on air now (ends a sweep in the way)
    void retune(quint64 id, double hz, Mode mode);
    void setSquelch(quint64 id, bool on, double db);
    double frequency(quint64 id) const;
    Mode mode(quint64 id) const;
    bool squelch(quint64 id, double* db) const;
    Status status(quint64 id) const;
    QString spectrumSource(quint64 id) const;   // its rows on the SpectrumBus; empty: not on air
    decode::Decoder* decoder(quint64 id) const;
    Modulation modulation(quint64 id) const;
    QString chosenDevice(quint64 id) const;      // empty: automatic
    void chooseDevice(quint64 id, const QString& deviceId);
    // Where it is listened to, for the analog voice it records ("Tuner");
    // empty: a tab of its own.
    void setOrigin(quint64 id, const QString& where) { m_origin[id] = where; }
    void setFollow(quint64 id, bool on);
    FollowInfo follow(quint64 id) const;
    // What its decoders said, and what sdrint did with the calls, oldest first:
    // for people to read or copy.
    QString rawLog(quint64 id) const;
    QString chosenFollowDevice(quint64 id) const;   // for the calls; empty: automatic
    void chooseFollowDevice(quint64 id, const QString& deviceId);

    // sweep
    bool startSweep(const SweepConfig& c, QString* error);
    void stopSweep();
    bool sweepWanted() const { return m_sweepOn; }
    SweepConfig sweepConfig() const { return m_sweepCfg; }
    // The first one scans (an empty id: any), the others verify; no list: automatic.
    QStringList chosenSweepDevices() const { return m_sweepDevices; }
    void chooseSweepDevices(const QStringList& ids);
    QString chosenScanDevice() const { return m_sweepDevices.value(0); }
    QStringList chosenVerifyDevices() const { return m_sweepDevices.mid(1); }
    void chooseScanDevice(const QString& id);
    void chooseVerifyDevices(const QStringList& ids);
    QStringList sweepDevices() const;                    // it runs on
    QString sweepScanner() const { return m_scanner; }   // the one of them that goes over the range
    QList<double> sweepChecks() const;   // the frequencies being verified
    QList<double> sweepQueue() const;    // and those waiting for it
    double sweepProgress() const;    // 0..1 of the pass
    int sweepPasses() const { return m_passes; }
    QString sweepText() const;
    QString verifyText() const;      // the part of it about what is being verified; empty: nothing

    // scanlist
    struct ScanStatus {
        bool on = false;
        bool running = false;    // it has a dongle
        QString device;
        QString text;            // for people
        double freqHz = 0;       // stopped here; 0: going round
        Mode mode = Mode::Nfm;
        bool open = false;       // somebody talks right now
        double snrDb = 0;
        QString protocol;        // what it is decoded as; empty: not known
        int channels = 0;
    };
    const QList<ScanEntry>& scanlist() const { return m_scanlist; }
    void setScanlist(const QList<ScanEntry>& list);   // also while it scans
    ScanConfig scanConfig() const { return m_scanCfg; }
    void setScanConfig(const ScanConfig& c);
    bool startScan(QString* error);
    void stopScan();
    bool scanWanted() const { return m_scanOn; }
    ScanStatus scanStatus() const;
    void skipScan();             // goes on, and passes over this frequency until the scan is started again
    int scanSkipped() const { return int(m_scanSkip.size()); }
    void holdScan(bool on);      // stays on the frequency
    bool scanHeld() const { return m_scanHold; }
    void hearScan();             // the scan is heard, not the signal in front
    // What the scan sees, for the scan bar: every channel, lowest first, its
    // level above the noise when last looked at (dB; -99: not yet) and the
    // step it is looking at now (-1: none: stopped, or not scanning).
    struct ScanView {
        QList<ScanChannel> channels;
        QVector<float> levelDb;
        QList<int> stepNow;   // the channels of the step looked at now
        double squelchDb = 0;
    };
    ScanView scanView() const;
    QString chosenScanlistDevice() const { return m_scanDevice; }
    void chooseScanlistDevice(const QString& id);
    double heardFrequency() const;   // of what the sound comes from; 0: nothing

    QStringList pausedSources() const;
    QStringList usedDevices() const;
    QString deviceUse(const QString& deviceId) const;   // "listening to 2 signals", "sweeping"; empty: not used

signals:
    void changed();
    void audio(const QByteArray& pcm);                    // of the signal in front, 32 kHz
    void signalAudio(quint64 id, const QByteArray& pcm);  // of every one (recording)
    void chunk(const sdrint::radio::SweepChunk& c);
    void event(const sdrint::Event& e);                   // calls, messages, positions
    void scanlistChanged();

private:
    // Analog voice: how long the squelch was open, transmission by transmission.
    struct Talk {
        qint64 since = 0, lastOpen = 0;
        double hz = 0, openMs = 0;
        float peakDb = -99;
        SpeechMeter speech;
    };
    void talkBlock(quint64 vfo, const decode::TapBlock& b, const decode::Decoder* dec, Mode mode, const QString& via);
    void endTalk(quint64 vfo, double hz, const decode::Decoder* dec, Mode mode, const QString& via);
    QString channelName(double hz) const;
    QHash<quint64, Talk> m_talk;          // by VFO
    QHash<quint64, QString> m_origin;

    struct Sig {
        quint64 id = 0;
        double freqHz = 0;
        Mode mode = Mode::Nfm;
        bool squelch = true;
        double squelchDb = 6;
        QString device;            // chosen by the user; empty: any
        decode::Decoder* dec = nullptr;
        Classifier cls;
        quint64 parent = 0;        // a call that is being followed
        bool follow = false;
        QString followDevice;      // chosen for the calls; empty: any
        quint64 child = 0;
        bool active = true;        // a followed call: going on
        decode::P25Grant call;
        int quality = -1;          // percent of the call received intact; kept when it is over
        qint64 callSince = 0;
        qint64 firstTalk = 0;      // a followed call: when its voice was first heard; 0: not yet
        int calls = 0;
        QHash<quint32, qint64> skip;   // talkgroups found to be encrypted -> until
        struct Waiting {
            decode::P25Grant call;
            qint64 seen = 0;       // the control channel last said it is on
        };
        QList<Waiting> waiting;    // calls on while another is followed, the latest said first
        qint64 endedAt = 0;        // the last followed call
        QHash<QString, qint64> noted;  // what the raw log was told about a call -> not again until
        qint64 lastTouched = 0;
    };
    struct Ident {                 // a hit being listened to by the sweep
        quint64 vfo = 0, hit = 0;
        Classifier cls;
        decode::Decoder* dec = nullptr;
        bool heard = false;
        QString proto;             // verified as this ...
        qint64 since = 0;          // ... all the time since then
    };
    struct Sweeper {               // a dongle's part in the sweep
        quint64 serial = 0;
        int step = 0;
        bool scanning = false;     // goes over the range; else it only verifies
        QList<std::shared_ptr<Ident>> ident;
        QList<decode::Decoder*> decoders;
        qint64 identSince = 0;
        int identLeft = 0;
    };
    struct Rx {
        QString device, owner;
        std::shared_ptr<WideReceiver> sink;
        device::TuneConfig cfg;
        QList<quint64> ids;
        bool sweep = false;
        bool scan = false;       // has the scanlist; its signal is in ids while it has stopped
        Sweeper sw;
        double center = 0;
        device::OwnerState state = device::OwnerState::Stopped;
        QString message;
        qint64 retryAt = 0;
        QStringList paused;        // receivers it took the dongle from
        bool running = false;
    };
    void replanSoon();
    void replan();
    void applyChannels(Rx& rx);
    void releaseRx(const std::shared_ptr<Rx>& rx, bool giveBack);
    std::shared_ptr<Rx> makeRx(const QString& device);
    QList<Vfo> vfosOf(const QList<quint64>& ids) const;
    bool fits(const QList<quint64>& ids, double* center) const;
    void onOwnerState(const QString& owner, device::OwnerState s, const QString& msg);
    void onChunk(const QString& device, const SweepChunk& c);
    void onLora(const QString& device, quint64 serial, const LoraDetection& d);
    void assignSweep();
    bool hasHelpers() const;
    bool checking(quint64 hit) const;
    void dropIdent(Rx& rx);
    void beginPass(Rx& rx);
    bool beginIdentify(Rx& rx);
    void identifyTick(Rx& rx);
    void endIdentify(Rx& rx);
    void passDone(Rx& rx);
    void endSweepOn(Rx& rx);
    Rx* scanRx() const;
    bool scanStopped() const { const Rx* rx = scanRx(); return rx && !rx->ids.isEmpty(); }
    void planScanlist();
    void scanOn(Rx& rx);         // goes round (again)
    void scanStop(Rx& rx, const ScanChannel& c);
    void onScanChunk(Rx& rx, const SweepChunk& c);
    void scanTick();
    bool heard(quint64 id) const;   // does its sound go to the loudspeaker?
    void tick();
    void onGrant(quint64 id, const decode::P25Grant& g);
    void endFollow(Sig& child, const QString& why);
    void followNote(Sig& s, const decode::P25Grant& g, const QString& what);
    bool wanted(const Sig& s, const decode::P25Grant& g, qint64 now) const;
    void startCall(Sig& s, const decode::P25Grant& g, qint64 now);
    void nextCall(Sig& s, qint64 now);
    Sig* sig(quint64 id);
    const Sig* sig(quint64 id) const;
    Rx* rxOf(quint64 id) const;
    QList<Rx*> sweepers() const;
    void hookDecoder(Sig* s);
    void learnFrom(quint64 hit, const decode::Decoder* d, const Modulation& m);
    bool channelOpen(const decode::Decoder* d) const;   // could still turn out to be a control channel
    void pauseReceiversOn(const QString& device, QStringList* paused);
    bool collectorsOn(const QString& device) const;

    device::DeviceArbiter* m_arb;
    MonitorController* m_ctl;
    QPointer<dsp::SpectrumBus> m_bus;
    HitList* m_hits;
    Config m_cfg;
    QString m_dir;
    bool m_down = false;

    QHash<quint64, std::shared_ptr<Sig>> m_sigs;   // and the followed calls
    QList<quint64> m_order;
    quint64 m_next = 1;
    quint64 m_focus = 0;
    QList<std::shared_ptr<Rx>> m_rx;
    QSet<QString> m_yieldedDevices;
    bool m_yielded = false;      // a receiver was given the dongle: do not take it back unasked
    QTimer m_replan, m_tick, m_turn;
    int m_turnOffset = 0;

    bool m_sweepOn = false, m_sweepFirst = false;
    SweepConfig m_sweepCfg;
    QStringList m_sweepDevices;
    QString m_scanner;
    int m_passes = 0;
    QList<double> m_centers;
    quint64 m_sweepSerial = 0;
    QSet<quint64> m_toIdentify;
    QHash<QString, qint64> m_loraLogged;   // by contact: when it last went to the log

    QList<ScanEntry> m_scanlist;
    ScanConfig m_scanCfg;
    QString m_scanDevice;
    bool m_scanOn = false, m_scanFirst = false, m_scanHold = false, m_scanHeard = false;
    quint64 m_scanSig = 0;       // what it listens to; not in m_order
    QList<ScanChannel> m_scanCh;
    QList<ScanStep> m_scanSteps;
    QVector<float> m_scanLevel;  // per channel, as ScanView
    int m_scanStepNow = -1;
    QSet<qint64> m_scanSkip;     // Hz
    quint64 m_scanSerial = 0;
    qint64 m_scanSince = 0;      // stopped then, ...
    qint64 m_scanTalk = 0;       // ... and last heard somebody then; 0: nobody yet
};

} // namespace sdrint::radio
