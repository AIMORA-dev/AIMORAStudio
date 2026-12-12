// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include "aimora/studio/canvas/painter_scene_renderer.hpp"
#include "aimora/studio/shell/drawing_scene_transport.hpp"

#include <functional>
class QPrinter;
namespace aimora::studio::shell {
enum class PrintSizing { Actual, Fit, Tile };
struct PrintPlan final {
    QSizeF sheetMm;
    QSizeF printableMm;
    qreal scale{1.0};
    int columns{1};
    int rows{1};
    QString error;
};
[[nodiscard]] PrintPlan planPrint(QSizeF sheetMm, QSizeF printableMm, PrintSizing sizing);
[[nodiscard]] QString
printSheet(QPrinter& device, const canvas::RetainedScene& scene, PrintSizing sizing);
void paintSheet(QPainter& painter, const canvas::RetainedScene& scene, QSizeF area);
[[nodiscard]] bool mayClipLabel(const canvas::RetainedScene& scene);
[[nodiscard]] bool mayOverlapLabels(const canvas::RetainedScene& scene);
[[nodiscard]] int printTileIndex(qint64 ordinal, int pages, int copies, bool collate, bool reverse);
struct SheetPdf final {
    QByteArray bytes;
    QString error;
};
struct PlotStyle final {
    PlotInk ink{PlotInk::Color};
    bool lineweights{true};
};
[[nodiscard]] DrawingSceneDecodeResult decodePlotScene(const QJsonObject& payload,
                                                       PlotStyle style = {});
struct PlotPage final {
    std::reference_wrapper<const canvas::RetainedScene> scene;
    QString view;
};
[[nodiscard]] SheetPdf
plotSheetSetPdf(const QList<PlotPage>& pages, const QString& revision, PlotStyle style = {});
[[nodiscard]] SheetPdf plotSheetPdf(const canvas::RetainedScene& scene,
                                    const QString& revision,
                                    const QString& view,
                                    PlotStyle style = {});
} // namespace aimora::studio::shell
