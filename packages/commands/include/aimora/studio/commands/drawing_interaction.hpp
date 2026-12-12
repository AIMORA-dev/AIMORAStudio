// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineF>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QStringView>
#include <QVector>
#include <QtTypes>
#include <array>
#include <cstdint>
#include <optional>

namespace aimora::studio::commands {

enum class CoordinateInputKind : std::uint8_t {
    Absolute,
    Relative,
    Polar,
};

struct CoordinateInput final {
    QPointF point;
    CoordinateInputKind kind{CoordinateInputKind::Absolute};
};

class CoordinateInterpreter final {
  public:
    [[nodiscard]] static std::optional<CoordinateInput> parse(QStringView input,
                                                              const QPointF& anchor);
};

struct PrecisionViewport final {
    QPointF center;
    qreal zoom{1.0};
    qreal minimumZoom{0.01};
    qreal maximumZoom{256.0};

    [[nodiscard]] bool isValid(const QSizeF& pixelExtent) const noexcept;
    [[nodiscard]] QPointF scenePoint(const QPointF& pixel,
                                     const QSizeF& pixelExtent) const noexcept;
    [[nodiscard]] QPointF pixelPoint(const QPointF& scene,
                                     const QSizeF& pixelExtent) const noexcept;
    [[nodiscard]] bool
    zoomAt(const QPointF& pixel, const QSizeF& pixelExtent, qreal wheelSteps) noexcept;
    void panBy(const QPointF& pixelDelta) noexcept;
    [[nodiscard]] bool
    fitBounds(const QRectF& bounds, const QSizeF& pixelExtent, qreal paddingPixels = 24.0) noexcept;
};

enum class SnapKind : std::uint8_t {
    None,
    Grid,
    Alignment,
    Center,
    Midpoint,
    Intersection,
    Endpoint,
    ElectricalPort,
    Nearest,
    Perpendicular,
    Tangent,
    Extension,
};

[[nodiscard]] std::optional<QPointF>
projectSegmentSnap(const QLineF& segment, const QPointF& reference, SnapKind kind) noexcept;

[[nodiscard]] std::optional<QPointF> projectLineExtensionSnap(const QLineF& segment,
                                                              const QPointF& cursor,
                                                              qreal maximumExtension) noexcept;

[[nodiscard]] std::optional<QPointF> projectCircularNearestSnap(const QPointF& center,
                                                                qreal radius,
                                                                qreal startDegrees,
                                                                qreal sweepDegrees,
                                                                const QPointF& cursor) noexcept;

[[nodiscard]] std::optional<QPointF> projectCircularTangentSnap(const QPointF& center,
                                                                qreal radius,
                                                                qreal startDegrees,
                                                                qreal sweepDegrees,
                                                                const QPointF& anchor,
                                                                const QPointF& cursor) noexcept;

[[nodiscard]] std::optional<QPointF> projectEllipticNearestSnap(const QPointF& center,
                                                                qreal radiusX,
                                                                qreal radiusY,
                                                                const QPointF& cursor) noexcept;

[[nodiscard]] std::optional<QPointF> projectEllipticTangentSnap(const QPointF& center,
                                                                qreal radiusX,
                                                                qreal radiusY,
                                                                const QPointF& anchor,
                                                                const QPointF& cursor) noexcept;

struct SnapCandidate final {
    quint64 itemId{0};
    QPointF point;
    SnapKind kind{SnapKind::Endpoint};
    QString semanticId;
    QString pinLabel{};
    bool open{false};
    bool branch{false};
};

struct AlignmentGuide final {
    Qt::Orientation orientation{Qt::Horizontal};
    qreal coordinate{0.0};
};

struct SnapSettings final {
    bool gridEnabled{true};
    bool objectEnabled{true};
    bool electricalPortEnabled{true};
    bool alignmentEnabled{true};
    bool orthoEnabled{false};
    bool polarEnabled{false};
    qreal gridSpacing{10.0};
    qreal tolerancePixels{10.0};
    qreal polarIncrementDegrees{15.0};
    SnapKind segmentKind{SnapKind::None};

    [[nodiscard]] bool isValid() const noexcept;
};

struct SnapResult final {
    QPointF scenePoint;
    SnapKind kind{SnapKind::None};
    quint64 itemId{0};
    QVector<AlignmentGuide> guides;
    QString semanticId;

