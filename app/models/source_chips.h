// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// A row of toggle buttons, one per receiver (APRS, ADS-B, Meshtastic,
// MeshCore), coloured like the receiver. Used as a source filter.
#pragma once

#include <QHash>
#include <QStringList>
#include <QWidget>

class QToolButton;

namespace sdrint::ui {

class SourceChips : public QWidget {
    Q_OBJECT
public:
    explicit SourceChips(QWidget* parent = nullptr);

    QStringList selected() const;
    int sourceBits() const;            // EventFilter::Sources bits
    bool isSelected(const QString& source) const;

signals:
    void changed();

private:
    void restyle();
    QHash<QString, QToolButton*> m_buttons;
};

} // namespace sdrint::ui
