// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include "aimora/studio/canvas/math_annotation.hpp"

#include <QInputDialog>
#include <optional>

namespace aimora::studio::shell {

inline std::optional<QString>
promptDraftingText(QWidget* parent, const QString& title, QString initialText) {
    QString guidance = QInputDialog::tr("Text (paragraphs and Unicode supported):");
    while (true) {
        bool accepted = false;
        const auto text =
            QInputDialog::getMultiLineText(parent, title, guidance, initialText, &accepted);
        if (!accepted) {
            return std::nullopt;
        }
        const auto parsed = canvas::parseMathAnnotation(text, QFont{});
        if (parsed.error.isEmpty()) {
            return text;
        }
        initialText = text;
        guidance = QInputDialog::tr("Text retained. Correct the annotation: %1").arg(parsed.error);
    }
}

} // namespace aimora::studio::shell
