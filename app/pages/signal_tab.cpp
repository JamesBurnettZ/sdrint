// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "pages/signal_tab.h"

#include "app_context.h"
#include "codec/codecs.h"
#include "helpers.h"
#include "theme.h"
#include "widgets/dongle_picker.h"
#include "widgets/meter.h"
#include "widgets/spectrum_view.h"

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QSlider>
#include <QSplitter>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace sdrint::ui {

namespace {
constexpr int kMaxRows = 500;
const double kSpans[] = {25e3, 50e3, 100e3, 200e3, 500e3, 1e6, 2.048e6};

bool startsWithAny(const QString& s, std::initializer_list<const char*> list)
{
    return std::any_of(list.begin(), list.end(), [&](const char* p) { return s.startsWith(QLatin1String(p)); });
}

QTableWidgetItem* cell(const QString& text, const QVariant& data = {})
{
    auto* i = new QTableWidgetItem(text);
    i->setToolTip(text);
    if (data.isValid())
        i->setData(Qt::UserRole, data);
    return i;
}
} // namespace

SignalTab::SignalTab(AppContext* ctx, quint64 id, QWidget* parent)
    : QWidget(parent), m_ctx(ctx), m_radio(ctx->engine()->radio), m_id(id)
{
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(14, 10, 14, 8);
    v->setSpacing(8);

    // ---- header
    auto* head = new QHBoxLayout;
    head->setSpacing(10);
    m_freq = new QLineEdit(this);
    QFont big = m_freq->font();
    big.setPointSizeF(big.pointSizeF() * 1.8);
    big.setBold(true);
    m_freq->setFont(big);
    m_freq->setFixedWidth(QFontMetrics(big).horizontalAdvance(QStringLiteral("1766.0000")) + 24);
    m_freq->setToolTip(tr("Type another frequency and press Enter"));
    head->addWidget(m_freq);
    head->addWidget(mutedLabel(tr("MHz"), this));
    m_mode = new QComboBox(this);
    for (radio::Mode m : {radio::Mode::Nfm, radio::Mode::Wfm, radio::Mode::Am})
        m_mode->addItem(radio::modeLabel(m), int(m));
    head->addWidget(m_mode);
    m_protoLabel = new QLabel(this);
    QFont pf = m_protoLabel->font();
    pf.setPointSizeF(pf.pointSizeF() * 1.25);
    pf.setBold(true);
    m_protoLabel->setFont(pf);
    head->addWidget(m_protoLabel);
    head->addStretch();
    m_state = new QLabel(this);
    m_state->setWordWrap(true);
    m_listen = new QPushButton(tr("Listen now"), this);
    m_listen->setProperty("role", QStringLiteral("primary"));
    m_listen->setToolTip(tr("Put this signal on air, instead of what uses the dongle at the moment"));
    head->addWidget(m_listen);
    m_dongle = new DonglePicker(ctx, this);
    head->addWidget(m_dongle);
    connect(m_dongle, &DonglePicker::picked, this, [this](const QString& dev) { m_radio->chooseDevice(m_id, dev); });
    m_record = new QPushButton(tr("● Record"), this);
    m_record->setToolTip(tr("Record what is heard here to a WAV file"));
    head->addWidget(m_record);
    v->addLayout(head);
    m_codecNote = new QLabel(this);   // AMBE+2 voice without the decoder
    m_codecNote->setWordWrap(true);
    m_codecNote->setTextFormat(Qt::RichText);
    m_codecNote->hide();
    connect(m_codecNote, &QLabel::linkActivated, this, &SignalTab::openCodecs);
    v->addWidget(m_codecNote);

    auto* split = new QSplitter(Qt::Vertical, this);
    split->setChildrenCollapsible(false);
    v->addWidget(split, 1);

    // ---- spectrum and what is known
    auto* upper = new QWidget(split);
    auto* uh = new QHBoxLayout(upper);
    uh->setContentsMargins(0, 0, 0, 0);
    uh->setSpacing(10);
    auto* specBox = new QVBoxLayout;
    auto* tools = new QHBoxLayout;
    m_meter = new Meter(upper);
    m_snr = mutedLabel(QString(), upper);
    m_snr->setMinimumWidth(60);
    m_squelch = new QCheckBox(tr("Squelch"), upper);
    m_squelchDb = new QSlider(Qt::Horizontal, upper);
    m_squelchDb->setRange(2, 40);
    m_squelchDb->setFixedWidth(80);
    m_squelchText = mutedLabel(QString(), upper);
    m_squelchText->setMinimumWidth(44);
    tools->addWidget(m_meter, 1);
    tools->addWidget(m_snr);
    tools->addWidget(m_squelch);
    tools->addWidget(m_squelchDb);
    tools->addWidget(m_squelchText);
    for (const auto& [text, step] : {std::pair{QStringLiteral("−"), -1}, std::pair{QStringLiteral("+"), 1}}) {
        auto* b = new QToolButton(upper);
        b->setText(text);
        b->setToolTip(tr("Zoom around the frequency tuned to (the mouse wheel zooms where the mouse is)"));
        connect(b, &QToolButton::clicked, this, [this, s = step] { zoom(s); });
        tools->addWidget(b);
    }
    m_zoomText = mutedLabel(QString(), upper);
    tools->addWidget(m_zoomText);
    specBox->addLayout(tools);
    m_spec = new SpectrumView(kSourceRadio, upper);
    m_spec->setWaterfall(true);
    m_spec->setAverage(false);
    m_spec->setToolTip(tr("Click to tune there, Ctrl+click to open a signal in a new tab, wheel to zoom"));
    specBox->addWidget(m_spec, 1);
    uh->addLayout(specBox, 1);

    auto* card = new QFrame(upper);
    card->setProperty("card", true);
    card->setFixedWidth(230);
    auto* cv = new QVBoxLayout(card);
    cv->setContentsMargins(12, 10, 12, 10);
    cv->addWidget(m_state);
    m_info = new QLabel(card);
    m_info->setTextFormat(Qt::RichText);
    m_info->setWordWrap(true);
    m_info->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_info->setTextInteractionFlags(Qt::TextSelectableByMouse);
    cv->addWidget(m_info);
    m_followOn = new QCheckBox(tr("Follow calls"), card);
    m_followOn->setToolTip(tr("Tune to each call this control channel announces and come back when it is over.\n"
                              "Encrypted calls are left out. With a second dongle, the control channel is received all the time."));
    cv->addWidget(m_followOn);
    m_followDongleText = mutedLabel(tr("Dongle for the calls"), card);
    cv->addWidget(m_followDongleText);
    m_followDongle = new DonglePicker(ctx, card);
    cv->addWidget(m_followDongle);
    connect(m_followDongle, &DonglePicker::picked, this, [this](const QString& dev) { m_radio->chooseFollowDevice(m_id, dev); });
    m_follow = mutedLabel(QString(), card);
    m_follow->setWordWrap(true);
    cv->addWidget(m_follow);
    m_followInfo = new QLabel(card);
    m_followInfo->setTextFormat(Qt::RichText);
    m_followInfo->setWordWrap(true);
    m_followInfo->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_followInfo->setTextInteractionFlags(Qt::TextSelectableByMouse);
    cv->addWidget(m_followInfo);
    cv->addStretch();
    uh->addWidget(card);
    split->addWidget(upper);

    // ---- what was received
    m_views = new QTabWidget(split);
    m_calls = table({tr("Time"), tr("From"), tr("To"), tr("MHz"), tr("What"), tr("×")}, 4);
    m_groups = table({tr("Talkgroup"), tr("Calls"), tr("Last radio"), tr("Last heard")}, 2);
    m_radios = table({tr("Radio"), tr("Calls"), tr("Last called"), tr("Last heard")}, 2);
    m_messages = table({tr("Time"), tr("Kind"), tr("Message"), tr("×")}, 2);
    m_sensors = table({tr("Device"), tr("Received"), tr("Latest reading"), tr("Last heard")}, 2);
    m_activity = table({tr("Time"), tr("Length"), tr("Level"), QString()}, 3);
    m_logBox = new QWidget;
    auto* lv = new QVBoxLayout(m_logBox);
    lv->setContentsMargins(0, 4, 0, 0);
    auto* lh = new QHBoxLayout;
    m_meaningful = new QCheckBox(tr("Meaningful only"), m_logBox);
    m_meaningful->setChecked(false);
    auto* clear = new QPushButton(tr("Clear"), m_logBox);
    auto* raw = new QPushButton(tr("Raw log…"), m_logBox);
    raw->setToolTip(tr("Everything the decoders said, word for word, and what sdrint did with each call: to read, copy or save"));
    lh->addWidget(m_meaningful);
    lh->addStretch();
    lh->addWidget(raw);
    lh->addWidget(clear);
    lv->addLayout(lh);
    m_log = table({tr("Time"), tr("Protocol"), tr("Text"), tr("×")}, 2);
    lv->addWidget(m_log);
    m_views->addTab(m_calls, tr("Calls"));
    m_views->addTab(m_groups, tr("Talkgroups"));
    m_views->addTab(m_radios, tr("Radios"));
    m_views->addTab(m_messages, tr("Messages"));
    m_views->addTab(m_sensors, tr("Devices"));
    m_views->addTab(m_activity, tr("Transmissions"));
    m_views->addTab(m_logBox, tr("Decoder log"));
    split->addWidget(m_views);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 1);

    m_freq->setText(QString::number(m_radio->frequency(id) / 1e6, 'f', 4));
    m_mode->setCurrentIndex(m_mode->findData(int(m_radio->mode(id))));
    double db = 6;
    m_squelch->setChecked(m_radio->squelch(id, &db));
    m_squelchDb->setValue(int(db));
    if (m_radio->mode(id) == radio::Mode::Wfm)
        m_span = 500e3;
    zoom(0);

    connect(m_freq, &QLineEdit::returnPressed, this, [this] {
        const double hz = radio::parseFrequency(m_freq->text());
        if (hz > 0)
            setFrequency(hz, radio::Mode(m_mode->currentData().toInt()));
        else
            m_freq->setText(QString::number(m_radio->frequency(m_id) / 1e6, 'f', 4));
        m_freq->clearFocus();
    });
    connect(m_mode, &QComboBox::activated, this, [this] { setFrequency(m_radio->frequency(m_id), radio::Mode(m_mode->currentData().toInt())); });
    auto squelch = [this] {
        m_squelchText->setText(tr("%1 dB").arg(m_squelchDb->value()));
        m_squelchDb->setEnabled(m_squelch->isChecked());
        m_radio->setSquelch(m_id, m_squelch->isChecked(), m_squelchDb->value());
    };
    connect(m_squelch, &QCheckBox::toggled, this, squelch);
    connect(m_squelchDb, &QSlider::valueChanged, this, squelch);
    squelch();
    connect(m_listen, &QPushButton::clicked, this, [this] { m_radio->listen(m_id); });
    connect(m_record, &QPushButton::clicked, this, &SignalTab::toggleRecord);
    connect(m_followOn, &QCheckBox::toggled, this, [this](bool on) {
        m_radio->setFollow(m_id, on);
        updateViews();
        refresh();
    });
    connect(m_spec, &SpectrumView::zoomed, this, [this](int steps, double hz, double across) {
        if (hz > 0)
            zoomAt(steps, hz, across);
    });
    connect(m_spec, &SpectrumView::clicked, this, [this](double hz, double hzPerPixel) {
        // where the line is; on a channel, if there is one within a few pixels
        const radio::Mode mode = m_radio->mode(m_id);
        const double channel = radio::snapFrequency(hz, mode == radio::Mode::Wfm ? 180e3 : 12500);
        const double f = std::fabs(channel - hz) <= 3 * hzPerPixel ? channel : std::round(hz / 100) * 100;
        if (radio::validFrequency(f))
            setFrequency(f, mode);
    });
    connect(m_spec, &SpectrumView::ctrlClicked, this, [this](double hz) {
        const radio::Mode mode = m_radio->mode(m_id);
        emit openSignal(radio::snapFrequency(hz, mode == radio::Mode::Wfm ? 180e3 : 12500), mode);
    });
    connect(m_calls, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        const double hz = m_calls->item(row, 3)->data(Qt::UserRole).toDouble();
        if (hz > 0)
            emit openSignal(hz, radio::Mode::Nfm);
    });
    connect(m_meaningful, &QCheckBox::toggled, this, [this](bool on) {
        for (int r = 0; r < m_log->rowCount(); ++r)
            m_log->setRowHidden(r, on && m_log->item(r, 1)->data(Qt::UserRole + 1).toString().isEmpty());
    });
    connect(clear, &QPushButton::clicked, this, [this] { m_log->setRowCount(0); });
    connect(raw, &QPushButton::clicked, this, &SignalTab::showRawLog);
    connect(m_radio->decoder(id), &decode::Decoder::entries, this, &SignalTab::onEntries);
    connect(ctx->engine()->bus, &dsp::SpectrumBus::rowReady, this, &SignalTab::onRow);
    connect(m_radio, &radio::RadioManager::signalAudio, this, [this](quint64 sig, const QByteArray& pcm) {
        if (sig == m_id && m_wav.isOpen())
            m_wav.write(pcm);
    });
    auto* t = new QTimer(this);
    connect(t, &QTimer::timeout, this, &SignalTab::refresh);
    t->start(250);
    updateViews();
    refresh();
}

