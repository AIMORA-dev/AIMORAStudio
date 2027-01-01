// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/canvas/paragraph_layout.hpp"
#include "aimora/studio/shell/studio_shell.hpp"
#include "drawing_bounds.hpp"

#include <QContextMenuEvent>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEvent>
#include <QHash>
#include <QInputDialog>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QPushButton>
#include <QSet>
#include <QStackedLayout>
#include <QVariant>
#include <QWheelEvent>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <numbers>
#include <utility>

namespace aimora::studio::shell {
namespace {

constexpr qsizetype maximumNearbyRecords = 128;
constexpr qsizetype maximumPortCandidates = 1'024;
constexpr qreal minimumMarqueePixels = 3.0;
constexpr qreal crosshairRadiusPixels = 10.0;
constexpr qreal gripRadiusPixels = 4.0;

[[nodiscard]] std::optional<std::array<QPointF, 3>>
affineEllipseAxes(const canvas::RetainedScene& scene, quint64 owner) {
    const auto& instances = scene.symbolInstances();
    const auto instance = std::find_if(instances.cbegin(),
                                       instances.cend(),
                                       [owner](const auto& item) { return item.id == owner; });
    const auto& geometries = scene.symbolGeometries();
    if (instance == instances.cend() || instance->geometryIndex < 0 ||
        instance->geometryIndex >= geometries.size()) {
        return std::nullopt;
    }
    const auto& geometry = geometries[instance->geometryIndex];
    if (geometry.key != owner || geometry.detail.analyticRadials.size() != 1) {
        return std::nullopt;
    }
    const auto& ellipse = geometry.detail.analyticRadials.front();
    if (ellipse.id != owner || ellipse.kind != canvas::PrimitiveKind::Ellipse ||
        !instance->transform.isAffine() || !instance->transform.isInvertible()) {
        return std::nullopt;
    }
    return std::array<QPointF, 3>{
        instance->transform.map(ellipse.center),
        instance->transform.map(ellipse.center + QPointF{ellipse.radiusX, 0.0}),
        instance->transform.map(ellipse.center + QPointF{0.0, ellipse.radiusY})};
}

class DrawingInteractionSurface final : public QWidget {
  public:
    using PaintHandler = std::function<void(QPainter& painter, const QSizeF& pixelExtent)>;

    DrawingInteractionSurface(PaintHandler paintHandler, QWidget* parent)
        : QWidget{parent}, paintHandler_{std::move(paintHandler)} {
        setObjectName(QStringLiteral("aimoraDrawingInteractionSurface"));
        setAccessibleName(tr("Precision drawing interaction surface"));
        setAccessibleDescription(
            tr("Crosshair, selection, snapping, grips, guides, and command previews."));
        setAttribute(Qt::WA_NoSystemBackground);
        setAttribute(Qt::WA_TranslucentBackground);
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
        setAcceptDrops(true);
    }

  protected:
    void paintEvent(QPaintEvent* event) override {
        Q_UNUSED(event);
        QPainter painter{this};
        painter.setRenderHint(QPainter::Antialiasing);
        paintHandler_(painter, size());
    }

