// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/canvas/painter_scene_renderer.hpp"

#include "aimora/studio/canvas/paragraph_layout.hpp"
#include "aimora/studio/canvas/stroke_join.hpp"

#include <QFont>
#include <QLineF>
#include <QPainterPath>
#include <QPen>
#include <algorithm>
#include <cmath>
#include <limits>

namespace aimora::studio::canvas {
namespace {

constexpr int majorGridInterval = 5;
constexpr int maximumGridLines = 512;

void drawGrid(QPainter& painter,
              const QRectF& visible,
              const qreal zoom,
              const RenderPalette& palette) {
    if (!palette.gridVisible) {
        return;
    }
    qreal spacing = palette.gridSpacing;
    while (spacing * zoom < 12.0) {
        spacing *= static_cast<qreal>(majorGridInterval);
    }
    const qreal firstX = std::floor(visible.left() / spacing) * spacing;
    const qreal firstY = std::floor(visible.top() / spacing) * spacing;
    int count = 0;
    QPen pen;
    pen.setCosmetic(true);
    for (qreal x = firstX; x <= visible.right() && count < maximumGridLines;
         x += spacing, ++count) {
        const auto ordinal = static_cast<qint64>(std::llround(x / spacing));
        pen.setColor((ordinal % majorGridInterval) == 0 ? palette.gridMajor : palette.gridMinor);
        painter.setPen(pen);
        painter.drawLine(QLineF{x, visible.top(), x, visible.bottom()});
    }
    count = 0;
    for (qreal y = firstY; y <= visible.bottom() && count < maximumGridLines;
         y += spacing, ++count) {
        const auto ordinal = static_cast<qint64>(std::llround(y / spacing));
        pen.setColor((ordinal % majorGridInterval) == 0 ? palette.gridMajor : palette.gridMinor);
        painter.setPen(pen);
        painter.drawLine(QLineF{visible.left(), y, visible.right(), y});
    }
}

void configurePen(QPainter& painter, const SceneStyle& style, qreal dashOffset = 0.0) {
    QPen pen{style.stroke};
    pen.setWidthF(style.strokeWidth);
    pen.setStyle(style.penStyle);
    if (style.penStyle != Qt::SolidLine && style.penStyle != Qt::NoPen) {
        pen.setDashOffset(dashOffset);
    }
    pen.setCosmetic(false);
    pen.setCapStyle(Qt::FlatCap);
    pen.setJoinStyle(Qt::MiterJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
}

void drawSegmentJoin(QPainter& painter,
                     const SegmentBuffer& buffer,
                     qsizetype index,
                     const SceneStyle& style) {
    const auto previous = precedingStrokeSegment(buffer, index);
    if (style.penStyle != Qt::SolidLine || !previous.has_value()) {
        return;
    }
    const auto join = strokeJoin(
        buffer.starts[*previous], buffer.starts[index], buffer.ends[index], style.strokeWidth);
    if (join.has_value()) {
        QPainterPath triangle;
        triangle.moveTo((*join)[0]);
        triangle.lineTo((*join)[1]);
        triangle.lineTo((*join)[2]);
        triangle.lineTo((*join)[3]);
        triangle.closeSubpath();
        painter.fillPath(triangle, style.stroke);
    }
}

void drawSegmentBuffer(QPainter& painter,
                       const SegmentBuffer& buffer,
                       const QVector<SceneStyle>& styles,
                       qsizetype& renderedSegments,
                       bool nonSolidOnly) {
    quint32 activeStyle = std::numeric_limits<quint32>::max();
    for (qsizetype index = 0; index < buffer.size(); ++index) {
        if (nonSolidOnly && styles[buffer.styleIndices[index]].penStyle == Qt::SolidLine) {
            continue;
        }
        if (buffer.styleIndices[index] != activeStyle ||
            styles[buffer.styleIndices[index]].penStyle != Qt::SolidLine) {
            activeStyle = buffer.styleIndices[index];
            configurePen(painter, styles[activeStyle], buffer.dashOffsets[index]);
        }
        painter.drawLine(QLineF{buffer.starts[index], buffer.ends[index]});
        drawSegmentJoin(painter, buffer, index, styles[buffer.styleIndices[index]]);
        ++renderedSegments;
    }
}

} // namespace

bool RenderPalette::isValid() const noexcept {
    return canvas.isValid() && gridMinor.isValid() && gridMajor.isValid() && selection.isValid() &&
           diagnostic.isValid() && text.isValid() && std::isfinite(gridSpacing) &&
           gridSpacing > 0.0;
}

static void paintRecords(QPainter& painter,
                         const RetainedScene& scene,
                         const QVector<SpatialRecord>& candidates,
                         qreal zoom,
                         const RenderPalette& palette,
                         PainterRenderPass pass,
                         const QSet<SceneItemId>& hiddenDrawingOwners,
                         RenderStatistics& statistics) {
    if (pass == PainterRenderPass::Complete ||
        pass == PainterRenderPass::NonSolidTextAndDiagnostics) {
        quint32 activeStyle = std::numeric_limits<quint32>::max();
        for (const SpatialRecord& record : candidates) {
            if (record.kind != SceneItemKind::Segment || hiddenDrawingOwners.contains(record.id)) {
                continue;
            }
            const SegmentBuffer& segments = scene.segments();
            if (pass == PainterRenderPass::NonSolidTextAndDiagnostics &&
                scene.styles()[segments.styleIndices[record.index]].penStyle == Qt::SolidLine) {
                continue;
            }
            if (segments.styleIndices[record.index] != activeStyle ||
                scene.styles()[segments.styleIndices[record.index]].penStyle != Qt::SolidLine) {
                activeStyle = segments.styleIndices[record.index];
                configurePen(
                    painter, scene.styles()[activeStyle], segments.dashOffsets[record.index]);
            }
            painter.drawLine(QLineF{segments.starts[record.index], segments.ends[record.index]});
            drawSegmentJoin(painter,
                            segments,
                            record.index,
                            scene.styles()[segments.styleIndices[record.index]]);
            ++statistics.renderedSegments;
        }
        for (const SpatialRecord& record : candidates) {
            if (record.kind != SceneItemKind::Symbol) {
                continue;
            }
            const SymbolInstance& instance = scene.symbolInstances()[record.index];
            const SymbolGeometry& geometry = scene.symbolGeometries()[instance.geometryIndex];
            const auto level = palette.plotFont.isEmpty()
                                   ? selectSymbolLevelOfDetail(instance, zoom)
                                   : SemanticLevelOfDetail::Detail;
            painter.save();
            painter.setTransform(instance.transform, true);
            drawSegmentBuffer(painter,
                              symbolSegments(geometry, level),
                              scene.styles(),
                              statistics.renderedSegments,
                              pass == PainterRenderPass::NonSolidTextAndDiagnostics);
            painter.restore();
            ++statistics.renderedSymbols;
        }
    }

    for (const SpatialRecord& record : candidates) {
        if (record.kind == SceneItemKind::Text && !hiddenDrawingOwners.contains(record.id)) {
            const SceneText& text = scene.texts()[record.index];
            QFont font{text.fontFamily};
            if (palette.plotFont.isEmpty()) {
                font.setPointSizeF(text.pointSize);
            } else {
                font.setFamily(palette.plotFont);
                font.setPixelSize(std::max(1, qRound(text.pointSize * 96.0 / 72.0)));
            }
            font.setBold(text.bold);
            font.setItalic(text.italic);
            painter.setFont(font);
            painter.setPen(scene.styles()[text.styleIndex].stroke);
            static_cast<void>(
                layoutParagraph(text.text, font, text.paragraphWidth, text.position, &painter));
            ++statistics.renderedTexts;
        } else if (record.kind == SceneItemKind::Symbol) {
            const SymbolInstance& instance = scene.symbolInstances()[record.index];
            if (instance.selected || instance.diagnostic) {
                QPen pen{instance.diagnostic ? palette.diagnostic : palette.selection};
                pen.setCosmetic(true);
                pen.setWidth(2);
                painter.setPen(pen);
                painter.setBrush(Qt::NoBrush);
                painter.drawRect(instance.bounds);
            }
        } else if (record.kind == SceneItemKind::Overlay) {
            const SceneOverlay& overlay = scene.overlays()[record.index];
            QPen pen{overlay.color};
            pen.setWidthF(overlay.width);
            pen.setCosmetic(true);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(overlay.bounds);
            ++statistics.renderedOverlays;
        }
    }
}

RenderStatistics PainterSceneRenderer::render(QPainter& painter,
                                              const RetainedScene& scene,
                                              const ViewportState& viewport,
                                              const QSizeF& viewportPixels,
                                              const RenderPalette& palette,
                                              const PainterRenderPass pass,
                                              const QSet<SceneItemId>& hiddenDrawingOwners) const {
    RenderStatistics statistics;
    if (!scene.isValid() || !viewport.isValid() || !viewportPixels.isValid() ||
        viewportPixels.isEmpty() || !palette.isValid()) {
        return statistics;
    }

    const QRectF visible = viewport.visibleSceneRect(viewportPixels);
    const QVector<SpatialRecord> candidates = scene.spatialIndex().query(visible);
    statistics.spatialCandidates = candidates.size();

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    if (pass == PainterRenderPass::Complete) {
        painter.fillRect(QRectF{QPointF{0.0, 0.0}, viewportPixels}, palette.canvas);
    }
    painter.translate(viewportPixels.width() / 2.0, viewportPixels.height() / 2.0);
    painter.scale(viewport.zoom, viewport.zoom);
    painter.translate(-viewport.center.x(), -viewport.center.y());

    if (pass == PainterRenderPass::Complete ||
        pass == PainterRenderPass::NonSolidTextAndDiagnostics) {
        if (pass == PainterRenderPass::Complete && scene.page().has_value() &&
            scene.page()->bounds.intersects(visible)) {
            painter.fillRect(scene.page()->bounds, scene.page()->paper);
            QPen pagePen{palette.gridMajor};
            pagePen.setCosmetic(true);
            painter.setPen(pagePen);
            painter.drawRect(scene.page()->bounds);
        }
        if (pass == PainterRenderPass::Complete) {
            drawGrid(painter, visible, viewport.zoom, palette);
        }
        if (pass == PainterRenderPass::Complete && scene.page()) {
            for (const auto& window : scene.page()->viewports) {
                const QRectF clip =
                    visible.intersected(window.clip).intersected(scene.page()->bounds);
                if (clip.isEmpty()) {
                    continue;
                }
                painter.save();
                painter.setClipRect(clip, Qt::IntersectClip);
                painter.setTransform(window.modelToPaper, true);
                const auto modelArea = window.modelToPaper.inverted().mapRect(clip);
                const auto records = window.model->spatialIndex().query(modelArea);
                statistics.spatialCandidates += records.size();
                const qreal scale =
                    std::hypot(window.modelToPaper.m11(), window.modelToPaper.m12());
                paintRecords(painter,
                             *window.model,
                             records,
                             viewport.zoom * scale,
                             palette,
                             pass,
                             {},
                             statistics);
                painter.restore();
                QPen frame{palette.gridMajor};
                frame.setCosmetic(true);
                painter.setPen(frame);
                painter.setBrush(Qt::NoBrush);
                painter.drawRect(window.clip);
            }
            const auto& artwork = scene.page()->artwork;
            const auto ink = scene.page()->paper.lightness() < 128 ? Qt::white : Qt::black;
            painter.save();
            for (const auto& rule : artwork.rules) {
                painter.setPen(QPen{ink, rule.width});
                painter.drawLine(rule.line);
            }
            painter.setPen(ink);
            QFont label = palette.plotFont.isEmpty() ? painter.font() : QFont{palette.plotFont};
            label.setPixelSize(64);
            painter.setFont(label);
            const QFontMetricsF metrics{label};
            for (const auto& cell : artwork.cells) {
                if (!visible.intersects(cell.bounds) || cell.text.isEmpty()) {
                    continue;
                }
                const qreal factor =
                    std::min({3.5 / metrics.height(),
                              cell.bounds.height() * 0.8 / metrics.height(),
                              cell.bounds.width() * 0.9 /
                                  std::max(1.0, metrics.horizontalAdvance(cell.text))});
                painter.save();
                painter.translate(cell.bounds.center());
                painter.scale(factor, factor);
                painter.drawText(QPointF{-metrics.horizontalAdvance(cell.text) / 2,
                                         (metrics.ascent() - metrics.descent()) / 2},
                                 cell.text);
                painter.restore();
            }
            painter.restore();
        }
    }
    paintRecords(
        painter, scene, candidates, viewport.zoom, palette, pass, hiddenDrawingOwners, statistics);
    painter.restore();
    return statistics;
}

QImage
PainterSceneRenderer::renderReferenceImage(const RetainedScene& scene,
                                           const ViewportState& viewport,
                                           const QSize& pixelSize,
                                           const RenderPalette& palette,
                                           const qreal devicePixelRatio,
                                           const QSet<SceneItemId>& hiddenDrawingOwners) const {
    if (pixelSize.isEmpty() || !std::isfinite(devicePixelRatio) || devicePixelRatio <= 0.0) {
        return {};
    }
    const QSize physicalSize{
        qRound(pixelSize.width() * devicePixelRatio),
        qRound(pixelSize.height() * devicePixelRatio),
    };
    QImage image{physicalSize, QImage::Format_ARGB32_Premultiplied};
    image.setDevicePixelRatio(devicePixelRatio);
    image.fill(palette.canvas);
    QPainter painter{&image};
    (void)render(painter,
                 scene,
                 viewport,
                 QSizeF{pixelSize},
                 palette,
                 PainterRenderPass::Complete,
                 hiddenDrawingOwners);
    painter.end();
    return image;
}

} // namespace aimora::studio::canvas
