// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include "aimora/studio/canvas/retained_scene.hpp"

#include <functional>
namespace aimora::studio::shell {
inline std::optional<QRectF>
drawingBounds(const canvas::RetainedScene& scene,
              const std::function<bool(canvas::SceneItemId)>& selected = {}) {
    QRectF extent;
    bool hasExtent = false;
    const auto includeBounds = [&extent, &hasExtent](const QRectF& bounds) {
        extent = hasExtent ? extent.united(bounds) : bounds;
        hasExtent = true;
    };
    for (qsizetype index = 0; index < scene.segments().bounds.size(); ++index) {
        if (!selected || selected(scene.segments().ids[index])) {
            includeBounds(scene.segments().bounds[index]);
        }
    }
    for (const auto& instance : scene.symbolInstances()) {
        if (!selected || selected(instance.id)) {
            includeBounds(instance.bounds);
        }
    }
    for (const auto& text : scene.texts()) {
        if (!selected || selected(text.id)) {
            includeBounds(text.bounds);
        }
    }
    if (!selected && !hasExtent && scene.page().has_value()) {
        includeBounds(scene.page()->bounds);
    }
    return hasExtent ? std::optional<QRectF>{extent} : std::nullopt;
}
} // namespace aimora::studio::shell