  private:
    PaintHandler paintHandler_;
};

[[nodiscard]] commands::SelectionOperation
selectionOperation(const Qt::KeyboardModifiers modifiers) noexcept {
    if (modifiers.testFlag(Qt::AltModifier)) {
        return commands::SelectionOperation::Subtract;
    }
    if (modifiers.testFlag(Qt::ControlModifier)) {
        return commands::SelectionOperation::Toggle;
    }
    if (modifiers.testFlag(Qt::ShiftModifier)) {
        return commands::SelectionOperation::Add;
    }
    return commands::SelectionOperation::Replace;
}

[[nodiscard]] QVector<commands::SelectionRecord>
selectionRecords(const QVector<canvas::SpatialRecord>& spatialRecords) {
    QVector<commands::SelectionRecord> records;
    records.reserve(spatialRecords.size());
    for (const canvas::SpatialRecord& record : spatialRecords) {
        if (record.kind == canvas::SceneItemKind::Page ||
            record.kind == canvas::SceneItemKind::Overlay) {
            continue;
        }
        records.append({record.id, record.bounds});
    }
    return records;
}

[[nodiscard]] std::optional<QPointF>
projectTransformedArcSnap(const canvas::AnalyticRadialGeometry& curve,
                          const QTransform& transform,
                          const QPointF& cursor,
                          const std::optional<QPointF>& anchor,
                          commands::SnapKind kind);

void appendSegmentCandidates(QVector<commands::SnapCandidate>& candidates,
                             const canvas::RetainedScene& scene,
                             const canvas::SpatialRecord& record,
                             const QPointF& scenePoint,
                             const std::optional<QPointF>& anchor,
                             const commands::SnapKind segmentKind,
                             const qreal toleranceScene) {
    const canvas::SegmentBuffer& segments = scene.segments();
    if (record.index < 0 || record.index >= segments.size()) {
        return;
    }
    const QPointF start = segments.starts[record.index];
    const QPointF end = segments.ends[record.index];
    candidates.append({record.id, start, commands::SnapKind::Endpoint, {}});
    candidates.append({record.id, end, commands::SnapKind::Endpoint, {}});
    candidates.append({record.id, (start + end) / 2.0, commands::SnapKind::Midpoint, {}});
    if (segmentKind == commands::SnapKind::Tangent || segmentKind == commands::SnapKind::Nearest) {
        if (record.index >= segments.analyticRadialIndices.size()) {
            return;
        }
        const quint32 curveIndex = segments.analyticRadialIndices[record.index];
        if (curveIndex == canvas::noAnalyticRadialIndex ||
            curveIndex >= segments.analyticRadials.size()) {
            if (segmentKind == commands::SnapKind::Tangent) {
                return;
            }
        } else {
            const canvas::AnalyticRadialGeometry& curve = segments.analyticRadials[curveIndex];
            const bool circular = curve.radiusX == curve.radiusY;
            if (!circular && std::abs(curve.sweepDegrees) < 360.0 - 1e-9) {
                if (const auto point = projectTransformedArcSnap(
                        curve, QTransform{}, scenePoint, anchor, segmentKind)) {
                    candidates.append({record.id, *point, segmentKind, {}});
                }
                return;
            }
            const auto point =
                segmentKind == commands::SnapKind::Tangent
                    ? anchor.has_value()
                          ? circular ? commands::projectCircularTangentSnap(curve.center,
                                                                            curve.radiusX,
                                                                            curve.startDegrees,
                                                                            curve.sweepDegrees,
                                                                            *anchor,
                                                                            scenePoint)
                                     : commands::projectEllipticTangentSnap(curve.center,
                                                                            curve.radiusX,
                                                                            curve.radiusY,
                                                                            *anchor,
                                                                            scenePoint)
                          : std::nullopt
                : circular ? commands::projectCircularNearestSnap(curve.center,
                                                                  curve.radiusX,
                                                                  curve.startDegrees,
                                                                  curve.sweepDegrees,
                                                                  scenePoint)
                           : commands::projectEllipticNearestSnap(
                                 curve.center, curve.radiusX, curve.radiusY, scenePoint);
            if (point.has_value()) {
                candidates.append({record.id, *point, segmentKind, {}});
            }
            return;
        }
        if (segmentKind == commands::SnapKind::Tangent) {
            return;
        }
    }
    if (record.index >= segments.exactLinear.size() || !segments.exactLinear[record.index] ||
        segmentKind == commands::SnapKind::None ||
        (segmentKind == commands::SnapKind::Perpendicular && !anchor.has_value())) {
        return;
    }
    if (segmentKind == commands::SnapKind::Extension) {
        if (const auto point = commands::projectLineExtensionSnap(
                QLineF{start, end}, scenePoint, toleranceScene * 4.0)) {
            candidates.append({record.id, *point, segmentKind, {}});
        }
        return;
    }
    const QPointF reference =
        segmentKind == commands::SnapKind::Perpendicular ? *anchor : scenePoint;
    if (const auto point =
            commands::projectSegmentSnap(QLineF{start, end}, reference, segmentKind)) {
        candidates.append({record.id, *point, segmentKind, {}});
    }
}

[[nodiscard]] QString snapIndicatorLabel(const commands::SnapKind kind) {
    switch (kind) {
    case commands::SnapKind::None:
        return {};
    case commands::SnapKind::Grid:
        return QStringLiteral("GRID");
    case commands::SnapKind::Alignment:
        return QStringLiteral("ALIGN");
    case commands::SnapKind::Center:
        return QStringLiteral("CEN");
    case commands::SnapKind::Midpoint:
        return QStringLiteral("MID");
    case commands::SnapKind::Intersection:
        return QStringLiteral("INT");
    case commands::SnapKind::Endpoint:
        return QStringLiteral("END");
    case commands::SnapKind::ElectricalPort:
        return QStringLiteral("PORT");
    case commands::SnapKind::Nearest:
        return QStringLiteral("NEAR");
    case commands::SnapKind::Perpendicular:
        return QStringLiteral("PERP");
    case commands::SnapKind::Tangent:
        return QStringLiteral("TAN");
    case commands::SnapKind::Extension:
        return QStringLiteral("EXT");
    }
    return {};
}

void appendBoundsCandidates(QVector<commands::SnapCandidate>& candidates,
                            const canvas::SpatialRecord& record) {
    const QRectF bounds = record.bounds.normalized();
    candidates.append({record.id, bounds.center(), commands::SnapKind::Center, {}});
    candidates.append({record.id, bounds.topLeft(), commands::SnapKind::Endpoint, {}});
    candidates.append({record.id, bounds.topRight(), commands::SnapKind::Endpoint, {}});
    candidates.append({record.id, bounds.bottomLeft(), commands::SnapKind::Endpoint, {}});
    candidates.append({record.id, bounds.bottomRight(), commands::SnapKind::Endpoint, {}});
}

[[nodiscard]] std::optional<QPointF>
projectTransformedEllipseSnap(const canvas::AnalyticRadialGeometry& curve,
                              const QTransform& transform,
                              const QPointF& cursor,
                              const std::optional<QPointF>& anchor,
                              const commands::SnapKind kind) {
    if (!transform.isAffine() || curve.radiusX <= 0.0 || curve.radiusY <= 0.0) {
        return std::nullopt;
    }
    const QPointF center = transform.map(curve.center);
    const QPointF horizontal{transform.m11() * curve.radiusX, transform.m12() * curve.radiusX};
    const QPointF vertical{transform.m21() * curve.radiusY, transform.m22() * curve.radiusY};
    const qreal scale = std::max(std::hypot(horizontal.x(), horizontal.y()),
                                 std::hypot(vertical.x(), vertical.y()));
    if (!std::isfinite(scale) || scale <= 0.0 || !std::isfinite(center.x()) ||
        !std::isfinite(center.y())) {
        return std::nullopt;
    }
    const QPointF first = horizontal / scale;
    const QPointF second = vertical / scale;
    const qreal xx = first.x() * first.x() + second.x() * second.x();
    const qreal yy = first.y() * first.y() + second.y() * second.y();
    const qreal xy = first.x() * first.y() + second.x() * second.y();
    const qreal discriminant = std::hypot(xx - yy, 2.0 * xy);
    const qreal majorNormalized = std::sqrt((xx + yy + discriminant) / 2.0);
    const qreal determinant = first.x() * second.y() - first.y() * second.x();
    if (!std::isfinite(majorNormalized) || majorNormalized <= 0.0 || determinant == 0.0) {
        return std::nullopt;
    }
    // The determinant avoids cancellation in the small eigenvalue for thin ellipses.
    const qreal major = scale * majorNormalized;
    const qreal minor = scale * (std::abs(determinant) / majorNormalized);
    const qreal angle = 0.5 * std::atan2(2.0 * xy, xx - yy);
    const qreal cosine = std::cos(angle);
    const qreal sine = std::sin(angle);
    const QTransform principalFrame{cosine, sine, -sine, cosine, center.x(), center.y()};
    const QTransform inverseFrame = principalFrame.inverted();
    const QPointF localCursor = inverseFrame.map(cursor);
    std::optional<QPointF> point;
    if (kind == commands::SnapKind::Nearest) {
        point = commands::projectEllipticNearestSnap({}, major, minor, localCursor);
    } else if (kind == commands::SnapKind::Tangent && anchor.has_value()) {
        point = commands::projectEllipticTangentSnap(
            {}, major, minor, inverseFrame.map(*anchor), localCursor);
    }
    if (!point.has_value()) {
        return std::nullopt;
    }
    const QPointF result = principalFrame.map(*point);
    return std::isfinite(result.x()) && std::isfinite(result.y()) ? std::optional<QPointF>{result}
                                                                  : std::nullopt;
}

using ArcStationaryPolynomial = std::array<qreal, 5>;

[[nodiscard]] QVector<qreal> boundedArcStationaryRoots(ArcStationaryPolynomial coefficients,
                                                       int degree) {
    while (degree > 0 && coefficients[static_cast<std::size_t>(degree)] == 0.0) {
        --degree;
    }
    if (degree == 0) {
        return {};
    }
    qreal magnitude = 0.0;
    for (int index = 0; index <= degree; ++index) {
        magnitude = std::max(magnitude, std::abs(coefficients[static_cast<std::size_t>(index)]));
    }
    if (!std::isfinite(magnitude) || magnitude == 0.0) {
        return {};
    }
    for (qreal& coefficient : coefficients) {
        coefficient /= magnitude;
    }
    const auto evaluate = [&](const qreal parameter) {
        qreal value = coefficients[static_cast<std::size_t>(degree)];
        for (int index = degree - 1; index >= 0; --index) {
            value = value * parameter + coefficients[static_cast<std::size_t>(index)];
        }
        return value;
    };
    ArcStationaryPolynomial derivative{};
    for (int index = 1; index <= degree; ++index) {
        derivative[static_cast<std::size_t>(index - 1)] =
            index * coefficients[static_cast<std::size_t>(index)];
    }
    QVector<qreal> partitions{-1.0};
    partitions.append(boundedArcStationaryRoots(derivative, degree - 1));
    partitions.append(1.0);
    std::sort(partitions.begin(), partitions.end());
    constexpr qreal rootTolerance = 64.0 * std::numeric_limits<qreal>::epsilon();
    QVector<qreal> roots;
    for (const qreal parameter : partitions) {
        if (std::abs(evaluate(parameter)) <= rootTolerance) {
            roots.append(parameter);
        }
    }
    for (qsizetype index = 1; index < partitions.size(); ++index) {
        qreal lower = partitions[index - 1];
        qreal upper = partitions[index];
        qreal lowerValue = evaluate(lower);
        if ((lowerValue < 0.0) == (evaluate(upper) < 0.0)) {
            continue;
        }
        for (int step = 0; step < 96; ++step) {
            const qreal midpoint = lower + (upper - lower) / 2.0;
            const qreal value = evaluate(midpoint);
            if (value == 0.0) {
                lower = upper = midpoint;
                break;
            }
            if ((value < 0.0) == (lowerValue < 0.0)) {
                lower = midpoint;
                lowerValue = value;
            } else {
                upper = midpoint;
            }
        }
        roots.append(lower + (upper - lower) / 2.0);
    }
    std::sort(roots.begin(), roots.end());
    return roots;
}

[[nodiscard]] std::optional<QPointF>
projectTransformedArcSnap(const canvas::AnalyticRadialGeometry& curve,
                          const QTransform& transform,
                          const QPointF& cursor,
                          const std::optional<QPointF>& anchor,
                          const commands::SnapKind kind) {
    if (!transform.isAffine() || !transform.isInvertible() || !std::isfinite(curve.startDegrees) ||
        !std::isfinite(curve.sweepDegrees) || curve.sweepDegrees == 0.0 ||
        std::abs(curve.sweepDegrees) > 360.0 || !std::isfinite(curve.radiusX) ||
        !std::isfinite(curve.radiusY) || curve.radiusX <= 0.0 || curve.radiusY <= 0.0) {
        return std::nullopt;
    }
    const QPointF center = transform.map(curve.center);
    const QPointF horizontal{transform.m11() * curve.radiusX, transform.m12() * curve.radiusX};
    const QPointF vertical{transform.m21() * curve.radiusY, transform.m22() * curve.radiusY};
    const qreal radiansPerDegree = std::numbers::pi_v<qreal> / 180.0;
    const qreal start = std::remainder(curve.startDegrees, 360.0);
    const auto onArc = [&](const qreal angle) {
        const qreal degrees = angle / radiansPerDegree;
        const qreal progress =
            std::fmod(curve.sweepDegrees > 0.0 ? degrees - start : start - degrees, 360.0);
        return (progress < 0.0 ? progress + 360.0 : progress) <=
               std::abs(curve.sweepDegrees) + 1e-10;
    };
    QVector<qreal> angles;
    if (kind == commands::SnapKind::Nearest) {
        angles.append(start * radiansPerDegree);
        angles.append((start + curve.sweepDegrees) * radiansPerDegree);
        const QPointF offset = center - cursor;
        const qreal scale = std::max({std::hypot(horizontal.x(), horizontal.y()),
                                      std::hypot(vertical.x(), vertical.y()),
                                      std::hypot(offset.x(), offset.y())});
        if (!std::isfinite(scale) || scale <= 0.0) {
            return std::nullopt;
        }
        const QPointF first = horizontal / scale;
        const QPointF second = vertical / scale;
        const QPointF normalizedOffset = offset / scale;
        const auto dot = [](const QPointF& left, const QPointF& right) {
            return left.x() * right.x() + left.y() * right.y();
        };
        const qreal x = dot(normalizedOffset, first);
        const qreal y = dot(normalizedOffset, second);
        const qreal cross = dot(first, second);
        const qreal difference = (dot(second, second) - dot(first, first)) / 2.0;
        ArcStationaryPolynomial polynomial{
            y + cross, -2 * x + 4 * difference, -6 * cross, -2 * x - 4 * difference, -y + cross};
        for (const qreal parameter : boundedArcStationaryRoots(polynomial, 4)) {
            angles.append(2.0 * std::atan(parameter));
        }
        std::reverse(polynomial.begin(), polynomial.end());
        for (const qreal parameter : boundedArcStationaryRoots(polynomial, 4)) {
            angles.append(2.0 * std::atan2(qreal{1.0}, parameter));
        }
    } else if (kind == commands::SnapKind::Tangent && anchor.has_value()) {
        const QPointF offset = transform.inverted().map(*anchor) - curve.center;
        const QPointF normalized{offset.x() / curve.radiusX, offset.y() / curve.radiusY};
        const qreal distance = std::hypot(normalized.x(), normalized.y());
        if (!std::isfinite(distance) || distance <= 1.0) {
            return std::nullopt;
        }
        const QPointF unit = normalized / distance;
        const qreal along = 1.0 / distance;
        const qreal across = std::sqrt(std::max(qreal{0.0}, 1.0 - along * along));
        for (const qreal sign : {qreal{-1.0}, qreal{1.0}}) {
            angles.append(std::atan2(unit.y() * along + sign * unit.x() * across,
                                     unit.x() * along - sign * unit.y() * across));
        }
    } else {
        return std::nullopt;
    }
    std::optional<QPointF> best;
    qreal bestDistance = std::numeric_limits<qreal>::infinity();
    for (const qreal angle : angles) {
        if (!onArc(angle)) {
            continue;
        }
        const QPointF point = center + horizontal * std::cos(angle) + vertical * std::sin(angle);
        const qreal distance = std::hypot(point.x() - cursor.x(), point.y() - cursor.y());
        if (std::isfinite(point.x()) && std::isfinite(point.y()) && std::isfinite(distance) &&
            distance < bestDistance) {
            best = point;
            bestDistance = distance;
        }
    }
    return best;
}

void appendSymbolCandidates(QVector<commands::SnapCandidate>& candidates,
                            const canvas::RetainedScene& scene,
                            const canvas::SpatialRecord& record,
                            const QPointF& scenePoint,
                            const std::optional<QPointF>& anchor,
                            const commands::SnapKind segmentKind,
                            const qreal toleranceScene) {
    const auto& instances = scene.symbolInstances();
    if (record.index < 0 || record.index >= instances.size()) {
        return;
    }
    const auto& instance = instances[record.index];
    const auto& geometries = scene.symbolGeometries();
    if (instance.geometryIndex < 0 || instance.geometryIndex >= geometries.size()) {
        return;
    }
    const auto& geometry = geometries[instance.geometryIndex];
    const auto& segments = geometry.detail;
    const qreal radius =
        segmentKind == commands::SnapKind::Extension ? toleranceScene * 5.0 : toleranceScene;
    const QTransform inverse = instance.transform.inverted();
    const QRectF nearby{scenePoint - QPointF{radius, radius}, QSizeF{radius * 2.0, radius * 2.0}};
    const auto details = geometry.detailIndex.query(inverse.mapRect(nearby));
    QSet<quint32> visitedCurves;
    for (const auto& detail : details) {
        const qsizetype index = detail.index;
        if (index < 0 || index >= segments.size()) {
            continue;
        }
        if (!segments.exactLinear[index]) {
            const quint32 curveIndex = segments.analyticRadialIndices[index];
            if (curveIndex == canvas::noAnalyticRadialIndex || visitedCurves.contains(curveIndex)) {
                continue;
            }
            visitedCurves.insert(curveIndex);
            const auto& curve = segments.analyticRadials[curveIndex];
            const QPointF center = instance.transform.map(curve.center);
            candidates.append({record.id, center, commands::SnapKind::Center, {}});
            if (std::abs(curve.sweepDegrees) >= 360.0 - 1e-9) {
                if (const auto point = projectTransformedEllipseSnap(
                        curve, instance.transform, scenePoint, anchor, segmentKind)) {
                    candidates.append({record.id, *point, segmentKind, {}});
                }
                continue;
            }
            if (const auto point = projectTransformedArcSnap(
                    curve, instance.transform, scenePoint, anchor, segmentKind)) {
                candidates.append({record.id, *point, segmentKind, {}});
            }
            continue;
        }
        const QPointF start = instance.transform.map(segments.starts[index]);
        const QPointF end = instance.transform.map(segments.ends[index]);
        if (!std::isfinite(start.x()) || !std::isfinite(start.y()) || !std::isfinite(end.x()) ||
            !std::isfinite(end.y()) ||
            !QRectF{start, end}
                 .normalized()
                 .adjusted(-radius, -radius, radius, radius)
                 .contains(scenePoint)) {
            continue;
        }
        candidates.append({record.id, start, commands::SnapKind::Endpoint, {}});
        candidates.append({record.id, end, commands::SnapKind::Endpoint, {}});
        candidates.append({record.id, (start + end) / 2.0, commands::SnapKind::Midpoint, {}});
        std::optional<QPointF> point;
        if (segmentKind == commands::SnapKind::Extension) {
            point = commands::projectLineExtensionSnap(
                QLineF{start, end}, scenePoint, toleranceScene * 4.0);
        } else if (segmentKind == commands::SnapKind::Nearest ||
                   (segmentKind == commands::SnapKind::Perpendicular && anchor.has_value())) {
            const QPointF reference =
                segmentKind == commands::SnapKind::Perpendicular ? *anchor : scenePoint;
            point = commands::projectSegmentSnap(QLineF{start, end}, reference, segmentKind);
        }
        if (point.has_value()) {
            candidates.append({record.id, *point, segmentKind, {}});
        }
    }
}

void appendIntersections(QVector<commands::SnapCandidate>& candidates,
                         const canvas::RetainedScene& scene,
                         const QVector<canvas::SpatialRecord>& records) {
    const canvas::SegmentBuffer& segments = scene.segments();
    for (qsizetype first = 0; first < records.size(); ++first) {
        if (records[first].kind != canvas::SceneItemKind::Segment || records[first].index < 0 ||
            records[first].index >= segments.size()) {
            continue;
        }
        const QLineF firstLine{segments.starts[records[first].index],
                               segments.ends[records[first].index]};
        for (qsizetype second = first + 1; second < records.size(); ++second) {
            if (records[second].kind != canvas::SceneItemKind::Segment ||
                records[second].index < 0 || records[second].index >= segments.size()) {
                continue;
            }
            const QLineF secondLine{segments.starts[records[second].index],
                                    segments.ends[records[second].index]};
            QPointF intersection;
            if (firstLine.intersects(secondLine, &intersection) == QLineF::BoundedIntersection) {
                candidates.append({std::min(records[first].id, records[second].id),
                                   intersection,
                                   commands::SnapKind::Intersection,
                                   {}});
            }
        }
    }
}

[[nodiscard]] QVector<commands::SnapCandidate>
nearbySnapCandidates(const std::shared_ptr<const canvas::RetainedScene>& scene,
                     const QPointF& scenePoint,
                     const qreal toleranceScene,
                     const QVector<commands::SnapCandidate>& electricalPorts,
                     const std::optional<QPointF>& anchor,
                     const commands::SnapKind segmentKind) {
    QVector<commands::SnapCandidate> candidates;
    if (scene == nullptr || toleranceScene < 0.0 || !std::isfinite(toleranceScene)) {
        return candidates;
    }
    const qreal queryRadius =
        segmentKind == commands::SnapKind::Extension ? toleranceScene * 5.0 : toleranceScene;
    const QRectF queryArea{scenePoint - QPointF{queryRadius, queryRadius},
                           QSizeF{queryRadius * 2.0, queryRadius * 2.0}};
    QVector<canvas::SpatialRecord> records = scene->spatialIndex().query(queryArea);
    if (records.size() > maximumNearbyRecords) {
        records.resize(maximumNearbyRecords);
    }
    candidates.reserve(records.size() * 5 +
                       std::min(electricalPorts.size(), maximumPortCandidates));
    for (const canvas::SpatialRecord& record : records) {
        if (record.kind == canvas::SceneItemKind::Segment) {
            appendSegmentCandidates(
                candidates, *scene, record, scenePoint, anchor, segmentKind, toleranceScene);
        } else if (record.kind == canvas::SceneItemKind::Symbol) {
            appendSymbolCandidates(
                candidates, *scene, record, scenePoint, anchor, segmentKind, toleranceScene);
        } else if (record.kind == canvas::SceneItemKind::Text) {
            appendBoundsCandidates(candidates, record);
        }
    }
    if (segmentKind == commands::SnapKind::None ||
        segmentKind == commands::SnapKind::Intersection) {
        appendIntersections(candidates, *scene, records);
    }
    qsizetype portCount = 0;
    for (const auto& port : electricalPorts) {
        if (std::abs(port.point.x() - scenePoint.x()) <= toleranceScene &&
            std::abs(port.point.y() - scenePoint.y()) <= toleranceScene) {
            candidates.append(port);
            if (++portCount == maximumPortCandidates) {
                break;
            }
        }
    }
    return candidates;
}

[[nodiscard]] QVector<commands::SelectionRecord>
visibleSelectionRecords(const std::shared_ptr<const canvas::RetainedScene>& scene,
                        const commands::PrecisionViewport& viewport,
                        const QSizeF& pixelExtent,
                        const commands::SelectionModel* selection = nullptr) {
    if (scene == nullptr || !viewport.isValid(pixelExtent) ||
        (selection != nullptr && selection->size() == 0)) {
        return {};
    }
    const QPointF topLeft = viewport.scenePoint(QPointF{0.0, 0.0}, pixelExtent);
    const QPointF bottomRight =
        viewport.scenePoint(QPointF{pixelExtent.width(), pixelExtent.height()}, pixelExtent);
    const auto spatialRecords =
        scene->spatialIndex().query(QRectF{topLeft, bottomRight}.normalized());
    auto records = selectionRecords(spatialRecords);
    if (selection == nullptr || selection->size() == 0) {
        return records;
    }
    QHash<quint64, QVector<QPointF>> curveGrips;
    QHash<quint64, qsizetype> segmentCounts;
    for (const auto& record : spatialRecords) {
        if (record.kind == canvas::SceneItemKind::Segment) {
            ++segmentCounts[record.id];
        }
    }
    const auto& segments = scene->segments();
    for (const auto& record : spatialRecords) {
        if (record.kind != canvas::SceneItemKind::Segment || !selection->contains(record.id) ||
            curveGrips.contains(record.id) || record.index < 0 ||
            record.index >= segments.analyticRadialIndices.size()) {
            continue;
        }
        const quint32 curveIndex = segments.analyticRadialIndices[record.index];
        if (curveIndex == canvas::noAnalyticRadialIndex ||
            curveIndex >= segments.analyticRadials.size()) {
            if (segmentCounts.value(record.id) == 1 && record.index < segments.size()) {
                const QPointF start = segments.starts[record.index];
                const QPointF end = segments.ends[record.index];
                curveGrips.insert(record.id, QVector<QPointF>{start, (start + end) / 2.0, end});
            }
            continue;
        }
        const auto& curve = segments.analyticRadials[curveIndex];
        QVector<QPointF> grips{curve.center};
        auto pointAtAngle = [&curve](const qreal degrees) {
            const qreal radians = degrees * std::numbers::pi_v<qreal> / 180.0;
            return curve.center +
                   QPointF{curve.radiusX * std::cos(radians), curve.radiusY * std::sin(radians)};
        };
        if (std::abs(curve.sweepDegrees) >= 360.0 - 1e-9) {
            for (const qreal angle : {0.0, 90.0, 180.0, 270.0}) {
                grips.append(pointAtAngle(angle));
            }
        } else if (curve.hasDefiningPoints) {
            for (const auto& point : curve.definingPoints) {
                grips.append(point);
            }
        } else {
            grips.append(pointAtAngle(curve.startDegrees));
            grips.append(pointAtAngle(curve.startDegrees + curve.sweepDegrees / 2.0));
            grips.append(pointAtAngle(curve.startDegrees + curve.sweepDegrees));
        }
        curveGrips.insert(record.id, std::move(grips));
    }
    QHash<quint64, QVector<qsizetype>> pathSegments;
    for (const auto& record : spatialRecords) {
        if (record.kind == canvas::SceneItemKind::Segment && selection->contains(record.id) &&
            segments.exactLinear[record.index] != 0) {
            pathSegments[record.id].append(record.index);
        }
    }
    for (auto iterator = pathSegments.begin(); iterator != pathSegments.end(); ++iterator) {
        auto& indices = iterator.value();
        std::sort(indices.begin(), indices.end());
        QVector<QPointF> grips;
        bool continuous = true;
        for (const qsizetype index : indices) {
            if (!grips.isEmpty() && grips.last() != segments.starts[index]) {
                continuous = false;
                break;
            }
            if (grips.isEmpty()) {
                grips.append(segments.starts[index]);
            }
            grips.append(segments.ends[index]);
        }
        if (continuous && !grips.isEmpty()) {
            for (const qsizetype index : indices) {
                grips.append(segments.starts[index] / 2 + segments.ends[index] / 2);
            }
            curveGrips.insert(iterator.key(), std::move(grips));
        }
    }
    for (auto& record : records) {
        const auto grips = curveGrips.constFind(record.itemId);
        if (grips != curveGrips.constEnd()) {
            record.gripPoints = grips.value();
        }
    }
    return records;
}

} // namespace

DrawingWorkspace::DrawingWorkspace(QWidget* parent) : QWidget{parent} {
    setObjectName(QStringLiteral("aimoraDrawingWorkspace"));
    setAccessibleName(tr("AIMORA drawing workspace"));
    setAccessibleDescription(
        tr("Central engineering drawing area for single-line diagrams and CAD sheets."));
    setFocusPolicy(Qt::StrongFocus);

    auto* layout = new QStackedLayout{this};
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setStackingMode(QStackedLayout::StackAll);
    sceneSurface_ = new renderer::SceneSurface{renderer::RendererBackend::Automatic, this};
    sceneSurface_->setObjectName(QStringLiteral("aimoraSceneSurface"));
    sceneSurface_->setAccessibleName(tr("Engineering drawing canvas"));
    sceneSurface_->setAccessibleDescription(
        tr("Retained-scene view of the current single-line diagram or CAD sheet."));
    layout->addWidget(sceneSurface_);

    auto paintInteraction = [this,
                             gripScene = std::weak_ptr<const canvas::RetainedScene>{},
                             gripSelection = QVector<quint64>{},
                             gripCenter = QPointF{},
                             gripZoom = qreal{-1.0},
                             gripExtent = QSizeF{},
                             gripHandles = QVector<commands::EditHandle>{}](
                                QPainter& painter, const QSizeF& pixelExtent) mutable {
        const auto& previewSession =
            submittedCommand_.has_value() ? *submittedCommand_ : commandSession_;
        const bool pathMovement =
            previewSession.activeCommandId() == QStringLiteral("modify.move") &&
            previewSession.anchor().has_value();
        sceneSurface_->setHiddenDrawingOwners(paragraphResize_.has_value()
                                                  ? QSet<quint64>{paragraphResize_->text.id}
                                              : pathMovement ? selection_.selectedIdSet()
                                                             : QSet<quint64>{});
        const auto drawParagraph =
            [&](const canvas::SceneText& text, qreal width, const QPointF& delta) {
                painter.save();
                painter.translate(precisionViewport_.pixelPoint(QPointF{}, pixelExtent));
                painter.scale(precisionViewport_.zoom, precisionViewport_.zoom);
                QFont font{text.fontFamily};
                font.setPointSizeF(text.pointSize);
                font.setBold(text.bold);
                font.setItalic(text.italic);
                painter.setFont(font);
                painter.setPen(tokens_.accent);
                static_cast<void>(canvas::layoutParagraph(
                    text.text, font, width, text.position + delta, &painter));
                painter.restore();
            };
        if (paragraphResize_.has_value()) {
            drawParagraph(paragraphResize_->text, paragraphResize_->width, QPointF{});
        }
        if (marqueeActive_) {
            const QPointF first =
                precisionViewport_.pixelPoint(marqueeSceneArea_.topLeft(), pixelExtent);
            const QPointF second =
                precisionViewport_.pixelPoint(marqueeSceneArea_.bottomRight(), pixelExtent);
            QColor fill = tokens_.accent;
            fill.setAlpha(38);
            painter.setPen(QPen{tokens_.accent, 1.0, Qt::DashLine});
            painter.setBrush(fill);
            painter.drawRect(QRectF{first, second}.normalized());
        }

        painter.setBrush(Qt::NoBrush);
        if (pointerAvailable_) {
            QPen guidePen{tokens_.accent, 1.0, Qt::DashLine};
            guidePen.setCosmetic(true);
            painter.setPen(guidePen);
            for (const commands::AlignmentGuide& guide : pointerSnap_.guides) {
                if (guide.orientation == Qt::Vertical) {
                    const qreal x =
                        precisionViewport_.pixelPoint(QPointF{guide.coordinate, 0.0}, pixelExtent)
                            .x();
                    painter.drawLine(QPointF{x, 0.0}, QPointF{x, pixelExtent.height()});
                } else {
                    const qreal y =
                        precisionViewport_.pixelPoint(QPointF{0.0, guide.coordinate}, pixelExtent)
                            .y();
                    painter.drawLine(QPointF{0.0, y}, QPointF{pixelExtent.width(), y});
                }
            }
        }

        const commands::CommandPreview preview = submittedCommand_.has_value()
                                                     ? submittedCommand_->preview()
                                                     : commandSession_.preview();
        const auto translation = submittedCommand_.has_value()
                                     ? submittedCommand_->translationPreview()
                                     : commandSession_.translationPreview();
        const bool moving = (submittedCommand_.has_value() ? submittedCommand_->activeCommandId()
                                                           : commandSession_.activeCommandId()) ==
                            QStringLiteral("modify.move");
        QPen previewPen{
            tokens_.accent, 1.5, moving || previewSession.wiring() ? Qt::SolidLine : Qt::DashLine};
        previewPen.setCosmetic(true);
        painter.setPen(previewPen);
        for (const QLineF& segment : preview.segments) {
            if (translation.has_value()) {
                break;
            }
            painter.drawLine(QLineF{precisionViewport_.pixelPoint(segment.p1(), pixelExtent),
                                    precisionViewport_.pixelPoint(segment.p2(), pixelExtent)});
        }
        const auto retainedScene = sceneSurface_->scene();
        if (translation.has_value() && retainedScene != nullptr && selection_.size() > 0) {
            const QSizeF extent{interactionSurface_->size()};
            const QPointF topLeft = precisionViewport_.scenePoint(QPointF{}, extent) - *translation;
            const QPointF bottomRight =
                precisionViewport_.scenePoint(QPointF{extent.width(), extent.height()}, extent) -
                *translation;
            const auto visible =
                retainedScene->spatialIndex().query(QRectF{topLeft, bottomRight}.normalized());
            const auto& segments = retainedScene->segments();
            painter.save();
            painter.setPen(QPen{tokens_.accent, 1.5, Qt::SolidLine});
            for (const auto& record : visible) {
                if (record.kind == canvas::SceneItemKind::Text && selection_.contains(record.id)) {
                    const auto& text = retainedScene->texts()[record.index];
                    drawParagraph(text, text.paragraphWidth, *translation);
                }
                if (record.kind == canvas::SceneItemKind::Segment &&
                    selection_.contains(record.id) && record.index >= 0 &&
                    record.index < segments.size()) {
                    painter.drawLine(precisionViewport_.pixelPoint(
                                         segments.starts[record.index] + *translation, extent),
                                     precisionViewport_.pixelPoint(
                                         segments.ends[record.index] + *translation, extent));
                }
            }
            painter.restore();
        }
        if (objectDragActive_ && radialGripDrag_.has_value() && commandSession_.isActive()) {
            const auto& grip = *radialGripDrag_;
            const QSizeF radii{grip.radii.width() * grip.factorX,
                               grip.radii.height() * grip.factorY};
            if (std::isfinite(radii.width()) && std::isfinite(radii.height()) &&
                radii.width() > 0.0 && radii.height() > 0.0) {
                const QPointF center = precisionViewport_.pixelPoint(grip.center, pixelExtent);
                painter.setBrush(Qt::NoBrush);
                painter.drawEllipse(center,
                                    radii.width() * precisionViewport_.zoom,
                                    radii.height() * precisionViewport_.zoom);
            }
        }

        const auto scene = sceneSurface_->scene();
        const auto selectedIds = selection_.selectedIds();
        if (!branchPoints_.isEmpty()) {
            painter.save();
            painter.setBrush(tokens_.textPrimary);
            painter.setPen(Qt::NoPen);
            const qreal radius = std::clamp(precisionViewport_.zoom * 2.0, 3.0, 8.0);
            for (const auto& point : branchPoints_) {
                painter.drawEllipse(
                    precisionViewport_.pixelPoint(point, pixelExtent), radius, radius);
            }
            painter.restore();
        }
        if (scene != nullptr && selectedIds.size() == 1) {
            const QString node = routeNodes_.value(selectedIds.first());
            if (!node.isEmpty()) {
                // Highlight the whole net while retaining the picked route's own editable grips.
                painter.save();
                painter.setPen(QPen{tokens_.accent, 2.5});
                const QRectF visible{precisionViewport_.scenePoint({}, pixelExtent),
                                     precisionViewport_.scenePoint(
                                         {pixelExtent.width(), pixelExtent.height()}, pixelExtent)};
                const auto& segments = scene->segments();
                for (const auto& record : scene->spatialIndex().query(visible.normalized())) {
                    if (record.kind == canvas::SceneItemKind::Segment &&
                        routeNodes_.value(record.id) == node) {
                        painter.drawLine(precisionViewport_.pixelPoint(
                                             segments.starts[record.index], pixelExtent),
                                         precisionViewport_.pixelPoint(segments.ends[record.index],
                                                                       pixelExtent));
                    }
                }
                painter.restore();
            }
            for (const auto& text : scene->texts()) {
                if (text.id != selectedIds.first() ||
                    !semanticMemberIds_.value(text.id).isEmpty()) {
                    continue;
                }
                const qreal width = paragraphResize_.has_value() ? paragraphResize_->width
                                    : text.paragraphWidth > 0
                                        ? text.paragraphWidth
                                        : text.bounds.right() - text.position.x();
                const QPointF grip = precisionViewport_.pixelPoint(
                    QPointF{text.position.x() + width, text.bounds.center().y()}, pixelExtent);
                painter.setPen(QPen{tokens_.accent, 1});
                painter.setBrush(tokens_.canvas);
                painter.drawRect(QRectF{grip - QPointF{gripRadiusPixels, gripRadiusPixels},
                                        QSizeF{gripRadiusPixels * 2, gripRadiusPixels * 2}});
            }
        }
        if (gripScene.lock() != scene || gripSelection != selectedIds ||
            gripCenter != precisionViewport_.center || gripZoom != precisionViewport_.zoom ||
            gripExtent != pixelExtent) {
            gripHandles = selection_.handles(
                visibleSelectionRecords(scene, precisionViewport_, pixelExtent, &selection_));
            if (scene != nullptr) {
                for (const quint64 id : selectedIds) {
                    const auto axes = semanticMemberIds_.value(id).isEmpty()
                                          ? affineEllipseAxes(*scene, id)
                                          : std::nullopt;
                    if (!axes.has_value()) {
                        continue;
                    }
                    gripHandles.erase(
                        std::remove_if(gripHandles.begin(),
                                       gripHandles.end(),
                                       [id](const auto& handle) { return handle.itemId == id; }),
                        gripHandles.end());
                    gripHandles.append({id, (*axes)[0], commands::EditHandleKind::Grip});
                    for (const int axis : {1, 2}) {
                        gripHandles.append({id,
                                            (*axes)[static_cast<std::size_t>(axis)],
                                            commands::EditHandleKind::Grip});
                        gripHandles.append(
                            {id,
                             (*axes)[0] * 2.0 - (*axes)[static_cast<std::size_t>(axis)],
                             commands::EditHandleKind::Grip});
                    }
                }
            }
            gripScene = scene;
            gripSelection = selectedIds;
            gripCenter = precisionViewport_.center;
            gripZoom = precisionViewport_.zoom;
            gripExtent = pixelExtent;
            const quint64 rebuildCount =
                interactionSurface_->property("selectionGripRebuildCount").toULongLong();
            interactionSurface_->setProperty("selectionGripRebuildCount",
                                             QVariant::fromValue(rebuildCount + 1));
        }
        for (const commands::EditHandle& handle : gripHandles) {
            const QPointF pixel = precisionViewport_.pixelPoint(handle.point, pixelExtent);
            painter.setPen(QPen{tokens_.accent, 1.0});
            painter.setBrush(handle.kind == commands::EditHandleKind::Grip ? tokens_.canvas
                                                                           : tokens_.accent);
            // The fitted contact blade can be smaller than a filled move diamond.
            if (selectedIds.size() == 1 && !contactOwner_.isEmpty() &&
                semanticItemIds_.value(handle.itemId) == contactOwner_)
                painter.setBrush(Qt::NoBrush);
            if (handle.kind == commands::EditHandleKind::Grip) {
                painter.drawRect(QRectF{pixel - QPointF{gripRadiusPixels, gripRadiusPixels},
                                        QSizeF{gripRadiusPixels * 2.0, gripRadiusPixels * 2.0}});
            } else {
                const QPolygonF diamond{{pixel.x(), pixel.y() - gripRadiusPixels},
                                        {pixel.x() + gripRadiusPixels, pixel.y()},
                                        {pixel.x(), pixel.y() + gripRadiusPixels},
                                        {pixel.x() - gripRadiusPixels, pixel.y()}};
                painter.drawPolygon(diamond);
            }
        }

        if (!previewPins_.isEmpty()) {
            painter.save();
            painter.setBrush(tokens_.canvas);
            painter.setPen(QPen{tokens_.accent, 2});
            for (const auto& pin : previewPins_)
                painter.drawEllipse(precisionViewport_.pixelPoint(pin, pixelExtent), 4, 4);
            painter.restore();
        } else if (const auto* selected = selectedEquipment();
                   selected && !commandSession_.isActive() && !quickOpen_ &&
                   equipmentToPlace_.isEmpty()) {
            painter.save();
            painter.setPen(QPen{tokens_.accent, 1.5});
            painter.setBrush(tokens_.canvas);
            const auto corner = sizeGrip(*selected);
            painter.drawRect(QRectF(corner - QPointF(5, 5), QSizeF(10, 10)));
            painter.drawLine(corner + QPointF(-3, 3), corner + QPointF(3, -3));
            if (sizeDrag_) {
                const auto center =
                    precisionViewport_.pixelPoint(selected->transform.map(QPointF{}), pixelExtent);
                const auto factor =
                    QLineF(center, pointerPixel_).length() / QLineF(center, *sizeDrag_).length();
                painter.setBrush(Qt::NoBrush);
                painter.drawRect(
                    QRectF(center - (corner - center) * factor, center + (corner - center) * factor)
                        .normalized());
                painter.drawText(pointerPixel_ + QPointF(10, -10),
                                 tr("Size ×%1").arg(factor, 0, 'f', 2));
            }
            painter.restore();
        }
        if (commandSession_.wiring()) {
            painter.save();
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen{tokens_.textPrimary, 1.5});
            for (const auto& pin : electricalPortSnaps_) {
                if (pin.open) {
                    const auto pixel = precisionViewport_.pixelPoint(pin.point, pixelExtent);
                    painter.drawRect(QRectF{pixel - QPointF{4, 4}, QSizeF{8, 8}});
                }
            }
            painter.restore();
        }
        if (pointerAvailable_) {
            const QPointF pointer =
                precisionViewport_.pixelPoint(pointerSnap_.scenePoint, pixelExtent);
            const bool placing = quickOpen_ || !equipmentToPlace_.isEmpty();
            const auto& insertIcon = quickOpen_ ? quickIcon_ : equipmentIcon_;
            if (placing && !insertIcon.isNull()) {
                painter.save();
                painter.translate(pointer);
                painter.rotate(quickOpen_ ? 0 : placementRotation_);
                if (pointerSnap_.kind == commands::SnapKind::ElectricalPort)
                    painter.translate(-(quickOpen_ ? quickPin_ : placementPin_));
                painter.setOpacity(0.8);
                insertIcon.paint(&painter, QRect{-21, -15, 42, 30});
                painter.restore();
            }
            QPen crosshairPen{tokens_.textPrimary, 1.0};
            crosshairPen.setCosmetic(true);
            painter.setPen(crosshairPen);
            painter.setBrush(Qt::NoBrush);
            painter.drawLine(pointer - QPointF{crosshairRadiusPixels, 0.0},
                             pointer + QPointF{crosshairRadiusPixels, 0.0});
            painter.drawLine(pointer - QPointF{0.0, crosshairRadiusPixels},
                             pointer + QPointF{0.0, crosshairRadiusPixels});
            if (pointerSnap_.snapped()) {
                painter.setPen(QPen{tokens_.accent, 1.5});
                painter.drawEllipse(pointer, gripRadiusPixels + 1.0, gripRadiusPixels + 1.0);
                const QString label =
                    (commandSession_.wiring() || placing) &&
                            pointerSnap_.kind == commands::SnapKind::ElectricalPort
                        ? (placing ? tr("Align to %1 · wire separately").arg(pointerSnap_.pinLabel)
                                   : pointerSnap_.pinLabel)
                        : snapIndicatorLabel(pointerSnap_.kind);
                if (!label.isEmpty()) {
                    painter.save();
                    QFont labelFont = painter.font();
                    labelFont.setBold(true);
                    painter.setFont(labelFont);
                    if ((commandSession_.wiring() || placing) &&
                        pointerSnap_.kind == commands::SnapKind::ElectricalPort) {
                        // Keep the pin name away from the leads and equipment caption under the
                        // cursor.
                        const auto metrics = painter.fontMetrics();
                        const auto text = metrics.elidedText(
                            label, Qt::ElideMiddle, std::max(0, qFloor(pixelExtent.width()) - 32));
                        const qreal height = metrics.height() + 8;
                        const qreal top = pointer.y() < pixelExtent.height() / 2
                                              ? pixelExtent.height() - height - 8
                                              : 8;
                        const QRectF badge{8,
                                           top == 8 && addEquipment_->isVisible()
                                               ? top + addEquipment_->height() + 8
                                               : top,
                                           qreal(metrics.horizontalAdvance(text) + 16),
                                           height};
                        painter.setBrush(tokens_.canvas);
                        painter.drawRoundedRect(badge, 4, 4);
                        painter.setPen(tokens_.textPrimary);
                        painter.drawText(badge, Qt::AlignCenter, text);
                    } else {
                        painter.drawText(
                            pointer + QPointF{gripRadiusPixels + 5.0, -gripRadiusPixels - 5.0},
                            label);
                    }
                    painter.restore();
                }
            }
        }
    };
    interactionSurface_ = new DrawingInteractionSurface{std::move(paintInteraction), this};
    interactionSurface_->installEventFilter(this);
    layout->addWidget(interactionSurface_);
    interactionSurface_->raise();
    auto* add = new QPushButton(tr("+ Add Equipment"), interactionSurface_);
    addEquipment_ = add;
    add->setObjectName(QStringLiteral("aimora.canvas.addEquipment"));
    add->setToolTip(tr("Double-click empty space or type a name on the canvas. Shift+Enter repeats "
                       "the last item."));
    add->setCursor(Qt::PointingHandCursor);
    add->move(8, 8);
    add->adjustSize();
    add->hide();
    auto* repeat = new QPushButton(tr("Repeat"), interactionSurface_);
    repeatButton_ = repeat;
    repeat->setObjectName(QStringLiteral("aimora.canvas.repeatEquipment"));
    repeat->setToolTip(tr("Place another item from the last family · Shift+Enter"));
    repeat->setCursor(Qt::PointingHandCursor);
    repeat->move(add->geometry().right() + 5, 8);
    repeat->adjustSize();
    repeat->hide();
    connect(repeat, &QPushButton::clicked, this, [this] { repeatLastPlacement(); });
    connect(add, &QPushButton::clicked, this, [this] {
        quickInsert(interactionSurface_->rect().center());
    });
    setFocusProxy(interactionSurface_);
    setThemeTokens(tokens_);
}

