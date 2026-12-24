// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "radio_dialog.h"

#include "app_context.h"
#include "device/dongle_label.h"
#include "helpers.h"
#include "theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace sdrint::ui {

RadioDialog::RadioDialog(AppContext* ctx, QWidget* parent) : QDialog(parent)
{
    setWindowTitle(tr("Dongles"));
    setMinimumWidth(560);
    auto* v = new QVBoxLayout(this);
    Engine* e = ctx->engine();
    radio::RadioManager* r = e->radio;
    const auto cfg = r->config();
    const QList<device::DongleInfo> devs = e->controller->devices();
    const QHash<QString, QString> labels = device::dongleLabels(devs);

    auto* form = new QFormLayout;
    QHash<QString, QSpinBox*> ppm;
    if (devs.isEmpty())
        v->addWidget(new QLabel(tr("No dongle found.")));
    for (const device::DongleInfo& d : devs) {
        const QString use = r->deviceUse(d.id), owner = e->arbiter->ownerOfDevice(d.id);
        auto* box = new QVBoxLayout;
        auto* l = new QLabel(QStringLiteral("<b>%1</b><br><span style='color:%2'>%3</span>")
                                 .arg((d.serial.isEmpty() ? labels.value(d.id) : tr("%1 · SN %2").arg(labels.value(d.id), d.serial)).toHtmlEscaped(),
                                      theme().muted.name(),
                                      (!d.problem.isEmpty()   ? d.problem
                                       : !use.isEmpty()       ? tr("in use: %1").arg(use)
                                       : !owner.isEmpty()     ? tr("in use: %1").arg(owner)
                                                              : tr("free")).toHtmlEscaped()));
        l->setWordWrap(true);
        auto* s = new QSpinBox;
        s->setRange(-200, 200);
        s->setSuffix(tr(" ppm"));
        s->setValue(cfg.ppm.value(d.id, 0));
        s->setToolTip(tr("Frequency correction of this dongle"));
        ppm.insert(d.id, s);
        box->addWidget(l);
        form->addRow(box);
        form->addRow(tr("Frequency correction"), s);
    }
    auto* prefer = new QComboBox;
    prefer->addItem(tr("Any free one"), QString());
    for (const device::DongleInfo& d : devs) {
        prefer->addItem(labels.value(d.id), d.id);
        prefer->setItemData(prefer->count() - 1, d.displayName(), Qt::ToolTipRole);
    }
    prefer->setCurrentIndex(std::max(0, prefer->findData(cfg.deviceId)));
    form->addRow(tr("Use first"), prefer);

    auto* gain = new QComboBox;
    gain->addItem(tr("Automatic"), -1);
    for (int g : {0, 90, 144, 197, 254, 297, 338, 372, 402, 434, 480, 496})   // an R820T's steps, roughly
        gain->addItem(tr("%1 dB").arg(g / 10.0, 0, 'f', 1), g);
    gain->setCurrentIndex(std::max(0, gain->findData(cfg.gainTenths)));
    form->addRow(tr("Gain"), gain);
    auto* sq = new QSpinBox;
    sq->setRange(2, 40);
    sq->setSuffix(tr(" dB over noise"));
    sq->setValue(int(cfg.squelchDb));
    form->addRow(tr("Squelch of new tabs"), sq);
    auto* turns = new QSpinBox;
    turns->setRange(0, 600);
    turns->setSpecialValueText(tr("off"));
    turns->setSuffix(tr(" s each"));
    turns->setValue(e->settings.alternateSec);
    turns->setToolTip(tr("What shares a dongle, here or on a remote receiver, takes turns on it this long each: the Data tab's "
                         "receivers, and open frequencies too far apart for one dongle. An open frequency (Tuner, its tab) always "
                         "goes first: receivers on its dongle wait until it is closed. Off: what has the dongle keeps it."));
    form->addRow(tr("Take turns"), turns);
    v->addLayout(form);

    // dongles on other computers
    QTableWidget* remotes = nullptr;
    if (e->remotes) {
        v->addWidget(heading(tr("Remote receivers")));
        auto* about = mutedLabel(tr("Dongles on other computers: run remote-sdr there and add its name or IP address here. "
                                    "They are then used like the ones plugged in here."), this);
        about->setWordWrap(true);
        v->addWidget(about);
        remotes = new QTableWidget(0, 3, this);
        remotes->setHorizontalHeaderLabels({tr("Computer"), tr("Password"), tr("State")});
        remotes->verticalHeader()->hide();
        remotes->setSelectionBehavior(QAbstractItemView::SelectRows);
        remotes->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
        remotes->setColumnWidth(0, 170);
        remotes->setMinimumHeight(120);
        auto add = [this, remotes](const QString& address, const QString& password) {
            const int row = remotes->rowCount();
            remotes->insertRow(row);
            auto* a = new QLineEdit(address);
            a->setPlaceholderText(tr("192.168.1.20"));
            a->setToolTip(tr("Name or IP address; with :port if remote-sdr there does not use its usual one"));
            auto* p = new QLineEdit(password);
            p->setEchoMode(QLineEdit::Password);
            p->setPlaceholderText(tr("none"));
            a->setFrame(false);
            p->setFrame(false);
            remotes->setCellWidget(row, 0, a);
            remotes->setCellWidget(row, 1, p);
            auto* s = new QTableWidgetItem;
            s->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            remotes->setItem(row, 2, s);
            return a;
        };
        for (const AppSettings::Remote& x : std::as_const(e->settings.remotes))
            add(x.address, x.password);
        v->addWidget(remotes);
        auto* row = new QHBoxLayout;
        auto* plus = new QPushButton(tr("Add"), this);
        auto* minus = new QPushButton(tr("Remove"), this);
        plus->setAutoDefault(false);
        minus->setAutoDefault(false);
        row->addWidget(plus);
        row->addWidget(minus);
        row->addStretch();
        v->addLayout(row);
        connect(plus, &QPushButton::clicked, this, [remotes, add] {
            auto* a = add(QString(), QString());
            remotes->selectRow(remotes->rowCount() - 1);
            a->setFocus();
        });
        connect(minus, &QPushButton::clicked, this, [remotes] {
            if (remotes->currentRow() >= 0)
                remotes->removeRow(remotes->currentRow());
        });
        auto show = [e, remotes] {
            for (int i = 0; i < remotes->rowCount(); ++i) {
                const QString address = static_cast<QLineEdit*>(remotes->cellWidget(i, 0))->text().trimmed();
                const QString s = e->remotes->status(address);
                remotes->item(i, 2)->setText(s.isEmpty() ? tr("press OK to connect") : s);
                remotes->item(i, 2)->setToolTip(s);
            }
        };
        show();
        auto* t = new QTimer(this);
        connect(t, &QTimer::timeout, this, show);
        t->start(1000);
    }

    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    v->addWidget(bb);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(bb, &QDialogButtonBox::accepted, this, [this, ctx, e, r, prefer, gain, sq, turns, ppm, remotes] {
        e->settings.alternateSec = turns->value() > 0 ? std::max(5, turns->value()) : 0;
        if (remotes) {
            QList<AppSettings::Remote> l;
            for (int i = 0; i < remotes->rowCount(); ++i) {
                const QString address = static_cast<QLineEdit*>(remotes->cellWidget(i, 0))->text().trimmed();
                QString host;
                quint16 port = 0;
                if (address.isEmpty())
                    continue;
                if (!device::net::parseAddress(address, &host, &port)) {
                    QMessageBox::warning(this, tr("Remote receivers"), tr("\u201c%1\u201d is not a computer's name or IP address.").arg(address));
                    return;
                }
                l.append({address, static_cast<QLineEdit*>(remotes->cellWidget(i, 1))->text()});
            }
            e->settings.remotes = l;
        }
        ctx->settingsChanged();
        auto c = r->config();
        c.deviceId = prefer->currentData().toString();
        c.gainTenths = gain->currentData().toInt();
        c.squelchDb = sq->value();
        c.turnsSec = e->settings.alternateSec;
        for (auto it = ppm.cbegin(); it != ppm.cend(); ++it)
            c.ppm[it.key()] = it.value()->value();
        r->setConfig(c);
        accept();
    });
}

} // namespace sdrint::ui
