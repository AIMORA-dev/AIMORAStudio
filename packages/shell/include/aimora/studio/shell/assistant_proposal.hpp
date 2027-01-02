// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QString>
#include <cmath>

namespace aimora::studio::shell {
inline QString proposalVersion() {
    return QStringLiteral("aimora-review-v1");
}

// Only positional data. No user-supplied method names, paths, IDs or scripts.
inline QJsonArray parseProposal(const QByteArray& bytes, const QString& nonce, bool load) {
    if (bytes.size() > 4096 || nonce.isEmpty())
        return {};
    const auto row = QJsonDocument::fromJson(bytes).array();
    if (row.size() != (load ? 5 : 7) || row.at(0).toString() != proposalVersion() ||
        row.at(1).toString() != nonce)
        return {};
    const auto kind = row.at(2).toString();
    if (load) {
        const QRegularExpression decimal{QStringLiteral("\\A-?[0-9]{1,12}(?:\\.[0-9]{1,9})?\\z")};
        if (kind != QStringLiteral("demand") ||
            !decimal.match(row.at(3).toString()).hasMatch() ||
            row.at(3).toString().startsWith(QLatin1Char('-')) ||
            !decimal.match(row.at(4).toString()).hasMatch())
            return {};
        return row;
    }
    if (kind != QStringLiteral("line") && kind != QStringLiteral("rectangle"))
        return {};
    for (int i = 3; i < 7; ++i) {
        const auto n = row.at(i).toDouble();
        if (!row.at(i).isDouble() || !std::isfinite(n) || std::abs(n) > 1000000 ||
            std::trunc(n) != n)
            return {};
    }
    const bool sameX = row.at(3) == row.at(5);
    const bool sameY = row.at(4) == row.at(6);
    if ((sameX && sameY) || (kind == QStringLiteral("rectangle") && (sameX || sameY)))
        return {};
    return row;
}
} // namespace aimora::studio::shell