SignalTab::~SignalTab() = default;

QTableWidget* SignalTab::table(const QStringList& columns, int stretch)
{
    auto* t = new QTableWidget(0, int(columns.size()));
    t->setHorizontalHeaderLabels(columns);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setAlternatingRowColors(true);
    t->setShowGrid(false);
    t->setWordWrap(false);
    t->verticalHeader()->hide();
    t->verticalHeader()->setDefaultSectionSize(t->fontMetrics().height() + 7);
    t->horizontalHeader()->setHighlightSections(false);
    t->horizontalHeader()->setSectionResizeMode(stretch, QHeaderView::Stretch);
    for (int i = 0; i < columns.size(); ++i)
        if (i != stretch)
            t->setColumnWidth(i, t->fontMetrics().horizontalAdvance(QLatin1Char('0')) * (columns[i] == QStringLiteral("×") ? 6 : 17));
    return t;
}

void SignalTab::setFrequency(double hz, radio::Mode mode)
{
    const bool moved = std::fabs(hz - m_radio->frequency(m_id)) > 0.5;
    m_radio->retune(m_id, hz, mode);
    m_radio->hits()->add(hz, mode, true);
    if (const radio::Hit* h = m_radio->hits()->at(hz, 1000))
        m_radio->hits()->setMode(h->id, mode);
    m_freq->setText(QString::number(hz / 1e6, 'f', 4));
    if (moved)
        resetViews();
    zoom(0);
}

