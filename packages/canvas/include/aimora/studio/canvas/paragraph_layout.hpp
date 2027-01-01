// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include "aimora/studio/canvas/math_annotation.hpp"

#include <QFontMetricsF>
#include <QPainter>
#include <QTextLayout>
#include <algorithm>

namespace aimora::studio::canvas {
inline QFont plotTextFont(const QString& family, qreal points, bool bold, bool italic) {
    QFont font{family};
    font.setPixelSize(std::max(1, qRound(points * 96.0 / 72.0)));
    font.setBold(bold);
    font.setItalic(italic);
    return font;
}

// Shared presentation layout; canonical content and width remain Julia-owned.
inline QRectF layoutParagraph(const QString& text,
                              const QFont& font,
                              qreal width,
                              const QPointF& origin,
                              QPainter* painter = nullptr) {
    const QFontMetricsF metrics{font};
    QRectF bounds;
    qreal baseline = 0;
    for (const auto& paragraph : text.split(QChar{'\n'})) {
        const auto parsed = parseMathAnnotation(paragraph, font);
        if (!parsed.error.isEmpty()) {
            return {};
        }
        if ((width == 0 && parsed.formats.isEmpty()) || paragraph.isEmpty()) {
            const auto lineBounds =
                metrics.boundingRect(parsed.display).translated(origin + QPointF{0, baseline});
            bounds = bounds.isNull() ? lineBounds : bounds.united(lineBounds);
            if (painter != nullptr) {
                painter->drawText(origin + QPointF{0, baseline}, parsed.display);
            }
            baseline += metrics.lineSpacing();
            continue;
        }
        QTextLayout layout{parsed.display, font};
        layout.setFormats(parsed.formats);
        QTextOption option;
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        layout.setTextOption(option);
        layout.beginLayout();
        while (true) {
            auto line = layout.createLine();
            if (!line.isValid()) {
                break;
            }
            line.setLineWidth(
                width > 0 ? width : metrics.horizontalAdvance(parsed.display) + metrics.height());
            line.setPosition(QPointF{0, baseline - line.ascent()});
            const auto lineBounds = line.naturalTextRect().translated(origin);
            bounds = bounds.isNull() ? lineBounds : bounds.united(lineBounds);
            baseline += metrics.lineSpacing();
        }
        layout.endLayout();
        if (painter != nullptr) {
            layout.draw(painter, origin);
        }
    }
    return bounds;
}
} // namespace aimora::studio::canvas
