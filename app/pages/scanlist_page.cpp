// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "pages/scanlist_page.h"

#include "app_context.h"
#include "helpers.h"
#include "models/scan_model.h"
#include "theme.h"
#include "widgets/scan_bar.h"
#include "widgets/dongle_picker.h"

#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QShortcut>
#include <QSpinBox>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace sdrint::ui {

ScanlistPage::ScanlistPage(AppContext* ctx, QWidget* parent) : QWidget(parent), m_radio(ctx->engine()->radio)
{
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(14, 12, 14, 8);
    v->setSpacing(8);

    // ---- adding
    auto* row = new QHBoxLayout;
    row->setSpacing(8);
    m_freq = new QLineEdit(this);
    m_freq->setPlaceholderText(tr("MHz: 462.5625 or 462.55-462.725"));
    m_freq->setToolTip(tr("One frequency, or a range with a dash between its ends"));
    m_freq->setClearButtonEnabled(true);
    m_freq->setMinimumWidth(170);
    m_name = new QLineEdit(this);
    m_name->setPlaceholderText(tr("Name (optional)"));
    m_name->setMaxLength(200);
    m_name->setMinimumWidth(100);
    m_mode = new QComboBox(this);
    m_mode->addItem(tr("Automatic"), -1);
    for (radio::Mode m : {radio::Mode::Nfm, radio::Mode::Wfm, radio::Mode::Am})
        m_mode->addItem(radio::modeLabel(m), int(m));
    m_mode->setToolTip(tr("How it is heard. Automatic: what is usual on that frequency."));
    m_step = new QComboBox(this);
    m_step->addItem(tr("Automatic step"), 0.0);
    for (const double k : {2.5, 5.0, 6.25, 10.0, 12.5, 15.0, 20.0, 25.0, 50.0, 100.0, 200.0})
        m_step->addItem(tr("%1 kHz").arg(k), k * 1000);
    m_step->setToolTip(tr("Between the channels of a range. Automatic: what is usual on that band."));
    auto* add = new QPushButton(tr("Add"), this);
    add->setProperty("role", QStringLiteral("primary"));
    row->addWidget(m_freq, 3);
    row->addWidget(m_name, 2);
    row->addWidget(m_mode);
    row->addWidget(m_step);
    row->addWidget(add);
    v->addLayout(row);
    row = new QHBoxLayout;
    row->setSpacing(8);
    row->addWidget(mutedLabel(tr("Add all of"), this));
    const struct {
        radio::ScanPreset preset;
        QString name, tip;
    } presets[] = {
        {radio::ScanPreset::Frs, tr("FRS"), tr("The 22 FRS channels")},
        {radio::ScanPreset::Gmrs, tr("GMRS"), tr("The 22 GMRS channels, with what the repeaters send (15 to 22). They are the same frequencies as FRS.")},
        {radio::ScanPreset::GmrsInput, tr("GMRS Input"), tr("The 8 frequencies on which radios send to GMRS repeaters (467.550 to 467.725)")},
        {radio::ScanPreset::Cb, tr("CB"), tr("The 40 CB channels, AM (needs an antenna for 27 MHz)")},
    };
    for (const auto& p : presets) {
        auto* b = new QPushButton(p.name, this);
        b->setToolTip(p.tip);
        connect(b, &QPushButton::clicked, this, [this, preset = p.preset, name = p.name] { addPreset(preset, name); });
        row->addWidget(b);
    }
    m_message = mutedLabel(QString(), this);
    m_message->setWordWrap(true);
    row->addWidget(m_message, 1);
    v->addLayout(row);

    // ---- the scan
    auto* card = new QFrame(this);
    card->setProperty("card", true);
    auto* cv = new QVBoxLayout(card);
    cv->setContentsMargins(12, 10, 12, 10);
    row = new QHBoxLayout;
    row->setSpacing(8);
    m_big = new QLabel(card);
    QFont big = m_big->font();
    big.setPointSizeF(big.pointSizeF() * 1.7);
    big.setBold(true);
    m_big->setFont(big);
    m_big->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_hold = new QPushButton(tr("Hold"), card);
    m_hold->setCheckable(true);
    m_hold->setToolTip(tr("Stay on this frequency"));
    m_skip = new QPushButton(tr("Skip"), card);
    m_skip->setToolTip(tr("Go on, and pass over this frequency until the scan is started again. To leave one out for good, untick it."));
    m_open = new QPushButton(tr("Open"), card);
    m_open->setToolTip(tr("Open this frequency in a tab of its own"));
    m_start = new QPushButton(card);
    row->addWidget(m_big, 1);
    row->addWidget(m_hold);
    row->addWidget(m_skip);
    row->addWidget(m_open);
    row->addWidget(m_start);
    cv->addLayout(row);
    m_state = mutedLabel(QString(), card);
    m_state->setWordWrap(true);
    cv->addWidget(m_state);
    cv->addWidget(new ScanBar(m_radio, card));
    row = new QHBoxLayout;
    row->setSpacing(8);
    m_squelch = new QSpinBox(card);
    m_squelch->setRange(4, 40);
    m_squelch->setSuffix(tr(" dB"));
    m_squelch->setToolTip(tr("Stops at signals this far above the noise. Raise it if the scan stops where nobody talks."));
    m_resume = new QSpinBox(card);
    m_resume->setRange(0, 60);
    m_resume->setSuffix(tr(" s"));
    m_resume->setToolTip(tr("How long it waits for a reply when a transmission is over"));
    row->addWidget(mutedLabel(tr("Squelch"), card));
    row->addWidget(m_squelch);
    row->addWidget(mutedLabel(tr("Go on after"), card));
    row->addWidget(m_resume);
    row->addStretch();
    row->addWidget(mutedLabel(tr("Scan with"), card));
    m_dongle = new DonglePicker(ctx, card);
    row->addWidget(m_dongle);
    cv->addLayout(row);
    v->addWidget(card);

    // ---- the list
    row = new QHBoxLayout;
    row->setSpacing(8);
    m_count = mutedLabel(QString(), this);
    auto* all = new QPushButton(tr("Tick all"), this);
    auto* none = new QPushButton(tr("Untick all"), this);
    auto* del = new QPushButton(tr("Remove"), this);
    del->setToolTip(tr("Remove the selected lines (Del)"));
    auto* clear = new QPushButton(tr("Clear list"), this);
    row->addWidget(m_count, 1);
    row->addWidget(all);
    row->addWidget(none);
    row->addWidget(del);
    row->addWidget(clear);
    v->addLayout(row);
    m_model = new ScanModel(m_radio, this);
    m_sort = new ScanSort(this);
    m_sort->setSourceModel(m_model);
    m_sort->setSortRole(ScanModel::SortRole);
    m_table = new QTableView(this);
    m_table->setModel(m_sort);
    m_table->setToolTip(tr("Ticked lines are scanned. Double-click a frequency to open it, or a name to change it."));
    m_table->setSortingEnabled(true);
    m_table->sortByColumn(ScanModel::Frequency, Qt::AscendingOrder);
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
    hh->setSectionResizeMode(ScanModel::Name, QHeaderView::Stretch);
    const int cw = m_table->fontMetrics().horizontalAdvance(QLatin1Char('0'));
    m_table->setColumnWidth(ScanModel::Frequency, cw * 27);
    m_table->setColumnWidth(ScanModel::ModeCol, cw * 9);
    m_table->setColumnWidth(ScanModel::Step, cw * 25);
    m_table->setColumnWidth(ScanModel::LastHeard, cw * 25);
    m_table->setColumnWidth(ScanModel::Times, cw * 8);
    v->addWidget(m_table, 1);

    // ---- what it does
    const radio::ScanConfig cfg = m_radio->scanConfig();
    m_squelch->setValue(int(cfg.squelchDb));
    m_resume->setValue(cfg.resumeSec);
    auto config = [this] {
        radio::ScanConfig c;
        c.squelchDb = m_squelch->value();
        c.resumeSec = m_resume->value();
        m_radio->setScanConfig(c);
    };
    connect(m_squelch, &QSpinBox::valueChanged, this, config);
    connect(m_resume, &QSpinBox::valueChanged, this, config);
    connect(add, &QPushButton::clicked, this, &ScanlistPage::addTyped);
    connect(m_freq, &QLineEdit::returnPressed, this, &ScanlistPage::addTyped);
    connect(m_name, &QLineEdit::returnPressed, this, &ScanlistPage::addTyped);
    connect(m_start, &QPushButton::clicked, this, &ScanlistPage::startStop);
    connect(m_hold, &QPushButton::clicked, m_radio, &radio::RadioManager::holdScan);
    connect(m_skip, &QPushButton::clicked, m_radio, &radio::RadioManager::skipScan);
    connect(m_open, &QPushButton::clicked, this, [this] {
        if (const auto st = m_radio->scanStatus(); st.freqHz > 0)
            emit openSignal(st.freqHz, st.mode);
    });
    connect(m_dongle, &DonglePicker::picked, this, [this](const QString& id) {
        m_radio->chooseScanlistDevice(id);
        refresh();
    });
    auto tick = [this](bool on) {
        QList<int> rows;
        for (int i = 0; i < m_model->rowCount(); ++i)
            rows << i;
        change(rows, [on](radio::ScanEntry& e) { e.on = on; });
    };
    connect(all, &QPushButton::clicked, this, [tick] { tick(true); });
    connect(none, &QPushButton::clicked, this, [tick] { tick(false); });
    connect(del, &QPushButton::clicked, this, [this] { remove(selectedRows()); });
    connect(clear, &QPushButton::clicked, this, [this] {
        if (m_model->rowCount() > 0
            && QMessageBox::question(this, tr("Clear list"), tr("Remove all %n line(s) from the scanlist?", nullptr, m_model->rowCount())) == QMessageBox::Yes)
            m_radio->setScanlist({});
    });
    auto* delKey = new QShortcut(QKeySequence(QKeySequence::Delete), m_table);
    delKey->setContext(Qt::WidgetShortcut);
    connect(delKey, &QShortcut::activated, this, [this] { remove(selectedRows()); });
    connect(m_table, &QTableView::doubleClicked, this, &ScanlistPage::activate);
    connect(m_table, &QTableView::customContextMenuRequested, this, &ScanlistPage::contextMenu);
    connect(m_radio, &radio::RadioManager::changed, this, &ScanlistPage::refresh);
    connect(m_radio, &radio::RadioManager::scanlistChanged, this, &ScanlistPage::refresh);
    auto* t = new QTimer(this);
    connect(t, &QTimer::timeout, this, [this] {
        if (!isVisible())
            return;
        refresh();
        m_model->refreshTimes();
    });
    t->start(500);
    refresh();
}