void SignalTab::resetViews()
{
    m_proto.clear();
    for (QTableWidget* t : {m_calls, m_groups, m_radios, m_messages, m_sensors, m_activity, m_log})
        t->setRowCount(0);
    m_groupCount.clear();
    m_radioCount.clear();
    m_sensorCount.clear();
    m_activeSince = 0;
    updateViews();
}

void SignalTab::zoom(int steps)
{
    zoomAt(steps, m_radio->frequency(m_id), 0.5);
}

void SignalTab::zoomAt(int steps, double at, double across)
{
    int i = 0;
    while (i + 1 < int(std::size(kSpans)) && kSpans[i] < m_span)
        ++i;
    i = std::clamp(i - steps, 0, int(std::size(kSpans)) - 1);
    m_span = kSpans[i];
    const double hz = m_radio->frequency(m_id);
    m_spec->setView(at - (across - 0.5) * m_span, m_span);
    m_spec->setTargetHz(hz);
    m_spec->setBandwidth(2 * radio::halfBandwidthHz(m_radio->mode(m_id)));
    m_zoomText->setText(m_span >= 1e6 ? tr("%1 MHz").arg(m_span / 1e6, 0, 'f', m_span == 1e6 ? 0 : 1) : tr("%1 kHz").arg(m_span / 1e3, 0, 'f', 0));
}