    QString pinLabel{};
    bool ambiguous{false};
    bool open{false};
    [[nodiscard]] bool snapped() const noexcept;
};

class SnapResolver final {
  public:
    [[nodiscard]] SnapResult resolveWirePin(const QPointF& point,
                                            const PrecisionViewport& viewport,
                                            const QSizeF& pixelExtent,
                                            const QVector<SnapCandidate>& ports,
                                            const SnapSettings& settings) const;
    [[nodiscard]] SnapResult resolve(const QPointF& rawScenePoint,
                                     const std::optional<QPointF>& anchor,
                                     const PrecisionViewport& viewport,
                                     const QSizeF& pixelExtent,
                                     const QVector<SnapCandidate>& candidates,
                                     const SnapSettings& settings) const;
};

enum class SelectionOperation : std::uint8_t {
    Replace,
    Add,
    Toggle,
    Subtract,
};

struct SelectionRecord final {
    quint64 itemId{0};
    QRectF bounds;
    QVector<QPointF> gripPoints{};
};

enum class EditHandleKind : std::uint8_t {
    Grip,
    VirtualNode,
};

struct EditHandle final {
    quint64 itemId{0};
    QPointF point;
    EditHandleKind kind{EditHandleKind::Grip};
};

class SelectionModel final {
  public:
    void clear() noexcept;
    void replaceSelection(const QVector<quint64>& itemIds);
    void applyHit(const QVector<quint64>& hitIds, SelectionOperation operation);
    void applyMarquee(const QVector<SelectionRecord>& records,
                      const QRectF& area,
                      bool crossing,
                      SelectionOperation operation);

    [[nodiscard]] bool contains(quint64 itemId) const;
    [[nodiscard]] QVector<quint64> selectedIds() const;
    [[nodiscard]] const QSet<quint64>& selectedIdSet() const noexcept {
        return selectedIds_;
    }
    [[nodiscard]] QVector<EditHandle> handles(const QVector<SelectionRecord>& records) const;
    [[nodiscard]] qsizetype size() const noexcept;

  private:
    void applyIds(const QVector<quint64>& itemIds, SelectionOperation operation);

    QSet<quint64> selectedIds_;
};

struct CommandPreview final {
    QVector<QLineF> segments;
    QVector<QPointF> fixedPoints;
    std::optional<QPointF> pointerPoint;
};

struct CanonicalEditRequest final {
    quint64 serial{0};
    QString commandId;
    QVector<QPointF> points;
    QVector<quint64> selectedItemIds;
    QStringList semanticIds;
    QJsonObject attributes;
};

enum class CommandStartResult : std::uint8_t {
    Started,
    UnknownCommand,
    AlreadyActive,
};

class DrawingCommandSession final {
  public:
    DrawingCommandSession();
    [[nodiscard]] bool selectLineEndpoint(int index,
                                          std::optional<QPointF> fixedPoint = std::nullopt) {
        if (activeCommandId_ != QStringLiteral("modify.move") || (index != 1 && index != 2) ||
            attributes_.contains(QStringLiteral("arc_point_index")) ||
            attributes_.contains(QStringLiteral("ellipse_axis_index")) ||
            attributes_.contains(QStringLiteral("path_vertex_index")) ||
            attributes_.contains(QStringLiteral("path_segment_move_index")) ||
            attributes_.contains(QStringLiteral("path_segment_index"))) {
            return false;
        }
        attributes_.insert(QStringLiteral("endpoint_index"), QString::number(index));
        lineEndpointFixedPoint_ = fixedPoint;
        return true;
    }
    [[nodiscard]] bool setCustomAliases(const QHash<QString, QString>& aliases);
    [[nodiscard]] bool selectArcPoint(int index, const std::array<QPointF, 3>& points) {
        if (activeCommandId_ != QStringLiteral("modify.move") || index < 1 || index > 3 ||
            attributes_.contains(QStringLiteral("endpoint_index")) ||
            attributes_.contains(QStringLiteral("ellipse_axis_index")) ||
            attributes_.contains(QStringLiteral("path_vertex_index")) ||
            attributes_.contains(QStringLiteral("path_segment_move_index")) ||
            attributes_.contains(QStringLiteral("path_segment_index"))) {
            return false;
        }
        attributes_.insert(QStringLiteral("arc_point_index"), QString::number(index));
        arcPointPreview_ = ArcPointPreview{points, index};
        return true;
    }
    [[nodiscard]] QHash<QString, QString> commandAliases() const;
    [[nodiscard]] bool selectEllipseAxis(int index, const std::array<QPointF, 3>& points);
    [[nodiscard]] bool selectPathVertex(int index, const QVector<QPointF>& points);
    [[nodiscard]] bool selectPathInsertion(int segmentIndex, const QVector<QPointF>& points);
    [[nodiscard]] bool selectPathSegment(int segmentIndex, const QVector<QPointF>& points);

