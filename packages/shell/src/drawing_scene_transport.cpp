// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/shell/drawing_scene_transport.hpp"

#include "aimora/studio/canvas/paragraph_layout.hpp"
#include "aimora/studio/themes/theme_system.hpp"

#include <QFont>
#include <QFontMetricsF>
#include <QHash>
#include <QJsonArray>
#include <QLineF>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <limits>

namespace aimora::studio::shell {

namespace {
QString crossedRouteLabel(const DrawingSceneDecodeResult& drawing, const QRectF& visible = {}) {
    if (drawing.routeNodes.isEmpty())
        return {};
    const auto& segments = drawing.scene->segments();
    for (const auto& text : drawing.scene->texts()) {
        const auto box = visible.isValid() ? text.bounds.intersected(visible) : text.bounds;
        if (box.isEmpty())
            continue;
        for (const auto& hit : drawing.scene->spatialIndex().query(box)) {
            if (hit.kind != canvas::SceneItemKind::Segment || !drawing.routeNodes.contains(hit.id))
                continue;
            const QLineF line(segments.starts.at(hit.index), segments.ends.at(hit.index));
            const auto crosses = [&](QPointF start, QPointF end) {
                return line.intersects(QLineF(start, end), nullptr) == QLineF::BoundedIntersection;
            };
            if (box.contains(line.p1()) || box.contains(line.p2()) ||
                crosses(box.topLeft(), box.bottomLeft()) ||
                crosses(box.topRight(), box.bottomRight()) ||
                crosses(box.topLeft(), box.topRight()) ||
                crosses(box.bottomLeft(), box.bottomRight()))
                return text.text.simplified().left(64);
        }
    }
    return {};
}
} // namespace

DrawingSceneDecodeResult decodeDrawingScene(const QJsonObject& payload,
                                            const QColor& foreground,
                                            const bool plotLineweightPreview,
                                            const QColor& background,
                                            PlotInk ink,
                                            const QString& plotFont) {
    const auto fail = [](const QString& error) {
        DrawingSceneDecodeResult result;
        result.error = error;
        return result;
    };
    if (!payload.value(QStringLiteral("items")).isArray() ||
        !payload.value(QStringLiteral("unsupported_owner_ids")).isArray()) {
        return fail(QStringLiteral("Invalid drawing display envelope."));
    }
    const QJsonArray items = payload.value(QStringLiteral("items")).toArray();
    const QJsonArray unsupported = payload.value(QStringLiteral("unsupported_owner_ids")).toArray();
    if (items.size() + unsupported.size() > 4096) {
        return fail(QStringLiteral("Drawing display item limit exceeded."));
    }
    DrawingSceneDecodeResult result;
    canvas::SceneDocument document;
    const QColor paperColor =
        foreground.lightness() < 128 ? QColor{Qt::white} : QColor{QStringLiteral("#20252b")};
    const QColor surface = payload.contains(QStringLiteral("paper")) ? paperColor : background;
    canvas::SceneStyle style;
    style.stroke = foreground;
    document.styles.append(style);
    QHash<QString, quint32> displayStyles;
    QSet<QString> owners;
    qsizetype pointCount = 0;
    for (const auto& value : items) {
        if (!value.isObject()) {
            return fail(QStringLiteral("Invalid drawing display item."));
        }
        const QJsonObject item = value.toObject();
        bool validId = false;
        const quint64 id = item.value(QStringLiteral("item_id")).toString().toULongLong(&validId);
        const QString owner = item.value(QStringLiteral("owner_id")).toString();
        const QJsonValue memberValue = item.value(QStringLiteral("member_id"));
        const QString member = memberValue.isUndefined() ? QString{} : memberValue.toString();
        if (!validId || id == 0 || owner.isEmpty() || owner.size() > 1024 ||
            (!memberValue.isUndefined() && (member.isEmpty() || member.size() > 1024)) ||
            result.ownerIds.contains(id) || !item.value(QStringLiteral("points")).isArray()) {
            return fail(QStringLiteral("Invalid or duplicate drawing identity."));
        }
        QVector<QPointF> points;
        const QJsonArray coordinates = item.value(QStringLiteral("points")).toArray();
        pointCount += coordinates.size();
        if (pointCount > 100000) {
            return fail(QStringLiteral("Drawing display point limit exceeded."));
        }
        for (const auto& coordinate : coordinates) {
            const QJsonArray pair = coordinate.toArray();
            if (!coordinate.isArray() || pair.size() != 2 || !pair[0].isDouble() ||
                !pair[1].isDouble() || !std::isfinite(pair[0].toDouble()) ||
                !std::isfinite(pair[1].toDouble())) {
                return fail(QStringLiteral("Invalid drawing coordinate."));
            }
            points.append({pair[0].toDouble(), pair[1].toDouble()});
        }
        const QString kind = item.value(QStringLiteral("kind")).toString();
        const auto node = item.value(QStringLiteral("electrical_node"));
        if (!node.isUndefined()) {
            if (kind != QStringLiteral("polyline") || node.toString().isEmpty() ||
                node.toString().size() > 1024) {
                return fail(QStringLiteral("Invalid electrical route identity."));
            }
            result.routeNodes.insert(id, node.toString());
        }
        const bool hasArcPoints = item.contains(QStringLiteral("arc_points"));
        const bool hasArcGeometry = item.contains(QStringLiteral("arc_geometry"));
        if (hasArcPoints != hasArcGeometry ||
            (hasArcPoints &&
             (kind != QStringLiteral("polyline") ||
              item.contains(QStringLiteral("ellipse_bounds")) || !member.isEmpty()))) {
            return fail(QStringLiteral("Invalid or contradictory analytic arc metadata."));
        }
        if (item.contains(QStringLiteral("ellipse_bounds")) && kind != QStringLiteral("polyline")) {
            return fail(QStringLiteral("Only a polyline may carry analytic ellipse bounds."));
        }
        quint32 styleIndex = 0;
        if (item.contains(QStringLiteral("stroke_color")) ||
            item.contains(QStringLiteral("stroke_pattern")) ||
            item.contains(QStringLiteral("stroke_width")) ||
            item.contains(QStringLiteral("plot_lineweight"))) {
            canvas::SceneStyle appearance = style;
            if (item.contains(QStringLiteral("stroke_width"))) {
                const QJsonValue width = item.value(QStringLiteral("stroke_width"));
                if (!width.isDouble() || !std::isfinite(width.toDouble()) ||
                    width.toDouble() <= 0.0 || width.toDouble() > 1000.0) {
                    return fail(QStringLiteral("Invalid drawing stroke width."));
                }
                appearance.strokeWidth = width.toDouble();
            }
            if (item.contains(QStringLiteral("plot_lineweight"))) {
                const QJsonValue width = item.value(QStringLiteral("plot_lineweight"));
                if (!width.isDouble() || !std::isfinite(width.toDouble()) ||
                    width.toDouble() <= 0.0 || width.toDouble() > 1000.0) {
                    return fail(QStringLiteral("Invalid plot lineweight."));
                }
                if (plotLineweightPreview) {
                    appearance.strokeWidth = width.toDouble();
                }
            }
            if (item.contains(QStringLiteral("stroke_color"))) {
                const QJsonValue color = item.value(QStringLiteral("stroke_color"));
                static const QRegularExpression colorPattern{QStringLiteral("^#[0-9a-fA-F]{6}$")};
                if (!color.isString() || !colorPattern.match(color.toString()).hasMatch()) {
                    return fail(QStringLiteral("Invalid drawing stroke color."));
                }
                appearance.stroke = QColor{color.toString()};
            }
            QString pattern = QStringLiteral("solid");
            if (item.contains(QStringLiteral("stroke_pattern"))) {
                const QJsonValue supplied = item.value(QStringLiteral("stroke_pattern"));
                if (!supplied.isString()) {
                    return fail(QStringLiteral("Invalid drawing stroke pattern."));
                }
                pattern = supplied.toString();
            }
            if (pattern == QStringLiteral("dash")) {
                appearance.penStyle = Qt::DashLine;
            } else if (pattern == QStringLiteral("dot")) {
                appearance.penStyle = Qt::DotLine;
            } else if (pattern == QStringLiteral("dash_dot")) {
                appearance.penStyle = Qt::DashDotLine;
            } else if (pattern != QStringLiteral("solid")) {
                return fail(QStringLiteral("Unsupported drawing stroke pattern."));
            }
            const QString key = appearance.stroke.name(QColor::HexArgb) + pattern +
                                QString::number(appearance.strokeWidth, 'g', 17);
            const auto found = displayStyles.constFind(key);
            if (found == displayStyles.cend()) {
                styleIndex = static_cast<quint32>(document.styles.size());
                document.styles.append(appearance);
                displayStyles.insert(key, styleIndex);
            } else {
                styleIndex = found.value();
            }
        }
        if (kind != QStringLiteral("text") && (item.contains(QStringLiteral("font_family")) ||
                                               item.contains(QStringLiteral("font_point_size")) ||
                                               item.contains(QStringLiteral("font_bold")) ||
                                               item.contains(QStringLiteral("font_italic")))) {
            return fail(QStringLiteral("Typography requires a text display item."));
        }
        const auto editableText = item.value(QStringLiteral("editable_text"));
        if (!editableText.isUndefined() &&
            (kind != QStringLiteral("text") || !editableText.isBool())) {
            return fail(QStringLiteral("Invalid editable text metadata."));
        }
        if (kind == QStringLiteral("text")) {
            if (editableText.toBool()) {
                result.editableTextIds.insert(id);
            }
            if (points.size() != 1 || !item.value(QStringLiteral("text")).isString()) {
                return fail(QStringLiteral("Invalid drawing text."));
            }
            canvas::SceneTextSource text;
            text.id = id;
            text.styleIndex = styleIndex;
            text.text = item.value(QStringLiteral("text")).toString();
            if (text.text.size() > 65536) {
                return fail(QStringLiteral("Drawing text limit exceeded."));
            }
            text.position = points[0];
            QFont font;
            if (item.contains(QStringLiteral("font_family"))) {
                const QJsonValue family = item.value(QStringLiteral("font_family"));
                static const QRegularExpression controls{
                    QStringLiteral("[\\x00-\\x1f\\x7f-\\x9f]")};
                if (!family.isString() || family.toString().trimmed().isEmpty() ||
                    family.toString().toUtf8().size() > 256 ||
                    controls.match(family.toString()).hasMatch()) {
                    return fail(QStringLiteral("Invalid drawing font family."));
                }
                font.setFamily(family.toString());
            }
            if (item.contains(QStringLiteral("font_point_size"))) {
                const QJsonValue size = item.value(QStringLiteral("font_point_size"));
                if (!size.isDouble() || !std::isfinite(size.toDouble()) || size.toDouble() <= 0.0 ||
                    size.toDouble() > 1000.0) {
                    return fail(QStringLiteral("Invalid drawing font point size."));
                }
                text.pointSize = size.toDouble();
            }
            for (const QString& key :
                 {QStringLiteral("font_bold"), QStringLiteral("font_italic")}) {
                if (item.contains(key) && !item.value(key).isBool()) {
                    return fail(QStringLiteral("Invalid drawing font emphasis."));
                }
            }
            text.bold = item.value(QStringLiteral("font_bold")).toBool();
            text.italic = item.value(QStringLiteral("font_italic")).toBool();
            font.setPointSizeF(text.pointSize);
            font.setBold(text.bold);
            font.setItalic(text.italic);
            if (!plotFont.isEmpty())
                font = canvas::plotTextFont(plotFont, text.pointSize, text.bold, text.italic);
            text.fontFamily = font.family();
            const auto notation = canvas::parseMathAnnotation(text.text, font);
            if (!notation.error.isEmpty()) {
                return fail(QStringLiteral("Annotation %1: %2").arg(id).arg(notation.error));
            }
            if (item.contains(QStringLiteral("paragraph_width"))) {
                const auto width = item.value(QStringLiteral("paragraph_width"));
                if (!width.isDouble() || !std::isfinite(width.toDouble()) || width.toDouble() < 0 ||
                    width.toDouble() > 1000) {
                    return fail(QStringLiteral("Invalid paragraph width."));
                }
                text.paragraphWidth = width.toDouble();
            }
            text.bounds =
                canvas::layoutParagraph(text.text, font, text.paragraphWidth, text.position);
            // Preserve a pixel for fractional glyph bearings at the clipping edge.
            if (!plotFont.isEmpty() && text.bounds.isValid())
                text.bounds.adjust(-1, -1, 1, 1);
            document.texts.append(text);
        } else if (kind == QStringLiteral("circle")) {
            if (points.size() != 2) {
                return fail(QStringLiteral("A circle requires a center and circumference point."));
            }
            const qreal radius =
                std::hypot(points[1].x() - points[0].x(), points[1].y() - points[0].y());
            if (!std::isfinite(radius) || radius <= 0.0) {
                return fail(QStringLiteral("Invalid drawing circle radius."));
            }
            canvas::PrimitiveVector circle;
            circle.id = id;
            circle.styleIndex = styleIndex;
            circle.kind = canvas::PrimitiveKind::Circle;
            circle.points = {points[0]};
            circle.radii = {radius, radius};
            document.primitives.append(circle);
        } else if (kind == QStringLiteral("polyline") && hasArcPoints) {
            const QJsonValue definingValue = item.value(QStringLiteral("arc_points"));
            const QJsonValue geometryValue = item.value(QStringLiteral("arc_geometry"));
            const QJsonArray defining = definingValue.toArray();
            const QJsonObject geometry = geometryValue.toObject();
            const QJsonValue centerValue = geometry.value(QStringLiteral("center"));
            const QJsonArray center = centerValue.toArray();
            const QJsonValue radius = geometry.value(QStringLiteral("radius"));
            const QJsonValue start = geometry.value(QStringLiteral("start_degrees"));
            const QJsonValue sweep = geometry.value(QStringLiteral("sweep_degrees"));
            pointCount += 4;
            if (pointCount > 100000 || !definingValue.isArray() || defining.size() != 3 ||
                !geometryValue.isObject() || !centerValue.isArray() || center.size() != 2 ||
                !center[0].isDouble() || !center[1].isDouble() ||
                !std::isfinite(center[0].toDouble()) || !std::isfinite(center[1].toDouble()) ||
                !radius.isDouble() || !std::isfinite(radius.toDouble()) ||
                radius.toDouble() <= 0.0 || !start.isDouble() || !std::isfinite(start.toDouble()) ||
                !sweep.isDouble() || !std::isfinite(sweep.toDouble()) || sweep.toDouble() == 0.0 ||
                std::abs(sweep.toDouble()) > 360.0 || points.size() < 2) {
                return fail(
                    QStringLiteral("Invalid analytic arc geometry or display point budget."));
            }
            canvas::PrimitiveVector arc;
            arc.id = id;
            arc.styleIndex = styleIndex;
            arc.kind = canvas::PrimitiveKind::Arc;
            arc.points = {QPointF{center[0].toDouble(), center[1].toDouble()}};
            arc.radii = QSizeF{radius.toDouble(), radius.toDouble()};
            arc.startDegrees = start.toDouble();
            arc.sweepDegrees = sweep.toDouble();
            for (qsizetype index = 0; index < 3; ++index) {
                const QJsonArray pair = defining[index].toArray();
                if (!defining[index].isArray() || pair.size() != 2 || !pair[0].isDouble() ||
                    !pair[1].isDouble() || !std::isfinite(pair[0].toDouble()) ||
                    !std::isfinite(pair[1].toDouble())) {
                    return fail(QStringLiteral("Invalid arc defining-point coordinate."));
                }
                arc.definingPoints[static_cast<std::size_t>(index)] =
                    QPointF{pair[0].toDouble(), pair[1].toDouble()};
            }
            arc.hasDefiningPoints = true;
            document.primitives.append(arc);
        } else if (kind == QStringLiteral("polyline") &&
                   item.contains(QStringLiteral("ellipse_bounds"))) {
            const QJsonValue boundsValue = item.value(QStringLiteral("ellipse_bounds"));
            const QJsonArray bounds = boundsValue.toArray();
            if (!boundsValue.isArray() || (bounds.size() != 2 && bounds.size() != 3) ||
                points.size() < 2) {
                return fail(QStringLiteral("Invalid analytic ellipse bounds."));
            }
            QPointF corners[3];
            for (qsizetype index = 0; index < bounds.size(); ++index) {
                const QJsonArray pair = bounds[index].toArray();
                if (!bounds[index].isArray() || pair.size() != 2 || !pair[0].isDouble() ||
                    !pair[1].isDouble() || !std::isfinite(pair[0].toDouble()) ||
                    !std::isfinite(pair[1].toDouble())) {
                    return fail(QStringLiteral("Invalid analytic ellipse coordinate."));
                }
                corners[index] = {pair[0].toDouble(), pair[1].toDouble()};
            }
            if (bounds.size() == 3) {
                const QPointF horizontal = corners[1] - corners[0];
                const QPointF vertical = corners[2] - corners[0];
                const qreal determinant =
                    horizontal.x() * vertical.y() - horizontal.y() * vertical.x();
                if (!std::isfinite(horizontal.x()) || !std::isfinite(horizontal.y()) ||
                    !std::isfinite(vertical.x()) || !std::isfinite(vertical.y()) ||
                    !std::isfinite(determinant) || determinant == 0.0) {
                    return fail(QStringLiteral("Degenerate affine ellipse axes."));
                }
                canvas::PrimitiveVector ellipse;
                ellipse.id = id;
                ellipse.styleIndex = styleIndex;
                ellipse.kind = canvas::PrimitiveKind::Ellipse;
                ellipse.points = {QPointF{}};
                ellipse.radii = QSizeF{1.0, 1.0};
                canvas::SymbolGeometrySource geometry;
                geometry.key = id;
                geometry.detail.append(ellipse);
                geometry.compact.append(ellipse);
                canvas::SymbolInstanceSource instance;
                instance.id = id;
                instance.geometryKey = id;
                instance.transform = QTransform{horizontal.x(),
                                                horizontal.y(),
                                                vertical.x(),
                                                vertical.y(),
                                                corners[0].x(),
                                                corners[0].y()};
                document.symbolGeometries.append(geometry);
                document.symbolInstances.append(instance);
                result.ownerIds.insert(id, owner);
                if (!member.isEmpty()) {
                    result.memberIds.insert(id, member);
                }
                owners.insert(owner);
                continue;
            }
            const QPointF center{corners[0].x() / 2.0 + corners[1].x() / 2.0,
                                 corners[0].y() / 2.0 + corners[1].y() / 2.0};
            const QSizeF radii{std::abs(corners[1].x() / 2.0 - corners[0].x() / 2.0),
                               std::abs(corners[1].y() / 2.0 - corners[0].y() / 2.0)};
            if (!std::isfinite(center.x()) || !std::isfinite(center.y()) ||
                !std::isfinite(radii.width()) || !std::isfinite(radii.height()) ||
                radii.width() <= 0.0 || radii.height() <= 0.0) {
                return fail(QStringLiteral("Degenerate analytic ellipse bounds."));
            }
            canvas::PrimitiveVector ellipse;
            ellipse.id = id;
            ellipse.styleIndex = styleIndex;
            ellipse.kind = canvas::PrimitiveKind::Ellipse;
            ellipse.points = {center};
            ellipse.radii = radii;
            document.primitives.append(ellipse);
        } else if (kind == QStringLiteral("line") || kind == QStringLiteral("polyline") ||
                   kind == QStringLiteral("polygon")) {
            canvas::PrimitiveVector primitive;
            primitive.id = id;
            primitive.styleIndex = styleIndex;
            primitive.kind = kind == QStringLiteral("line")      ? canvas::PrimitiveKind::Line
                             : kind == QStringLiteral("polygon") ? canvas::PrimitiveKind::Polygon
                                                                 : canvas::PrimitiveKind::Polyline;
            primitive.points = points;
            document.primitives.append(primitive);
        } else {
            return fail(QStringLiteral("Unsupported drawing display primitive."));
        }
        result.ownerIds.insert(id, owner);
        if (!member.isEmpty()) {
            result.memberIds.insert(id, member);
        }
        owners.insert(owner);
    }
    const QJsonValue symbolGeometriesValue = payload.value(QStringLiteral("symbol_geometries"));
    const QJsonValue symbolInstancesValue = payload.value(QStringLiteral("symbol_instances"));
    if (symbolGeometriesValue.isUndefined() != symbolInstancesValue.isUndefined() ||
        (!symbolGeometriesValue.isUndefined() &&
         (!symbolGeometriesValue.isArray() || !symbolInstancesValue.isArray()))) {
        return fail(QStringLiteral("Invalid semantic symbol scene envelope."));
    }
    const QJsonArray symbolGeometries = symbolGeometriesValue.toArray();
    const QJsonArray symbolInstances = symbolInstancesValue.toArray();
    if (symbolGeometries.size() > 4096 || symbolInstances.size() > 4096) {
        return fail(QStringLiteral("Semantic symbol scene item limit exceeded."));
    }
    if (items.size() + unsupported.size() + symbolInstances.size() > 4096) {
        return fail(QStringLiteral("Drawing display item limit exceeded."));
    }
    QHash<quint64, qsizetype> geometryIndices;
    QSet<quint64> symbolPrimitiveIds;
    for (qsizetype index = 0; index < document.symbolGeometries.size(); ++index) {
        const auto& geometry = document.symbolGeometries[index];
        geometryIndices.insert(geometry.key, index);
    }
    qsizetype symbolPrimitiveCount = 0;
    for (const auto& value : symbolGeometries) {
        if (!value.isObject()) {
            return fail(QStringLiteral("Invalid semantic symbol geometry."));
        }
        const QJsonObject geometryValue = value.toObject();
        bool validKey = false;
        const quint64 key =
            geometryValue.value(QStringLiteral("geometry_id")).toString().toULongLong(&validKey);
        const QString symbolId = geometryValue.value(QStringLiteral("symbol_id")).toString();
        const QString contentHash =
            geometryValue.value(QStringLiteral("content_sha256")).toString();
        const QJsonArray primitives = geometryValue.value(QStringLiteral("primitives")).toArray();
        static const QRegularExpression identifier{QStringLiteral("^[a-z][a-z0-9_.]*$")};
        static const QRegularExpression hashPattern{QStringLiteral("^[0-9a-f]{64}$")};
        if (!validKey || key == 0 || geometryIndices.contains(key) ||
            !identifier.match(symbolId).hasMatch() || !hashPattern.match(contentHash).hasMatch() ||
            primitives.isEmpty()) {
            return fail(QStringLiteral("Invalid or duplicate semantic symbol geometry identity."));
        }
        canvas::SymbolGeometrySource geometry;
        geometry.key = key;
        for (const auto& primitiveValue : primitives) {
            if (!primitiveValue.isObject()) {
                return fail(QStringLiteral("Invalid semantic symbol primitive."));
            }
            const QJsonObject primitiveObject = primitiveValue.toObject();
            const QString kind = primitiveObject.value(QStringLiteral("kind")).toString();
            const QJsonArray coordinates =
                primitiveObject.value(QStringLiteral("points")).toArray();
            const QJsonArray radii = primitiveObject.value(QStringLiteral("radii")).toArray();
            const QJsonArray angles = primitiveObject.value(QStringLiteral("angles")).toArray();
            const QJsonValue suppliedId = primitiveObject.value(QStringLiteral("id"));
            bool validPrimitiveId = false;
            const quint64 primitiveId = suppliedId.toString().toULongLong(&validPrimitiveId);
            if (!validPrimitiveId || primitiveId == 0 ||
                !primitiveObject.value(QStringLiteral("points")).isArray() ||
                !primitiveObject.value(QStringLiteral("radii")).isArray() ||
                !primitiveObject.value(QStringLiteral("angles")).isArray()) {
                return fail(
                    QStringLiteral("Invalid semantic symbol primitive identity or points."));
            }
            if (symbolPrimitiveIds.contains(primitiveId)) {
                return fail(QStringLiteral("Duplicate semantic symbol primitive identity."));
            }
            symbolPrimitiveIds.insert(primitiveId);
            canvas::PrimitiveVector primitive;
            primitive.id = primitiveId;
            primitive.styleIndex = 0;
            for (const auto& coordinate : coordinates) {
                const QJsonArray pair = coordinate.toArray();
                if (!coordinate.isArray() || pair.size() != 2 || !pair[0].isDouble() ||
                    !pair[1].isDouble() || !std::isfinite(pair[0].toDouble()) ||
                    !std::isfinite(pair[1].toDouble())) {
                    return fail(QStringLiteral("Invalid semantic symbol coordinate."));
                }
                primitive.points.append({pair[0].toDouble(), pair[1].toDouble()});
            }
            if (kind == QStringLiteral("line")) {
                primitive.kind = canvas::PrimitiveKind::Line;
            } else if (kind == QStringLiteral("polyline")) {
                primitive.kind = canvas::PrimitiveKind::Polyline;
            } else if (kind == QStringLiteral("arc")) {
                primitive.kind = canvas::PrimitiveKind::Arc;
            } else if (kind == QStringLiteral("circle")) {
                primitive.kind = canvas::PrimitiveKind::Circle;
            } else if (kind == QStringLiteral("ellipse")) {
                primitive.kind = canvas::PrimitiveKind::Ellipse;
            } else if (kind == QStringLiteral("polygon")) {
                primitive.kind = canvas::PrimitiveKind::Polygon;
            } else {
                return fail(QStringLiteral("Unsupported semantic symbol primitive."));
            }
            if (primitive.kind == canvas::PrimitiveKind::Arc ||
                primitive.kind == canvas::PrimitiveKind::Circle ||
                primitive.kind == canvas::PrimitiveKind::Ellipse) {
                if (radii.isEmpty() || radii.size() > 2 ||
                    !std::all_of(radii.begin(), radii.end(), [](const QJsonValue& radius) {
                        return radius.isDouble() && std::isfinite(radius.toDouble()) &&
                               radius.toDouble() > 0.0;
                    })) {
                    return fail(QStringLiteral("Invalid semantic symbol radii."));
                }
                const qreal firstRadius = radii[0].toDouble();
                const qreal secondRadius = radii.size() == 2 ? radii[1].toDouble() : firstRadius;
                primitive.radii = QSizeF{firstRadius, secondRadius};
                if (primitive.kind == canvas::PrimitiveKind::Arc) {
                    if (angles.size() != 2 || !angles[0].isDouble() || !angles[1].isDouble() ||
                        std::floor(angles[0].toDouble()) != angles[0].toDouble() ||
                        std::floor(angles[1].toDouble()) != angles[1].toDouble()) {
                        return fail(QStringLiteral("Invalid semantic symbol arc angles."));
                    }
                    primitive.startDegrees = angles[0].toDouble();
                    primitive.sweepDegrees = angles[1].toDouble();
                }
            } else if (!radii.isEmpty() || !angles.isEmpty()) {
                return fail(QStringLiteral(
                    "Linear semantic symbol primitives cannot have radii or angles."));
            }
            canvas::SceneStyle appearance;
            const QString stroke = primitiveObject.value(QStringLiteral("stroke_color")).toString();
            const QString fill = primitiveObject.value(QStringLiteral("fill_color")).toString();
            const QJsonValue strokeWidth = primitiveObject.value(QStringLiteral("stroke_width"));
            static const QRegularExpression strokePattern{QStringLiteral("^#[0-9a-fA-F]{6}$")};
            static const QRegularExpression fillPattern{
                QStringLiteral("^(?:#[0-9a-fA-F]{6}|#00000000)$")};
            if (!strokePattern.match(stroke).hasMatch() || !fillPattern.match(fill).hasMatch() ||
                !strokeWidth.isDouble() || !std::isfinite(strokeWidth.toDouble()) ||
                strokeWidth.toDouble() <= 0.0 || strokeWidth.toDouble() > 1000.0) {
                return fail(QStringLiteral("Invalid semantic symbol appearance."));
            }
            appearance.stroke = QColor{stroke};
            // Preserve symbol colors when they meet the graphical contrast minimum.
            if (surface.isValid() && themes::contrastRatio(appearance.stroke, surface) < 3.0 &&
                themes::contrastRatio(foreground, surface) >
                    themes::contrastRatio(appearance.stroke, surface)) {
                appearance.stroke = foreground;
            }
            appearance.fill =
                fill == QStringLiteral("#00000000") ? QColor{Qt::transparent} : QColor{fill};
            appearance.strokeWidth = strokeWidth.toDouble();
            const QString styleKey = appearance.stroke.name(QColor::HexArgb) +
                                     appearance.fill.name(QColor::HexArgb) +
                                     QString::number(appearance.strokeWidth, 'g', 17);
            const auto foundStyle = displayStyles.constFind(styleKey);
            if (foundStyle == displayStyles.cend()) {
                primitive.styleIndex = static_cast<quint32>(document.styles.size());
                document.styles.append(appearance);
                displayStyles.insert(styleKey, primitive.styleIndex);
            } else {
                primitive.styleIndex = foundStyle.value();
            }
            geometry.detail.append(primitive);
            symbolPrimitiveCount += 1;
            if (symbolPrimitiveCount > 100000) {
                return fail(QStringLiteral("Semantic symbol primitive budget exceeded."));
            }
            pointCount += primitive.points.size();
            if (pointCount > 100000) {
                return fail(QStringLiteral("Semantic symbol point budget exceeded."));
            }
        }
        geometryIndices.insert(key, document.symbolGeometries.size());
        document.symbolGeometries.append(geometry);
    }
    QSet<quint64> usedInstanceIds;
    for (auto iterator = result.ownerIds.cbegin(); iterator != result.ownerIds.cend(); ++iterator) {
        usedInstanceIds.insert(iterator.key());
    }
    for (const auto& primitive : document.primitives) {
        usedInstanceIds.insert(primitive.id);
    }
    for (const quint64 primitiveId : symbolPrimitiveIds) {
        if (usedInstanceIds.contains(primitiveId)) {
            return fail(QStringLiteral("Duplicate semantic symbol primitive identity."));
        }
        usedInstanceIds.insert(primitiveId);
    }
    for (const auto& value : symbolInstances) {
        if (!value.isObject()) {
            return fail(QStringLiteral("Invalid semantic symbol instance."));
        }
        const QJsonObject instanceValue = value.toObject();
        bool validId = false;
        const quint64 id =
            instanceValue.value(QStringLiteral("item_id")).toString().toULongLong(&validId);
        const QString owner = instanceValue.value(QStringLiteral("owner_id")).toString();
        bool validKey = false;
        const quint64 geometryKey =
            instanceValue.value(QStringLiteral("geometry_id")).toString().toULongLong(&validKey);
        const QJsonArray matrix = instanceValue.value(QStringLiteral("transform")).toArray();
        if (!validId || id == 0 || usedInstanceIds.contains(id) || owner.isEmpty() ||
            owner.size() > 1024 || !validKey || !geometryIndices.contains(geometryKey) ||
            matrix.size() != 6 ||
            !std::all_of(matrix.begin(), matrix.end(), [](const QJsonValue& item) {
                return item.isDouble() && std::isfinite(item.toDouble());
            })) {
            return fail(QStringLiteral("Invalid semantic symbol instance identity or transform."));
        }
        canvas::SymbolInstanceSource instance;
        instance.id = id;
        const auto geometryIndex = geometryIndices.value(geometryKey);
        instance.geometryKey = document.symbolGeometries[geometryIndex].key;
        instance.transform = QTransform{matrix[0].toDouble(),
                                        matrix[1].toDouble(),
                                        0.0,
                                        matrix[2].toDouble(),
                                        matrix[3].toDouble(),
                                        0.0,
                                        matrix[4].toDouble(),
                                        matrix[5].toDouble(),
                                        1.0};
        if (!instance.transform.isInvertible()) {
            return fail(QStringLiteral("Semantic symbol transform is singular."));
        }
        const QJsonValue portValues = instanceValue.value(QStringLiteral("electrical_ports"));
        if (!portValues.isUndefined() && !portValues.isArray()) {
            return fail(QStringLiteral("Invalid electrical terminal display envelope."));
        }
        const auto ports = portValues.toArray();
        if (result.electricalPorts.size() + ports.size() > 100000) {
            return fail(QStringLiteral("Electrical terminal display limit exceeded."));
        }
        QSet<QString> instancePortIds;
        for (const auto& portValue : ports) {
            const auto port = portValue.toObject();
            const auto terminal = port.value(QStringLiteral("id")).toString();
            const auto point = port.value(QStringLiteral("point")).toArray();
            if (terminal.isEmpty() || terminal.size() > 1024 ||
                instancePortIds.contains(terminal) || point.size() != 2 || !point[0].isDouble() ||
                !point[1].isDouble() || !std::isfinite(point[0].toDouble()) ||
                !std::isfinite(point[1].toDouble())) {
                return fail(QStringLiteral("Invalid electrical terminal display record."));
            }
            const auto label = port.value(QStringLiteral("label"));
            const auto open = port.value(QStringLiteral("open"));
            const auto branch = port.value(QStringLiteral("branch"));
            if ((!label.isUndefined() && (!label.isString() || label.toString().size() > 2048)) ||
                (!open.isUndefined() && !open.isBool()) ||
                (!branch.isUndefined() && !branch.isBool())) {
                return fail(QStringLiteral("Invalid electrical terminal description."));
            }
            instancePortIds.insert(terminal);
            result.electricalPorts.append({id,
                                           QPointF{point[0].toDouble(), point[1].toDouble()},
                                           commands::SnapKind::ElectricalPort,
                                           terminal,
                                           label.toString(terminal),
                                           open.toBool(),
                                           branch.toBool()});
        }
        document.symbolInstances.append(instance);
        usedInstanceIds.insert(id);
        result.ownerIds.insert(id, owner);
        owners.insert(owner);
    }
    for (const auto& value : unsupported) {
        const QString owner = value.toString();
        if (!value.isString() || owner.isEmpty() || owner.size() > 1024 || owners.contains(owner)) {
            return fail(QStringLiteral("Invalid unsupported drawing identity."));
        }
        result.unsupportedOwnerIds.append(owner);
        owners.insert(owner);
    }
    std::shared_ptr<const canvas::RetainedScene> legend;
    QRectF titleBounds;
    QRectF indexBounds;
    if (payload.contains(QStringLiteral("paper"))) {
        const auto paper = payload.value(QStringLiteral("paper")).toObject();
        bool validId = false;
        const auto id = paper.value(QStringLiteral("item_id")).toString().toULongLong(&validId);
        const auto width = paper.value(QStringLiteral("width")).toDouble();
        const auto height = paper.value(QStringLiteral("height")).toDouble();
        const auto windows = paper.value(QStringLiteral("viewports"));
        if (!validId || !id || !std::isfinite(width) || !std::isfinite(height) || width <= 0 ||
            height <= 0 || !windows.isArray()) {
            return fail(QStringLiteral("Invalid paper geometry."));
        }
        canvas::ScenePageSource page{id, QRectF{0, 0, width, height}, paperColor};
        for (const auto& section :
             {QStringLiteral("frame"), QStringLiteral("title"), QStringLiteral("index")}) {
            if (!paper.contains(section)) {
                continue;
            }
            const auto frame = paper.value(section).toObject();
            if (section == QStringLiteral("index") && frame.contains(QStringLiteral("warning"))) {
                result.indexWarning = frame.value(QStringLiteral("warning")).toString();
                if (result.indexWarning.isEmpty() || result.indexWarning.size() > 1024)
                    return fail(QStringLiteral("Invalid schedule warning."));
                continue;
            }
            const auto rules = frame.value(QStringLiteral("rules"));
            const auto cells = frame.value(QStringLiteral("cells"));
            if (!rules.isArray() || !cells.isArray() || rules.toArray().size() > 4096 ||
                cells.toArray().size() > 4096 || rules.toArray().isEmpty()) {
                return fail(QStringLiteral("Invalid sheet artwork."));
            }
            const auto number = [](const QJsonValue& value) {
                return value.isDouble() && std::isfinite(value.toDouble());
            };
            for (const auto& entry : rules.toArray()) {
                const auto row = entry.toArray();
                if (row.size() != 5 || !std::all_of(row.begin(), row.end(), number)) {
                    return fail(QStringLiteral("Invalid paper line."));
                }
                page.artwork.rules.append(canvas::PaperRule{
                    QLineF{
                        row[0].toDouble(), row[1].toDouble(), row[2].toDouble(), row[3].toDouble()},
                    row[4].toDouble()});
            }
            for (const auto& entry : cells.toArray()) {
                const auto row = entry.toObject();
                const auto rect = row.value(QStringLiteral("rect")).toArray();
                const auto text = row.value(QStringLiteral("text"));
                if (rect.size() != 4 || !std::all_of(rect.begin(), rect.end(), number) ||
                    !text.isString()) {
                    return fail(QStringLiteral("Invalid paper label."));
                }
                page.artwork.cells.append(canvas::PaperCell{QRectF{rect[0].toDouble(),
                                                                   rect[1].toDouble(),
                                                                   rect[2].toDouble(),
                                                                   rect[3].toDouble()},
                                                            text.toString()});
                if (section == QStringLiteral("title")) {
                    titleBounds = titleBounds.united(page.artwork.cells.last().bounds);
                } else if (section == QStringLiteral("index")) {
                    indexBounds = indexBounds.united(page.artwork.cells.last().bounds);
                }
            }
            pointCount += 2 * rules.toArray().size() + cells.toArray().size();
            if (pointCount > 100000) {
                return fail(QStringLiteral("Paper display point limit exceeded."));
            }
        }
        qsizetype count = items.size() + unsupported.size() + document.symbolInstances.size();
        qsizetype bytes = 0;
        QSet<QString> windowIds;
        for (const auto& value : windows.toArray()) {
            const auto window = value.toObject();
            const auto key = window.value(QStringLiteral("id")).toString();
            const auto clip = window.value(QStringLiteral("clip")).toArray();
            const auto origin = window.value(QStringLiteral("origin")).toArray();
            const auto scale = window.value(QStringLiteral("scale")).toDouble();
            const auto rotation = window.value(QStringLiteral("rotation"));
            const auto model = window.value(QStringLiteral("model")).toObject();
            const auto finite = [](const QJsonValue& number) {
                return number.isDouble() && std::isfinite(number.toDouble());
            };
            if (key.isEmpty() || key.size() > 1024 || windowIds.contains(key) ||
                model.contains(QStringLiteral("paper")) || clip.size() != 4 || origin.size() != 2 ||
                !std::all_of(clip.begin(), clip.end(), finite) ||
                !std::all_of(origin.begin(), origin.end(), finite) || !finite(rotation) ||
                !std::isfinite(scale) || scale <= 0) {
                return fail(QStringLiteral("Invalid model viewport."));
            }
            windowIds.insert(key);
            count += 1 + model.value(QStringLiteral("items")).toArray().size() +
                     model.value(QStringLiteral("unsupported_owner_ids")).toArray().size() +
                     model.value(QStringLiteral("symbol_instances")).toArray().size();
            for (const auto& modelItem : model.value(QStringLiteral("items")).toArray()) {
                pointCount += modelItem.toObject().value(QStringLiteral("points")).toArray().size();
            }
            if (count > 4096 || pointCount > 100000) {
                return fail(QStringLiteral("Paper display item limit exceeded."));
            }
            const auto nested = decodeDrawingScene(
                model, foreground, plotLineweightPreview, surface, ink, plotFont);
            if (!nested.scene) {
                return fail(nested.error);
            }
            bytes += nested.scene->statistics().estimatedBytes;
            if (bytes > canvas::SceneLimits{}.maximumBytes) {
                return fail(QStringLiteral("Paper display memory limit exceeded."));
            }
            result.unsupportedOwnerIds.append(nested.unsupportedOwnerIds);
            QTransform transform;
            transform.translate(origin[0].toDouble(), origin[1].toDouble());
            transform.rotate(rotation.toDouble());
            transform.scale(scale, scale);
            if (result.crossedLabel.isEmpty()) {
                const QRectF frameRect(
                    clip[0].toDouble(), clip[1].toDouble(), clip[2].toDouble(), clip[3].toDouble());
                result.crossedLabel =
                    crossedRouteLabel(nested, transform.inverted().mapRect(frameRect));
            }
            page.viewports.append(canvas::ModelViewport{
                QRectF{
                    clip[0].toDouble(), clip[1].toDouble(), clip[2].toDouble(), clip[3].toDouble()},
                transform,
                nested.scene});
        }
        const auto key =
            paper.value(QStringLiteral("index")).toObject().value(QStringLiteral("key"));
        if (!key.isUndefined()) {
            const auto payloadKey = key.toObject();
            if (!indexBounds.isValid() || payloadKey.contains(QStringLiteral("paper")) ||
                !payloadKey.value(QStringLiteral("items")).toArray().isEmpty() ||
                payloadKey.value(QStringLiteral("symbol_instances")).toArray().isEmpty()) {
                return fail(QStringLiteral("Invalid symbol legend."));
            }
            const auto nested = decodeDrawingScene(
                payloadKey, foreground, plotLineweightPreview, surface, ink, plotFont);
            if (!nested.scene || !nested.electricalPorts.isEmpty() ||
                !nested.unsupportedOwnerIds.isEmpty() ||
                count + nested.scene->symbolInstances().size() > 4096 ||
                bytes + nested.scene->statistics().estimatedBytes >
                    canvas::SceneLimits{}.maximumBytes) {
                return fail(QStringLiteral("Invalid or oversized symbol legend."));
            }
            legend = nested.scene;
            const auto visible = indexBounds.intersected(page.bounds);
            const auto& marks = legend->symbolInstances();
            if (std::any_of(marks.cbegin(), marks.cend(), [&](const auto& mark) {
                    return !visible.contains(mark.bounds);
                })) {
                result.indexWarning = QStringLiteral(
                    "A legend symbol extends outside the visible legend. Check the sheet layout.");
            }
            page.viewports.append(canvas::ModelViewport{indexBounds, QTransform{}, legend});
        }
        document.page = std::move(page);
    }
    if (ink != PlotInk::Color) {
        for (auto& appearance : document.styles) {
            const auto gray = ink == PlotInk::Monochrome ? 0 : qGray(appearance.stroke.rgb());
            appearance.stroke = QColor{gray, gray, gray, appearance.stroke.alpha()};
        }
    }
    const auto compiled = canvas::RetainedSceneCompiler{}.compile(document);
    if (!compiled.succeeded()) {
        return fail(QStringLiteral("Drawing scene compilation failed."));
    }
    result.scene = compiled.scene;
    if (result.crossedLabel.isEmpty() && plotFont.isEmpty())
        result.crossedLabel = crossedRouteLabel(result);
    const auto overlaps = [&](const QRectF& bounds) {
        if (!bounds.isValid() || !result.scene->page())
            return false;
        if (!result.scene->spatialIndex().query(bounds).isEmpty())
            return true;
        for (const auto& viewport : result.scene->page()->viewports) {
            // The legend illustrates its own cells without becoming an editable model.
            if (viewport.model == legend)
                continue;
            const auto area = viewport.clip.intersected(bounds);
            if (area.isEmpty())
                continue;
            const auto records = viewport.model->spatialIndex().query(
                viewport.modelToPaper.inverted().mapRect(area));
            if (std::any_of(records.cbegin(), records.cend(), [&](const auto& record) {
                    return viewport.modelToPaper.mapRect(record.bounds).intersects(area);
                }))
                return true;
        }
        return false;
    };
    result.possibleTitleOverlap = overlaps(titleBounds) || titleBounds.intersects(indexBounds);
    if (overlaps(indexBounds) || titleBounds.intersects(indexBounds)) {
        result.indexWarning =
            QStringLiteral("Possible schedule or note overlap. Review the sheet layout.");
    }
    return result;
}

} // namespace aimora::studio::shell
