// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Chooses the dongle of a signal, a receiver or the sweep. "Automatic" also
// says which one is in use at the moment.
#pragma once

#include "app_context.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QStandardItemModel>

namespace sdrint::ui {

class DonglePicker : public QComboBox {
    Q_OBJECT
public:
    explicit DonglePicker(AppContext* ctx, QWidget* parent = nullptr) : QComboBox(parent), m_ctx(ctx)
    {
        setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        setMinimumContentsLength(17);
        connect(this, &QComboBox::activated, this, [this](int i) {
            m_key.clear();   // the labels change
            emit picked(itemData(i).toString());
        });
    }

    // chosen: what the user picked (empty: automatic); inUse: what it runs on now.
    void refresh(const QString& chosen, const QString& inUse)
    {
        if (view()->isVisible())
            return;
        Engine* e = m_ctx->engine();
        const QList<device::DongleInfo> devs = e->controller->devices();
        struct Item {
            QString text, tip, id;
            bool ok;
        };
        QList<Item> items;
        QString now;
        bool known = chosen.isEmpty();
        for (const device::DongleInfo& d : devs) {
            const QString name = shortName(d);
            if (d.id == inUse)
                now = name;
            known = known || d.id == chosen;
            QString use = e->radio->deviceUse(d.id);
            if (use.isEmpty())
                use = e->arbiter->ownerOfDevice(d.id);
            const QString state = !d.openable ? tr("problem") : use.isEmpty() ? tr("free") : use;
            items.append({d.id == chosen ? name : QStringLiteral("%1 – %2").arg(name, state), QStringLiteral("%1\n%2").arg(d.displayName(), d.problem.isEmpty() ? state : d.problem),
                          d.id, d.openable});
        }
        items.prepend({now.isEmpty() || !chosen.isEmpty() ? tr("Automatic") : tr("Automatic: %1").arg(now), tr("Any dongle that is free"), QString(), true});
        if (!known)
            items.append({tr("%1 (not connected)").arg(chosen.section(QLatin1Char(':'), -1)), tr("Another one is used until it is back"), chosen, true});
        QString key = chosen;
        for (const Item& i : std::as_const(items))
            key += QLatin1Char('\n') + i.text + i.tip + (i.ok ? QLatin1Char('+') : QLatin1Char('-'));
        if (key == m_key)
            return;
        m_key = key;
        const QSignalBlocker block(this);
        clear();
        for (const Item& i : std::as_const(items)) {
            addItem(i.text, i.id);
            setItemData(count() - 1, i.tip, Qt::ToolTipRole);
            if (!i.ok)
                qobject_cast<QStandardItemModel*>(model())->item(count() - 1)->setEnabled(false);
        }
        setCurrentIndex(std::max(0, findData(chosen)));
        setToolTip(tr("Dongle: %1").arg(currentData(Qt::ToolTipRole).toString()));
        view()->setMinimumWidth(view()->sizeHintForColumn(0) + 24);
    }

signals:
    void picked(const QString& deviceId);

private:
    static QString shortName(const device::DongleInfo& d) { return d.serial.isEmpty() ? d.displayName() : QStringLiteral("SN %1").arg(d.serial); }
    AppContext* m_ctx;
    QString m_key;
};

} // namespace sdrint::ui