void SignalTab::onRow(const dsp::SpectrumRow& row)
{
    if (isVisible() && row.source == m_radio->spectrumSource(m_id))
        m_spec->push(row);
}

QString SignalTab::title() const
{
    const double mhz = m_radio->frequency(m_id) / 1e6;
    QString p = m_proto;
    if (p.isEmpty())
        if (const radio::Hit* h = m_radio->hits()->at(mhz * 1e6, 1000); h && h->confidence == radio::Hit::Confirmed)
            p = h->protocol;
    p = p.section(QLatin1String(" Phase"), 0, 0);
    return p.isEmpty() ? QString::number(mhz, 'f', 4) : QStringLiteral("%1 %2").arg(p).arg(mhz, 0, 'f', 4);
}

QColor SignalTab::stateColor() const
{
    const auto st = m_radio->status(m_id);
    using S = radio::RadioManager::State;
    const ThemeColors& t = theme();
    if (st.state == S::Error || st.state == S::NoDongle)
        return t.bad;
    if (st.state == S::Live)
        return st.vfo.open ? t.ok : t.accent;
    return t.muted;
}

SignalTab::Family SignalTab::family() const
{
    if (m_proto.isEmpty())
        return Family::None;
    if (startsWithAny(m_proto, {"P25", "DMR", "NXDN", "D-STAR", "Yaesu", "M17", "dPMR", "EDACS", "ProVoice", "X2-TDMA"}))
        return Family::Voice;
    if (startsWithAny(m_proto, {"POCSAG", "FLEX", "APRS", "Packet", "AX.25", "NET/ROM", "TCP/IP", "Winlink", "BBS", "AFSK", "HAPN", "FSK9600",
                                "ACARS", "AIS", "EAS", "RDS", "MDC", "CTCSS", "DCS", "DTMF", "FMSFSK"}))
        return Family::Text;
    return Family::Sensor;   // rtl_433 names the device
}

// Shows the views that suit what it is; ones that have content stay.
void SignalTab::updateViews()
{
    const Family f = family();
    auto show = [this](QWidget* w, bool on) { m_views->setTabVisible(m_views->indexOf(w), on); };
    const bool voice = f == Family::Voice || m_calls->rowCount() > 0;
    show(m_calls, voice);
    show(m_groups, voice);
    show(m_radios, voice);
    show(m_messages, f == Family::Text || m_messages->rowCount() > 0);
    show(m_sensors, f == Family::Sensor || m_sensors->rowCount() > 0);
    const bool following = m_followOn->isChecked();
    m_followOn->setVisible(following || m_proto.startsWith(QLatin1String("P25")));
    m_followDongleText->setVisible(following);
    m_followDongle->setVisible(following);
    m_follow->setVisible(following);
    m_followInfo->setVisible(following);
}

