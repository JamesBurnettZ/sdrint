// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "pages/hits_page.h"

#include "app_context.h"
#include "core/app_paths.h"
#include "helpers.h"
#include "models/hit_model.h"
#include "theme.h"
#include "widgets/dongle_picker.h"
#include "widgets/sweep_view.h"
#include "widgets/verify_dongles.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QShortcut>
#include <QSplitter>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>

namespace sdrint::ui {

namespace {
struct Band {
    const char* name;
    double lo, hi;   // MHz
};
const Band kBands[] = {
    {"VHF low (30–50)", 30, 50},           {"FM broadcast (88–108)", 88, 108},   {"Airband (118–137)", 118, 137},
    {"2 m amateur (144–148)", 144, 148},   {"VHF high (150–174)", 150, 174},     {"Marine VHF (156–162)", 156, 162.1},
    {"NOAA weather (162.4–162.55)", 162.3, 162.65}, {"1.25 m amateur (222–225)", 222, 225},
    {"Military air (225–400)", 225, 400},  {"70 cm amateur (430–450)", 430, 450}, {"UHF (450–470)", 450, 470},
    {"GMRS / FRS (462–468)", 462, 468},    {"UHF T-band (470–512)", 470, 512},   {"700 MHz public safety (769–775)", 769, 775},
    {"800 MHz (851–869)", 851, 869},       {"ISM 902–928", 902, 928},            {"Pagers 929–932", 929, 932},
};
} // namespace

HitsPage::HitsPage(AppContext* ctx, QWidget* parent) : QWidget(parent), m_ctx(ctx), m_radio(ctx->engine()->radio)
{
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(14, 12, 14, 8);
    v->setSpacing(8);

    // ---- one frequency
    auto* top = new QHBoxLayout;
    top->setSpacing(8);
    m_freq = new QLineEdit(this);
    m_freq->setPlaceholderText(tr("Frequency in MHz, e.g. 460.450"));
    m_freq->setClearButtonEnabled(true);
    m_freq->setMinimumWidth(190);
    m_freq->setMaximumWidth(340);
    QFont big = m_freq->font();
    big.setPointSizeF(big.pointSizeF() * 1.15);
    m_freq->setFont(big);
    m_mode = new QComboBox(this);
    m_mode->addItem(tr("Automatic"), -1);
    for (radio::Mode m : {radio::Mode::Nfm, radio::Mode::Wfm, radio::Mode::Am})
        m_mode->addItem(radio::modeLabel(m), int(m));
    m_mode->setToolTip(tr("How it is heard. What it is gets detected either way."));
    auto* open = new QPushButton(tr("Open"), this);
    open->setProperty("role", QStringLiteral("primary"));
    auto* dongles = new QPushButton(tr("Dongles…"), this);
    dongles->setToolTip(tr("Gain, frequency correction, squelch"));
    top->addWidget(m_freq);
    top->addWidget(m_mode);
    top->addWidget(open);
    top->addStretch();
    top->addWidget(dongles);
    v->addLayout(top);

    // ---- sweep
    auto* split = new QSplitter(Qt::Vertical, this);   // the sweep above, the list below
    split->setChildrenCollapsible(false);
    auto* card = new QFrame(split);
    card->setProperty("card", true);
    auto* cv = new QVBoxLayout(card);
    cv->setContentsMargins(12, 10, 12, 10);
    auto* row = new QHBoxLayout;
    row->setSpacing(8);
    m_band = new QComboBox(card);
    m_band->addItem(tr("Choose a band…"));
    for (const Band& b : kBands)
        m_band->addItem(QString::fromUtf8(b.name));
    row->addWidget(m_band);
    m_from = new QLineEdit(card);
    m_to = new QLineEdit(card);
    for (QLineEdit* e : {m_from, m_to}) {
        e->setMaximumWidth(90);
        e->setAlignment(Qt::AlignRight);
    }
    row->addWidget(m_from);
    row->addWidget(mutedLabel(QStringLiteral("–"), card));
    row->addWidget(m_to);
    row->addWidget(mutedLabel(tr("MHz"), card));
    row->addStretch();
    row->addWidget(mutedLabel(tr("Sweep with"), card));
    m_dongle = new DonglePicker(ctx, card);
    connect(m_dongle, &DonglePicker::picked, this, [this](const QString& id) {
        m_radio->chooseScanDevice(id);
        refresh();
    });
    row->addWidget(m_dongle);
    m_start = new QPushButton(card);
    row->addWidget(m_start);
    cv->addLayout(row);
    row = new QHBoxLayout;
    row->setSpacing(8);
    m_threshold = new QDoubleSpinBox(card);
    m_threshold->setRange(4, 40);
    m_threshold->setDecimals(0);
    m_threshold->setSuffix(tr(" dB"));
    m_threshold->setToolTip(tr("Find signals this far above the noise. Lower finds weaker ones, and more that are not real."));
    row->addWidget(mutedLabel(tr("Sensitivity"), card));
    row->addWidget(m_threshold);
    m_identSec = new QSpinBox(card);
    m_identSec->setRange(5, 120);
    m_identSec->setSuffix(tr(" s"));
    m_identSec->setToolTip(tr("What a pass finds is listened to this long, and up to three times longer if it looks like something. It is listed once a decoder has verified what it is."));
    row->addWidget(mutedLabel(tr("Check each for"), card));
    row->addWidget(m_identSec);
    m_continuous = new QCheckBox(tr("Keep sweeping"), card);
    row->addWidget(m_continuous);
    row->addStretch();
    row->addWidget(mutedLabel(tr("Verify with"), card));
    m_verify = new VerifyDongles(ctx, card);
    row->addWidget(m_verify);
    cv->addLayout(row);
    m_view = new SweepView(m_radio->hits(), card);
    m_view->setMinimumHeight(60);
    m_view->setToolTip(tr("Orange line: the sweep. Green boxes: signals being verified; the green ticks at the bottom wait for it. Click a signal to open it."));
    cv->addWidget(m_view, 1);
    auto* st = new QHBoxLayout;
    m_status = mutedLabel(QString(), card);
    m_progress = new QProgressBar(card);
    m_progress->setRange(0, 1000);
    m_progress->setTextVisible(false);
    m_progress->setFixedSize(180, 6);
    st->addWidget(m_status, 1);
    st->addWidget(m_progress);
    cv->addLayout(st);
    split->addWidget(card);
    auto* list = new QWidget(split);
    auto* lv = new QVBoxLayout(list);
    lv->setContentsMargins(0, 2, 0, 0);
    lv->setSpacing(8);

    // ---- the list
    auto* bar = new QHBoxLayout;
    bar->setSpacing(8);
    m_show = new QComboBox(this);
    m_show->addItems({tr("Verified"), tr("Control"), tr("New"), tr("Ignored")});   // as HitFilter::Show
    m_text = new QLineEdit(this);
    m_text->setPlaceholderText(tr("Filter…"));
    m_text->setClearButtonEnabled(true);
    m_text->setMaximumWidth(260);
    m_count = mutedLabel(QString(), this);
    auto* known = new QPushButton(tr("Mark all as known"), this);
    known->setToolTip(tr("From now on, only signals that turn up later count as new"));
    auto* noise = new QPushButton(tr("Learn my noise"), this);
    noise->setToolTip(tr("Sweeps once with the antenna unplugged: what is found then comes from the dongle or the computer and is ignored"));
    auto* clear = new QPushButton(tr("Clear"), this);
    clear->setToolTip(tr("Remove what sweeps found (not what you typed in, ignored or wrote a note on)"));
    bar->addWidget(m_show);
    bar->addWidget(m_text);
    bar->addWidget(m_count, 1);
    bar->addWidget(known);
    bar->addWidget(noise);
    bar->addWidget(clear);
    lv->addLayout(bar);

    m_model = new HitModel(m_radio->hits(), this);
    m_filter = new HitFilter(this);
    m_filter->setSourceModel(m_model);
    m_filter->setSortRole(HitModel::SortRole);
    m_table = new QTableView(this);
    m_table->setModel(m_filter);
    m_table->setToolTip(tr("Double-click a hit to open it"));
    m_table->setSortingEnabled(true);
    m_table->sortByColumn(HitModel::Frequency, Qt::AscendingOrder);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setEditTriggers(QAbstractItemView::EditKeyPressed);
    m_table->setAlternatingRowColors(true);
    m_table->setShowGrid(false);
    m_table->setWordWrap(false);
    m_table->setContextMenuPolicy(Qt::CustomContextMenu);
    m_table->verticalHeader()->hide();
    m_table->verticalHeader()->setDefaultSectionSize(m_table->fontMetrics().height() + 9);
    QHeaderView* hh = m_table->horizontalHeader();
    hh->setHighlightSections(false);
    hh->setStretchLastSection(true);
    const int cw = m_table->fontMetrics().horizontalAdvance(QLatin1Char('0'));
    const int widths[] = {13, 18, 13, 18, 7, 8, 7, 11, 13};
    for (int i = 0; i < int(std::size(widths)); ++i)
        m_table->setColumnWidth(i, cw * widths[i]);
    m_table->setMinimumHeight(80);
    lv->addWidget(m_table, 1);
    split->addWidget(list);
    split->setStretchFactor(0, 0);
    split->setStretchFactor(1, 1);
    split->handle(1)->setToolTip(tr("Drag to resize the sweep and the list"));
    const QString key = QStringLiteral("window/sweepSplit");
    if (!split->restoreState(AppPaths::settings()->value(key).toByteArray()))
        split->setSizes({230, 500});
    connect(split, &QSplitter::splitterMoved, this, [split, key] { AppPaths::settings()->setValue(key, split->saveState()); });
    v->addWidget(split, 1);

    // ---- what it does
    connect(open, &QPushButton::clicked, this, &HitsPage::openTyped);
    connect(m_freq, &QLineEdit::returnPressed, this, &HitsPage::openTyped);
    connect(dongles, &QPushButton::clicked, this, &HitsPage::openRadioSettings);
    connect(m_band, &QComboBox::activated, this, [this](int i) {
        if (i > 0)
            setRangeFields(kBands[i - 1].lo * 1e6, kBands[i - 1].hi * 1e6);
    });
    connect(m_start, &QPushButton::clicked, this, &HitsPage::startStop);
    connect(m_view, &SweepView::clicked, this, [this](double hz) {
        const radio::Hit* h = m_radio->hits()->at(hz, 1000);
        emit openSignal(h ? h->freqHz : hz, h ? h->mode : radio::guessMode(hz));
    });
    connect(m_show, &QComboBox::currentIndexChanged, this, [this](int i) { m_filter->setShow(HitFilter::Show(i)); refresh(); });
    connect(m_text, &QLineEdit::textChanged, this, [this](const QString& t) { m_filter->setText(t); refresh(); });
    connect(known, &QPushButton::clicked, m_radio->hits(), &radio::HitList::markAllKnown);
    connect(noise, &QPushButton::clicked, this, [this] {
        if (QMessageBox::information(this, tr("Learn my noise"),
                                     tr("Unplug the antenna from the dongle, then press OK. The range is swept once, and everything found "
                                        "is ignored from then on (see “Ignored” in the list)."),
                                     QMessageBox::Ok | QMessageBox::Cancel) == QMessageBox::Ok)
            startSweep(true);
    });
    connect(clear, &QPushButton::clicked, m_radio->hits(), &radio::HitList::clearFound);
    connect(m_table, &QTableView::doubleClicked, this, &HitsPage::activate);
    auto* enter = new QShortcut(QKeySequence(Qt::Key_Return), m_table);
    enter->setContext(Qt::WidgetShortcut);
    connect(enter, &QShortcut::activated, this, [this] { activate(m_table->currentIndex()); });
    connect(m_table, &QTableView::customContextMenuRequested, this, &HitsPage::contextMenu);
    connect(m_radio, &radio::RadioManager::changed, this, &HitsPage::refresh);
    connect(m_radio, &radio::RadioManager::chunk, m_view, &SweepView::add);
    connect(m_radio->hits(), &radio::HitList::changed, this, &HitsPage::refresh);
    auto* t = new QTimer(this);
    connect(t, &QTimer::timeout, this, [this] {
        if (!isVisible())
            return;
        refresh();
        m_model->refreshTimes();
    });
    t->start(500);

    const radio::SweepConfig c = m_radio->sweepConfig();
    m_threshold->setValue(c.thresholdDb);
    m_identSec->setValue(c.identifySec);
    m_continuous->setChecked(c.continuous);
    setRangeFields(c.ranges.value(0).first, c.ranges.value(0).second);

    refresh();
}

void HitsPage::setRangeFields(double lo, double hi)
{
    m_from->setText(QString::number(lo / 1e6, 'f', 3));
    m_to->setText(QString::number(hi / 1e6, 'f', 3));
    m_view->setRange(lo, hi);
}

void HitsPage::message(const QString& text, bool bad)
{
    m_status->setText(text);
    m_status->setStyleSheet(bad ? QStringLiteral("color: %1").arg(theme().bad.name()) : QString());
}

void HitsPage::openTyped()
{
    const double hz = radio::parseFrequency(m_freq->text());
    if (hz <= 0) {
        message(tr("Enter a frequency from 24 to 1766 MHz."), true);
        return;
    }
    const int m = m_mode->currentData().toInt();
    emit openSignal(hz, m < 0 ? radio::guessMode(hz) : radio::Mode(m));
    m_freq->clear();
}

void HitsPage::startStop()
{
    if (m_radio->sweepWanted())
        m_radio->stopSweep();
    else
        startSweep(false);
    refresh();
}

void HitsPage::startSweep(bool learn)
{
    radio::SweepConfig c;
    const double lo = radio::parseFrequency(m_from->text()), hi = radio::parseFrequency(m_to->text());
    if (lo <= 0 || hi <= 0) {
        message(tr("The range must lie within 24 to 1766 MHz."), true);
        return;
    }
    c.ranges = {{std::min(lo, hi), std::max(lo, hi)}};
    c.thresholdDb = m_threshold->value();
    c.identifySec = m_identSec->value();
    c.continuous = m_continuous->isChecked();
    c.learn = learn;
    m_view->setRange(lo, hi);
    QString err;
    if (!m_radio->startSweep(c, &err))
        message(err, true);
}

void HitsPage::refresh()
{
    const bool on = m_radio->sweepWanted();
    m_dongle->refresh(m_radio->chosenScanDevice(), on ? m_radio->sweepScanner() : QString());
    m_verify->refresh();
    m_start->setText(on ? tr("Stop sweep") : tr("Start sweep"));
    setStyleProperty(m_start, "role", on ? QStringLiteral("danger") : QStringLiteral("primary"));
    m_progress->setVisible(on);
    m_view->setVerifying(on, m_radio->sweepChecks(), m_radio->sweepQueue());
    if (on) {
        const auto range = m_radio->sweepConfig().ranges.value(0);
        m_view->setRange(range.first, range.second);
        m_progress->setValue(int(m_radio->sweepProgress() * 1000));
        QString text = m_radio->sweepText().toHtmlEscaped();
        if (const QString v = m_radio->verifyText().toHtmlEscaped(); !v.isEmpty())
            text.replace(v, QStringLiteral("<b style='color:%1'>%2</b>").arg(theme().verify.name(), v));
        message(text, false);
    } else if (m_status->styleSheet().isEmpty()) {
        m_status->setText(m_radio->sweepPasses() > 0 ? tr("Sweep stopped after %n pass(es).", nullptr, m_radio->sweepPasses()) : QString());
    }
    int open = 0;
    for (const radio::Hit& h : m_radio->hits()->hits())
        open += !h.listed() && !h.ignored;
    m_count->setText(tr("%n listed", nullptr, m_filter->rowCount()) + (open ? tr(" · %1 not verified yet").arg(open) : QString()));
}

void HitsPage::activate(const QModelIndex& ix)
{
    if (!ix.isValid())
        return;
    if (ix.column() == HitModel::Note && (m_filter->flags(ix) & Qt::ItemIsEditable)) {
        m_table->edit(ix);
        return;
    }
    const radio::Hit h = m_model->hitAt(m_filter->mapToSource(ix).row());
    if (!h.service.isEmpty())
        emit openService(h.service);
    else
        emit openSignal(h.freqHz, h.mode);
}

void HitsPage::contextMenu(const QPoint& pos)
{
    const QModelIndex ix = m_table->indexAt(pos);
    if (!ix.isValid())
        return;
    QList<radio::Hit> sel;
    for (const QModelIndex& i : m_table->selectionModel()->selectedRows())
        sel.append(m_model->hitAt(m_filter->mapToSource(i).row()));
    const radio::Hit h = m_model->hitAt(m_filter->mapToSource(ix).row());
    QMenu menu(this);
    menu.addAction(tr("Open"), this, [this, ix] { activate(ix.siblingAtColumn(0)); });
    menu.addAction(tr("Copy frequency"), this, [h] { QApplication::clipboard()->setText(QString::number(h.freqHz / 1e6, 'f', 4)); });
    if (h.service.isEmpty()) {
        menu.addSeparator();
        menu.addAction(tr("Write a note"), this, [this, ix] { m_table->edit(ix.siblingAtColumn(HitModel::Note)); });
        if (h.channel != decode::ChannelUse::Control)
            menu.addAction(h.markedControl ? tr("Not a control frequency") : tr("Mark as control"), this, [this, sel, on = !h.markedControl] {
                for (const radio::Hit& x : sel)
                    if (x.service.isEmpty())
                        m_radio->hits()->markControl(x.id, on);
            });
        menu.addAction(h.ignored ? tr("Stop ignoring") : tr("Ignore"), this, [this, sel, on = !h.ignored] {
            for (const radio::Hit& x : sel)
                if (x.service.isEmpty())
                    m_radio->hits()->setIgnored(x.id, on);
        });
        menu.addAction(tr("Remove"), this, [this, sel] {
            for (const radio::Hit& x : sel)
                m_radio->hits()->remove(x.id);
        });
    }
    menu.exec(m_table->viewport()->mapToGlobal(pos));
}

} // namespace sdrint::ui
