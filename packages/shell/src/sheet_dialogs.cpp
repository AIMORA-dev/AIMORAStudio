// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "sheet_dialogs.hpp"

#include "aimora/studio/canvas/painter_scene_renderer.hpp"
#include "aimora/studio/protocol/service_client.hpp"
#include "aimora/studio/shell/drawing_scene_transport.hpp"
#include "aimora/studio/shell/sheet_plot.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPrintDialog>
#include <QPrinter>
#include <QPrinterInfo>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace aimora::studio::shell {
namespace {

QString trSheet(const char* label) {
    return QCoreApplication::translate("DrawingSheet", label);
}

class StyleControls final : public QWidget {
  public:
    explicit StyleControls(QWidget* parent)
        : QWidget{parent}, ink{new QComboBox{this}},
          lineweights{new QCheckBox{trSheet("Use plot lineweights"), this}} {
        auto* layout = new QHBoxLayout{this};
        layout->setContentsMargins(0, 0, 0, 0);
        ink->setAccessibleName(trSheet("Plot style"));
        ink->addItem(trSheet("Color"), static_cast<int>(PlotInk::Color));
        ink->addItem(trSheet("Grayscale"), static_cast<int>(PlotInk::Grayscale));
        ink->addItem(trSheet("Monochrome"), static_cast<int>(PlotInk::Monochrome));
        layout->addWidget(new QLabel{trSheet("Plot style"), this});
        layout->addWidget(ink);
        lineweights->setChecked(true);
        layout->addWidget(lineweights);
        layout->addStretch();
    }
    PlotStyle value() const {
        return {static_cast<PlotInk>(ink->currentData().toInt()), lineweights->isChecked()};
    }
    QComboBox* ink;
    QCheckBox* lineweights;
};

class PaperPreview final : public QWidget {
  public:
    explicit PaperPreview(std::shared_ptr<const canvas::RetainedScene> scene, QWidget* parent)
        : QWidget{parent}, scene_{std::move(scene)} {
        setAccessibleName(trSheet("Paper preview"));
    }

    void setScene(std::shared_ptr<const canvas::RetainedScene> scene) {
        scene_ = std::move(scene);
        update();
    }

  protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter{this};
        paintSheet(painter, *scene_, size());
    }

  private:
    std::shared_ptr<const canvas::RetainedScene> scene_;
};
void saveOutput(QWidget* parent,
                const QByteArray& bytes,
                const std::function<bool()>& current,
                bool dxf) {
    const auto label = dxf ? trSheet("Export DXF") : trSheet("Export PDF");
    const auto suffix = dxf ? QStringLiteral("dxf") : QStringLiteral("pdf");
    QFileDialog picker{parent,
                       label,
                       QString{},
                       dxf ? trSheet("DXF drawings (*.dxf)") : trSheet("PDF documents (*.pdf)")};
    picker.setAcceptMode(QFileDialog::AcceptSave);
    picker.setDefaultSuffix(suffix);
    if (picker.exec() != QDialog::Accepted || picker.selectedFiles().isEmpty())
        return;
    const auto name = picker.selectedFiles().first();
    if (!name.endsWith(QStringLiteral(".") + suffix, Qt::CaseInsensitive)) {
        QMessageBox::warning(parent, label, trSheet("Choose a .%1 filename.").arg(suffix));
        return;
    }
    if (!current()) {
        QMessageBox::warning(parent,
                             label,
                             trSheet("The drawing changed or the service is unavailable. "
                                     "Reopen the export dialog."));
        return;
    }
    // Directory projects reject unclassified siblings of their root document.
    if (QFileInfo{name}.dir().exists(QStringLiteral("project.aimora.yaml"))) {
        QMessageBox::warning(
            parent,
            label,
            trSheet("Choose a folder outside the project root or use its results folder."));
        return;
    }
    QSaveFile file{name};
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        QMessageBox::warning(parent, label, file.errorString());
}
void savePdf(QWidget* parent, const SheetPdf& output, const std::function<bool()>& current) {
    if (!output.error.isEmpty()) {
        QMessageBox::warning(parent, trSheet("Export PDF"), output.error);
        return;
    }
    saveOutput(parent, output.bytes, current, false);
}
} // namespace