void SignalTab::trackActivity(const radio::RadioManager::Status& st)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const bool open = st.state == radio::RadioManager::State::Live && st.vfo.open;
    if (open && !m_activeSince) {
        m_activeSince = now;
        m_activePeak = st.vfo.snrDb;
    }
    if (open)
        m_activePeak = std::max<double>(m_activePeak, st.vfo.snrDb);
    if (!open && m_activeSince) {
        const qint64 ms = now - m_activeSince;
        if (ms >= 400) {
            m_activity->insertRow(0);
            m_activity->setItem(0, 0, cell(fmtTime(m_activeSince)));
            m_activity->setItem(0, 1, cell(tr("%1 s").arg(ms / 1000.0, 0, 'f', 1)));
            m_activity->setItem(0, 2, cell(tr("%1 dB").arg(m_activePeak, 0, 'f', 0)));
            while (m_activity->rowCount() > kMaxRows)
                m_activity->removeRow(m_activity->rowCount() - 1);
        }
        m_activeSince = 0;
    }
}

void SignalTab::refresh()
{
    if (!m_radio->has(m_id))
        return;
    const auto st = m_radio->status(m_id);
    const decode::Decoder* d = m_radio->decoder(m_id);
    const ThemeColors& t = theme();
    trackActivity(st);

    // what it is
    if (d->digital() && d->frequency() == m_radio->frequency(m_id) && d->protocol() != m_proto) {
        const bool first = m_proto.isEmpty();
        m_proto = d->protocol();
        updateViews();
        if (first && family() == Family::Voice)
            m_views->setCurrentWidget(m_calls);
        else if (first && family() == Family::Text)
            m_views->setCurrentWidget(m_messages);
        else if (first && family() == Family::Sensor)
            m_views->setCurrentWidget(m_sensors);
    }
    if (const QString now = title(); now != m_title) {
        m_title = now;
        emit titleChanged();
    }
    if (m_wav.isOpen())
        m_record->setText(tr("■ Stop (%1 s)").arg(m_wav.seconds(), 0, 'f', 0));
    if (!isVisible())
        return;

    const radio::Modulation mod = m_radio->modulation(m_id);
    const QJsonObject s = d->statusJson();
    QString proto = m_proto;
    if (proto.isEmpty())
        proto = mod.digital ? tr("Unknown digital") : mod.name == QLatin1String("FM") ? tr("Analog FM") : mod.name;
    const bool control = !m_proto.isEmpty() && d->frequency() == m_radio->frequency(m_id) && d->channelUse() == decode::ChannelUse::Control;
    m_protoLabel->setText(proto.isEmpty() ? tr("Listening…") : control ? tr("%1 · Control").arg(proto) : proto);
    setStyleSheetIfChanged(m_protoLabel, QStringLiteral("color: %1").arg((proto.isEmpty() ? t.muted : d->digital() ? t.accent : t.text).name()));
    m_dongle->refresh(m_radio->chosenDevice(m_id), st.device);
    const bool noCodec = codec::usesAmbe2(m_proto) && !m_ctx->engine()->codecs->installed();
    if (noCodec != m_codecNote->isVisible()) {
        m_codecNote->setText(tr("<span style='color:%1'>The voice of %2 is AMBE+2, which sdrint does not include, so it stays silent. "
                                "Calls are still shown.</span> <a href='codecs'>Install AMBE+2…</a>")
                                 .arg(t.warn.name(), m_proto.toHtmlEscaped()));
        m_codecNote->setVisible(noCodec);
    }
    const QColor sc = stateColor();
    m_state->setText(QStringLiteral("<span style='color:%1'>●</span> %2").arg(sc.name(), st.text.toHtmlEscaped()));
    using S = radio::RadioManager::State;
    m_listen->setVisible(st.state == S::Sweeping || st.state == S::Yielded || st.state == S::Waiting || st.state == S::Error);
    const bool live = st.state == S::Live && st.vfo.snrDb > -90;
    m_meter->set(live ? st.vfo.snrDb / 40.0 : 0, m_squelch->isChecked() ? m_squelchDb->value() / 40.0 : -1, st.vfo.open ? t.ok : t.muted);
    m_snr->setText(live ? tr("%1 dB").arg(std::max(0.f, st.vfo.snrDb), 0, 'f', 0) : QString());

    // facts
    const QString table = QStringLiteral("<table cellspacing='0' cellpadding='2'>");
    QString html = table;
    auto fact = [&](const QString& k, const QString& val, const QColor& c = QColor()) {
        html += QStringLiteral("<tr><td style='color:%1; padding-right:12px'>%2</td><td%3><b>%4</b></td></tr>")
                    .arg(t.muted.name(), k.toHtmlEscaped(), c.isValid() ? QStringLiteral(" style='color:%1'").arg(c.name()) : QString(), val.toHtmlEscaped());
    };
    const bool current = s.value(QStringLiteral("live")).toBool();
    if (current) {
        for (const QJsonValue& m : s.value(QStringLiteral("meta")).toArray())
            fact(m.toArray().at(0).toString(), m.toArray().at(1).toString());
        if (family() == Family::Voice) {
            const bool enc = s.value(QStringLiteral("encrypted")).toBool();
            fact(tr("Voice"), enc ? tr("encrypted") : s.value(QStringLiteral("talking")).toBool() ? tr("talking") : tr("idle"),
                 enc ? t.warn : s.value(QStringLiteral("talking")).toBool() ? t.ok : QColor());
        }
        if (s.contains(QStringLiteral("quality"))) {
            const int q = s.value(QStringLiteral("quality")).toInt();
            fact(tr("Received intact"), tr("%1 %").arg(q), q > 80 ? t.ok : q > 40 ? t.warn : t.bad);
        }
    }
    if (const QString sys = d->p25System(); sys.size() == 11 && m_proto.startsWith(QLatin1String("P25"))) {
        fact(tr("WACN"), sys.left(5));
        fact(tr("System"), sys.mid(5, 3));
    }
    if (!mod.name.isEmpty())
        fact(tr("Modulation"), mod.name);
    if (st.vfo.lastOpenMs)
        fact(tr("Last signal"), st.vfo.open ? tr("now") : fmtAgo(st.vfo.lastOpenMs, QDateTime::currentMSecsSinceEpoch()));
    html += QStringLiteral("</table>");
    m_info->setText(html);

    const auto f = m_radio->follow(m_id);
    if (f.on)
        m_followDongle->refresh(m_radio->chosenFollowDevice(m_id), f.device);
    if (f.active && !f.received)
        m_follow->setText(tr("There is a call, but its dongle is busy"));
    else if (f.active)
        m_follow->setText(f.call.emergency ? tr("Following an EMERGENCY call") : tr("Following a call"));
    else if (f.on && f.shared)
        m_follow->setText(tr("The control channel uses this dongle too, and may pause during calls. Pick another for one of them."));
    else if (f.on)
        m_follow->setText(f.calls ? tr("Waiting for a call (%n followed so far). The last one:", nullptr, f.calls) : tr("Waiting for a call"));
    else
        m_follow->clear();
    if (f.on) {   // the latest call stays until the next one
        const QString none = QStringLiteral("–");
        const bool any = f.call.freqHz > 0;
        QString mhz = none;
        if (any) {
            mhz = tr("%1 MHz").arg(double(f.call.freqHz) / 1e6, 0, 'f', 4);
            if (f.call.slot)
                mhz += tr(", slot %1").arg(f.call.slot);
        }
        html = table;
        fact(any && f.call.unit ? tr("Radio called") : tr("Talkgroup"), any ? QString::number(f.call.target) : none,
             any && f.call.emergency ? t.bad : QColor());
        fact(tr("From radio"), f.call.source ? QString::number(f.call.source) : none);
        fact(tr("Frequency"), mhz);
        // what the call was decoded as; before that, what its grant says
        const QString proto = !f.protocol.isEmpty() ? f.protocol
                              : !any ? QString() : f.call.slot ? QStringLiteral("P25 Phase 2") : QStringLiteral("P25 Phase 1");
        const QString codecName = codec::voiceCodec(proto);
        const bool missing = codec::usesAmbe2(proto) && !m_ctx->engine()->codecs->installed();
        fact(tr("Codec"), codecName.isEmpty() ? none : missing ? tr("%1 (not installed: silent)").arg(codecName) : codecName,
             missing ? t.warn : QColor());
        const int q = f.quality;
        fact(tr("Received intact"), q < 0 ? none : tr("%1 %").arg(q), q < 0 ? QColor() : q > 80 ? t.ok : q > 40 ? t.warn : t.bad);
        html += QStringLiteral("</table>");
        m_followInfo->setText(html);
    }
}