void DrawingWorkspace::setScene(std::shared_ptr<const canvas::RetainedScene> scene) {
    previewPins_.clear();
    sizeDrag_.reset();
    paragraphResize_.reset();
    editableTextIds_.clear();
    electricalPortSnaps_.clear();
    equipmentIndices_.clear();
    routeNodes_.clear();
    branchPoints_.clear();
    sceneSurface_->setHiddenDrawingOwners({});
    radialGripDrag_.reset();
    sceneSurface_->setScene(std::move(scene));
    selection_.clear();
    if (inspectionSelectionHandler_) {
        inspectionSelectionHandler_({}, false);
    }
    interactionSurface_->update();
}

void DrawingWorkspace::setPresentationScene(std::shared_ptr<const canvas::RetainedScene> scene) {
    paragraphResize_.reset();
    sceneSurface_->setHiddenDrawingOwners({});
    sceneSurface_->setScene(std::move(scene));
    interactionSurface_->update();
}

renderer::SceneSurface* DrawingWorkspace::sceneSurface() const noexcept {
    return sceneSurface_;
}

void DrawingWorkspace::setThemeTokens(const themes::ThemeTokens& tokens) {
    if (!tokens.isValid()) {
        return;
    }
    tokens_ = tokens;
    QPalette workspacePalette = palette();
    workspacePalette.setColor(QPalette::Window, tokens_.canvas);
    workspacePalette.setColor(QPalette::WindowText, tokens_.textPrimary);
    setPalette(workspacePalette);
    sceneSurface_->setRenderPalette(canvas::RenderPalette{
        .canvas = tokens_.canvas,
        .gridMinor = tokens_.gridMinor,
        .gridMajor = tokens_.gridMajor,
        .selection = tokens_.accent,
        .diagnostic = tokens_.error,
        .text = tokens_.textPrimary,
        .gridVisible = gridVisible(),
        .gridSpacing = snapSettings_.gridSpacing,
    });
    interactionSurface_->update();
}