void exportDxf(QWidget* parent,
               protocol::ServiceClient& client,
               const QString& project,
               const QString& revision,
               const QString& view,
               const std::function<bool()>& current) {
    QDialog dialog{parent};
    dialog.setWindowTitle(trSheet("Export DXF"));
    auto* layout = new QVBoxLayout{&dialog};
    auto* status = new QLabel{trSheet("Checking model geometry…"), &dialog};
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    status->setMinimumWidth(400);
    layout->addWidget(status);
    auto* items = new QListWidget{&dialog};
    items->setAccessibleName(trSheet("Unsupported drawing items"));
    items->setTextElideMode(Qt::ElideNone);
    items->hide();
    layout->addWidget(items);
    const auto report = [&](const QString& message) {
        status->setText(message);
        status->setMinimumHeight(status->heightForWidth(status->minimumWidth()));
        dialog.adjustSize();
    };
    auto* buttons =
        new QDialogButtonBox{QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog};
    layout->addWidget(buttons);
    auto* save = buttons->button(QDialogButtonBox::Save);
    save->setEnabled(false);
    QByteArray bytes;
    const auto request = client.sendRequest(protocol::generated::Method::ProjectDescribe,
                                            {{QStringLiteral("project_id"), project},
                                             {QStringLiteral("base_revision"), revision},
                                             {QStringLiteral("dxf_view"), view},
                                             {QStringLiteral("dxf_layer_states"), true},
                                             {QStringLiteral("dxf_blocks"), true}});
    if (request.isEmpty()) {
        QMessageBox::warning(
            parent, dialog.windowTitle(), trSheet("The service could not accept this export."));
        return;
    }
    QObject::connect(
        &client,
        &protocol::ServiceClient::responseReceived,
        &dialog,
        [&](const QString& id,
            bool ok,
            const QJsonObject& result,
            const QString&,
            const QString& error) {
            if (id != request)
                return;
            if (!ok) {
                report(error);
                return;
            }
            const auto unsupported = result.value(QStringLiteral("unsupported"));
            const auto count = result.value(QStringLiteral("line_count")).toInt(-1);
            const auto curves = result.value(QStringLiteral("curve_count")).toInt(-1);
            const auto labels = result.value(QStringLiteral("text_count")).toInt(-1);
            const auto paths = result.value(QStringLiteral("polyline_count")).toInt(-1);
            const auto blocks = result.value(QStringLiteral("block_count")).toInt(-1);
            const auto inserts = result.value(QStringLiteral("insert_count")).toInt(-1);
            const auto hidden = result.value(QStringLiteral("hidden_layer_count")).toInt(-1);
            const auto nonprinting =
                result.value(QStringLiteral("nonprinting_layer_count")).toInt(-1);
            if (!current() || result.value(QStringLiteral("revision")).toString() != revision ||
                result.value(QStringLiteral("view")).toString() != view || !unsupported.isArray() ||
                count < 0 || paths < 0 || curves < 0 || labels < 0 || hidden < 0 ||
                nonprinting < 0 || blocks < 0 || inserts < 0) {
                report(trSheet("The drawing or export response changed. Reopen Export DXF."));
                return;
            }
            const auto skipped = unsupported.toArray();
            if (!skipped.isEmpty()) {
                for (const auto& item : skipped)
                    items->addItem(item.toString());
                items->show();
                report(
                    trSheet(
                        "Unsupported items: %1. Use lines, polylines, curves or "
                        "plain ASCII labels. Use only unnested blocks without rotation, scaling "
                        "or mirroring. Geometry supports line patterns and standard DXF "
                        "plot weights. Remove custom colors and screen widths. "
                        "Labels need one line, up to 255 characters, without bindings, "
                        "edge spaces, markup or CAD controls. Electrical items cannot be exported. "
                        "No file was written.")
                        .arg(skipped.size()));
                return;
            }
            if (blocks > inserts || (blocks == 0 && inserts != 0)) {
                report(trSheet("Invalid block counts. Reopen Export DXF."));
                return;
            }
            if (count == 0 && paths == 0 && curves == 0 && labels == 0) {
                report(trSheet("Draw geometry or a plain label in model space before exporting."));
                return;
            }
            bytes = result.value(QStringLiteral("dxf")).toString().toUtf8();
            if (bytes.isEmpty()) {
                report(trSheet("No DXF data was returned."));
                return;
            }
            report(trSheet(
                       "Editable lines: %1. Polylines: %2. Curves: %3. Labels: %4. "
                       "Blocks: %7. Insertions: %8. Block members count once per definition. "
                       "Units: millimetres. "
                       "Drawing Y is reversed for DXF. Layer names and AIMORA identities "
                       "are included. Hidden layers included: %5. Nonprinting layers included: %6.")
                       .arg(count)
                       .arg(paths)
                       .arg(curves)
                       .arg(labels)
                       .arg(hidden)
                       .arg(nonprinting)
                       .arg(blocks)
                       .arg(inserts) +
                   (labels > 0 ? trSheet(" Single-line ASCII TEXT uses a left baseline and nominal "
                                         "10 pt height. The reader supplies the Standard font. "
                                         "Glyphs and spacing may vary.")
                               : QString{}));
            save->setEnabled(true);
        });
    QObject::connect(&client, &protocol::ServiceClient::disconnected, &dialog, &QDialog::reject);
    QObject::connect(&client, &QObject::destroyed, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() == QDialog::Accepted && !bytes.isEmpty())
        saveOutput(parent, bytes, current, true);
}

