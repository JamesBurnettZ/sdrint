// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// One signal: its spectrum, sound, and the views that suit what it turns out
// to be. Calls, talkgroups and radios for voice systems (and following the
// calls of a P25 system), messages for pagers and packet radio, a table of
// devices for sensors, the list of transmissions for plain FM.
#pragma once

#include "audio/wav_writer.h"
#include "radio/radio_manager.h"

#include <QHash>
#include <QJsonArray>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QTableWidget;
class QTabWidget;

namespace sdrint::dsp {
struct SpectrumRow;
}

namespace sdrint::ui {

class AppContext;
class DonglePicker;
class Meter;
class SpectrumView;

class SignalTab : public QWidget {
    Q_OBJECT
public:
    SignalTab(AppContext* ctx, quint64 id, QWidget* parent = nullptr);
    ~SignalTab() override;

    quint64 id() const { return m_id; }
    QString title() const;      // "P25 460.4500"
    QColor stateColor() const;  // of the dot on the tab

signals:
    void openSignal(double hz, sdrint::radio::Mode mode);
    void titleChanged();
    void openCodecs();   // Settings, Voice codecs

private:
    enum class Family { None, Voice, Text, Sensor };
    Family family() const;
    QTableWidget* table(const QStringList& columns, int stretch);
    void refresh();
    void onRow(const dsp::SpectrumRow& row);
    void onEntries(const QJsonArray& entries);
    void addCall(const QJsonObject& e);
    void addMessage(const QJsonObject& e);
    void addSensor(const QJsonObject& e);
    void addLog(const QJsonObject& e);
    void showRawLog();
    void upsert(QTableWidget* t, QHash<QString, int>& counts, const QString& key, const QStringList& cells, qint64 ms);
    void updateViews();
    void trackActivity(const radio::RadioManager::Status& st);
    void setFrequency(double hz, radio::Mode mode);
    void zoom(int steps);       // around the frequency tuned to
    void zoomAt(int steps, double hz, double across);   // hz stays where it is on screen
    void toggleRecord();
    void resetViews();

    AppContext* m_ctx;
    radio::RadioManager* m_radio;
    quint64 m_id;
    QString m_proto;             // what it was last recognised as
    QString m_title;

    QLineEdit* m_freq;
    QComboBox* m_mode;
    QLabel* m_codecNote;
    QLabel *m_protoLabel, *m_state, *m_snr, *m_follow, *m_followDongleText, *m_followInfo, *m_info;
    QPushButton *m_listen, *m_record;
    DonglePicker *m_dongle, *m_followDongle;
    Meter* m_meter;
    QCheckBox *m_squelch, *m_followOn, *m_meaningful;
    QSlider* m_squelchDb;
    QLabel* m_squelchText;
    SpectrumView* m_spec;
    QLabel* m_zoomText;
    double m_span = 100000;
    QTabWidget* m_views;
    QTableWidget *m_calls, *m_groups, *m_radios, *m_messages, *m_sensors, *m_log, *m_activity;
    QWidget* m_logBox;
    QHash<QString, int> m_groupCount, m_radioCount, m_sensorCount;
    QHash<quint64, int> m_seenCount;        // log entry -> its count when last shown
    qint64 m_activeSince = 0;
    double m_activePeak = 0;
    WavWriter m_wav;
};

} // namespace sdrint::ui