const themes::ThemeTokens& DrawingWorkspace::themeTokens() const noexcept {
    return tokens_;
}

void DrawingWorkspace::setRouteNodes(QHash<quint64, QString> nodes) {
    routeNodes_ = std::move(nodes);
}

void DrawingWorkspace::setElectricalPortSnaps(QVector<commands::SnapCandidate> ports) {
    ports.erase(std::remove_if(ports.begin(),
                               ports.end(),
                               [](const commands::SnapCandidate& candidate) {
                                   return candidate.kind != commands::SnapKind::ElectricalPort ||
                                          candidate.semanticId.trimmed().isEmpty() ||
                                          !std::isfinite(candidate.point.x()) ||
                                          !std::isfinite(candidate.point.y());
                               }),
                ports.end());
    branchPoints_.clear();
    for (const auto& port : ports) {
        if (port.branch) {
            branchPoints_.append(port.point);
        }
    }
    equipmentIndices_.clear();
    if (const auto scene = sceneSurface_->scene()) {
        QSet<canvas::SceneItemId> connected;
        for (const auto& port : std::as_const(ports))
            if (port.pinLabel != QStringLiteral("Junction"))
                connected.insert(port.itemId);
        const auto& instances = scene->symbolInstances();
        for (qsizetype i = 0; i < instances.size(); ++i)
            if (connected.contains(instances.at(i).id))
                equipmentIndices_.insert(instances.at(i).id, i);
    }
    electricalPortSnaps_ = std::move(ports);
}

void DrawingWorkspace::setSemanticItemIds(QHash<quint64, QString> semanticItemIds) {
    for (auto iterator = semanticItemIds.begin(); iterator != semanticItemIds.end();) {
        if (iterator.key() == 0 || iterator.value().trimmed().isEmpty()) {
            iterator = semanticItemIds.erase(iterator);
        } else {
            ++iterator;
        }
    }
    semanticItemIds_ = std::move(semanticItemIds);
}

void DrawingWorkspace::setSemanticMemberIds(QHash<quint64, QString> semanticMemberIds) {
    for (auto iterator = semanticMemberIds.begin(); iterator != semanticMemberIds.end();) {
        if (iterator.key() == 0 || iterator.value().trimmed().isEmpty()) {
            iterator = semanticMemberIds.erase(iterator);
        } else {
            ++iterator;
        }
    }
    semanticMemberIds_ = std::move(semanticMemberIds);
}

void DrawingWorkspace::setContactOwner(const QString& owner) {
    if (owner == contactOwner_)
        return;
    contactOwner_ = owner;
    interactionSurface_->update();
}

void DrawingWorkspace::setEditableTextIds(QSet<quint64> editableTextIds) {
    editableTextIds_ = std::move(editableTextIds);
}

bool DrawingWorkspace::replaceSelectionForSemanticIds(const QStringList& semanticIds,
                                                      const bool includeBlockMembers) {
    if (sceneSurface_ == nullptr || sceneSurface_->scene() == nullptr || semanticIds.isEmpty()) {
        return false;
    }
    QVector<quint64> itemIds;
    for (auto iterator = semanticItemIds_.cbegin(); iterator != semanticItemIds_.cend();
         ++iterator) {
        const bool matchesOwner = semanticIds.contains(iterator.value());
        const bool matchesMember =
            includeBlockMembers && semanticIds.contains(semanticMemberIds_.value(iterator.key()));
        if ((matchesOwner || matchesMember) && !itemIds.contains(iterator.key())) {
            itemIds.append(iterator.key());
        }
    }
    if (itemIds.isEmpty()) {
        return false;
    }
    selection_.replaceSelection(itemIds);
    marqueeActive_ = false;
    if (inspectionSelectionHandler_) {
        inspectionSelectionHandler_(selection_.selectedIds(), false);
    }
    interactionSurface_->update();
    return true;
}

bool DrawingWorkspace::beginSemanticCommand(QStringView command, QStringList semanticIds) {
    if (!canonicalEditHandler_ || submittedCommand_.has_value() || commandSession_.isActive() ||
        semanticIds.isEmpty()) {
        return false;
    }
    for (const QString& id : semanticIds) {
        if (id.trimmed().isEmpty()) {
            return false;
        }
    }
    semanticIds.removeDuplicates();
    if (commandSession_.begin(command) != commands::CommandStartResult::Started) {
        return false;
    }
    commandSemanticIds_ = std::move(semanticIds);
    interactionSurface_->update();
    return true;
}

void DrawingWorkspace::setCanonicalEditHandler(CanonicalEditHandler handler) {
    canonicalEditHandler_ = std::move(handler);
    pendingEquipment_.clear();
    pendingInputs_ = {};
    repeatInputs_ = {};
    repeatEquipment_.clear();
    repeatButton_->hide();
    if (!canonicalEditHandler_)
        setEquipmentContext({});
    commandSemanticIds_.clear();
    lastCompletedCommand_.clear();
    commandSession_.cancel();
    clearEquipmentPlacement();
    showDrawingPrompt({});
    submittedCommand_.reset();
    submittedCommandId_.clear();
}

void DrawingWorkspace::setCanonicalEditConfirmationRequired(const bool required) {
    canonicalEditConfirmationRequired_ = required;
}

void DrawingWorkspace::resolveCanonicalEdit(const bool accepted) {
    if (!pendingEquipment_.isEmpty()) {
        if (accepted) {
            repeatEquipment_ = pendingEquipment_;
            repeatAssembly_ = pendingAssembly_;
            repeatInputs_ = pendingInputs_;
            repeatRotation_ = pendingRotation_;
            repeatIcon_ = equipmentIcon_;
            repeatPin_ = placementPin_;
            repeatButton_->show();
        }
        pendingEquipment_.clear();
        pendingInputs_ = {};
    }
    if (paragraphResize_.has_value() && paragraphResize_->submitted) {
        paragraphResize_.reset();
        sceneSurface_->setHiddenDrawingOwners({});
        interactionSurface_->update();
        return;
    }
    if (!submittedCommand_.has_value()) {
        return;
    }
    if (accepted) {
        lastCompletedCommand_ = submittedCommandId_;
        commandSemanticIds_.clear();
    } else {
        commandSession_ = *submittedCommand_;
        static_cast<void>(commandSession_.prepareRejectedDestinationRetry());
        updateDrawingPrompt();
    }
    submittedCommand_.reset();
    submittedCommandId_.clear();
    interactionSurface_->update();
}

void DrawingWorkspace::setCommandInputHandler(std::function<void(const QString&)> handler) {
    commandInputHandler_ = std::move(handler);
}

void DrawingWorkspace::setDrawingPromptHandler(std::function<void(const QString&)> handler) {
    drawingPromptHandler_ = std::move(handler);
}

void DrawingWorkspace::showDrawingPrompt(const QString& message) {
    if (drawingPrompt_ == message) {
        return;
    }
    drawingPrompt_ = message;
    if (drawingPromptHandler_) {
        drawingPromptHandler_(message);
    }
}

void DrawingWorkspace::updateDrawingPrompt() {
    if (!commandSession_.wiring()) {
        return;
    }
    if (commandSession_.wireReady()) {
        showDrawingPrompt(tr("Wire: both ends selected. Press Enter to connect or Esc to cancel."));
    } else if (pointerSnap_.ambiguous) {
        showDrawingPrompt(tr("Wire: two pins are equally close. Move closer to one or zoom in."));
    } else {
        const auto step =
            commandSession_.anchor()
                ? tr("Wire: pick the other pin or a junction. Click empty space for a bend.")
                : tr("Wire: pick the first equipment pin or junction.");
        showDrawingPrompt(pointerSnap_.kind == commands::SnapKind::ElectricalPort
                              ? step + QStringLiteral("  ") + pointerSnap_.pinLabel +
                                    (pointerSnap_.open ? tr(" (open)") : QString{})
                              : step);
    }
}

void DrawingWorkspace::setEditRejectionHandler(std::function<void(const QString&)> handler) {
    editRejectionHandler_ = std::move(handler);
}

bool DrawingWorkspace::setCustomCommandAliases(const QHash<QString, QString>& aliases) {
    return commandSession_.setCustomAliases(aliases);
}

QHash<QString, QString> DrawingWorkspace::commandAliases() const {
    return commandSession_.commandAliases();
}

void DrawingWorkspace::setInspectionSelectionHandler(InspectionSelectionHandler handler) {
    inspectionSelectionHandler_ = std::move(handler);
}

