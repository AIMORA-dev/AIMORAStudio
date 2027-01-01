// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include <QAccessible>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QLabel>
#include <QStringView>
#include <QScreen>
#include <QScrollArea>
#include <QVBoxLayout>
#include <algorithm>
#include <memory>
#include <optional>

namespace aimora::studio::shell {

[[nodiscard]] inline std::optional<QJsonObject>
promptDrawingLayerEdit(QWidget* parent,
                       QStringView operation,
                       const QJsonArray& layers,
                       QStringView preferredLayer = {}) {
    const bool creation = operation == QStringView{u"layer.create"};
    const bool deletion = operation == QStringView{u"layer.delete"};
    const bool current = operation == QStringView{u"layer.current"};
    const bool assignment = operation == QStringView{u"modify.layer"} || deletion || current;
    if ((!creation && !assignment && operation != QStringView{u"layer.update"}) ||
        layers.size() > 4096 || (!creation && layers.isEmpty())) {
        return std::nullopt;
    }
    QDialog dialog{parent};
    dialog.setObjectName(QStringLiteral("drawingLayerDialog"));
    dialog.setWindowTitle(current      ? QObject::tr("Current Drawing Layer")
                          : deletion   ? QObject::tr("Delete Empty Drawing Layer")
                          : creation   ? QObject::tr("New Drawing Layer")
                          : assignment ? QObject::tr("Assign Drawing Layer")
                                       : QObject::tr("Edit Drawing Layer"));
    dialog.setAccessibleName(dialog.windowTitle());
    QVBoxLayout dialogLayout{&dialog};
    QScrollArea fieldsScroll{&dialog};
    fieldsScroll.setObjectName(QStringLiteral("layerFieldsScroll"));
    fieldsScroll.setAccessibleName(QObject::tr("Drawing layer fields"));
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
    QComboBox choice{&dialog};
    choice.setObjectName(QStringLiteral("layerChoice"));
    choice.setAccessibleName(QObject::tr("Drawing layer"));
    choice.setAccessibleDescription(QObject::tr("Choose an existing drawing layer."));
    choice.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    choice.setMinimumContentsLength(24);
    QLineEdit name{&dialog};
    name.setObjectName(QStringLiteral("layerName"));
    name.setAccessibleName(QObject::tr("Drawing layer name"));
    name.setAccessibleDescription(QObject::tr(
        "A nonblank name of at most 1024 UTF-8 bytes. Leading and trailing spaces are removed."));
    name.setMaxLength(1024);
    QCheckBox visible{QObject::tr("Visible in the drawing"), &dialog};
    visible.setObjectName(QStringLiteral("layerVisible"));
    visible.setAccessibleDescription(QObject::tr(
        "Controls screen visibility without changing electrical topology."));
    QCheckBox printable{QObject::tr("Included in printing"), &dialog};
    printable.setObjectName(QStringLiteral("layerPrintable"));
    printable.setAccessibleDescription(QObject::tr(
        "Controls printing independently of screen visibility."));
    for (const auto& value : layers) {
        const QJsonObject layer = value.toObject();
        if (!value.isObject() || !layer.value(QStringLiteral("id")).isString() ||
            layer.value(QStringLiteral("id")).toString().isEmpty() ||
            !layer.value(QStringLiteral("name")).isString() ||
            !layer.value(QStringLiteral("visible")).isBool() ||
            !layer.value(QStringLiteral("printable")).isBool()) {
            return std::nullopt;
        }
        choice.addItem(layer.value(QStringLiteral("name")).toString(),
                       layer.value(QStringLiteral("id")).toString());
    }
    if (!creation) {
        const int preferredIndex = choice.findData(preferredLayer.toString());
        if (preferredIndex >= 0) {
            choice.setCurrentIndex(preferredIndex);
        }
        layout.addRow(QObject::tr("Layer:"), &choice);
    } else {
        choice.hide();
    }
    if (!assignment) {
        layout.addRow(QObject::tr("Name:"), &name);
        layout.addRow(&visible);
        layout.addRow(&printable);
    } else {
        name.hide();
        visible.hide();
        printable.hide();
    }
    const auto loadLayer = [&](int index) {
        const QJsonObject layer = layers[index].toObject();
        name.setText(layer.value(QStringLiteral("name")).toString());
        choice.setToolTip(layer.value(QStringLiteral("name")).toString());
        visible.setChecked(layer.value(QStringLiteral("visible")).toBool());
        printable.setChecked(layer.value(QStringLiteral("printable")).toBool());
    };
    if (creation) {
        visible.setChecked(true);
        printable.setChecked(true);
    } else {
        loadLayer(choice.currentIndex());
        QObject::connect(&choice, &QComboBox::currentIndexChanged, &dialog, loadLayer);
    }
    QLabel inputError{&dialog};
    inputError.setObjectName(QStringLiteral("layerInputError"));
    inputError.setAccessibleName(QObject::tr("Layer input error"));
    inputError.setWordWrap(true);
    inputError.setMinimumHeight(inputError.fontMetrics().lineSpacing() * 2);
    if (!assignment) {
        dialogLayout.addWidget(&inputError);
    } else {
        inputError.hide();
    }
    QObject::connect(&name, &QLineEdit::textChanged, &dialog, [&]() {
        inputError.clear();
        inputError.setAccessibleDescription(QString{});
    });
    QDialogButtonBox buttons{QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog};
    dialogLayout.addWidget(&buttons);
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog, [&]() {
        if (assignment ||
            (!name.text().trimmed().isEmpty() && name.text().trimmed().toUtf8().size() <= 1024)) {
            dialog.accept();
        } else {
            const QString message = QObject::tr(
                "Enter a nonblank layer name of at most 1024 UTF-8 bytes.");
            inputError.setText(message);
            inputError.setAccessibleDescription(message);
            name.setFocus();
            name.selectAll();
            fieldsScroll.ensureWidgetVisible(&name);
            QAccessibleEvent notification{&inputError, QAccessible::Alert};
            QAccessible::updateAccessibility(&notification);
        }
    });
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (creation) {
        name.setFocus();
    } else {
        choice.setFocus();
    }
    const auto* screen = parent != nullptr ? parent->screen() : QGuiApplication::primaryScreen();
    if (screen != nullptr) {
        const QSize available = (screen->availableGeometry().size() - QSize{64, 64})
                                    .expandedTo(QSize{1, 1});
        choice.setMaximumWidth(std::max(120, available.width() / 2));
        dialogLayout.setSizeConstraint(QLayout::SetNoConstraint);
        dialog.setMaximumSize(available);
        dialog.resize(QSize{560, 480}.boundedTo(available));
    }
    if (dialog.exec() != QDialog::Accepted) {
        return std::nullopt;
    }
    QJsonObject attributes;
    if (!creation) {
        attributes.insert(QStringLiteral("layer_id"), choice.currentData().toString());
    }
    if (!assignment) {
        attributes.insert(QStringLiteral("name"), name.text().trimmed());
        attributes.insert(QStringLiteral("visible"), visible.isChecked());
        attributes.insert(QStringLiteral("printable"), printable.isChecked());
    }
    return attributes;
}

} // namespace aimora::studio::shell
