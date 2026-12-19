// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "models/source_chips.h"

#include "core/event.h"
#include "helpers.h"
#include "theme.h"

#include <QHBoxLayout>
#include <QToolButton>

namespace sdrint::ui {

SourceChips::SourceChips(QWidget* parent) : QWidget(parent)
{
    auto* h = new QHBoxLayout(this);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(4);
    for (const QString& s : eventSourceIds()) {
        auto* b = new QToolButton(this);
        b->setText(sourceName(s));
        b->setCheckable(true);
        b->setChecked(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setToolTip(tr("Show or hide %1").arg(sourceName(s)));
        connect(b, &QToolButton::toggled, this, [this] {
            restyle();
            emit changed();
        });
        m_buttons.insert(s, b);
        h->addWidget(b);
    }
    connect(ThemeManager::instance(), &ThemeManager::changed, this, &SourceChips::restyle);
    restyle();
}

QStringList SourceChips::selected() const
{
    QStringList out;
    for (const QString& s : eventSourceIds())
        if (m_buttons.value(s)->isChecked())
            out << s;
    return out;
}

int SourceChips::sourceBits() const
{
    int bits = 0;
    for (const QString& s : selected())
        bits |= sourceBit(s);
    return bits;
}

bool SourceChips::isSelected(const QString& source) const
{
    QToolButton* b = m_buttons.value(source);
    return b ? b->isChecked() : true;
}

void SourceChips::restyle()
{
    const ThemeColors& t = theme();
    for (auto it = m_buttons.cbegin(); it != m_buttons.cend(); ++it) {
        const QColor c = t.source(it.key());
        QColor bg = c;
        bg.setAlpha(t.dark ? 46 : 34);
        const bool on = it.value()->isChecked();
        it.value()->setStyleSheet(
            on ? QStringLiteral("QToolButton { color: %1; background: %2; border: 1px solid %1; border-radius: 11px; "
                                "padding: 3px 10px; font-weight: 600; }")
                     .arg(c.name(), bg.name(QColor::HexArgb))
               : QStringLiteral("QToolButton { color: %1; background: transparent; border: 1px solid %2; "
                                "border-radius: 11px; padding: 3px 10px; }")
                     .arg(t.muted.name(), t.border.name()));
    }
}

} // namespace sdrint::ui