bool DrawingWorkspace::executeCommandText(QStringView input) {
    if (submittedCommand_.has_value()) {
        return false;
    }
    const QString normalized = input.toString().trimmed().toLower();
    if (normalized == QStringLiteral("cancel") && paragraphResize_.has_value()) {
        if (!paragraphResize_->submitted) {
            paragraphResize_.reset();
            interactionSurface_->update();
        }
        return true;
    }
    const bool historyInput =
        normalized == QStringLiteral("undo") || normalized == QStringLiteral("redo") ||
        normalized == QStringLiteral("edit.undo") || normalized == QStringLiteral("edit.redo");
    if (historyInput && !commandSession_.isActive()) {
        if (zoomOptionPending_ || !canonicalEditHandler_ ||
            commandSession_.begin(QStringView{normalized}) !=
                commands::CommandStartResult::Started) {
            return false;
        }
        return completeCommand();
    }
    if (normalized.isEmpty() && !commandSession_.isActive() && !zoomOptionPending_ &&
        (lastCompletedCommand_ == QStringLiteral("edit.undo") ||
         lastCompletedCommand_ == QStringLiteral("edit.redo"))) {
        return executeCommandText(QStringView{lastCompletedCommand_});
    }
    if ((normalized == QStringLiteral("edit.undo") || normalized == QStringLiteral("edit.redo")) &&
        (commandSession_.isActive() || zoomOptionPending_)) {
        return false;
    }
    if (zoomOptionPending_ && normalized == QStringLiteral("cancel")) {
        zoomOptionPending_ = false;
        return true;
    }
    if (zoomOptionPending_ && normalized != QStringLiteral("cancel")) {
        if (normalized.isEmpty()) {
            zoomOptionPending_ = false;
            return true;
        }
        if (normalized == QStringLiteral("e") || normalized == QStringLiteral("extents")) {
            const bool fitted = zoomToExtents();
            zoomOptionPending_ = !fitted;
            return fitted;
        }
        if (normalized == QStringLiteral("p") || normalized == QStringLiteral("previous")) {
            if (zoomHistory_.isEmpty()) {
                return false;
            }
            precisionViewport_ = zoomHistory_.takeLast();
            zoomOptionPending_ = false;
            applyViewport();
            if (pointerAvailable_) {
                updatePointer(pointerPixel_);
            }
            interactionSurface_->update();
            return true;
        }
        if (normalized == QStringLiteral("o") || normalized == QStringLiteral("object")) {
            const bool fitted = zoomToSelection();
            zoomOptionPending_ = !fitted;
            return fitted;
        }
        if (normalized.endsWith(QLatin1Char('x'))) {
            bool converted = false;
            const qreal factor = normalized.chopped(1).toDouble(&converted);
            const qreal requestedZoom = precisionViewport_.zoom * factor;
            if (!converted || !std::isfinite(factor) || factor <= 0.0 ||
                !std::isfinite(requestedZoom) ||
                !precisionViewport_.isValid(QSizeF{interactionSurface_->size()})) {
                return false;
            }
            const auto previous = precisionViewport_;
            precisionViewport_.zoom = std::clamp(
                requestedZoom, precisionViewport_.minimumZoom, precisionViewport_.maximumZoom);
            rememberZoomView(previous);
            zoomOptionPending_ = false;
            applyViewport();
            interactionSurface_->update();
            return true;
        }
        return false;
    }
    if (normalized == QStringLiteral("z") || normalized == QStringLiteral("zoom")) {
        zoomOptionPending_ = true;
        return true;
    }
    if (normalized == QStringLiteral("ze") || normalized == QStringLiteral("zoomextents")) {
        return zoomToExtents();
    }
    if (normalized.isEmpty()) {
        if (!commandSession_.isActive()) {
            if (!canonicalEditHandler_ || lastCompletedCommand_.isEmpty()) {
                return false;
            }
            const bool started = commandSession_.begin(QStringView{lastCompletedCommand_}) ==
                                 commands::CommandStartResult::Started;
            if (started && commandSession_.wiring()) {
                clearEquipmentPlacement();
                updateDrawingPrompt();
            }
            interactionSurface_->update();
            return started;
        }
        return completeCommand();
    }
    if (normalized == QStringLiteral("cancel")) {
        zoomOptionPending_ = false;
        sizeDrag_.reset();
        commandSession_.cancel();
        clearEquipmentPlacement();
        showDrawingPrompt({});
        interactionSurface_->unsetCursor();
        commandSemanticIds_.clear();
        marqueeActive_ = false;
        panning_ = false;
        spacePanEnabled_ = false;
        spacePanUsed_ = false;
        selection_.clear();
        if (inspectionSelectionHandler_) {
            inspectionSelectionHandler_({}, false);
        }
        interactionSurface_->setCursor(Qt::BlankCursor);
        interactionSurface_->update();
        return true;
    }
    if (commandSession_.activeCommandId() == QStringLiteral("draw.polyline") ||
        commandSession_.activeCommandId() == QStringLiteral("draw.line") ||
        commandSession_.activeCommandId() == QStringLiteral("draw.arc")) {
        if (normalized == QStringLiteral("u") || normalized == QStringLiteral("undo")) {
            const bool removed = commandSession_.undoPathVertex();
            if (removed && pointerAvailable_) {
                updatePointer(pointerPixel_);
            }
            interactionSurface_->update();
            return removed;
        }
        if (normalized == QStringLiteral("c") || normalized == QStringLiteral("close")) {
            const auto openPath = commandSession_;
            if (!commandSession_.closePath()) {
                return false;
            }
            if (!completeCommand()) {
                commandSession_ = openPath;
                interactionSurface_->update();
                return false;
            }
            return true;
        }
    }
    if (normalized == QStringLiteral("grid")) {
        setGridSnapEnabled(!gridSnapEnabled());
        return true;
    }
    if (normalized == QStringLiteral("gridview")) {
        setGridVisible(!gridVisible());
        return true;
    }
    if (normalized == QStringLiteral("ortho")) {
        setOrthoEnabled(!orthoEnabled());
        return true;
    }
    if (normalized == QStringLiteral("polar")) {
        setPolarEnabled(!polarEnabled());
        return true;
    }
    if (normalized == QStringLiteral("snap")) {
        setObjectSnapEnabled(!objectSnapEnabled());
        return true;
    }
    if (commandSession_.activeCommandId() == QStringLiteral("draw.circle")) {
        const auto centerSelection = commandSession_;
        if (commandSession_.acceptCircleRadius(QStringView{normalized})) {
            if (!completeCommand()) {
                commandSession_ = centerSelection;
                interactionSurface_->update();
                return false;
            }
            return true;
        }
    }
    if (commandSession_.activeCommandId() == QStringLiteral("modify.scale")) {
        const auto pivotSelection = commandSession_;
        if (commandSession_.acceptScaleFactor(QStringView{normalized})) {
            if (!completeCommand()) {
                commandSession_ = pivotSelection;
                interactionSurface_->update();
                return false;
            }
            return true;
        }
    }
    if (commandSession_.activeCommandId() == QStringLiteral("modify.rotate")) {
        const auto pivotSelection = commandSession_;
        if (commandSession_.acceptRotationAngle(QStringView{normalized})) {
            if (!completeCommand()) {
                commandSession_ = pivotSelection;
                interactionSurface_->update();
                return false;
            }
            return true;
        }
    }
    if (normalized == QStringLiteral("select")) {
        commandSession_.cancel();
        clearEquipmentPlacement();
        showDrawingPrompt({});
        commandSemanticIds_.clear();
        interactionSurface_->update();
        return true;
    }
    if (normalized == QStringLiteral("selectall")) {
        return selectAllDrawingItems();
    }
    if (normalized == QStringLiteral("pan")) {
        commandSession_.cancel();
        clearEquipmentPlacement();
        showDrawingPrompt({});
        commandSemanticIds_.clear();
        interactionSurface_->setFocus();
        return true;
    }
    if (commandSession_.isActive()) {
        const QPointF anchor = commandSession_.anchor().value_or(pointerSnap_.scenePoint);
        const bool accepted =
            commandSession_.acceptCoordinateInput(QStringView{normalized}, anchor);
        interactionSurface_->update();
        return accepted;
    }
    if (!canonicalEditHandler_) {
        return false;
    }
    const auto started = commandSession_.begin(normalized);
    if (started == commands::CommandStartResult::Started && commandSession_.wiring()) {
        clearEquipmentPlacement();
        interactionSurface_->setCursor(Qt::BlankCursor);
        if (pointerAvailable_) {
            updatePointer(pointerPixel_);
        }
        updateDrawingPrompt();
    }
    interactionSurface_->update();
    return started == commands::CommandStartResult::Started;
}

bool DrawingWorkspace::selectAllDrawingItems() {
    const auto scene = sceneSurface_->scene();
    if (scene == nullptr) {
        return false;
    }
    QVector<quint64> ids = scene->segments().ids;
    ids.reserve(ids.size() + scene->symbolInstances().size() + scene->texts().size());
    for (const auto& instance : scene->symbolInstances()) {
        ids.append(instance.id);
    }
    for (const auto& text : scene->texts()) {
        ids.append(text.id);
    }
    selection_.replaceSelection(ids);
    marqueeActive_ = false;
    if (inspectionSelectionHandler_) {
        inspectionSelectionHandler_(selection_.selectedIds(), false);
    }
    interactionSurface_->update();
    return true;
}

void DrawingWorkspace::rememberZoomView(const commands::PrecisionViewport& previous) {
    if (previous.center == precisionViewport_.center && previous.zoom == precisionViewport_.zoom) {
        return;
    }
    constexpr qsizetype maximumZoomHistory = 32;
    if (zoomHistory_.size() == maximumZoomHistory) {
        zoomHistory_.removeFirst();
    }
    zoomHistory_.append(previous);
}

bool DrawingWorkspace::zoomToExtents() {
    fitDrawingOnResize_ = zoomToDrawingBounds(false);
    return fitDrawingOnResize_;
}

bool DrawingWorkspace::zoomToSelection() {
    fitDrawingOnResize_ = false;
    return zoomToDrawingBounds(true);
}

bool DrawingWorkspace::zoomToDrawingBounds(const bool selectedOnly) {
    const auto scene = sceneSurface_->scene();
    if (scene == nullptr) {
        return false;
    }
    const auto extent =
        selectedOnly
            ? drawingBounds(*scene,
                            [this](canvas::SceneItemId id) { return selection_.contains(id); })
            : drawingBounds(*scene);
    const auto previous = precisionViewport_;
    if (!extent || !precisionViewport_.fitBounds(*extent, interactionSurface_->size())) {
        return false;
    }
    rememberZoomView(previous);
    applyViewport();
    if (pointerAvailable_) {
        updatePointer(pointerPixel_);
    }
    return true;
}

void DrawingWorkspace::setGridVisible(const bool visible) {
    auto palette = sceneSurface_->renderPalette();
    if (palette.gridVisible != visible) {
        palette.gridVisible = visible;
        sceneSurface_->setRenderPalette(palette);
    }
}

bool DrawingWorkspace::gridVisible() const noexcept {
    return sceneSurface_->renderPalette().gridVisible;
}

void DrawingWorkspace::setGridSnapEnabled(const bool enabled) {
    snapSettings_.gridEnabled = enabled;
    if (pointerAvailable_) {
        updatePointer(pointerPixel_);
    }
    interactionSurface_->update();
}

void DrawingWorkspace::setObjectSnapEnabled(const bool enabled) {
    snapSettings_.objectEnabled = enabled;
    if (pointerAvailable_) {
        updatePointer(pointerPixel_);
    }
    interactionSurface_->update();
}

void DrawingWorkspace::setSegmentSnapKind(const commands::SnapKind kind) {
    if (kind != commands::SnapKind::None && kind != commands::SnapKind::Nearest &&
        kind != commands::SnapKind::Perpendicular && kind != commands::SnapKind::Tangent &&
        kind != commands::SnapKind::Extension) {
        return;
    }
    snapSettings_.segmentKind = kind;
    if (pointerAvailable_) {
        updatePointer(pointerPixel_);
    }
    interactionSurface_->update();
}

commands::SnapKind DrawingWorkspace::segmentSnapKind() const noexcept {
    return snapSettings_.segmentKind;
}

void DrawingWorkspace::setOrthoEnabled(const bool enabled) {
    snapSettings_.orthoEnabled = enabled;
    if (enabled) {
        snapSettings_.polarEnabled = false;
    }
    if (pointerAvailable_) {
        updatePointer(pointerPixel_);
    }
    interactionSurface_->update();
}

void DrawingWorkspace::setPolarEnabled(const bool enabled) {
    snapSettings_.polarEnabled = enabled;
    if (enabled) {
        snapSettings_.orthoEnabled = false;
    }
    if (pointerAvailable_) {
        updatePointer(pointerPixel_);
    }
    interactionSurface_->update();
}

bool DrawingWorkspace::gridSnapEnabled() const noexcept {
    return snapSettings_.gridEnabled;
}

bool DrawingWorkspace::objectSnapEnabled() const noexcept {
    return snapSettings_.objectEnabled;
}

bool DrawingWorkspace::orthoEnabled() const noexcept {
    return snapSettings_.orthoEnabled;
}

bool DrawingWorkspace::polarEnabled() const noexcept {
    return snapSettings_.polarEnabled;
}

const commands::SelectionModel& DrawingWorkspace::selection() const noexcept {
    return selection_;
}

const commands::PrecisionViewport& DrawingWorkspace::precisionViewport() const noexcept {
    return precisionViewport_;
}

QWidget* DrawingWorkspace::interactionSurface() const noexcept {
    return interactionSurface_;
}

quint64 DrawingWorkspace::dispatchedCanonicalEditCount() const noexcept {
    return dispatchedCanonicalEditCount_;
}

QSize DrawingWorkspace::sizeHint() const {
    return QSize{1200, 760};
}