// The decoders' own words, to copy into a message or a bug report.
void SignalTab::showRawLog()
{
    auto* dlg = new QDialog(this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->resize(1000, 600);
    auto* v = new QVBoxLayout(dlg);
    auto* text = new QPlainTextEdit(dlg);
    text->setReadOnly(true);
    text->setLineWrapMode(QPlainTextEdit::NoWrap);
    text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    v->addWidget(text);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dlg);
    auto* refresh = buttons->addButton(tr("Refresh"), QDialogButtonBox::ActionRole);
    auto* copy = buttons->addButton(tr("Copy all"), QDialogButtonBox::ActionRole);
    auto* save = buttons->addButton(tr("Save…"), QDialogButtonBox::ActionRole);
    v->addWidget(buttons);
    const auto load = [this, dlg, text] {
        const double mhz = m_radio->frequency(m_id) / 1e6;
        dlg->setWindowTitle(tr("Raw decoder log · %1 MHz").arg(mhz, 0, 'f', 4));
        text->setPlainText(tr("sdrint %1 · %2 MHz · %3 · lines marked \"call\" are from the followed calls\n")
                               .arg(QCoreApplication::applicationVersion())
                               .arg(mhz, 0, 'f', 4)
                               .arg(QDateTime::currentDateTime().toString(Qt::ISODate))
                           + m_radio->rawLog(m_id));
        text->moveCursor(QTextCursor::End);
    };
    load();
    connect(refresh, &QPushButton::clicked, dlg, load);
    connect(copy, &QPushButton::clicked, dlg, [text] { QGuiApplication::clipboard()->setText(text->toPlainText()); });
    connect(save, &QPushButton::clicked, dlg, [this, dlg, text] {
        const QString name = QStringLiteral("sdrint-decoder-log-%1.txt").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")));
        const QString path = QFileDialog::getSaveFileName(dlg, tr("Save the raw log"),
                                                          QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(name),
                                                          tr("Text (*.txt)"));
        if (path.isEmpty())
            return;
        QSaveFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Text) || f.write(text->toPlainText().toUtf8()) < 0 || !f.commit())
            QMessageBox::warning(dlg, tr("Save the raw log"), tr("It could not be saved: %1").arg(f.errorString()));
    });
    connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::close);
    dlg->show();
}

