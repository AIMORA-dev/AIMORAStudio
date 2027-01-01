// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/protocol/service_client.hpp"
#include "aimora/studio/shell/sheet_plot.hpp"
#include "drawing_bounds.hpp"
#include "sheet_dialogs.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTimer>
#include <cmath>

namespace aimora::studio::shell {
void plotModel(QWidget* parent,
               protocol::ServiceClient& client,
               const QString& project,
               const QString& revision,
               const QString& view,
               const std::function<bool()>& current) {
    using Client = protocol::ServiceClient;
    const auto tr = [](const char* text) {
        return QCoreApplication::translate("DrawingSheet", text);
    };
    QDialog dialog{parent};
    dialog.setWindowTitle(tr("Plot Model"));
    auto* layout = new QFormLayout{&dialog};
    auto* paper = new QComboBox{&dialog};
    paper->addItem(tr("Custom"));
    auto* landscape = new QCheckBox{tr("Landscape"), &dialog};
    landscape->setChecked(true);
    layout->addRow(tr("Paper"), paper);
    layout->addRow(landscape);
    QMap<QString, QLineEdit*> fields;
    const auto add =
        [&](const QString& key, const QString& label, const QString& initial = QString{}) {
            auto* field = new QLineEdit{initial, &dialog};
            field->setMaxLength(40);
            fields.insert(key, field);
            layout->addRow(label, field);
            return field;
        };
    auto* width = add(QStringLiteral("width"), tr("Width (mm)"), QStringLiteral("420"));
    auto* height = add(QStringLiteral("height"), tr("Height (mm)"), QStringLiteral("297"));
    add(QStringLiteral("margin"), tr("Margin (mm)"), QStringLiteral("10"));
    auto* extents = new QCheckBox{tr("Use printable model extents"), &dialog};
    layout->addRow(extents);
    const QList<QLineEdit*> box{add(QStringLiteral("left"), tr("Left X")),
                                add(QStringLiteral("top"), tr("Top Y")),
                                add(QStringLiteral("right"), tr("Right X")),
                                add(QStringLiteral("bottom"), tr("Bottom Y"))};
    auto* center = new QCheckBox{tr("Center on paper"), &dialog};
    center->setChecked(true);
    auto* fit = new QCheckBox{tr("Fit to margins"), &dialog};
    fit->setChecked(true);
    layout->addRow(center);
    layout->addRow(fit);
    auto* scale = add(QStringLiteral("scale"), tr("mm per drawing unit"), QStringLiteral("1"));
    scale->setEnabled(false);
    QObject::connect(fit, &QCheckBox::toggled, scale, &QWidget::setDisabled);
    auto* status = new QLabel{tr("Reading printable model…"), &dialog};
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    layout->addRow(status);
    auto* buttons = new QDialogButtonBox{QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog};
    auto* preview = buttons->button(QDialogButtonBox::Ok);
    preview->setText(tr("Preview"));
    preview->setEnabled(false);
    layout->addRow(buttons);
    QRectF extent;
    QJsonObject output;
    QString request;
    bool loaded = false;
    const auto sizeChanged = [&]() {
        const auto size = paper->currentData().toJsonObject();
        const bool preset = !size.isEmpty();
        width->setReadOnly(preset);
        height->setReadOnly(preset);
        landscape->setEnabled(preset);
        if (!preset)
            return;
        const auto x = QString::number(size.value(QStringLiteral("width")).toInt());
        const auto y = QString::number(size.value(QStringLiteral("height")).toInt());
        width->setText(landscape->isChecked() ? y : x);
        height->setText(landscape->isChecked() ? x : y);
    };
    QObject::connect(paper, &QComboBox::currentIndexChanged, &dialog, sizeChanged);
    QObject::connect(landscape, &QCheckBox::toggled, &dialog, sizeChanged);
    QObject::connect(extents, &QCheckBox::toggled, &dialog, [&](bool checked) {
        const QList<qreal> values{extent.left(), extent.top(), extent.right(), extent.bottom()};
        for (qsizetype i = 0; i < box.size(); ++i) {
            box[i]->setReadOnly(checked);
            if (checked)
                box[i]->setText(QString::number(values[i], 'g', 17));
        }
    });
    const auto submit = [&]() {
        if (!current() || !request.isEmpty()) {
            status->setText(tr("Reopen the model plot to use the current revision."));
            return;
        }
        QJsonObject args{{QStringLiteral("project_id"), project},
                         {QStringLiteral("base_revision"), revision},
                         {QStringLiteral("plot_view"), view}};
        if (loaded) {
            QJsonObject window{{QStringLiteral("center"), center->isChecked()}};
            for (auto it = fields.cbegin(); it != fields.cend(); ++it) {
                if (it.value() == scale && fit->isChecked())
                    continue;
                bool ok = false;
                const auto number = it.value()->text().toDouble(&ok);
                if (!ok || !std::isfinite(number)) {
                    it.value()->setFocus();
                    status->setText(tr("Enter a finite number using a decimal point."));
                    return;
                }
                window.insert(it.key(), number);
            }
            args.insert(QStringLiteral("window"), window);
        }
        request = client.sendRequest(protocol::generated::Method::ProjectDescribe, args);
        preview->setEnabled(false);
        status->setText(request.isEmpty() ? tr("The service could not accept this plot.")
                                          : tr("Preparing model…"));
    };
    QObject::connect(
        &client,
        &Client::responseReceived,
        &dialog,
        [&](const QString& id,
            bool ok,
            const QJsonObject& result,
            const QString&,
            const QString& error) {
            if (request.isEmpty() || id != request)
                return;
            request.clear();
            if (!ok) {
                status->setText(error);
                preview->setEnabled(loaded);
                return;
            }
            if (result.value(QStringLiteral("revision")).toString() != revision ||
                result.value(QStringLiteral("view")).toString() != view) {
                status->setText(tr("The service did not return this model revision."));
                return;
            }
            const auto scene = result.value(QStringLiteral("scene")).toObject();
            if (loaded) {
                output = scene;
                dialog.accept();
                return;
            }
            const auto decoded = decodePlotScene(scene);
            if (!decoded.scene || decoded.scene->page() || !decoded.unsupportedOwnerIds.isEmpty()) {
                status->setText(tr("The model contains unsupported geometry."));
                return;
            }
            const auto bounds = drawingBounds(*decoded.scene);
            if (!bounds || !bounds->isValid()) {
                status->setText(tr("There is no printable geometry in this view."));
                return;
            }
            extent = *bounds;
            extents->setChecked(true);
            for (const auto& value : result.value(QStringLiteral("sizes")).toArray()) {
                const auto size = value.toObject();
                paper->addItem(size.value(QStringLiteral("name")).toString(), size);
            }
            paper->setCurrentIndex(qMax(0, paper->findText(QStringLiteral("A3"))));
            sizeChanged();
            status->setText(
                tr("Clear model extents to enter a clipping window in drawing coordinates."));
            loaded = true;
            preview->setEnabled(true);
        });
    QObject::connect(&client, &Client::disconnected, &dialog, &QDialog::reject);
    QObject::connect(&client, &QObject::destroyed, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, submit);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QTimer::singleShot(0, &dialog, submit);
    if (dialog.exec() == QDialog::Accepted && current())
        previewSheet(parent, output, revision, view, current);
}
} // namespace aimora::studio::shell