bool DrawingWorkspace::eventFilter(QObject* watched, QEvent* event) {
    if (watched == interactionSurface_ && event->type() == QEvent::ContextMenu) {
        return showPathVertexMenu(static_cast<QContextMenuEvent*>(event)->pos());
    }
    if (watched != interactionSurface_) {
        return QWidget::eventFilter(watched, event);
    }
    const QSizeF pixelExtent = interactionSurface_->size();
    switch (event->type()) {
    case QEvent::Resize:
        if (fitDrawingOnResize_) {
            static_cast<void>(zoomToDrawingBounds(false));
        }
        return QWidget::eventFilter(watched, event);
    case QEvent::DragEnter: {
        auto* dragEvent = static_cast<QDragEnterEvent*>(event);
        if (dragEvent->mimeData()->hasFormat(
                QStringLiteral("application/vnd.aimora.catalog-entry+json"))) {
            dragEvent->acceptProposedAction();
            return true;
        }
        return false;
    }
    case QEvent::Drop: {
        auto* dropEvent = static_cast<QDropEvent*>(event);
        const QByteArray payload = dropEvent->mimeData()->data(
            QStringLiteral("application/vnd.aimora.catalog-entry+json"));
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(payload, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            return false;
        }
        const QJsonObject object = document.object();
        const QString catalogId = object.value(QStringLiteral("catalog_id")).toString();
        const QString kind = object.value(QStringLiteral("kind")).toString();
        if (commandSession_.isActive() || submittedCommand_ || !equipmentToPlace_.isEmpty())
            return false;
        if (catalogId.trimmed().isEmpty() ||
            (kind != QStringLiteral("equipment") && kind != QStringLiteral("assembly")))
            return false;
        updatePointer(dropEvent->position());
        if (kind == QStringLiteral("equipment") && modelDropHandler_ &&
            modelDropHandler_(catalogId)) {
            if (equipmentToPlace_ != catalogId)
                return false;
            dropEvent->acceptProposedAction();
            return true;
        }
        if (!requestEquipmentPlacement(
                catalogId, kind == QStringLiteral("assembly"), pointerSnap_.scenePoint)) {
            return false;
        }
        dropEvent->acceptProposedAction();
        return true;
    }
    case QEvent::MouseMove: {
        auto* mouseEvent = static_cast<QMouseEvent*>(event);
        if (paragraphResize_.has_value()) {
            if (!paragraphResize_->submitted) {
                const qreal width =
                    precisionViewport_.scenePoint(mouseEvent->position(), pixelExtent).x() -
                    paragraphResize_->text.position.x();
                if (std::isfinite(width) && width > 0 && width <= 1000) {
                    paragraphResize_->width = width;
                }
                interactionSurface_->update();
            }
            return true;
        }
        if (!commandSession_.isActive() && equipmentToPlace_.isEmpty() && !panning_ &&
            previewPins_.isEmpty()) {
            const auto* item = selectedEquipment();
            const auto at = mouseEvent->position();
            const bool corner = item && QLineF(sizeGrip(*item), at).length() <= 7;
            const bool body = item && item->bounds
                                          .adjusted(-7 / precisionViewport_.zoom,
                                                    -7 / precisionViewport_.zoom,
                                                    7 / precisionViewport_.zoom,
                                                    7 / precisionViewport_.zoom)
                                          .contains(precisionViewport_.scenePoint(at, pixelExtent));
            interactionSurface_->setCursor(corner || sizeDrag_ ? Qt::SizeBDiagCursor
                                           : body              ? Qt::SizeAllCursor
                                                               : Qt::BlankCursor);
        }
        if (panning_) {
            fitDrawingOnResize_ = false;
            precisionViewport_.panBy(mouseEvent->position() - previousPanPixel_);
            previousPanPixel_ = mouseEvent->position();
            applyViewport();
        }
        updatePointer(mouseEvent->position());
        if (marqueeActive_) {
            const QPointF origin = precisionViewport_.scenePoint(dragOriginPixel_, pixelExtent);
            marqueeSceneArea_ = QRectF{origin, pointerSnap_.scenePoint};
        }
        interactionSurface_->update();
        return true;
    }
    case QEvent::MouseButtonPress: {
        auto* mouseEvent = static_cast<QMouseEvent*>(event);
        if (mouseEvent->button() == Qt::LeftButton && mouseEvent->modifiers() == Qt::NoModifier &&
            !commandSession_.isActive() && !submittedCommand_ && equipmentToPlace_.isEmpty() &&
            previewPins_.isEmpty()) {
            if (const auto* item = selectedEquipment();
                item && QLineF(sizeGrip(*item), mouseEvent->position()).length() <= 7) {
                sizeDrag_ = mouseEvent->position();
                return true;
            }
        }
        if (mouseEvent->button() == Qt::LeftButton && !equipmentToPlace_.isEmpty()) {
            updatePointer(mouseEvent->position());
            const QString catalogueId = std::exchange(equipmentToPlace_, {});
            showDrawingPrompt({});
            interactionSurface_->unsetCursor();
            if (!requestEquipmentPlacement(
                    catalogueId, placeAssembly_, pointerSnap_.scenePoint, placementRotation_) &&
                editRejectionHandler_) {
                editRejectionHandler_(tr("The equipment location could not be submitted."));
            }
            return true;
        }
        if (paragraphResize_.has_value()) {
            return true;
        }
        if (mouseEvent->button() == Qt::LeftButton && mouseEvent->modifiers() == Qt::NoModifier &&
            !commandSession_.isActive() && !submittedCommand_.has_value() &&
            canonicalEditHandler_ && selection_.size() == 1 && sceneSurface_->scene() != nullptr) {
            for (const auto& text : sceneSurface_->scene()->texts()) {
                if (!selection_.contains(text.id) || !semanticMemberIds_.value(text.id).isEmpty() ||
                    semanticItemIds_.value(text.id).isEmpty()) {
                    continue;
                }
                const qreal width = text.paragraphWidth > 0
                                        ? text.paragraphWidth
                                        : text.bounds.right() - text.position.x();
                const QPointF grip = precisionViewport_.pixelPoint(
                    QPointF{text.position.x() + width, text.bounds.center().y()}, pixelExtent);
                if ((QLineF{grip, mouseEvent->position()}.length() <= gripRadiusPixels + 2) &&
                    width > 0) {
                    paragraphResize_ = ParagraphResize{text, width, false, mouseEvent->position()};
                    interactionSurface_->setFocus();
                    interactionSurface_->update();
                    return true;
                }
            }
        }
        interactionSurface_->setFocus();
        updatePointer(mouseEvent->position());
        if (mouseEvent->button() == Qt::MiddleButton ||
            (mouseEvent->button() == Qt::LeftButton && spacePanEnabled_)) {
            panning_ = true;
            spacePanUsed_ = spacePanEnabled_;
            previousPanPixel_ = mouseEvent->position();
            interactionSurface_->setCursor(Qt::ClosedHandCursor);
            return true;
        }
        if (mouseEvent->button() != Qt::LeftButton) {
            return false;
        }
        if (!commandSession_.isActive() && !submittedCommand_.has_value() &&
            canonicalEditHandler_ && mouseEvent->modifiers() == Qt::NoModifier) {
            const auto hits = bodyHits(mouseEvent->position(), mouseEvent->modifiers());
            if (!hits.isEmpty() && !selection_.contains(hits.front())) {
                selection_.applyHit(hits, selectionOperation(mouseEvent->modifiers()));
            }
            // Opening a dock here can refit the scene before grip hit testing.
            // Inspect clicks on release, once we know this was not a drag.
            inspectionPressPending_ = !hits.isEmpty();
        }
        if (!commandSession_.isActive() && !submittedCommand_.has_value() &&
            selection_.size() > 0 && canonicalEditHandler_) {
            radialGripDrag_.reset();
            const auto scene = sceneSurface_->scene();
            if (selection_.size() == 1 && scene != nullptr &&
                mouseEvent->modifiers() == Qt::NoModifier) {
                const quint64 selected = selection_.selectedIds().front();
                const auto axes = semanticMemberIds_.value(selected).isEmpty()
                                      ? affineEllipseAxes(*scene, selected)
                                      : std::nullopt;
                if (axes.has_value()) {
                    for (const int axis : {1, 2, -1, -2}) {
                        const QPointF endpoint = (*axes)[static_cast<std::size_t>(std::abs(axis))];
                        const QPointF point = axis < 0 ? (*axes)[0] * 2.0 - endpoint : endpoint;
                        const QPointF pixel = precisionViewport_.pixelPoint(point, pixelExtent);
                        if (QLineF{pixel, mouseEvent->position()}.length() <=
                                gripRadiusPixels + 2.0 &&
                            commandSession_.begin(QStringView{u"modify.move"}) ==
                                commands::CommandStartResult::Started) {
                            static_cast<void>(commandSession_.selectEllipseAxis(axis, *axes));
                            commandSemanticIds_.clear();
                            objectDragActive_ = commandSession_.acceptPoint(point);
                            dragOriginPixel_ = mouseEvent->position();
                            interactionSurface_->update();
                            return true;
                        }
                    }
                }
                const auto& curves = scene->segments().analyticRadials;
                const auto curve =
                    std::find_if(curves.cbegin(), curves.cend(), [selected](const auto& radial) {
                        return radial.id == selected;
                    });
                if (curve != curves.cend() && curve->kind == canvas::PrimitiveKind::Arc &&
                    curve->hasDefiningPoints && semanticMemberIds_.value(selected).isEmpty()) {
                    for (std::size_t index = 0; index < curve->definingPoints.size(); ++index) {
                        const QPointF point = curve->definingPoints[index];
                        const QPointF pixel = precisionViewport_.pixelPoint(point, pixelExtent);
                        if (QLineF{pixel, mouseEvent->position()}.length() <=
                                gripRadiusPixels + 2.0 &&
                            commandSession_.begin(QStringView{u"modify.move"}) ==
                                commands::CommandStartResult::Started) {
                            static_cast<void>(commandSession_.selectArcPoint(
                                static_cast<int>(index + 1), curve->definingPoints));
                            commandSemanticIds_.clear();
                            objectDragActive_ = commandSession_.acceptPoint(point);
                            dragOriginPixel_ = mouseEvent->position();
                            interactionSurface_->update();
                            return true;
                        }
                    }
                }
                if (curve != curves.cend() && semanticMemberIds_.value(selected).isEmpty() &&
                    std::count_if(
                        curves.cbegin(),
                        curves.cend(),
                        [selected](const auto& radial) { return radial.id == selected; }) == 1 &&
                    (curve->kind == canvas::PrimitiveKind::Circle ||
                     curve->kind == canvas::PrimitiveKind::Ellipse)) {
                    const std::array<QPointF, 4> offsets{QPointF{curve->radiusX, 0.0},
                                                         QPointF{0.0, curve->radiusY},
                                                         QPointF{-curve->radiusX, 0.0},
                                                         QPointF{0.0, -curve->radiusY}};
                    for (std::size_t index = 0; index < offsets.size(); ++index) {
                        const QPointF gripPixel = precisionViewport_.pixelPoint(
                            curve->center + offsets[index], pixelExtent);
                        if (QLineF{gripPixel, mouseEvent->position()}.length() <=
                                gripRadiusPixels + 2.0 &&
                            commandSession_.begin(QStringView{u"modify.scale"}) ==
                                commands::CommandStartResult::Started) {
                            radialGripDrag_ =
                                RadialGripDrag{curve->center,
                                               QSizeF{curve->radiusX, curve->radiusY},
                                               curve->kind == canvas::PrimitiveKind::Circle,
                                               static_cast<int>(index % 2)};
                            commandSemanticIds_.clear();
                            objectDragActive_ = commandSession_.acceptPoint(curve->center);
                            dragOriginPixel_ = mouseEvent->position();
                            interactionSurface_->update();
                            return true;
                        }
                    }
                }
            }
            const auto records = visibleSelectionRecords(
                sceneSurface_->scene(), precisionViewport_, pixelExtent, &selection_);
            for (const auto& record : records) {
                if (!selection_.contains(record.itemId) ||
                    (record.gripPoints.size() != 4 && record.gripPoints.size() != 5)) {
                    continue;
                }
                const QPointF center = record.gripPoints.first();
                const auto& radialGrips = sceneSurface_->scene()->segments().analyticRadials;
                if (!std::any_of(
                        radialGrips.cbegin(), radialGrips.cend(), [&record](const auto& curve) {
                            return curve.id == record.itemId;
                        })) {
                    continue;
                }
                const QPointF centerPixel = precisionViewport_.pixelPoint(center, pixelExtent);
                if (QLineF{centerPixel, mouseEvent->position()}.length() > gripRadiusPixels + 2.0) {
                    continue;
                }
                if (commandSession_.begin(QStringView{u"modify.move"}) ==
                    commands::CommandStartResult::Started) {
                    commandSemanticIds_.clear();
                    objectDragActive_ = commandSession_.acceptPoint(center);
                    dragOriginPixel_ = mouseEvent->position();
                    interactionSurface_->update();
                    return true;
                }
            }
        }
        if (!commandSession_.isActive() && !submittedCommand_.has_value() &&
            canonicalEditHandler_ &&
            (mouseEvent->modifiers() == Qt::NoModifier ||
             mouseEvent->modifiers() == Qt::ShiftModifier) &&
            selection_.size() == 1) {
            const auto scene = sceneSurface_->scene();
            if (scene != nullptr) {
                const auto& segments = scene->segments();
                const quint64 selected = selection_.selectedIds().front();
                const qsizetype index = segments.ids.indexOf(selected);
                if (mouseEvent->modifiers() == Qt::NoModifier && index >= 0 &&
                    segments.ids.count(selected) == 1 && segments.exactLinear[index] != 0) {
                    const QPointF first = segments.starts[index];
                    const QPointF last = segments.ends[index];
                    const qreal firstDistance =
                        QLineF{precisionViewport_.pixelPoint(first, pixelExtent),
                               mouseEvent->position()}.length();
                    const qreal lastDistance =
                        QLineF{precisionViewport_.pixelPoint(last, pixelExtent),
                               mouseEvent->position()}.length();
                    const bool firstIsNearest = firstDistance <= lastDistance;
                    if (std::min(firstDistance, lastDistance) <= snapSettings_.tolerancePixels &&
                        commandSession_.begin(QStringView{u"modify.move"}) ==
                            commands::CommandStartResult::Started) {
                        commandSemanticIds_.clear();
                        static_cast<void>(commandSession_.selectLineEndpoint(
                            firstIsNearest ? 1 : 2, firstIsNearest ? last : first));
                        objectDragActive_ =
                            commandSession_.acceptPoint(firstIsNearest ? first : last);
                        dragOriginPixel_ = mouseEvent->position();
                        interactionSurface_->update();
                        return true;
                    }
                }
                QVector<QPointF> pathPoints;
                bool continuousPath = true;
                for (qsizetype segment = 0; segment < segments.size(); ++segment) {
                    if (segments.ids[segment] != selected) {
                        continue;
                    }
                    if (segments.exactLinear[segment] == 0 ||
                        (!pathPoints.isEmpty() && pathPoints.last() != segments.starts[segment])) {
                        continuousPath = false;
                        break;
                    }
                    if (pathPoints.isEmpty()) {
                        pathPoints.append(segments.starts[segment]);
                    }
                    pathPoints.append(segments.ends[segment]);
                }
                if (continuousPath && pathPoints.size() >= 2) {
                    const auto beginPathGrip = [this, mouseEvent](int gripIndex,
                                                                  const QVector<QPointF>& points,
                                                                  bool insertion,
                                                                  bool segmentMove,
                                                                  const QPointF& origin) {
                        if (commandSession_.begin(QStringView{u"modify.move"}) !=
                            commands::CommandStartResult::Started) {
                            return false;
                        }
                        const bool selectedGrip =
                            segmentMove ? commandSession_.selectPathSegment(gripIndex, points)
                            : insertion ? commandSession_.selectPathInsertion(gripIndex, points)
                                        : commandSession_.selectPathVertex(gripIndex, points);
                        if (!selectedGrip || !commandSession_.acceptPoint(origin)) {
                            commandSession_.cancel();
                            return false;
                        }
                        commandSemanticIds_.clear();
                        objectDragActive_ = true;
                        dragOriginPixel_ = mouseEvent->position();
                        interactionSurface_->update();
                        return true;
                    };
                    if (mouseEvent->modifiers() == Qt::ShiftModifier) {
                        const QPointF cursor =
                            precisionViewport_.scenePoint(mouseEvent->position(), pixelExtent);
                        qreal bestDistance =
                            snapSettings_.tolerancePixels / precisionViewport_.zoom;
                        qsizetype bestSegment = 0;
                        QPointF grabPoint;
                        for (qsizetype segment = 1; segment < pathPoints.size(); ++segment) {
                            const auto nearest = commands::projectSegmentSnap(
                                QLineF{pathPoints[segment - 1], pathPoints[segment]},
                                cursor,
                                commands::SnapKind::Nearest);
                            if (!nearest.has_value()) {
                                continue;
                            }
                            const qreal distance = QLineF{cursor, *nearest}.length();
                            if (distance <= bestDistance &&
                                (bestSegment == 0 || distance < bestDistance)) {
                                bestDistance = distance;
                                bestSegment = segment;
                                grabPoint = *nearest;
                            }
                        }
                        if (bestSegment != 0 &&
                            beginPathGrip(static_cast<int>(bestSegment),
                                          pathPoints,
                                          false,
                                          true,
                                          grabPoint)) {
                            return true;
                        }
                    } else {
                        qreal bestDistance = snapSettings_.tolerancePixels;
                        int bestGrip = 0;
                        bool insertion = false;
                        QPointF grabPoint;
                        const auto considerGrip = [&](int gripIndex, const QPointF& point,
                                                      bool isInsertion) {
                            const QPointF pixel = precisionViewport_.pixelPoint(point, pixelExtent);
                            const qreal distance = QLineF{pixel, mouseEvent->position()}.length();
                            if (distance <= bestDistance &&
                                (bestGrip == 0 || distance < bestDistance)) {
                                bestDistance = distance;
                                bestGrip = gripIndex;
                                insertion = isInsertion;
                                grabPoint = point;
                            }
                        };
                        // For coincident grips, keep endpoints ahead of bends and midpoints.
                        considerGrip(1, pathPoints.first(), false);
                        considerGrip(static_cast<int>(pathPoints.size()), pathPoints.last(), false);
                        for (qsizetype vertex = 1; vertex + 1 < pathPoints.size(); ++vertex) {
                            considerGrip(static_cast<int>(vertex) + 1, pathPoints[vertex], false);
                        }
                        for (qsizetype segment = 1; segment < pathPoints.size(); ++segment) {
                            const QPointF midpoint =
                                pathPoints[segment - 1] / 2 + pathPoints[segment] / 2;
                            considerGrip(static_cast<int>(segment), midpoint, true);
                        }
                        if (bestGrip != 0 &&
                            beginPathGrip(bestGrip, pathPoints, insertion, false, grabPoint)) {
                            return true;
                        }
                    }
                }
            }
        }
        if (commandSession_.isActive()) {
            if (commandSession_.isPointGripEdit()) {
                if (commandSession_.acceptGripDestination(pointerSnap_.scenePoint,
                                                          pointerSnap_.kind ==
                                                                  commands::SnapKind::ElectricalPort
                                                              ? pointerSnap_.semanticId
                                                              : QString{})) {
                    static_cast<void>(completeCommand());
                }
                interactionSurface_->update();
                return true;
            }
            if (commandSession_.wiring() && pointerSnap_.ambiguous) {
                updateDrawingPrompt();
                return true;
            }
            const bool accepted = commandSession_.acceptPoint(
                pointerSnap_.scenePoint,
                pointerSnap_.kind == commands::SnapKind::ElectricalPort ? pointerSnap_.semanticId
                                                                        : QString{});
            if (commandSession_.wiring()) {
                if (!accepted && !pointerSnap_.ambiguous && !commandSession_.wireReady()) {
                    showDrawingPrompt(commandSession_.anchor()
                                          ? tr("Wire: choose a different pin.")
                                          : tr("Wire: no pin selected. Move closer to a pin."));
                } else {
                    updateDrawingPrompt();
                }
            }
            interactionSurface_->update();
            return true;
        }
        auto hits = bodyHits(mouseEvent->position(), mouseEvent->modifiers());
        if (auto* item = selectedEquipment(); item && previewPins_.isEmpty()) {
            const auto pad = 7.0 / precisionViewport_.zoom;
            const auto where = precisionViewport_.scenePoint(mouseEvent->position(), pixelExtent);
            if (item->bounds.adjusted(-pad, -pad, pad, pad).contains(where) &&
                (hits.isEmpty() || hits.contains(item->id)))
                hits = {item->id};
        }
        if (!hits.isEmpty()) {
            const bool plainPress = mouseEvent->modifiers() == Qt::NoModifier;
            const bool selectedHit = selection_.selectedIds().contains(hits.front());
            if (!plainPress || !selectedHit) {
                selection_.applyHit(hits, selectionOperation(mouseEvent->modifiers()));
            }
            inspectionPressPending_ = true;
            if (plainPress && canonicalEditHandler_ && !submittedCommand_.has_value() &&
                !selection_.selectedIds().isEmpty() &&
                commandSession_.begin(QStringView{u"modify.move"}) ==
                    commands::CommandStartResult::Started) {
                commandSemanticIds_.clear();
                objectDragActive_ = commandSession_.acceptPoint(pointerSnap_.scenePoint);
                dragOriginPixel_ = mouseEvent->position();
            }
            interactionSurface_->update();
            return true;
        }
        dragOriginPixel_ = mouseEvent->position();
        marqueeActive_ = true;
        marqueeSceneArea_ = QRectF{pointerSnap_.scenePoint, pointerSnap_.scenePoint};
        return true;
    }
    case QEvent::MouseButtonRelease: {
        auto* mouseEvent = static_cast<QMouseEvent*>(event);
        if (paragraphResize_.has_value() && mouseEvent->button() == Qt::LeftButton) {
            if (paragraphResize_->submitted) {
                return true;
            }
            const qreal width =
                precisionViewport_.scenePoint(mouseEvent->position(), pixelExtent).x() -
                paragraphResize_->text.position.x();
            if ((QLineF{paragraphResize_->originPixel, mouseEvent->position()}.length() < 3.0) ||
                !std::isfinite(width) || width <= 0 || width > 1000 ||
                width == paragraphResize_->text.paragraphWidth) {
                paragraphResize_.reset();
            } else {
                paragraphResize_->width = width;
                paragraphResize_->submitted = true;
                commands::CanonicalEditRequest request;
                request.commandId = QStringLiteral("modify.appearance");
                request.selectedItemIds = {paragraphResize_->text.id};
                request.semanticIds = {semanticItemIds_.value(paragraphResize_->text.id)};
                request.attributes.insert(QStringLiteral("paragraph_width"),
                                          QString::number(width, 'g', 17));
                if (!dispatchCanonicalEdit(request) || !canonicalEditConfirmationRequired_) {
                    paragraphResize_.reset();
                }
            }
            interactionSurface_->update();
            return true;
        }
        if (sizeDrag_ && mouseEvent->button() == Qt::LeftButton) {
            const auto start = *sizeDrag_;
            sizeDrag_.reset();
            interactionSurface_->update();
            const auto* item = selectedEquipment();
            if (!item || QLineF(start, mouseEvent->position()).length() < 3)
                return true;
            const auto center = item->transform.map(QPointF{});
            const auto origin = precisionViewport_.pixelPoint(center, pixelExtent);
            const auto factor =
                QLineF(origin, mouseEvent->position()).length() / QLineF(origin, start).length();
            if (std::isfinite(factor) && factor > 0) {
                commands::CanonicalEditRequest request;
                request.commandId = QStringLiteral("modify.scale");
                request.semanticIds = {semanticItemIds_.value(item->id)};
                request.points = {center};
                request.attributes.insert(QStringLiteral("factor"),
                                          QString::number(factor, 'g', 8));
                static_cast<void>(dispatchCanonicalEdit(request));
            }
            return true;
        }
        const bool inspectOnRelease = mouseEvent->button() == Qt::LeftButton &&
            std::exchange(inspectionPressPending_, false);
        if (objectDragActive_ && mouseEvent->button() == Qt::LeftButton) {
            objectDragActive_ = false;
            if (QLineF{dragOriginPixel_, mouseEvent->position()}.length() < 3.0) {
                commandSession_.cancel();
                radialGripDrag_.reset();
                commandSemanticIds_.clear();
                if (inspectOnRelease && inspectionSelectionHandler_) {
                    inspectionSelectionHandler_(selection_.selectedIds(), false);
                }
                interactionSurface_->update();
                return true;
            }
            updatePointer(mouseEvent->position());
            if (radialGripDrag_.has_value()) {
                const auto grip = *radialGripDrag_;
                if (grip.factorX == 1.0 && grip.factorY == 1.0) {
                    commandSession_.cancel();
                    commandSemanticIds_.clear();
                    radialGripDrag_.reset();
                    interactionSurface_->update();
                    return true;
                }
                const QString factors = grip.circular ? QString::number(grip.factorX, 'g', 17)
                                                      : QStringLiteral("%1x%2")
                                                            .arg(grip.factorX, 0, 'g', 17)
                                                            .arg(grip.factorY, 0, 'g', 17);
                if (commandSession_.acceptScaleFactor(QStringView{factors})) {
                    static_cast<void>(completeCommand());
                } else {
                    commandSession_.cancel();
                    commandSemanticIds_.clear();
                    if (editRejectionHandler_) {
                        editRejectionHandler_(grip.circular
                            ? tr("A circle requires a positive radius. "
                                 "Drag the grip away from the center.")
                            : tr("An ellipse requires positive radii. "
                                 "Drag the grip away from the center."));
                    }
                }
                radialGripDrag_.reset();
                interactionSurface_->update();
                return true;
            }
            if (commandSession_.acceptPoint(pointerSnap_.scenePoint)) {
                static_cast<void>(completeCommand());
            }
            interactionSurface_->update();
            return true;
        }
        if (panning_ &&
            (mouseEvent->button() == Qt::MiddleButton || mouseEvent->button() == Qt::LeftButton)) {
            panning_ = false;
            interactionSurface_->setCursor(Qt::BlankCursor);
            return true;
        }
        if (inspectOnRelease && inspectionSelectionHandler_) {
            inspectionSelectionHandler_(selection_.selectedIds(), false);
        }
        if (mouseEvent->button() != Qt::LeftButton || !marqueeActive_) {
            return false;
        }
        updatePointer(mouseEvent->position());
        const bool crossing = mouseEvent->position().x() < dragOriginPixel_.x();
        const qreal dragLength = QLineF{dragOriginPixel_, mouseEvent->position()}.length();
        const auto operation = selectionOperation(mouseEvent->modifiers());
        if (dragLength < minimumMarqueePixels) {
            selection_.applyHit(QVector<quint64>{}, operation);
        } else if (const auto scene = sceneSurface_->scene(); scene != nullptr) {
            const auto records =
                selectionRecords(scene->spatialIndex().query(marqueeSceneArea_.normalized()));
            selection_.applyMarquee(records, marqueeSceneArea_, crossing, operation);
        }
        marqueeActive_ = false;
        if (inspectionSelectionHandler_) {
            inspectionSelectionHandler_(selection_.selectedIds(), false);
        }
        interactionSurface_->update();
        return true;
    }
    case QEvent::MouseButtonDblClick: {
        if (commandSession_.isActive()) {
            completeCommand();
            return true;
        }
        const auto* mouseEvent = static_cast<QMouseEvent*>(event);
        if (mouseEvent->button() == Qt::LeftButton && mouseEvent->modifiers() == Qt::NoModifier &&
            canonicalEditHandler_ && !submittedCommand_.has_value() &&
            !editableTextIds_.isEmpty()) {
            const auto hits =
                sceneSurface_->hitTest(mouseEvent->position(), snapSettings_.tolerancePixels);
            if (!hits.isEmpty() && editableTextIds_.contains(hits.front()) &&
                commandSession_.begin(QStringView{u"modify.text"}) ==
                    commands::CommandStartResult::Started) {
                selection_.applyHit({hits.front()}, commands::SelectionOperation::Replace);
                commandSemanticIds_.clear();
                if (!completeCommand()) {
                    commandSession_.cancel();
                }
                return true;
            }
        }
        if (mouseEvent->button() == Qt::LeftButton && mouseEvent->modifiers() == Qt::NoModifier &&
            sceneSurface_->hitTest(mouseEvent->position(), snapSettings_.tolerancePixels)
                .isEmpty() &&
            quickInsert(mouseEvent->position()))
            return true;
        if (inspectionSelectionHandler_ && !selection_.selectedIds().isEmpty()) {
            inspectionSelectionHandler_(selection_.selectedIds(), true);
            return true;
        }
        return false;
    }
    case QEvent::Wheel: {
        auto* wheelEvent = static_cast<QWheelEvent*>(event);
        const qreal wheelSteps = wheelEvent->angleDelta().y() != 0
                                     ? static_cast<qreal>(wheelEvent->angleDelta().y()) / 120.0
                                     : static_cast<qreal>(wheelEvent->pixelDelta().y()) / 120.0;
        const auto previous = precisionViewport_;
        if (precisionViewport_.zoomAt(wheelEvent->position(), pixelExtent, wheelSteps)) {
            fitDrawingOnResize_ = false;
            rememberZoomView(previous);
            applyViewport();
            updatePointer(wheelEvent->position());
        }
        wheelEvent->accept();
        return true;
    }
    case QEvent::KeyPress: {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (keyEvent->isAutoRepeat() &&
            (keyEvent->key() == Qt::Key_Insert || keyEvent->key() == Qt::Key_Return ||
             keyEvent->key() == Qt::Key_Enter))
            return true;
        if ((keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) &&
            keyEvent->modifiers() == Qt::ShiftModifier && !repeatEquipment_.isEmpty() &&
            equipmentToPlace_.isEmpty())
            return repeatLastPlacement();
        if (keyEvent->key() == Qt::Key_Insert && keyEvent->modifiers() == Qt::NoModifier &&
            quickInsert(pointerAvailable_ ? pointerPixel_
                                          : QPointF(interactionSurface_->rect().center())))
            return true;
        if (!equipmentToPlace_.isEmpty() && keyEvent->modifiers() == Qt::NoModifier) {
            if (keyEvent->key() == Qt::Key_R) {
                placementRotation_ = (placementRotation_ + 90) % 360;
                interactionSurface_->update();
                return true;
            }
            if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
                const auto id = std::exchange(equipmentToPlace_, {});
                interactionSurface_->unsetCursor();
                showDrawingPrompt({});
                return requestEquipmentPlacement(
                    id, placeAssembly_, pointerSnap_.scenePoint, placementRotation_);
            }
        }
        if (!commandSession_.isActive() && !submittedCommand_.has_value() &&
            selection_.size() > 0 && !keyEvent->modifiers().testFlag(Qt::ControlModifier) &&
            !keyEvent->modifiers().testFlag(Qt::AltModifier) &&
            !keyEvent->modifiers().testFlag(Qt::MetaModifier)) {
            if (keyEvent->key() == Qt::Key_Delete) {
                if (!keyEvent->isAutoRepeat() && canonicalEditHandler_ &&
                    commandSession_.begin(QStringView{u"modify.erase"}) ==
                        commands::CommandStartResult::Started) {
                    commandSemanticIds_.clear();
                    static_cast<void>(completeCommand());
                }
                return true;
            }
            QPointF direction;
            switch (keyEvent->key()) {
            case Qt::Key_Left:
                direction = QPointF{-1.0, 0.0};
                break;
            case Qt::Key_Right:
                direction = QPointF{1.0, 0.0};
                break;
            case Qt::Key_Up:
                direction = QPointF{0.0, -1.0};
                break;
            case Qt::Key_Down:
                direction = QPointF{0.0, 1.0};
                break;
            default:
                break;
            }
            if (!direction.isNull() && canonicalEditHandler_) {
                const qreal step = snapSettings_.gridEnabled ? snapSettings_.gridSpacing : 1.0;
                const qreal multiplier =
                    keyEvent->modifiers().testFlag(Qt::ShiftModifier) ? 10.0 : 1.0;
                if (std::isfinite(step) && step > 0.0 &&
                    commandSession_.begin(QStringView{u"modify.move"}) ==
                        commands::CommandStartResult::Started) {
                    commandSemanticIds_.clear();
                    static_cast<void>(commandSession_.acceptPoint(QPointF{}));
                    static_cast<void>(commandSession_.acceptPoint(direction * step * multiplier));
                    static_cast<void>(completeCommand());
                }
                return true;
            }
        }
        if (keyEvent->matches(QKeySequence::SelectAll)) {
            if (!keyEvent->isAutoRepeat()) {
                static_cast<void>(selectAllDrawingItems());
            }
            return true;
        }
        if (keyEvent->key() == Qt::Key_Space && keyEvent->isAutoRepeat()) {
            return true;
        }
        if (keyEvent->key() == Qt::Key_Space && !keyEvent->isAutoRepeat()) {
            spacePanEnabled_ = true;
            spacePanUsed_ = false;
            interactionSurface_->setCursor(Qt::OpenHandCursor);
            return true;
        }
        if (keyEvent->key() == Qt::Key_Escape) {
            objectDragActive_ = false;
            radialGripDrag_.reset();
            static_cast<void>(executeCommandText(QStringView{u"cancel"}));
            return true;
        }
        if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            if (!keyEvent->isAutoRepeat()) {
                static_cast<void>(executeCommandText(QStringView{}));
            }
            return true;
        }
        if (keyEvent->key() == Qt::Key_F3) {
            if (!keyEvent->isAutoRepeat()) {
                setObjectSnapEnabled(!objectSnapEnabled());
            }
            return true;
        }
        if (keyEvent->key() == Qt::Key_F7) {
            if (!keyEvent->isAutoRepeat()) {
                setGridVisible(!gridVisible());
            }
            return true;
        }
        if (keyEvent->key() == Qt::Key_F9) {
            if (!keyEvent->isAutoRepeat()) {
                setGridSnapEnabled(!gridSnapEnabled());
            }
            return true;
        }
        if (keyEvent->key() == Qt::Key_F8) {
            if (!keyEvent->isAutoRepeat()) {
                setOrthoEnabled(!orthoEnabled());
            }
            return true;
        }
        if (keyEvent->key() == Qt::Key_F10) {
            if (!keyEvent->isAutoRepeat()) {
                setPolarEnabled(!polarEnabled());
            }
            return true;
        }
        if (commandInputHandler_ && !keyEvent->text().isEmpty() &&
            !keyEvent->modifiers().testFlag(Qt::ControlModifier) &&
            !keyEvent->modifiers().testFlag(Qt::AltModifier) &&
            !keyEvent->modifiers().testFlag(Qt::MetaModifier) &&
            keyEvent->text().front().isPrint()) {
            if (!keyEvent->isAutoRepeat() && keyEvent->text().front().isLetter() &&
                !zoomOptionPending_ && !objectDragActive_ && !marqueeActive_ && !spacePanEnabled_ &&
                quickInsert(pointerAvailable_ ? pointerPixel_
                                              : QPointF(interactionSurface_->rect().center()),
                            keyEvent->text()))
                return true;
            commandInputHandler_(keyEvent->text());
            return true;
        }
        return false;
    }
    case QEvent::KeyRelease: {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (keyEvent->key() == Qt::Key_Space && !keyEvent->isAutoRepeat()) {
            const bool repeatOrComplete = spacePanEnabled_ && !spacePanUsed_ && !panning_;
            spacePanEnabled_ = false;
            if (!panning_) {
                interactionSurface_->setCursor(Qt::BlankCursor);
            }
            if (repeatOrComplete) {
                static_cast<void>(executeCommandText(QStringView{}));
            }
            return true;
        }
        return false;
    }
    case QEvent::Enter:
        interactionSurface_->setCursor(Qt::BlankCursor);
        return false;
    case QEvent::Leave:
        if (quickOpen_ || !equipmentToPlace_.isEmpty())
            return false;
        pointerAvailable_ = false;
        interactionSurface_->update();
        return false;
    default:
        return QWidget::eventFilter(watched, event);
    }
}

