// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "widgets/codec_card.h"

#include "app_context.h"
#include "helpers.h"
#include "theme.h"

#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

namespace sdrint::ui {

CodecCard::CodecCard(AppContext* ctx, QWidget* parent) : QFrame(parent), m_ctx(ctx)
{
    setProperty("card", true);
    codec::Codecs* c = ctx->engine()->codecs;
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(16, 12, 16, 14);
    auto* hh = new QHBoxLayout;
    hh->addWidget(heading(tr("AMBE+2"), this));
    hh->addWidget(mutedLabel(tr("voice of DMR, NXDN, dPMR, Yaesu Fusion and P25 Phase 2"), this));
    hh->addStretch();
    v->addLayout(hh);
    auto* why = new QLabel(tr("AMBE+2 may be covered by patents where you live, so sdrint does not include it. "
                              "It can download the decoder's source code and compile it on this computer, "
                              "or compile a copy you have. Check the patent situation where you live first. "
                              "P25 Phase 1, ProVoice and D-STAR voice need nothing."), this);
    why->setWordWrap(true);
    v->addWidget(why);
    auto* form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setHorizontalSpacing(14);
    form->setVerticalSpacing(8);
    v->addLayout(form);
    m_state = new QLabel(this);
    m_state->setWordWrap(true);
    m_state->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(tr("State"), m_state);
    m_url = new QLineEdit(c->url().toString(), this);
    m_url->setMinimumWidth(420);
    m_url->setPlaceholderText(QStringLiteral("https://…/ambe2.scl"));
    form->addRow(tr("Source from"), m_url);
    connect(m_url, &QLineEdit::editingFinished, this, [this, c] { c->setUrl(QUrl(m_url->text().trimmed())); });
    auto* bw = new QWidget(this);
    auto* bh = new QHBoxLayout(bw);
    bh->setContentsMargins(0, 0, 0, 0);
    m_download = new QPushButton(tr("Download and compile"), bw);
    m_download->setProperty("role", QStringLiteral("primary"));
    m_file = new QPushButton(tr("Compile from file…"), bw);
    m_remove = new QPushButton(tr("Remove"), bw);
    bh->addWidget(m_download);
    bh->addWidget(m_file);
    bh->addWidget(m_remove);
    bh->addStretch();
    form->addRow(QString(), bw);
    m_result = new QLabel(this);
    m_result->setWordWrap(true);
    m_result->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(QString(), m_result);

    connect(m_download, &QPushButton::clicked, this, [this, c] {
        c->setUrl(QUrl(m_url->text().trimmed()));
        m_result->setText(tr("Downloading…"));
        m_result->setStyleSheet(QString());
        c->download();
    });
    connect(c, &codec::Codecs::finished, this, [this](bool ok, const QString& msg) {
        m_result->setText(msg);
        m_result->setStyleSheet(QStringLiteral("color: %1").arg((ok ? theme().ok : theme().bad).name()));
    });
    connect(m_file, &QPushButton::clicked, this, [this, c] {
        const QString path = QFileDialog::getOpenFileName(this, tr("AMBE+2 source"), QDir::homePath(), tr("SCL source (*.scl);;All files (*)"));
        if (path.isEmpty())
            return;
        QString error;
        const bool ok = c->installFile(path, &error);
        m_result->setText(ok ? tr("AMBE+2 %1 was compiled.").arg(c->version()) : tr("It does not compile: %1").arg(error));
        m_result->setStyleSheet(QStringLiteral("color: %1").arg((ok ? theme().ok : theme().bad).name()));
    });
    connect(m_remove, &QPushButton::clicked, this, [this, c] {
        if (QMessageBox::question(this, tr("Remove AMBE+2"), tr("Remove the AMBE+2 decoder? Its voice will be silent again.")) != QMessageBox::Yes)
            return;
        c->remove();
        m_result->clear();
    });
    connect(c, &codec::Codecs::changed, this, &CodecCard::refresh);
    refresh();
}

void CodecCard::refresh()
{
    codec::Codecs* c = m_ctx->engine()->codecs;
    const ThemeColors& t = theme();
    QString text, color;
    if (c->installed()) {
        text = tr("Installed: version %1, compiled on this computer from %2").arg(c->version(), QDir::toNativeSeparators(codec::Codecs::sourcePath()));
        color = t.ok.name();
    } else {
        text = tr("Not installed: AMBE+2 voice is silent. Talkgroups, radio IDs and positions are shown anyway.");
        color = t.muted.name();
    }
    if (const QString p = c->problem(); !p.isEmpty()) {
        text += QStringLiteral("\n") + p;
        color = t.bad.name();
    }
    m_state->setText(text);
    m_state->setStyleSheet(QStringLiteral("color: %1").arg(color));
    m_download->setEnabled(!c->downloading());
    m_download->setText(c->downloading() ? tr("Downloading…") : c->installed() ? tr("Download again") : tr("Download and compile"));
    m_remove->setEnabled(c->installed());
}

} // namespace sdrint::ui