std::optional<QJsonObject> editSheetIndex(QWidget* parent, const QJsonObject& paper) {
    const auto index = paper.value(QStringLiteral("index")).toObject();
    QDialog dialog{parent};
    dialog.setWindowTitle(trSheet("Schedule, Legend and Notes"));
    auto* layout = new QFormLayout{&dialog};
    auto* equipment = new QCheckBox{trSheet("Equipment and cable schedule"), &dialog};
    auto* legend = new QCheckBox{trSheet("Symbol legend"), &dialog};
    equipment->setChecked(index.value(QStringLiteral("equipment")).toBool());
    legend->setChecked(index.value(QStringLiteral("legend")).toBool());
    layout->addRow(equipment);
    layout->addRow(legend);
    layout->addRow(new QLabel{
        trSheet("Sheet references follow visible equipment anchors in model viewports."), &dialog});
    const auto notes = index.value(QStringLiteral("notes")).toArray();
    QList<QLineEdit*> fields;
    for (int i = 0; i < 6; ++i) {
        auto* field = new QLineEdit{&dialog};
        field->setMaxLength(72);
        if (i < notes.size())
            field->setText(notes.at(i).toString());
        layout->addRow(trSheet("General note %1").arg(i + 1), field);
        fields.append(field);
    }
    auto* buttons = new QDialogButtonBox{QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog};
    layout->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    QJsonArray rows;
    for (const auto* field : fields) {
        const auto text = field->text().trimmed();
        if (!text.isEmpty())
            rows.append(text);
    }
    return QJsonObject{{QStringLiteral("equipment"), equipment->isChecked()},
                       {QStringLiteral("legend"), legend->isChecked()},
                       {QStringLiteral("notes"), rows}};
}