void DrawingWorkspace::updatePointer(const QPointF& pixelPoint) {
    if (quickOpen_)
        return;
    pointerPixel_ = pixelPoint;
    pointerAvailable_ = true;
    const QSizeF pixelExtent = interactionSurface_->size();
    if (!precisionViewport_.isValid(pixelExtent)) {
        return;
    }
    const QPointF scenePoint = precisionViewport_.scenePoint(pixelPoint, pixelExtent);
    const qreal toleranceScene = snapSettings_.tolerancePixels / precisionViewport_.zoom;
    if (commandSession_.wiring()) {
        pointerSnap_ = snapResolver_.resolveWirePin(
            scenePoint, precisionViewport_, pixelExtent, electricalPortSnaps_, snapSettings_);
        if (!pointerSnap_.snapped() && !pointerSnap_.ambiguous && commandSession_.anchor()) {
            auto bends = snapSettings_;
            bends.electricalPortEnabled = false;
            pointerSnap_ = snapResolver_.resolve(
                scenePoint, commandSession_.anchor(), precisionViewport_, pixelExtent, {}, bends);
        }
        if (!commandSession_.wireReady()) {
            commandSession_.updatePointer(pointerSnap_.scenePoint);
        }
        updateDrawingPrompt();
        return;
    }
    const auto candidates =
        snapSettings_.objectEnabled           ? nearbySnapCandidates(sceneSurface_->scene(),
                                                           scenePoint,
                                                           toleranceScene,
                                                           electricalPortSnaps_,
                                                           commandSession_.anchor(),
                                                           snapSettings_.segmentKind)
        : snapSettings_.electricalPortEnabled ? electricalPortSnaps_
                                              : QVector<commands::SnapCandidate>{};
    pointerSnap_ = snapResolver_.resolve(scenePoint,
                                         commandSession_.anchor(),
                                         precisionViewport_,
                                         pixelExtent,
                                         candidates,
                                         snapSettings_);
    if (pointerSnap_.kind == commands::SnapKind::ElectricalPort) {
        const auto pin = snapResolver_.resolveWirePin(
            scenePoint, precisionViewport_, pixelExtent, electricalPortSnaps_, snapSettings_);
        if (pin.ambiguous || pin.semanticId == pointerSnap_.semanticId)
            pointerSnap_ = pin;
    }
    commandSession_.updatePointer(pointerSnap_.scenePoint);
    if (radialGripDrag_.has_value() && commandSession_.isActive()) {
        auto& grip = *radialGripDrag_;
        const QPointF delta = pointerSnap_.scenePoint - grip.center;
        if (grip.circular) {
            grip.factorX = std::hypot(delta.x(), delta.y()) / grip.radii.width();
            grip.factorY = grip.factorX;
        } else if (grip.axis == 0) {
            grip.factorX = std::abs(delta.x()) / grip.radii.width();
        } else {
            grip.factorY = std::abs(delta.y()) / grip.radii.height();
        }
    }
}

