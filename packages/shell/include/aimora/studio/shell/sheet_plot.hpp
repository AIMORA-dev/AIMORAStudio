// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include "aimora/studio/canvas/painter_scene_renderer.hpp"

#include <functional>
namespace aimora::studio::shell {
void paintSheet(QPainter& painter, const canvas::RetainedScene& scene, QSizeF area);
struct SheetPdf final {
    QByteArray bytes;
    QString error;
};
struct PlotPage final {
    std::reference_wrapper<const canvas::RetainedScene> scene;
    QString view;
};
[[nodiscard]] SheetPdf plotSheetSetPdf(const QList<PlotPage>& pages, const QString& revision);
[[nodiscard]] SheetPdf
plotSheetPdf(const canvas::RetainedScene& scene, const QString& revision, const QString& view);
} // namespace aimora::studio::shell
