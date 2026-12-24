// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// "Heard in": the time window of the map, the Contacts and the packets. One
// setting for all of them: picking a time in one of these boxes changes the
// others too.
#pragma once

#include "app_context.h"
#include "widgets/map_view.h"

#include <QComboBox>

namespace sdrint::ui {

class WindowCombo : public QComboBox {
    Q_OBJECT
public:
    explicit WindowCombo(AppContext* ctx, QWidget* parent = nullptr) : QComboBox(parent), m_ctx(ctx)
    {
        setFocusPolicy(Qt::NoFocus);
        setToolTip(tr("Show what was heard in this time (the map, the contacts and the packets)"));
        const QList<QPair<int, QString>> windows{{1, tr("1 min")}, {5, tr("5 min")},   {15, tr("15 min")}, {60, tr("1 h")},
                                                 {360, tr("6 h")}, {1440, tr("24 h")}, {0, tr("All")}};
        for (const auto& [min, label] : windows)
            addItem(label, min);
        show(minutes());
        // activated: picking the same time again also brings back a cleared map
        connect(this, &QComboBox::activated, this, [this](int i) { MapModel::of(m_ctx)->setWindowMinutes(itemData(i).toInt()); });
        connect(MapModel::of(ctx), &MapModel::windowChanged, this, &WindowCombo::show);
    }
    int minutes() const { return m_ctx->settings().mapWindowMin; }

private:
    void show(int min)
    {
        int i = findData(min);
        if (i < 0) {
            addItem(tr("%1 min").arg(min), min);
            i = count() - 1;
        }
        const QSignalBlocker block(this);
        setCurrentIndex(i);
    }
    AppContext* m_ctx;
};

} // namespace sdrint::ui