// ------------------------------------------------------------ what was received

void SignalTab::onEntries(const QJsonArray& entries)
{
    for (const QJsonValue& v : entries) {
        const QJsonObject e = v.toObject();
        if (std::fabs(e.value(QStringLiteral("f")).toDouble() - m_radio->frequency(m_id)) > 0.5)
            continue;
        const QString kind = e.value(QStringLiteral("k")).toString();
        if (kind == QLatin1String("voice") || kind == QLatin1String("call"))
            addCall(e);
        else if (!kind.isEmpty() && (kind == QLatin1String("sensor") || kind == QLatin1String("weather")) && e.value(QStringLiteral("x")).toString().contains(QLatin1Char('=')))
            addSensor(e);
        else if (!kind.isEmpty())
            addMessage(e);
        addLog(e);
    }
    if (m_seenCount.size() > 5000)
        m_seenCount.clear();
    updateViews();
}

namespace {
// The row of an entry that is updated in place, or a new one on top.
int rowFor(QTableWidget* t, quint64 id)
{
    for (int r = 0; r < std::min(t->rowCount(), 80); ++r)
        if (t->item(r, 0) && t->item(r, 0)->data(Qt::UserRole).toULongLong() == id)
            return r;
    t->insertRow(0);
    while (t->rowCount() > kMaxRows)
        t->removeRow(t->rowCount() - 1);
    return 0;
}
} // namespace

void SignalTab::addLog(const QJsonObject& e)
{
    const quint64 id = quint64(e.value(QStringLiteral("id")).toDouble());
    const int r = rowFor(m_log, id);
    m_log->setItem(r, 0, cell(fmtTime(qint64(e.value(QStringLiteral("t")).toDouble())), id));
    auto* p = cell(e.value(QStringLiteral("p")).toString());
    const QString kind = e.value(QStringLiteral("k")).toString();
    p->setData(Qt::UserRole + 1, kind);
    if (!kind.isEmpty())
        p->setForeground(theme().accent);
    m_log->setItem(r, 1, p);
    m_log->setItem(r, 2, cell(e.value(QStringLiteral("x")).toString()));
    const int n = e.value(QStringLiteral("n")).toInt();
    m_log->setItem(r, 3, cell(n > 1 ? QString::number(n) : QString()));
    m_log->setRowHidden(r, m_meaningful->isChecked() && kind.isEmpty());
}

void SignalTab::addMessage(const QJsonObject& e)
{
    const quint64 id = quint64(e.value(QStringLiteral("id")).toDouble());
    const int r = rowFor(m_messages, id);
    static const QHash<QString, QString> names{{QStringLiteral("text"), tr("Message")}, {QStringLiteral("gps"), tr("Position")},
                                               {QStringLiteral("weather"), tr("Weather")}, {QStringLiteral("id"), tr("ID")},
                                               {QStringLiteral("sensor"), tr("Telemetry")}};
    const QString kind = e.value(QStringLiteral("k")).toString();
    m_messages->setItem(r, 0, cell(fmtTime(qint64(e.value(QStringLiteral("t")).toDouble())), id));
    m_messages->setItem(r, 1, cell(QStringLiteral("%1 · %2").arg(names.value(kind, kind), e.value(QStringLiteral("p")).toString())));
    m_messages->setItem(r, 2, cell(e.value(QStringLiteral("s")).toString()));
    const int n = e.value(QStringLiteral("n")).toInt();
    m_messages->setItem(r, 3, cell(n > 1 ? QString::number(n) : QString()));
}

// One row per talkgroup, radio or device; the latest on top.
void SignalTab::upsert(QTableWidget* t, QHash<QString, int>& counts, const QString& key, const QStringList& cells, qint64 ms)
{
    const int n = ++counts[key];
    int row = -1;
    for (int r = 0; r < t->rowCount() && row < 0; ++r)
        if (t->item(r, 0)->text() == key)
            row = r;
    if (row > 0) {
        t->removeRow(row);
        row = -1;
    }
    if (row < 0) {
        t->insertRow(0);
        row = 0;
    }
    t->setItem(row, 0, cell(key));
    t->setItem(row, 1, cell(QString::number(n)));
    t->setItem(row, 2, cell(cells.value(0)));
    t->setItem(row, 3, cell(fmtTime(ms)));
    while (t->rowCount() > kMaxRows)
        t->removeRow(t->rowCount() - 1);
}