void ScanlistPage::showEvent(QShowEvent* e)
{
    QWidget::showEvent(e);
    m_radio->hearScan();
    refresh();
}

void ScanlistPage::message(const QString& text, bool bad)
{
    m_message->setText(text);
    setStyleSheetIfChanged(m_message, bad ? QStringLiteral("color: %1").arg(theme().bad.name()) : QString());
}

void ScanlistPage::addTyped()
{
    radio::ScanEntry e;
    if (!radio::parseScanRange(m_freq->text(), &e.loHz, &e.hiHz)) {
        message(tr("Enter a frequency from 24 to 1766 MHz, or a range such as 462.55-462.725."), true);
        return;
    }
    const int m = m_mode->currentData().toInt();
    e.mode = m < 0 ? radio::guessMode(e.loHz) : radio::Mode(m);
    e.name = m_name->text().trimmed();
    if (e.isRange()) {
        e.stepHz = m_step->currentData().toDouble();
        if (e.stepHz <= 0)
            e.stepHz = radio::defaultScanStep(e.loHz, e.mode);
        if (!e.valid()) {
            message(tr("That would be %1 channels; %2 at most can be scanned. Pick a wider step or a smaller range.").arg(e.channels()).arg(radio::kMaxScanChannels), true);
            return;
        }
    }
    QList<radio::ScanEntry> list = m_radio->scanlist();
    const int added = radio::addToScanlist(list, {e});
    m_radio->setScanlist(list);
    message(added ? (e.isRange() ? tr("Added %n channel(s).", nullptr, e.channels()) : tr("Added.")) : tr("That is on the list already."));
    m_freq->clear();
    m_name->clear();
    m_freq->setFocus();
}

