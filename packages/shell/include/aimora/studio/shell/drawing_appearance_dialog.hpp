// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include <QAccessible>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFontComboBox>
#include <QFormLayout>
#include <QGuiApplication>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollArea>
#include <QVBoxLayout>
#include <cmath>
#include <memory>
#include <optional>

namespace aimora::studio::shell {

[[nodiscard]] inline std::optional<QJsonObject> promptDrawingAppearance(QWidget* parent) {
    QDialog dialog{parent};
    dialog.setObjectName(QStringLiteral("drawingAppearanceDialog"));
    dialog.setWindowTitle(QObject::tr("Drawing Appearance and Typography"));
    dialog.setAccessibleName(dialog.windowTitle());
    QVBoxLayout dialogLayout{&dialog};
    QScrollArea fieldsScroll{&dialog};
    fieldsScroll.setObjectName(QStringLiteral("appearanceFieldsScroll"));
    fieldsScroll.setAccessibleName(QObject::tr("Drawing appearance fields"));
    fieldsScroll.setWidgetResizable(true);
    fieldsScroll.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    fieldsScroll.setMinimumSize(80, 48);
    fieldsScroll.setFrameShape(QFrame::NoFrame);
    auto fields = std::make_unique<QWidget>();
    QFormLayout layout{fields.get()};
    layout.setRowWrapPolicy(QFormLayout::WrapLongRows);
    layout.setSizeConstraint(QLayout::SetMinAndMaxSize);
    fieldsScroll.setWidget(fields.release());
    dialogLayout.addWidget(&fieldsScroll);
    QLabel guidance{QObject::tr("Blank fields and Keep existing preserve current values. "
                                "Typography changes preserve links on associative labels."),
                    &dialog};
    guidance.setObjectName(QStringLiteral("appearanceGuidance"));
    guidance.setWordWrap(true);
    layout.addRow(&guidance);
    QLineEdit color{&dialog};
    color.setObjectName(QStringLiteral("strokeColor"));
    color.setAccessibleName(QObject::tr("Stroke color"));
    color.setAccessibleDescription(
        QObject::tr("Opaque hexadecimal color, or blank to preserve existing colors."));
    color.setMaxLength(7);
    color.setPlaceholderText(QObject::tr("Keep existing"));
    layout.addRow(QObject::tr("&Color (#RRGGBB):"), &color);
    QPushButton choose{QObject::tr("C&hoose Color..."), &dialog};
    choose.setAccessibleName(QObject::tr("Choose stroke color"));
    layout.addRow(&choose);
    QObject::connect(&choose, &QPushButton::clicked, &dialog, [&]() {
        const QColor selected =
            QColorDialog::getColor(QColor{color.text()}, &dialog, QObject::tr("Stroke Color"));
        if (selected.isValid()) {
            color.setText(selected.name());
        }
    });
    QComboBox pattern{&dialog};
    pattern.setObjectName(QStringLiteral("strokePattern"));
    pattern.setAccessibleName(QObject::tr("Line pattern"));
    pattern.addItem(QObject::tr("Keep existing"));
    pattern.addItem(QObject::tr("Solid"), QStringLiteral("solid"));
    pattern.addItem(QObject::tr("Dashed"), QStringLiteral("dash"));
    pattern.addItem(QObject::tr("Dotted"), QStringLiteral("dot"));
    pattern.addItem(QObject::tr("Dash-dot"), QStringLiteral("dash_dot"));
    layout.addRow(QObject::tr("Line &pattern:"), &pattern);
    QLineEdit width{&dialog};
    width.setObjectName(QStringLiteral("strokeWidth"));
    width.setAccessibleName(QObject::tr("Stroke width in drawing units"));
    width.setAccessibleDescription(QObject::tr(
        "Drawing units; greater than zero and at most 1000. Blank preserves existing width."));
    width.setMaxLength(4096);
    width.setPlaceholderText(QObject::tr("Blank preserves existing width"));
    layout.addRow(QObject::tr("&Drawing width (drawing units, >0 to 1000):"), &width);
    QLineEdit plotWidth{&dialog};
    plotWidth.setObjectName(QStringLiteral("plotLineweight"));
    plotWidth.setAccessibleName(QObject::tr("Plot lineweight in drawing units"));
    plotWidth.setAccessibleDescription(QObject::tr(
        "Drawing units; greater than zero and at most 1000. Blank preserves plot lineweight."));
    plotWidth.setMaxLength(4096);
    plotWidth.setPlaceholderText(QObject::tr("Blank preserves plot lineweight"));
    layout.addRow(QObject::tr("P&lot lineweight (drawing units, >0 to 1000):"), &plotWidth);
    QCheckBox changeFamily{QObject::tr("Change font &family"), &dialog};
    changeFamily.setObjectName(QStringLiteral("changeFontFamily"));
    layout.addRow(&changeFamily);
    QFontComboBox family{&dialog};
    family.setObjectName(QStringLiteral("fontFamily"));
    family.setAccessibleName(QObject::tr("Font family"));
    family.setEnabled(false);
    layout.addRow(QObject::tr("Font:"), &family);
    QObject::connect(&changeFamily, &QCheckBox::toggled, &family, &QWidget::setEnabled);
    QLineEdit fontSize{&dialog};
    fontSize.setObjectName(QStringLiteral("fontPointSize"));
    fontSize.setAccessibleName(QObject::tr("Font size in points"));
    fontSize.setAccessibleDescription(QObject::tr(
        "Points; greater than zero and at most 1000. Blank preserves existing font size."));
    fontSize.setMaxLength(4096);
    fontSize.setPlaceholderText(QObject::tr("Keep existing"));
    layout.addRow(QObject::tr("Font &size (points, >0 to 1000):"), &fontSize);
    QComboBox weight{&dialog};
    QLineEdit paragraphWidth{&dialog};
    paragraphWidth.setObjectName(QStringLiteral("paragraphWidth"));
    paragraphWidth.setAccessibleName(QObject::tr("Paragraph width in drawing units"));
    paragraphWidth.setMaxLength(4096);
    paragraphWidth.setPlaceholderText(QObject::tr("Keep existing; 0 disables wrapping"));
    layout.addRow(QObject::tr("Paragraph width (0 to 1000):"), &paragraphWidth);
    weight.setObjectName(QStringLiteral("fontWeight"));
    weight.setAccessibleName(QObject::tr("Font weight"));
    weight.addItem(QObject::tr("Keep existing"));
    weight.addItem(QObject::tr("Regular"), false);
    weight.addItem(QObject::tr("Bold"), true);
    layout.addRow(QObject::tr("&Weight:"), &weight);
    QComboBox slant{&dialog};
    slant.setObjectName(QStringLiteral("fontSlant"));
    slant.setAccessibleName(QObject::tr("Font slant"));
    slant.addItem(QObject::tr("Keep existing"));
    slant.addItem(QObject::tr("Upright"), false);
    slant.addItem(QObject::tr("Italic"), true);
    layout.addRow(QObject::tr("S&lant:"), &slant);
    QLabel inputError{&dialog};
    inputError.setObjectName(QStringLiteral("appearanceInputError"));
    inputError.setAccessibleName(QObject::tr("Appearance input error"));
    inputError.setWordWrap(true);
    auto errorSizePolicy = inputError.sizePolicy();
    errorSizePolicy.setRetainSizeWhenHidden(true);
    inputError.setSizePolicy(errorSizePolicy);
    inputError.setMinimumHeight(inputError.fontMetrics().lineSpacing() * 2);
    inputError.setVisible(true);
    dialogLayout.addWidget(&inputError);
    QDialogButtonBox buttons{QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog};
    dialogLayout.addWidget(&buttons);
    const auto attributes = [&]() {
        QJsonObject result;
        if (!color.text().isEmpty()) {
            result.insert(QStringLiteral("stroke_color"), color.text().toLower());
        }
        if (pattern.currentData().isValid()) {
            result.insert(QStringLiteral("stroke_pattern"), pattern.currentData().toString());
        }
        if (!width.text().trimmed().isEmpty()) {
            result.insert(QStringLiteral("stroke_width"), width.text().trimmed());
        }
        if (!plotWidth.text().trimmed().isEmpty()) {
            result.insert(QStringLiteral("plot_lineweight"), plotWidth.text().trimmed());
        }
        if (changeFamily.isChecked()) {
            result.insert(QStringLiteral("font_family"), family.currentFont().family());
        }
        if (!fontSize.text().trimmed().isEmpty()) {
            result.insert(QStringLiteral("font_point_size"), fontSize.text().trimmed());
        }
        if (weight.currentData().isValid()) {
            // Font weight and paragraph geometry are independent properties.
            result.insert(QStringLiteral("font_bold"), weight.currentData().toBool());
        }
        if (!paragraphWidth.text().trimmed().isEmpty()) {
            result.insert(QStringLiteral("paragraph_width"), paragraphWidth.text().trimmed());
        }
        if (slant.currentData().isValid()) {
            result.insert(QStringLiteral("font_italic"), slant.currentData().toBool());
        }
        return result;
    };
    const auto updateAcceptance = [&]() {
        inputError.clear();
        inputError.setAccessibleDescription(QString{});
        inputError.setVisible(true);
        buttons.button(QDialogButtonBox::Ok)->setEnabled(!attributes().isEmpty());
    };
    for (auto* field : {&color, &width, &plotWidth, &fontSize, &paragraphWidth}) {
        QObject::connect(field, &QLineEdit::textChanged, &dialog, updateAcceptance);
    }
    for (auto* field : {&pattern, &weight, &slant}) {
        QObject::connect(field, &QComboBox::currentIndexChanged, &dialog, updateAcceptance);
    }
    QObject::connect(&changeFamily, &QCheckBox::toggled, &dialog, updateAcceptance);
    updateAcceptance();
    const auto rejectField = [&](QLineEdit& field, const QString& message) {
        inputError.setText(message);
        inputError.setAccessibleDescription(message);
        inputError.setVisible(true);
        field.setFocus();
        field.selectAll();
        fieldsScroll.ensureWidgetVisible(&field);
        QAccessibleEvent notification{&inputError, QAccessible::Alert};
        QAccessible::updateAccessibility(&notification);
    };
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog, [&]() {
        static const QRegularExpression validColor{QStringLiteral("^#[0-9a-fA-F]{6}$")};
        if (!color.text().isEmpty() && !validColor.match(color.text()).hasMatch()) {
            rejectField(color, QObject::tr("Stroke color must use #RRGGBB notation."));
            return;
        }
        if (!paragraphWidth.text().trimmed().isEmpty()) {
            bool valid = false;
            const double value = paragraphWidth.text().trimmed().toDouble(&valid);
            if (!valid || !std::isfinite(value) || value < 0 || value > 1000) {
                rejectField(paragraphWidth,
                            QObject::tr("Paragraph width must be between 0 and 1000."));
                return;
            }
        }
        for (auto* field : {&width, &plotWidth, &fontSize}) {
            if (!field->text().trimmed().isEmpty()) {
                bool valid = false;
                const double value = field->text().trimmed().toDouble(&valid);
                if (!valid || !std::isfinite(value) || value <= 0.0 || value > 1000.0) {
                    rejectField(*field,
                                QObject::tr("%1 must be a finite number greater than zero "
                                            "and at most 1000.")
                                    .arg(field->accessibleName()));
                    return;
                }
            }
        }
        if (!attributes().isEmpty()) {
            dialog.accept();
        }
    });
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    color.setFocus();
    if (const auto* screen =
            parent != nullptr ? parent->screen() : QGuiApplication::primaryScreen()) {
        const QSize available =
            (screen->availableGeometry().size() - QSize{64, 64}).expandedTo(QSize{1, 1});
        dialogLayout.setSizeConstraint(QLayout::SetNoConstraint);
        dialog.setMaximumSize(available);
        dialog.resize(QSize{600, 640}.boundedTo(available));
    }
    if (dialog.exec() != QDialog::Accepted) {
        return std::nullopt;
    }
    return attributes();
}

} // namespace aimora::studio::shell
