// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Chooses the dongles that verify what the sweep finds: one, or several.
#pragma once

#include "app_context.h"
#include "device/dongle_label.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QMenu>
#include <QToolButton>
#include <QWidgetAction>

namespace sdrint::ui {

class VerifyDongles : public QToolButton {
    Q_OBJECT
public:
    explicit VerifyDongles(AppContext* ctx, QWidget* parent = nullptr) : QToolButton(parent), m_ctx(ctx), m_menu(new QMenu(this))
    {
        setPopupMode(QToolButton::InstantPopup);
        setMenu(m_menu);
        setMinimumWidth(170);
        setToolTip(tr("The dongles that listen to what the sweep finds and work out what it is.\n"
                      "Automatic: the one that sweeps, if you picked it; otherwise all that are free."));
        connect(m_menu, &QMenu::aboutToShow, this, &VerifyDongles::fill);
    }

    void refresh()
    {
        const radio::RadioManager* r = m_ctx->engine()->radio;
        const QStringList chosen = r->chosenVerifyDevices();
        QString text = chosen.size() == 1 ? nameOf(chosen.first()) : chosen.size() > 1 ? tr("%1 dongles").arg(chosen.size()) : automatic();
        text += QStringLiteral("   ");   // room for the arrow
        if (this->text() != text)
            setText(text);
    }

private:
    QString automatic() const
    {
        return m_ctx->engine()->radio->chosenScanDevice().isEmpty() ? tr("Automatic (all free)") : tr("Automatic (same dongle)");
    }

    QString nameOf(const QString& id) const
    {
        const QList<device::DongleInfo> devs = m_ctx->engine()->controller->devices();
        const QHash<QString, QString> labels = device::dongleLabels(devs);
        if (labels.contains(id))
            return labels.value(id);
        return tr("%1 (not connected)").arg(id.section(QLatin1Char(':'), -1));
    }

    // check boxes, so the menu stays open while several are picked
    void fill()
    {
        m_menu->clear();
        m_boxes.clear();
        Engine* e = m_ctx->engine();
        const QStringList chosen = e->radio->chosenVerifyDevices();
        const QString scan = e->radio->chosenScanDevice();
        m_auto = add(automatic(), QString(), chosen.isEmpty(), true);
        QStringList ids;
        const QList<device::DongleInfo> devs = e->controller->devices();
        const QHash<QString, QString> labels = device::dongleLabels(devs);
        for (const device::DongleInfo& d : devs) {
            ids << d.id;
            if (d.id == scan)
                continue;   // it sweeps
            QString use = e->radio->deviceUse(d.id);
            if (use.isEmpty())
                use = e->arbiter->ownerOfDevice(d.id);
            m_boxes << add(QStringLiteral("%1 – %2").arg(labels.value(d.id), !d.openable ? tr("problem") : use.isEmpty() ? tr("free") : use), d.id,
                           chosen.contains(d.id), d.openable || chosen.contains(d.id));
        }
        for (const QString& id : chosen)
            if (!ids.contains(id))
                m_boxes << add(nameOf(id), id, true, true);
    }

    QCheckBox* add(const QString& text, const QString& id, bool on, bool enabled)
    {
        auto* box = new QWidget(m_menu);
        auto* h = new QHBoxLayout(box);
        h->setContentsMargins(10, 4, 16, 4);
        auto* c = new QCheckBox(text, box);
        c->setChecked(on);
        c->setEnabled(enabled);
        c->setProperty("dongle", id);
        h->addWidget(c);
        auto* a = new QWidgetAction(m_menu);
        a->setDefaultWidget(box);
        m_menu->addAction(a);
        connect(c, &QCheckBox::clicked, this, [this, c] {
            if (c == m_auto)
                for (QCheckBox* b : std::as_const(m_boxes))
                    b->setChecked(false);
            QStringList pick;
            for (QCheckBox* b : std::as_const(m_boxes))
                if (b->isChecked())
                    pick << b->property("dongle").toString();
            m_auto->setChecked(pick.isEmpty());
            m_ctx->engine()->radio->chooseVerifyDevices(pick);
            refresh();
        });
        return c;
    }

    AppContext* m_ctx;
    QMenu* m_menu;
    QCheckBox* m_auto = nullptr;
    QList<QCheckBox*> m_boxes;
};

} // namespace sdrint::ui