void ScanlistPage::addPreset(radio::ScanPreset p, const QString& name)
{
    const QList<radio::ScanEntry> more = radio::scanPreset(p);
    QList<radio::ScanEntry> list = m_radio->scanlist();
    const int added = radio::addToScanlist(list, more), there = int(more.size()) - added;
    m_radio->setScanlist(list);
    message(there == 0 ? tr("%1: %2 channels added.").arg(name).arg(added)
            : added == 0 ? tr("%1: all %2 frequencies are on the list already.").arg(name).arg(there)
                         : tr("%1: %2 channels added, %3 were on the list already.").arg(name).arg(added).arg(there));
}

void ScanlistPage::startStop()
{
    message(QString());
    QString err;
    if (m_radio->scanWanted())
        m_radio->stopScan();
    else if (!m_radio->startScan(&err))
        message(err, true);
    refresh();
}

void ScanlistPage::refresh()
{
    const radio::RadioManager::ScanStatus st = m_radio->scanStatus();
    const bool stopped = st.freqHz > 0;
    m_start->setText(st.on ? tr("Stop scan") : tr("Start scan"));
    setStyleProperty(m_start, "role", st.on ? QStringLiteral("danger") : QStringLiteral("primary"));
    for (QPushButton* b : {m_hold, m_skip, m_open})
        b->setEnabled(stopped);
    m_hold->setChecked(m_radio->scanHeld());
    m_dongle->refresh(m_radio->chosenScanlistDevice(), st.device);
    m_model->setPlaying(st.freqHz);
    QString big = st.on ? tr("Scanning…") : tr("Not scanning"), text = st.text;
    if (st.on && !st.running)
        big = tr("Waiting");
    if (stopped) {
        big = tr("%1 MHz").arg(QString::number(st.freqHz / 1e6, 'f', 4));
        // its own line before the range it lies in
        const radio::ScanEntry* of = nullptr;
        for (const radio::ScanEntry& e : m_radio->scanlist())
            if (e.on && e.covers(st.freqHz) && (!of || (of->isRange() && !e.isRange())))
                of = &e;
        if (of && !of->name.isEmpty())
            big += QStringLiteral(" · ") + of->name;
        QStringList parts{text, radio::modeLabel(st.mode)};
        if (!st.protocol.isEmpty())
            parts << st.protocol;
        if (st.open)
            parts << tr("%1 dB").arg(st.snrDb, 0, 'f', 0);
        text = parts.join(QStringLiteral(" · "));
    }
    if (st.on && m_radio->scanSkipped() > 0)
        text += tr(" · %1 skipped").arg(m_radio->scanSkipped());
    if (!st.on)
        text = tr("Goes over the ticked lines and stops where somebody talks.");
    m_big->setText(big);
    m_state->setText(text);
    setStyleSheetIfChanged(m_big, st.open ? QStringLiteral("color: %1").arg(theme().ok.name()) : QString());
    int on = 0;
    for (const radio::ScanEntry& e : m_radio->scanlist())
        on += e.on;
    m_count->setText(m_model->rowCount() ? tr("%1 of %2 lines ticked").arg(on).arg(m_model->rowCount())
                                         : tr("Nothing here yet: type in a frequency or a range, or add one of the lists."));
}

