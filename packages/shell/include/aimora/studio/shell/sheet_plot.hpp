// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include "aimora/studio/canvas/painter_scene_renderer.hpp"
namespace aimora::studio::shell {
void paintSheet(QPainter& painter, const canvas::RetainedScene& scene, QSizeF area);
struct SheetPdf final {
    QByteArray bytes;
    QString error;
};
[[nodiscard]] SheetPdf
plotSheetPdf(const canvas::RetainedScene& scene, const QString& revision, const QString& view);
} // namespace aimora::studio::shell
