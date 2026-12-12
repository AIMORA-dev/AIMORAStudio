// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "sheet_dialogs.hpp"

#include "aimora/studio/canvas/painter_scene_renderer.hpp"
#include "aimora/studio/shell/drawing_scene_transport.hpp"

#include <QCheckBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QScrollArea>
#include <QSlider>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace aimora::studio::shell {
namespace {

QString trSheet(const char* label) {
    return QCoreApplication::translate("DrawingSheet", label);
}

class PaperPreview final : public QWidget {
  public:
    explicit PaperPreview(std::shared_ptr<const canvas::RetainedScene> scene, QWidget* parent)
        : QWidget{parent}, scene_{std::move(scene)} {
        setAccessibleName(trSheet("Paper preview"));
    }

  protected:
    void paintEvent(QPaintEvent*) override {
        const auto bounds = scene_->page()->bounds;
        const qreal factor = std::min(width() / bounds.width(), height() / bounds.height());
        QPainter painter{this};
        painter.setClipRect(QRectF{(width() - factor * bounds.width()) / 2,
                                   (height() - factor * bounds.height()) / 2,
                                   factor * bounds.width(),
                                   factor * bounds.height()});
        canvas::RenderPalette palette;
        palette.canvas = Qt::white;
        palette.text = Qt::black;
        palette.gridVisible = false;
        palette.gridMajor = Qt::transparent;
        static_cast<void>(canvas::PainterSceneRenderer{}.render(
            painter, *scene_, {bounds.center(), factor}, size(), palette));
    }

  private:
    std::shared_ptr<const canvas::RetainedScene> scene_;
};
} // namespace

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

void previewSheet(QWidget* parent, const QJsonObject& payload) {
    const auto title = trSheet("Print Preview");
    if (!payload.contains(QStringLiteral("paper"))) {
        QMessageBox::information(
            parent, title, trSheet("Choose a paper sheet in View → Drawing Views first."));
        return;
    }
    auto decoded = decodeDrawingScene(payload, Qt::black, true, Qt::white);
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
    QStringList warnings;
    if (!decoded.unsupportedOwnerIds.isEmpty())
        warnings.append(trSheet("Some objects have no supported display."));
    if (decoded.possibleTitleOverlap)
        warnings.append(trSheet("Drawing geometry may overlap the title block."));
    if (!decoded.indexWarning.isEmpty())
        warnings.append(decoded.indexWarning);
    if (!warnings.isEmpty()) {
        auto* warning = new QLabel{&dialog};
        warning->setTextFormat(Qt::PlainText);
        warning->setText(warnings.join(QStringLiteral(" ")));
        warning->setWordWrap(true);
        layout->addWidget(warning);
    }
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
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.exec();
}
} // namespace aimora::studio::shell