QList<int> ScanlistPage::selectedRows() const
{
    QList<int> rows;
    for (const QModelIndex& i : m_table->selectionModel()->selectedRows())
        rows << m_sort->mapToSource(i).row();
    std::sort(rows.begin(), rows.end());
    return rows;
}

void ScanlistPage::change(const QList<int>& rows, const std::function<void(radio::ScanEntry&)>& f)
{
    QList<radio::ScanEntry> list = m_radio->scanlist();
    for (const int r : rows)
        if (r < list.size())
            f(list[r]);
    m_radio->setScanlist(list);
}

void ScanlistPage::remove(QList<int> rows)
{
    if (rows.isEmpty())
        return;
    QList<radio::ScanEntry> list = m_radio->scanlist();
    for (auto it = rows.crbegin(); it != rows.crend(); ++it)
        list.removeAt(*it);
    m_radio->setScanlist(list);
}

void ScanlistPage::activate(const QModelIndex& ix)
{
    if (!ix.isValid())
        return;
    if (ix.column() == ScanModel::Name) {
        m_table->edit(ix);
        return;
    }
    const radio::ScanEntry e = m_model->entryAt(m_sort->mapToSource(ix).row());
    if (!e.isRange())
        emit openSignal(e.loHz, e.mode);
    else if (e.lastHz > 0)
        emit openSignal(e.lastHz, e.mode);   // where something was heard in it
}

void ScanlistPage::contextMenu(const QPoint& pos)
{
    const QModelIndex ix = m_table->indexAt(pos);
    if (!ix.isValid())
        return;
    const QList<int> rows = selectedRows();
    const radio::ScanEntry e = m_model->entryAt(m_sort->mapToSource(ix).row());
    QMenu menu(this);
    const double hz = e.isRange() ? e.lastHz : e.loHz;
    QAction* open = menu.addAction(e.isRange() && hz > 0 ? tr("Open %1, last heard").arg(hz / 1e6, 0, 'f', 4) : tr("Open"), this,
                                   [this, ix] { activate(ix.siblingAtColumn(ScanModel::Frequency)); });
    open->setEnabled(hz > 0);
    menu.addAction(tr("Copy frequency"), this, [ix] { QApplication::clipboard()->setText(ix.siblingAtColumn(ScanModel::Frequency).data().toString()); });
    menu.addSeparator();
    menu.addAction(tr("Change the name"), this, [this, ix] { m_table->edit(ix.siblingAtColumn(ScanModel::Name)); });
    QMenu* mode = menu.addMenu(tr("Mode"));
    for (radio::Mode m : {radio::Mode::Nfm, radio::Mode::Wfm, radio::Mode::Am})
        mode->addAction(radio::modeLabel(m), this, [this, rows, m] { change(rows, [m](radio::ScanEntry& x) { x.mode = m; }); });
    menu.addAction(e.on ? tr("Untick") : tr("Tick"), this, [this, rows, on = !e.on] { change(rows, [on](radio::ScanEntry& x) { x.on = on; }); });
    menu.addAction(tr("Scan only this"), this, [this, rows] {
        QList<radio::ScanEntry> list = m_radio->scanlist();
        for (int i = 0; i < list.size(); ++i)
            list[i].on = rows.contains(i);
        m_radio->setScanlist(list);
    });
    menu.addSeparator();
    menu.addAction(tr("Remove"), this, [this, rows] { remove(rows); });
    menu.exec(m_table->viewport()->mapToGlobal(pos));
}

} // namespace sdrint::ui