    [[nodiscard]] CommandStartResult begin(QStringView commandOrAlias);
    [[nodiscard]] bool acceptPoint(const QPointF& point, QString semanticId = {});
    [[nodiscard]] bool isPointGripEdit() const noexcept {
        return activeCommandId_ == QStringLiteral("modify.move") &&
               (attributes_.contains(QStringLiteral("endpoint_index")) ||
                attributes_.contains(QStringLiteral("arc_point_index")) ||
                attributes_.contains(QStringLiteral("ellipse_axis_index")) ||
                attributes_.contains(QStringLiteral("path_vertex_index")) ||
                attributes_.contains(QStringLiteral("path_segment_index")) ||
                attributes_.contains(QStringLiteral("path_segment_move_index")));
    }
    [[nodiscard]] bool acceptGripDestination(const QPointF& point, QString semanticId = {});
    [[nodiscard]] bool prepareGripDestinationRetry();
    [[nodiscard]] bool prepareRejectedDestinationRetry();
    [[nodiscard]] bool acceptCoordinateInput(QStringView input, const QPointF& anchor);
    [[nodiscard]] bool undoPolylineVertex();
    [[nodiscard]] bool closePolyline();
    [[nodiscard]] bool undoPathVertex();
    [[nodiscard]] bool closePath();
    [[nodiscard]] bool acceptCircleRadius(QStringView input);
    [[nodiscard]] bool acceptScaleFactor(QStringView input);
    [[nodiscard]] bool acceptRotationAngle(QStringView input);
    void updatePointer(const QPointF& point);
    [[nodiscard]] std::optional<CanonicalEditRequest>
    complete(const QVector<quint64>& selectedItemIds);
    void cancel() noexcept;

    [[nodiscard]] bool isActive() const noexcept;
    [[nodiscard]] QString activeCommandId() const;
    [[nodiscard]] bool wiring() const noexcept;
    [[nodiscard]] bool wireReady() const noexcept;
    [[nodiscard]] std::optional<QPointF> anchor() const;
    [[nodiscard]] CommandPreview preview() const;
    [[nodiscard]] std::optional<QPointF> translationPreview() const;
    [[nodiscard]] quint64 completedEditCount() const noexcept;

  private:
    [[nodiscard]] static qsizetype minimumPointCount(QStringView commandId) noexcept;
    [[nodiscard]] QString resolveCommand(QStringView commandOrAlias) const;

    QHash<QString, QString> aliases_;
    QHash<QString, QString> customAliases_;
    QString activeCommandId_;
    QVector<QPointF> points_;
    QStringList pointSemanticIds_;
    QJsonObject attributes_;
    std::optional<QPointF> lineEndpointFixedPoint_;
    struct ArcPointPreview final {
        std::array<QPointF, 3> points;
        int index;
    };
    std::optional<ArcPointPreview> arcPointPreview_;
    struct EllipseAxisPreview final {
        std::array<QPointF, 3> points;
        int index;
    };
    std::optional<EllipseAxisPreview> ellipseAxisPreview_;
    struct PathGripPreview final {
        QVector<QPointF> points;
        int index;
        bool moveSegment{false};
    };
    std::optional<PathGripPreview> pathGripPreview_;
    QJsonArray coordinateInputs_;
    std::optional<QPointF> pointerPoint_;
    quint64 nextSerial_{1};
    quint64 completedEditCount_{0};
};

} // namespace aimora::studio::commands