void plotSheets(QWidget* parent,
                protocol::ServiceClient& client,
                const QString& project,
                const QString& revision,
                const QJsonArray& sheets,
                const QString& previewView,
                const std::function<bool()>& current) {
    if (sheets.isEmpty())
        return;
    QDialog dialog{parent};
    const bool single = !previewView.isEmpty();
    const auto title = single ? trSheet("Preparing Print Preview") : trSheet("Export Sheet Set");
    dialog.setWindowTitle(title);
    auto* first = new QComboBox{&dialog};
    auto* last = new QComboBox{&dialog};
    for (const auto& record : sheets) {
        const auto label = QStringLiteral("%1 · %2")
                               .arg(first->count() + 1)
                               .arg(record.toObject().value(QStringLiteral("name")).toString());
        first->addItem(label);
        last->addItem(label);
    }
    last->setCurrentIndex(last->count() - 1);
    if (single) {
        int selected = -1;
        for (int i = 0; i < first->count(); ++i)
            if (sheets.at(i).toObject().value(QStringLiteral("id")).toString() == previewView)
                selected = i;
        if (selected < 0) {
            QMessageBox::warning(
                parent, title, trSheet("The active paper view is missing from this document."));
            return;
        }
        first->setCurrentIndex(selected);
        last->setCurrentIndex(selected);
    }
    auto* form = new QFormLayout{&dialog};
    form->addRow(trSheet("First sheet"), first);
    form->addRow(trSheet("Last sheet"), last);
    auto* style = new StyleControls{&dialog};
    form->addRow(style);
    auto* status =
        new QLabel{trSheet("Use each sheet’s paper size. Lettering uses DejaVu Sans."), &dialog};
    status->setTextFormat(Qt::PlainText);
    form->addRow(status);
    auto* buttons = new QDialogButtonBox{QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog};
    form->addRow(buttons);
    using Client = protocol::ServiceClient;
    QString request;
    QJsonArray rows;
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    const auto submit = [&]() {
        if (!current()) {
            status->setText(trSheet("Reopen the sheet set after the project is ready."));
            return;
        }
        if (first->currentIndex() > last->currentIndex()) {
            status->setText(trSheet("Choose a last sheet at or after the first."));
            return;
        }
        const QJsonObject range{{QStringLiteral("first"), first->currentIndex() + 1},
                                {QStringLiteral("last"), last->currentIndex() + 1}};
        request = client.sendRequest(protocol::generated::Method::ProjectDescribe,
                                     {{QStringLiteral("project_id"), project},
                                      {QStringLiteral("base_revision"), revision},
                                      {QStringLiteral("sheet_range"), range}});
        if (request.isEmpty()) {
            status->setText(trSheet("Could not request the sheets."));
            return;
        }
        first->setEnabled(false);
        last->setEnabled(false);
        buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
        status->setText(trSheet("Preparing sheets…"));
    };
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, submit);
    QObject::connect(&client,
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
                             first->setEnabled(true);
                             last->setEnabled(true);
                             buttons->button(QDialogButtonBox::Ok)->setEnabled(true);
                             return;
                         }
                         rows = result.value(QStringLiteral("pages")).toArray();
                         if (result.value(QStringLiteral("revision")).toString() != revision ||
                             rows.size() != last->currentIndex() - first->currentIndex() + 1) {
                             status->setText(trSheet(
                                 "The service did not return this revision and page range."));
                             return;
                         }
                         dialog.accept();
                     });
    QObject::connect(&client, &Client::disconnected, &dialog, &QDialog::reject);
    QObject::connect(&client, &QObject::destroyed, &dialog, &QDialog::reject);
    if (single) {
        form->setRowVisible(first, false);
        form->setRowVisible(last, false);
        form->setRowVisible(style, false);
        buttons->button(QDialogButtonBox::Ok)->hide();
        QTimer::singleShot(0, &dialog, submit);
    }
    if (dialog.exec() != QDialog::Accepted || !current())
        return;
    if (single) {
        const auto row = rows.first().toObject();
        if (row.value(QStringLiteral("position")).toInteger() != first->currentIndex() + 1 ||
            row.value(QStringLiteral("view")).toString() != previewView) {
            QMessageBox::warning(parent, title, trSheet("The service returned a different sheet."));
            return;
        }
        previewSheet(
            parent, row.value(QStringLiteral("scene")).toObject(), revision, previewView, current);
        return;
    }
    QList<std::shared_ptr<const canvas::RetainedScene>> retained;
    QList<PlotPage> pages;
    const auto settings = style->value();
    QStringList overlaps;
    qsizetype remaining = canvas::SceneLimits{}.maximumBytes;
    for (const auto& value : rows) {
        const auto row = value.toObject();
        const auto index = first->currentIndex() + pages.size();
        const auto view = sheets.at(index).toObject().value(QStringLiteral("id")).toString();
        auto decoded = decodePlotScene(row.value(QStringLiteral("scene")).toObject(), settings);
        if (row.value(QStringLiteral("position")).toInteger() != index + 1 ||
            row.value(QStringLiteral("view")).toString() != view || !decoded.scene ||
            !decoded.scene->page() || !decoded.unsupportedOwnerIds.isEmpty() ||
            !decoded.indexWarning.isEmpty()) {
            QMessageBox::warning(
                parent,
                title,
                trSheet("Sheet %1 is incomplete or out of order. Check its print preview.")
                    .arg(index + 1));
            return;
        }
        if (decoded.possibleTitleOverlap || !decoded.crossedLabel.isEmpty() ||
            mayClipLabel(*decoded.scene) || mayOverlapLabels(*decoded.scene))
            overlaps.append(QString::number(index + 1));
        remaining -= decoded.scene->statistics().estimatedBytes;
        if (remaining < 0) {
            QMessageBox::warning(
                parent,
                title,
                trSheet("The plot exceeds the drawing memory budget. Choose fewer sheets."));
            return;
        }
        retained.append(decoded.scene);
        pages.append(PlotPage{std::cref(*decoded.scene), view});
    }
    if (!overlaps.isEmpty() &&
        QMessageBox::warning(
            parent,
            title,
            trSheet("Check label clipping, overlap and wire crossings on sheets %1. Continue?")
                .arg(overlaps.join(QStringLiteral(", "))),
            QMessageBox::Ok | QMessageBox::Cancel,
            QMessageBox::Cancel) != QMessageBox::Ok)
        return;
    savePdf(parent, plotSheetSetPdf(pages, revision, settings), current);
}
void previewSheet(QWidget* parent,
                  const QJsonObject& payload,
                  const QString& revision,
                  const QString& view,
                  const std::function<bool()>& current) {
    const auto title = trSheet("Print Preview");
    auto decoded = decodePlotScene(payload);
    if (!decoded.scene || !decoded.scene->page()) {
        QMessageBox::warning(parent, title, decoded.error);
        return;
    }
    QDialog dialog{parent};
    dialog.setWindowTitle(title);
    dialog.resize(980, 720);
    auto* layout = new QVBoxLayout{&dialog};
    const auto bounds = decoded.scene->page()->bounds;
    auto* heading = new QLabel{
        trSheet("Current sheet   %1 × %2 mm").arg(bounds.width()).arg(bounds.height()), &dialog};
    layout->addWidget(heading);
    auto* style = new StyleControls{&dialog};
    layout->addWidget(style);
    auto* warning = new QLabel{&dialog};
    warning->setTextFormat(Qt::PlainText);
    warning->setWordWrap(true);
    layout->addWidget(warning);
    auto* scroll = new QScrollArea{&dialog};
    auto* page = new PaperPreview{decoded.scene, scroll};
    scroll->setWidget(page);
    scroll->setWidgetResizable(true);
    scroll->setAlignment(Qt::AlignCenter);
    layout->addWidget(scroll, 1);
    auto* zoom = new QSlider{Qt::Horizontal, &dialog};
    zoom->setAccessibleName(trSheet("Preview zoom"));
    zoom->setRange(100, 400);
    zoom->setValue(100);
    layout->addWidget(zoom);
    QObject::connect(zoom, &QSlider::valueChanged, &dialog, [scroll, page, bounds](int percent) {
        const auto area = scroll->maximumViewportSize();
        const qreal scale =
            std::min(area.width() / bounds.width(), area.height() / bounds.height());
        page->setMinimumSize(percent == 100 ? QSize{0, 0}
                                            : (bounds.size() * (scale * percent / 100.0)).toSize());
    });
    auto* buttons = new QDialogButtonBox{QDialogButtonBox::Close, &dialog};
    auto* print = buttons->addButton(trSheet("Print..."), QDialogButtonBox::ActionRole);
    QObject::connect(print, &QPushButton::clicked, &dialog, [&dialog, &decoded, current]() {
        const auto scene = decoded.scene;
        const auto label = trSheet("Print");
        if (QPrinterInfo::availablePrinterNames().isEmpty()) {
            QMessageBox::information(
                &dialog,
                label,
                trSheet("No printers are configured. Use Export PDF or add a system printer."));
            return;
        }
        QPrinter device{QPrinter::HighResolution};
        device.setDocName(trSheet("AIMORA drawing"));
        const auto sheet = scene->page()->bounds.size();
        const auto portrait = sheet.width() > sheet.height() ? sheet.transposed() : sheet;
        device.setPageSize(QPageSize{portrait, QPageSize::Millimeter});
        device.setPageOrientation(sheet.width() > sheet.height() ? QPageLayout::Landscape
                                                                 : QPageLayout::Portrait);
        QPrintDialog native{&device, &dialog};
        native.setOptions(QAbstractPrintDialog::PrintShowPageSize |
                          QAbstractPrintDialog::PrintCollateCopies);
        if (native.exec() != QDialog::Accepted)
            return;
        if (device.outputFormat() != QPrinter::NativeFormat || !device.outputFileName().isEmpty()) {
            QMessageBox::warning(&dialog, label, trSheet("Use Export PDF for file output."));
            return;
        }
        device.setFullPage(false);
        QDialog options{&dialog};
        options.setWindowTitle(trSheet("Confirm print scale"));
        auto* form = new QFormLayout{&options};
        auto* mode = new QComboBox{&options};
        mode->addItem(trSheet("Actual size (1:1)"), static_cast<int>(PrintSizing::Actual));
        mode->addItem(trSheet("Fit to printable area"), static_cast<int>(PrintSizing::Fit));
        mode->addItem(trSheet("Tile at 1:1 across pages"), static_cast<int>(PrintSizing::Tile));
        form->addRow(trSheet("Scale"), mode);
        const auto area = device.pageLayout().paintRect(QPageLayout::Millimeter).size();
        form->addRow(new QLabel{
            trSheet("Printable area %1 × %2 mm").arg(area.width()).arg(area.height()), &options});
        auto* details = new QLabel{&options};
        form->addRow(details);
        auto* confirm =
            new QDialogButtonBox{QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &options};
        confirm->button(QDialogButtonBox::Ok)->setText(label);
        form->addRow(confirm);
        auto sizing = [mode]() { return static_cast<PrintSizing>(mode->currentData().toInt()); };
        const auto update = [&]() {
            const auto plan = planPrint(sheet, area, sizing());
            confirm->button(QDialogButtonBox::Ok)->setEnabled(plan.error.isEmpty());
            details->setText(plan.error.isEmpty() ?
                trSheet("%1% · %2 across × %3 down · %4 copies")
                                                        .arg(100 * plan.scale, 0, 'f', 2)
                                                        .arg(plan.columns)
                                                        .arg(plan.rows)
                                                        .arg(device.copyCount())
                                                  : plan.error);
        };
        QObject::connect(mode, &QComboBox::currentIndexChanged, &options, update);
        update();
        QObject::connect(confirm, &QDialogButtonBox::accepted, &options, &QDialog::accept);
        QObject::connect(confirm, &QDialogButtonBox::rejected, &options, &QDialog::reject);
        if (options.exec() != QDialog::Accepted)
            return;
        if (!current()) {
            QMessageBox::warning(
                &dialog, label, trSheet("Reopen Print Preview for the current drawing."));
            return;
        }
        const auto error = printSheet(device, *scene, sizing());
        if (!error.isEmpty())
            QMessageBox::warning(&dialog, label, error);
    });
    auto* pdf = buttons->addButton(trSheet("Export PDF..."), QDialogButtonBox::ActionRole);
    layout->addWidget(
        new QLabel{trSheet("Preview and PDF use DejaVu Sans for all lettering."), &dialog});
    QObject::connect(
        pdf, &QPushButton::clicked, &dialog, [&dialog, &decoded, revision, view, current, style]() {
            savePdf(&dialog, plotSheetPdf(*decoded.scene, revision, view, style->value()), current);
        });
    const auto showScene = [&](DrawingSceneDecodeResult next) {
        QStringList issues;
        if (!next.scene || !next.scene->page())
            issues.append(next.error);
        if (!next.unsupportedOwnerIds.isEmpty())
            issues.append(trSheet("Some objects have no supported display."));
        if (next.scene && mayClipLabel(*next.scene))
            issues.append(trSheet("A label may be clipped. Check the paper or viewport boundary."));
        if (next.scene && mayOverlapLabels(*next.scene))
            issues.append(trSheet("Labels may overlap. Check their positions before printing."));
        if (!next.crossedLabel.isEmpty())
            issues.append(
                trSheet("A wire may cross “%1”. Check its clearance.").arg(next.crossedLabel));
        if (next.possibleTitleOverlap)
            issues.append(trSheet("Drawing geometry may overlap the title block."));
        if (!next.indexWarning.isEmpty())
            issues.append(next.indexWarning);
        warning->setText(issues.join(QStringLiteral(" ")));
        warning->setVisible(!issues.isEmpty());
        const bool allowed = next.scene && next.scene->page() &&
                             next.unsupportedOwnerIds.isEmpty() && next.indexWarning.isEmpty();
        print->setEnabled(allowed);
        pdf->setEnabled(allowed);
        if (next.scene && next.scene->page()) {
            decoded = std::move(next);
            page->setScene(decoded.scene);
        }
    };
    showScene(std::move(decoded));
    const auto refresh = [&]() {
        const auto settings = style->value();
        showScene(decodePlotScene(payload, settings));
    };
    QObject::connect(style->ink, &QComboBox::currentIndexChanged, &dialog, refresh);
    QObject::connect(style->lineweights, &QCheckBox::toggled, &dialog, refresh);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.exec();
}
} // namespace aimora::studio::shell
