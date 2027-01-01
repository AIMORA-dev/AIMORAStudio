// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include "aimora/studio/canvas/math_annotation.hpp"

#include <QBoxLayout>
#include <QDialogButtonBox>
#include <QInputDialog>
#include <QPushButton>
#include <QTextEdit>
#include <optional>

namespace aimora::studio::shell {

inline std::optional<QString>
promptDraftingText(QWidget* parent, const QString& title, const QString& initialText) {
    QInputDialog dialog{parent};
    const QString guidance = QInputDialog::tr("Text (paragraphs and Unicode supported):");
    dialog.setWindowTitle(title);
    dialog.setOption(QInputDialog::UsePlainTextEditForTextInput);
    dialog.setLabelText(guidance);
    dialog.setTextValue(initialText);
    dialog.setOkButtonText(QInputDialog::tr("OK"));

    auto* preview = new QTextEdit{&dialog};
    preview->setObjectName(QStringLiteral("draftingTextPreview"));
    preview->setAccessibleName(QInputDialog::tr("Annotation preview"));
    preview->setReadOnly(true);
    auto* layout = qobject_cast<QBoxLayout*>(dialog.layout());
    layout->insertWidget(layout->count() - 1, preview);
    auto* accept = dialog.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);

    bool canAccept = false;
    const auto refresh = [&](const QString& text) {
        const auto parsed = canvas::parseMathAnnotation(text, preview->font());
        QString error = parsed.error;
        if (error.isEmpty() && text.toUtf8().size() > 65536) {
            error = QInputDialog::tr("Annotation text exceeds 65536 UTF-8 bytes.");
        }
        const bool valid = error.isEmpty();
        canAccept = valid && !text.trimmed().isEmpty();
        dialog.setLabelText(valid ? guidance
                                  : QInputDialog::tr("Correct the annotation: %1").arg(error));
        accept->setEnabled(canAccept);
        preview->setPlainText(valid ? parsed.display : QString{});
        if (!valid) {
            return;
        }
        QTextCursor cursor{preview->document()};
        for (const auto& range : parsed.formats) {
            cursor.setPosition(range.start);
            cursor.setPosition(range.start + range.length, QTextCursor::KeepAnchor);
            cursor.mergeCharFormat(range.format);
        }
    };
    QObject::connect(&dialog, &QInputDialog::textValueChanged, &dialog, refresh);
    refresh(initialText);
    while (dialog.exec() == QDialog::Accepted) {
        if (canAccept) {
            return dialog.textValue();
        }
    }
    return std::nullopt;
}

} // namespace aimora::studio::shell
