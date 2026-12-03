// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include <QPointF>
#include <array>
#include <cmath>
#include <optional>

namespace aimora::studio::canvas {

// Resolve only adjacent segments of one retained primitive, including its closed seam.
// Scanning occurs once at the primitive's first segment; total work remains linear.
template <typename SegmentStorage>
[[nodiscard]] inline std::optional<qsizetype> precedingStrokeSegment(const SegmentStorage& buffer,
                                                                     qsizetype index) {
    if (index < 0 || index >= buffer.size() || buffer.exactLinear[index] == 0) {
        return std::nullopt;
    }
    qsizetype previous = index - 1;
    if (index == 0 || buffer.ids[previous] != buffer.ids[index]) {
        previous = index;
        while (previous + 1 < buffer.size() && buffer.ids[previous + 1] == buffer.ids[index]) {
            ++previous;
        }
        if (previous == index) {
            return std::nullopt;
        }
    }
    if (buffer.exactLinear[previous] == 0 ||
        buffer.styleIndices[index] != buffer.styleIndices[previous] ||
        buffer.starts[index] != buffer.ends[previous]) {
        return std::nullopt;
    }
    return previous;
}

// A bounded sharp outer join, shared by the retained GPU and reference painters.
// Collinear strokes need no extra geometry; acute corners fall back to a bevel.
[[nodiscard]] inline std::optional<std::array<QPointF, 4>>
strokeJoin(const QPointF& start, const QPointF& corner, const QPointF& end, qreal width) {
    const QPointF first = corner - start;
    const QPointF second = end - corner;
    const qreal firstLength = std::hypot(first.x(), first.y());
    const qreal secondLength = std::hypot(second.x(), second.y());
    if (!std::isfinite(firstLength) || !std::isfinite(secondLength) || !std::isfinite(width) ||
        width <= 0.0 || firstLength <= 0.0001 || secondLength <= 0.0001) {
        return std::nullopt;
    }
    const QPointF incoming = first / firstLength;
    const QPointF outgoing = second / secondLength;
    const qreal cross = incoming.x() * outgoing.y() - incoming.y() * outgoing.x();
    if (std::abs(cross) <= 1e-9) {
        return std::nullopt;
    }
    const qreal halfWidth = width / 2.0;
    const qreal side = cross > 0.0 ? -1.0 : 1.0;
    const QPointF firstNormal{-incoming.y(), incoming.x()};
    const QPointF secondNormal{-outgoing.y(), outgoing.x()};
    const QPointF outerFirst = corner + firstNormal * (side * halfWidth);
    const QPointF outerSecond = corner + secondNormal * (side * halfWidth);
    const qreal denominator = 1.0 + incoming.x() * outgoing.x() + incoming.y() * outgoing.y();
    QPointF tip = corner;
    if (denominator > 1e-9) {
        const QPointF candidate =
            corner + (firstNormal + secondNormal) * (side * halfWidth / denominator);
        if (std::isfinite(candidate.x()) && std::isfinite(candidate.y()) &&
            std::hypot(candidate.x() - corner.x(), candidate.y() - corner.y()) <= 4.0 * halfWidth) {
            tip = candidate;
        }
    }
    return std::array<QPointF, 4>{outerFirst, tip, outerSecond, corner};
}

} // namespace aimora::studio::canvas
