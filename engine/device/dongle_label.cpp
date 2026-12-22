// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "device/dongle_label.h"

#include <QRegularExpression>
#include <algorithm>

namespace sdrint::device {

namespace {

// Product strings that only name the chip, as generic dongles report.
bool chipOnly(const QString& s)
{
    static const QRegularExpression re(QStringLiteral("^(RTL ?28\\d\\d\\w*|RTL2832U.*|Generic RTL2832U.*|USB ?2\\.0.*)$"),
                                       QRegularExpression::CaseInsensitiveOption);
    return s.isEmpty() || re.match(s).hasMatch();
}

} // namespace

QString dongleBrand(const DongleInfo& d)
{
    QString product = d.product.trimmed();
    if (!d.host.isEmpty() && product.endsWith(QStringLiteral(" on ") + d.host))
        product.chop(d.host.size() + 4);
    const QString maker = d.manufacturer.trimmed();
    QString brand;
    if (maker.contains(QStringLiteral("RTLSDRBlog"), Qt::CaseInsensitive) || product.startsWith(QStringLiteral("Blog V"), Qt::CaseInsensitive))
        brand = product.startsWith(QStringLiteral("RTL"), Qt::CaseInsensitive) ? product : QStringLiteral("RTL-SDR %1").arg(product.isEmpty() ? QStringLiteral("Blog") : product);
    else if (!chipOnly(product))
        brand = product;
    else if (!d.supported && !d.name.isEmpty())
        brand = d.name;   // a HackRF, an Airspy, ...
    else if (!d.name.isEmpty() && !chipOnly(d.name))
        brand = d.name;   // a known TV stick
    else
        brand = QStringLiteral("RTL-SDR");
    return brand;
}

QHash<QString, QString> dongleLabels(const QList<DongleInfo>& devices)
{
    QHash<QString, QList<const DongleInfo*>> groups;
    QHash<QString, QString> brands;
    for (const DongleInfo& d : devices) {
        QString b = dongleBrand(d);
        if (!d.host.isEmpty())
            b += QStringLiteral(" (%1)").arg(d.host);
        brands.insert(d.id, b);
        groups[b].append(&d);
    }
    QHash<QString, QString> out;
    for (auto it = groups.begin(); it != groups.end(); ++it) {
        QList<const DongleInfo*>& g = it.value();
        if (g.size() == 1) {
            out.insert(g.first()->id, it.key());
            continue;
        }
        std::stable_sort(g.begin(), g.end(), [](const DongleInfo* a, const DongleInfo* b) {
            return a->serial != b->serial ? a->serial < b->serial : a->id < b->id;
        });
        for (int i = 0; i < g.size(); ++i)
            out.insert(g[i]->id, QStringLiteral("%1 #%2").arg(it.key()).arg(i + 1));
    }
    return out;
}

} // namespace sdrint::device