void DrawingWorkspace::applyViewport() {
    sceneSurface_->setViewport(
        canvas::ViewportState{precisionViewport_.center, precisionViewport_.zoom});
    interactionSurface_->update();
}

bool DrawingWorkspace::completeCommand() {
    if (!canonicalEditHandler_ || submittedCommand_.has_value()) {
        return false;
    }
    const auto previousSession = commandSession_;
    const bool historyCommand = commandSession_.activeCommandId() == QStringLiteral("edit.undo") ||
                                commandSession_.activeCommandId() == QStringLiteral("edit.redo");
    auto request = commandSession_.complete(historyCommand || !commandSemanticIds_.isEmpty()
                                                ? QVector<quint64>{}
                                                : selection_.selectedIds());
    if (!request.has_value()) {
        return false;
    }
    request->semanticIds.append(commandSemanticIds_);
    if (request->commandId == QStringLiteral("block.remove")) {
        QString instanceId;
        bool sameInstance = true;
        for (const quint64 itemId : request->selectedItemIds) {
            const QString memberId = semanticMemberIds_.value(itemId);
            const QString ownerId = semanticItemIds_.value(itemId);
            if (!memberId.isEmpty() && !request->semanticIds.contains(memberId)) {
                request->semanticIds.append(memberId);
            }
            if (memberId.isEmpty() || ownerId.isEmpty()) {
                sameInstance = false;
            } else if (instanceId.isEmpty()) {
                instanceId = ownerId;
            } else if (ownerId != instanceId) {
                sameInstance = false;
            }
        }
        if (!sameInstance || instanceId.isEmpty()) {
            commandSession_ = previousSession;
            if (editRejectionHandler_) {
                editRejectionHandler_(tr("Select members from one block instance to detach."));
            }
            interactionSurface_->update();
            return false;
        }
        request->attributes.insert(QStringLiteral("block_instance_id"), instanceId);
    }
    for (const quint64 itemId : request->selectedItemIds) {
        if (request->commandId == QStringLiteral("block.remove")) {
            continue;
        }
        const QString semanticId = semanticItemIds_.value(itemId);
        const QString memberId = semanticMemberIds_.value(itemId);
        const bool editsSharedBlockMember =
            request->commandId == QStringLiteral("modify.text") ||
            request->commandId == QStringLiteral("modify.appearance");
        const QString targetId =
            editsSharedBlockMember && !memberId.isEmpty() ? memberId : semanticId;
        if (!request->commandId.startsWith(QStringLiteral("draw.")) && !targetId.isEmpty() &&
            !request->semanticIds.contains(targetId)) {
            request->semanticIds.append(targetId);
        }
    }
    const bool dispatched = dispatchCanonicalEdit(*request);
    if (dispatched) {
        if (previousSession.wiring()) {
            showDrawingPrompt({});
        }
        if (canonicalEditConfirmationRequired_) {
            submittedCommand_ = previousSession;
            submittedCommandId_ = request->commandId;
        } else {
            lastCompletedCommand_ = request->commandId;
            commandSemanticIds_.clear();
        }
    } else {
        commandSession_ = previousSession;
    }
    interactionSurface_->update();
    return dispatched;
}

bool DrawingWorkspace::dispatchCanonicalEdit(const commands::CanonicalEditRequest& request) {
    if (!canonicalEditHandler_ || request.commandId.isEmpty()) {
        return false;
    }
    if (!canonicalEditHandler_(request)) {
        return false;
    }
    ++dispatchedCanonicalEditCount_;
    return true;
}

void DrawingWorkspace::setPlacementEndHandler(std::function<void()> handler) {
    placementEndHandler_ = std::move(handler);
}

void DrawingWorkspace::clearEquipmentPlacement() {
    equipmentToPlace_.clear();
    placementAttributes_ = {};
    if (placementEndHandler_)
        placementEndHandler_();
}

void DrawingWorkspace::updatePlacementModel(const QJsonObject& model,
                                            const QJsonObject& inputs,
                                            const QIcon& icon) {
    if (equipmentToPlace_.isEmpty())
        return;
    placementAttributes_ = {
        {QStringLiteral("model_id"), model.value(QStringLiteral("id"))},
        {QStringLiteral("model_version"), model.value(QStringLiteral("version"))},
        {QStringLiteral("model_inputs"), inputs}};
    equipmentIcon_ = icon;
    placementPin_ = catalog::previewPinOffset(model);
    interactionSurface_->update();
}

void DrawingWorkspace::setQuickInsertHandler(InsertHandler handler) {
    quickInsertHandler_ = std::move(handler);
}

void DrawingWorkspace::setPendingEquipmentPins(QVector<QPointF> points) {
    previewPins_ = std::move(points);
    interactionSurface_->update();
}

QVector<canvas::SceneItemId> DrawingWorkspace::bodyHits(const QPointF& pixel,
                                                        Qt::KeyboardModifiers modifiers) const {
    auto hits = sceneSurface_->hitTest(pixel, snapSettings_.tolerancePixels);
    if (modifiers == (Qt::ShiftModifier | Qt::ControlModifier)) {
        // Explicitly target underlying routes without disturbing wire and grip tools.
        hits.removeIf([this](auto id) { return equipmentIndices_.contains(id); });
        return hits;
    }
    // Spatial hits are sorted by ID. Prefer the actual equipment body over a
    // connected route whose tolerance box extends into the symbol.
    if (const auto scene = sceneSurface_->scene(); scene && hits.size() > 1) {
        const auto where = precisionViewport_.scenePoint(pixel, interactionSurface_->size());
        const auto& instances = scene->symbolInstances();
        qsizetype best = -1;
        qreal distance = std::numeric_limits<qreal>::max();
        for (qsizetype i = 0; i < hits.size(); ++i) {
            const auto index = equipmentIndices_.value(hits.at(i), -1);
            if (index < 0 || index >= instances.size())
                continue;
            const auto& candidate = instances.at(index);
            const auto offset = QLineF(where, candidate.transform.map(QPointF{})).length();
            if (candidate.id == hits.at(i) && candidate.bounds.contains(where) &&
                offset < distance) {
                best = i;
                distance = offset;
            }
        }
        if (best >= 0)
            hits = {hits.at(best)};
    }
    return hits;
}

const canvas::SymbolInstance* DrawingWorkspace::selectedEquipment() const {
    const auto scene = sceneSurface_->scene();
    if (!scene || selection_.size() != 1)
        return nullptr;
    const auto id = selection_.selectedIds().value(0);
    const auto index = equipmentIndices_.value(id, -1);
    const auto& instances = scene->symbolInstances();
    return index >= 0 && index < instances.size() && instances.at(index).id == id
               ? &instances.at(index)
               : nullptr;
}

QPointF DrawingWorkspace::sizeGrip(const canvas::SymbolInstance& instance) const {
    const auto extent = interactionSurface_->size();
    const auto center = precisionViewport_.pixelPoint(instance.transform.map(QPointF{}), extent);
    const auto corner = precisionViewport_.pixelPoint(instance.bounds.topRight(), extent);
    return {std::max(center.x() + 16, corner.x() + 8), std::min(center.y() - 16, corner.y() - 8)};
}

QString DrawingWorkspace::equipmentTransformBlocker() const {
    if (!selectedEquipment())
        return tr("Select one editable equipment symbol on the model.");
    if (!previewPins_.isEmpty())
        return tr("Apply or revert the proposed model first.");
    if (commandSession_.isActive() || !equipmentToPlace_.isEmpty() || quickOpen_)
        return tr("Finish the current command or press Esc.");
    if (submittedCommand_ || !pendingEquipment_.isEmpty())
        return tr("Wait for the previous drawing edit to finish.");
    return {};
}

void DrawingWorkspace::editEquipmentTransform(bool scale) {
    const auto reason = equipmentTransformBlocker();
    if (!reason.isEmpty()) {
        if (editRejectionHandler_)
            editRejectionHandler_(reason);
        return;
    }
    const auto* item = selectedEquipment();
    const auto selectedId = item->id;
    const auto scene = sceneSurface_->scene();
    const auto center = item->transform.map(QPointF{});
    const auto owner = semanticItemIds_.value(item->id);
    bool ok = false;
    const auto value = QInputDialog::getText(
                           this,
                           scale ? tr("Symbol size") : tr("Move by"),
                           scale ? tr("Proportional factor about the center (1.5 enlarges by 50%)")
                                 : tr("Horizontal, vertical displacement in drawing units"),
                           QLineEdit::Normal,
                           {},
                           &ok)
                           .trimmed();
    if (!ok)
        return;
    if (!equipmentTransformBlocker().isEmpty() || sceneSurface_->scene() != scene ||
        selectedEquipment()->id != selectedId || semanticItemIds_.value(selectedId) != owner) {
        if (editRejectionHandler_)
            editRejectionHandler_(
                tr("The selection or drawing changed. Select the equipment again."));
        return;
    }
    if (value.isEmpty()) {
        if (editRejectionHandler_)
            editRejectionHandler_(tr("Enter a size factor or displacement before confirming."));
        return;
    }
    commands::CanonicalEditRequest request;
    request.semanticIds = {owner};
    if (scale) {
        request.commandId = QStringLiteral("modify.scale");
        request.points = {center};
        request.attributes.insert(QStringLiteral("factor"), value);
    } else {
        const auto parts = value.split(QLatin1Char(','));
        bool xOk = false, yOk = false;
        const QPointF delta(parts.value(0).toDouble(&xOk), parts.value(1).toDouble(&yOk));
        if (parts.size() != 2 || !xOk || !yOk || !std::isfinite(delta.x()) ||
            !std::isfinite(delta.y())) {
            if (editRejectionHandler_)
                editRejectionHandler_(tr("Enter two numbers separated by a comma."));
            return;
        }
        request.commandId = QStringLiteral("modify.move");
        request.points = {QPointF{}, delta};
    }
    if (!dispatchCanonicalEdit(request) && editRejectionHandler_)
        editRejectionHandler_(
            tr("The drawing is busy. Wait for the edit to finish and try again."));
}

void DrawingWorkspace::setEquipmentContext(const QJsonObject& library) {
    placementPins_.clear();
    for (auto it = library.constBegin(); it != library.constEnd(); ++it)
        placementPins_.insert(it.key(), catalog::previewPinOffset(it.value().toObject()));
    addEquipment_->setVisible(!library.isEmpty());
    if (!library.value(repeatEquipment_).toObject().value(QStringLiteral("available")).toBool()) {
        repeatEquipment_.clear();
        repeatInputs_ = {};
        repeatButton_->hide();
        repeatIcon_ = {};
    }
}

void DrawingWorkspace::previewQuickInsert(const QIcon& icon, const QPointF& offset) {
    quickPin_ = offset;
    quickIcon_ = icon;
    interactionSurface_->update();
}

void DrawingWorkspace::closeQuickInsert() {
    quickOpen_ = false;
    interactionSurface_->update();
}

bool DrawingWorkspace::placeQuickEquipment(const QString& id,
                                           bool assembly,
                                           const QJsonObject& model) {
    placementAttributes_ = {};
    if (!model.isEmpty())
        placementAttributes_ = {
            {QStringLiteral("model_id"), model.value(QStringLiteral("id"))},
            {QStringLiteral("model_version"), model.value(QStringLiteral("version"))}};
    interactionSurface_->setFocus(Qt::ShortcutFocusReason);
    equipmentIcon_ = quickIcon_;
    placementPin_ = quickPin_;
    quickIcon_ = {};
    return requestEquipmentPlacement(id, assembly, pointerSnap_.scenePoint);
}

bool DrawingWorkspace::quickInsert(const QPointF& pixelPoint, const QString& seed) {
    if (quickOpen_ || !pendingEquipment_.isEmpty() || addEquipment_->isHidden() ||
        !quickInsertHandler_ || !canonicalEditHandler_ || commandSession_.isActive() ||
        submittedCommand_ || !equipmentToPlace_.isEmpty() || paragraphResize_ || panning_)
        return false;
    marqueeActive_ = false;
    updatePointer(pixelPoint);
    const auto extent = interactionSurface_->size();
    const auto anchor =
        snapResolver_.resolveWirePin(precisionViewport_.scenePoint(pixelPoint, extent),
                                     precisionViewport_,
                                     extent,
                                     electricalPortSnaps_,
                                     snapSettings_);
    if (anchor.snapped() || anchor.ambiguous)
        pointerSnap_ = anchor;
    quickOpen_ = true;
    quickInsertHandler_(interactionSurface_->mapToGlobal(pixelPoint.toPoint()), seed);
    return true;
}

void DrawingWorkspace::setModelDropHandler(std::function<bool(const QString&)> handler) {
    modelDropHandler_ = std::move(handler);
}

bool DrawingWorkspace::repeatLastPlacement() {
    if (!startEquipmentPlacement(repeatEquipment_, repeatAssembly_, repeatIcon_))
        return false;
    placementAttributes_ = repeatInputs_;
    placementRotation_ = repeatRotation_;
    placementPin_ = repeatPin_;
    return true;
}

bool DrawingWorkspace::startEquipmentPlacement(const QString& catalogId,
                                               const bool assembly,
                                               const QIcon& icon) {
    if (!pendingEquipment_.isEmpty() || catalogId.trimmed().isEmpty() || !canonicalEditHandler_ ||
        commandSession_.isActive() || submittedCommand_.has_value() || paragraphResize_ ||
        panning_) {
        return false;
    }
    clearEquipmentPlacement();
    equipmentToPlace_ = catalogId;
    placementPin_ = placementPins_.value(catalogId);
    equipmentIcon_ = icon;
    placementRotation_ = 0;
    if (!pointerAvailable_)
        updatePointer(interactionSurface_->rect().center());
    showDrawingPrompt(tr("Click or Enter to place · R to rotate · Esc to cancel"));
    interactionSurface_->update();
    placeAssembly_ = assembly;
    interactionSurface_->setFocus(Qt::ShortcutFocusReason);
    interactionSurface_->setCursor(Qt::CrossCursor);
    return true;
}

bool DrawingWorkspace::requestEquipmentPlacement(const QString& catalogId,
                                                 const bool assembly,
                                                 const QPointF& scenePoint,
                                                 const int rotation) {
    if (!canonicalEditHandler_ || catalogId.trimmed().isEmpty() || !std::isfinite(scenePoint.x()) ||
        !std::isfinite(scenePoint.y()) || commandSession_.isActive() ||
        commandSession_.begin(QStringView{u"equipment.place"}) !=
            commands::CommandStartResult::Started ||
        !commandSession_.acceptPoint(scenePoint, catalogId)) {
        return false;
    }
    auto request = commandSession_.complete({});
    if (!request.has_value()) {
        commandSession_.cancel();
        return false;
    }
    const auto inputs = placementAttributes_;
    for (auto it = placementAttributes_.constBegin(); it != placementAttributes_.constEnd(); ++it)
        request->attributes.insert(it.key(), it.value());
    if (pointerSnap_.kind == commands::SnapKind::ElectricalPort &&
        pointerSnap_.scenePoint == scenePoint)
        request->attributes.insert(QStringLiteral("snap_terminal"), true);
    clearEquipmentPlacement();
    request->attributes.insert(QStringLiteral("catalog_id"), catalogId);
    request->attributes.insert(QStringLiteral("assembly"), assembly);
    if (rotation != 0)
        request->attributes.insert(QStringLiteral("rotation"), rotation);
    if (!dispatchCanonicalEdit(*request))
        return false;
    pendingInputs_ = inputs;
    pendingRotation_ = rotation;
    pendingEquipment_ = catalogId;
    pendingAssembly_ = assembly;
    if (!canonicalEditConfirmationRequired_)
        resolveCanonicalEdit(true);
    return true;
}

} // namespace aimora::studio::shell