void SignalTab::addSensor(const QJsonObject& e)
{
    static const QRegularExpression idRe(QStringLiteral("\\bid=(\\S+)")), chRe(QStringLiteral("\\bchannel=(\\S+)"));
    const QString text = e.value(QStringLiteral("x")).toString();
    QString key = e.value(QStringLiteral("p")).toString();
    if (const auto m = idRe.match(text); m.hasMatch())
        key += QStringLiteral(" #") + m.captured(1);
    if (const auto m = chRe.match(text); m.hasMatch())
        key += tr(" ch %1").arg(m.captured(1));
    QString plain = e.value(QStringLiteral("s")).toString().section(QStringLiteral(": "), 1);
    plain.replace(QRegularExpression(QStringLiteral("(\\w)=")), QStringLiteral("\\1 = ")).replace(QLatin1Char('_'), QLatin1Char(' '));
    upsert(m_sensors, m_sensorCount, key, {plain}, qint64(e.value(QStringLiteral("t")).toDouble()));
}

void SignalTab::addCall(const QJsonObject& e)
{
    const quint64 id = quint64(e.value(QStringLiteral("id")).toDouble());
    const qint64 ms = qint64(e.value(QStringLiteral("t")).toDouble());
    const QString plain = e.value(QStringLiteral("s")).toString();
    const double where = e.value(QStringLiteral("g")).toDouble();
    static const QRegularExpression calling(QStringLiteral("^(\\S+) calling (?:radio )?(\\S+)")), to(QStringLiteral("^Call to (?:radio )?(\\S+)"));
    static const QRegularExpression granted(QStringLiteral("^(?:Radio|Talkgroup) (\\d+)(?: · from radio (\\d+))?"));
    QString from, target;
    if (const auto m = calling.match(plain); m.hasMatch()) {
        from = m.captured(1);
        target = m.captured(2);
    } else if (const auto m2 = to.match(plain); m2.hasMatch()) {
        target = m2.captured(1);
    } else if (const auto m3 = granted.match(plain); m3.hasMatch()) {
        target = m3.captured(1);
        from = m3.captured(2);
    }
    const bool fresh = !m_seenCount.contains(id);
    m_seenCount.insert(id, e.value(QStringLiteral("n")).toInt());
    const int r = rowFor(m_calls, id);
    m_calls->setItem(r, 0, cell(fmtTime(ms), id));
    m_calls->setItem(r, 1, cell(from));
    m_calls->setItem(r, 2, cell(target));
    const double f = where > 0 ? where : m_radio->frequency(m_id);
    auto* fc = cell(QString::number(f / 1e6, 'f', 4), where);
    if (where > 0)
        fc->setToolTip(tr("Double-click to open this channel"));
    m_calls->setItem(r, 3, fc);
    auto* what = cell(plain);
    if (plain.contains(QLatin1String("EMERGENCY")))
        what->setForeground(theme().bad);
    else if (plain.contains(QLatin1String("encrypted")))
        what->setForeground(theme().muted);
    m_calls->setItem(r, 4, what);
    const int n = e.value(QStringLiteral("n")).toInt();
    m_calls->setItem(r, 5, cell(n > 1 ? QString::number(n) : QString()));
    if (!fresh)
        return;
    if (!target.isEmpty())
        upsert(m_groups, m_groupCount, target, {from}, ms);
    if (!from.isEmpty())
        upsert(m_radios, m_radioCount, from, {target}, ms);
}

void SignalTab::toggleRecord()
{
    if (m_wav.isOpen()) {
        const QString path = m_wav.path();
        const bool some = m_wav.seconds() > 0;
        m_wav.close();
        m_record->setText(tr("● Record"));
        m_record->setToolTip(some ? tr("Saved to %1").arg(QDir::toNativeSeparators(path)) : tr("Nothing was heard, so nothing was saved"));
        return;
    }
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation) + QStringLiteral("/sdrint");
    QDir().mkpath(dir);
    const QString path = QStringLiteral("%1/%2 %3.wav").arg(dir, QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH-mm-ss")),
                                                            QString::number(m_radio->frequency(m_id) / 1e6, 'f', 4));
    if (!m_wav.open(path, radio::WideReceiver::kAudioRate))
        QMessageBox::warning(this, tr("Record"), tr("Could not write %1").arg(QDir::toNativeSeparators(path)));
    else
        m_record->setToolTip(tr("Recording to %1").arg(QDir::toNativeSeparators(path)));
}

} // namespace sdrint::ui
