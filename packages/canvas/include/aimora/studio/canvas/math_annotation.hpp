// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <QHash>
#include <QTextCharFormat>
#include <QTextLayout>

namespace aimora::studio::canvas {
struct MathAnnotation final {
    QString display;
    QList<QTextLayout::FormatRange> formats;
    QString error;
};

// Presentation-only inline TeX subset. Never evaluates source or loads files.
inline MathAnnotation parseMathAnnotation(const QString& source, const QFont& font) {
    MathAnnotation result;
    if (source.size() > 65536) {
        result.error = QStringLiteral("Annotation source exceeds the display budget.");
        return result;
    }
    const QHash<QString, ushort> symbols{{QStringLiteral("alpha"), 0x03b1},
                                         {QStringLiteral("beta"), 0x03b2},
                                         {QStringLiteral("gamma"), 0x03b3},
                                         {QStringLiteral("delta"), 0x03b4},
                                         {QStringLiteral("theta"), 0x03b8},
                                         {QStringLiteral("lambda"), 0x03bb},
                                         {QStringLiteral("mu"), 0x03bc},
                                         {QStringLiteral("pi"), 0x03c0},
                                         {QStringLiteral("sigma"), 0x03c3},
                                         {QStringLiteral("phi"), 0x03c6},
                                         {QStringLiteral("omega"), 0x03c9},
                                         {QStringLiteral("Delta"), 0x0394},
                                         {QStringLiteral("Omega"), 0x03a9},
                                         {QStringLiteral("times"), 0x00d7},
                                         {QStringLiteral("cdot"), 0x00b7},
                                         {QStringLiteral("pm"), 0x00b1}};
    qsizetype index = 0;
    qsizetype mathStart = 0;
    bool math = false;
    const auto atom = [&]() -> QString {
        if (index >= source.size()) {
            result.error = QStringLiteral("Missing mathematical atom.");
            return {};
        }
        const auto character = source[index++];
        if (character == QChar{'\\'}) {
            const auto start = index;
            while (index < source.size() && source[index].isLetter()) {
                ++index;
            }
            const auto command = source.mid(start, index - start);
            const auto symbol = symbols.constFind(command);
            if (symbol == symbols.cend()) {
                result.error = QStringLiteral("Unsupported inline math command: \\%1").arg(command);
                return {};
            }
            return QString{QChar{symbol.value()}};
        }
        if (character == QChar{'{'} || character == QChar{'}'} || character == QChar{'^'} ||
            character == QChar{'_'} || character == QChar{'\n'}) {
            result.error = QStringLiteral("Unsupported nested math atom or line break.");
            return {};
        }
        QString value{character};
        if (character.isHighSurrogate() && index < source.size() &&
            source[index].isLowSurrogate()) {
            value.append(source[index++]);
        }
        return value;
    };
    while (index < source.size() && result.error.isEmpty()) {
        if (source.mid(index, 2) == QStringLiteral("\\(")) {
            if (math) {
                result.error = QStringLiteral("Nested inline math is unsupported.");
                break;
            }
            math = true;
            mathStart = result.display.size();
            index += 2;
            continue;
        }
        if (math && source.mid(index, 2) == QStringLiteral("\\)")) {
            math = false;
            index += 2;
            continue;
        }
        if (!math) {
            result.display.append(source[index++]);
            continue;
        }
        if (source[index] == QChar{'^'} || source[index] == QChar{'_'}) {
            const bool raised = source[index++] == QChar{'^'};
            if (result.display.size() == mathStart || result.display.back().isSpace()) {
                result.error = QStringLiteral("Script requires a base.");
                break;
            }
            const auto start = result.display.size();
            if (index < source.size() && source[index] == QChar{'{'}) {
                ++index;
                while (index < source.size() && source[index] != QChar{'}'} &&
                       result.error.isEmpty()) {
                    result.display.append(atom());
                }
                if (index == source.size()) {
                    result.error = QStringLiteral("Unclosed script group.");
                    break;
                }
                ++index;
            } else {
                result.display.append(atom());
            }
            if (result.display.size() == start) {
                result.error = QStringLiteral("Empty script group.");
                break;
            }
            QTextCharFormat format;
            format.setVerticalAlignment(raised ? QTextCharFormat::AlignSuperScript
                                               : QTextCharFormat::AlignSubScript);
            if (font.pixelSize() > 0) {
                format.setProperty(QTextFormat::FontPixelSize,
                                   qMax(1, qRound(font.pixelSize() * 0.75)));
            } else {
                format.setFontPointSize(font.pointSizeF() * 0.75);
            }
            if (result.formats.size() >= 4096) {
                result.error = QStringLiteral("Math format budget exceeded.");
                break;
            }
            result.formats.append(
                {static_cast<int>(start), static_cast<int>(result.display.size() - start), format});
        } else {
            result.display.append(atom());
        }
    }
    if (math && result.error.isEmpty()) {
        result.error = QStringLiteral("Unclosed inline math delimiter \\( ... \\).");
    }
    return result;
}
} // namespace aimora::studio::canvas
