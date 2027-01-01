// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include <QFont>
#include <QRegularExpression>
#include <QString>

namespace aimora::studio::themes {

[[nodiscard]] inline QString interfaceFontStyleSheet(QString styleSheet, const QFont& font) {
    const QString marker = QStringLiteral("\n/* aimora-interface-font */\n");
    const QRegularExpression ownedFontRule{
        QStringLiteral("\\n/\\* aimora-interface-font \\*/\\nQWidget \\{ font-size: "
                       "[0-9]+(?:\\.[0-9]+)?(?:pt|px); \\}")};
    styleSheet.remove(ownedFontRule);
    if (font.pointSizeF() > 0.0) {
        styleSheet +=
            marker +
            QStringLiteral("QWidget { font-size: %1pt; }").arg(font.pointSizeF(), 0, 'f', 3);
    } else if (font.pixelSize() > 0) {
        styleSheet += marker + QStringLiteral("QWidget { font-size: %1px; }").arg(font.pixelSize());
    }
    return styleSheet;
}

} // namespace aimora::studio::themes
