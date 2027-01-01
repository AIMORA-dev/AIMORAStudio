// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/shell/studio_shell.hpp"

#include <QAction>
#include <QTemporaryDir>
#include <QtTest>
#include <cmath>
#include <limits>

namespace commands = aimora::studio::commands;
namespace canvas = aimora::studio::canvas;
namespace shell = aimora::studio::shell;

namespace {

[[nodiscard]] canvas::SceneDocument straightAndCurvedDocument() {
    canvas::SceneDocument document;
    document.styles.append(canvas::SceneStyle{});
    canvas::PrimitiveVector line;
    line.id = 1;
    line.points = {{-100, 0}, {100, 0}};
    document.primitives.append(line);
    canvas::PrimitiveVector circle;
    circle.id = 2;
    circle.kind = canvas::PrimitiveKind::Circle;
    circle.points = {{0, 100}};
    circle.radii = QSizeF{20, 20};
    document.primitives.append(circle);
    return document;
}

} // namespace

class SegmentSnapTests final : public QObject {
    Q_OBJECT

  private slots:
    void smartSnappingPreservesTheChosenOrthogonalAxis() {
        commands::SnapSettings settings;
        settings.orthoEnabled = true;
        settings.gridEnabled = false;
        const commands::PrecisionViewport viewport;
        const QSizeF extent{640, 480};
        const QPointF anchor{0, 0};
        const QVector<commands::SnapCandidate> candidates{
            {1, {80, 4}, commands::SnapKind::Endpoint, {}},
            {2, {4, 80}, commands::SnapKind::Endpoint, {}}};
        const commands::SnapResolver resolver;
        const auto horizontal =
            resolver.resolve({80, 2}, anchor, viewport, extent, candidates, settings);
        QCOMPARE(horizontal.scenePoint.y(), qreal{0});
        const auto vertical =
            resolver.resolve({2, 80}, anchor, viewport, extent, candidates, settings);
        QCOMPARE(vertical.scenePoint.x(), qreal{0});
        settings.gridEnabled = true;
        const QPointF offsetAnchor{3, 7};
        const auto grid = resolver.resolve({83, 9}, offsetAnchor, viewport, extent, {}, settings);
        QCOMPARE(grid.scenePoint.y(), offsetAnchor.y());
    }

    void partialEllipticArcsRetainAnalyticSnapping() {
        for (const bool symbolic : {false, true}) {
            for (const bool reversed : {false, true}) {
                for (const auto kind : {commands::SnapKind::Nearest, commands::SnapKind::Tangent}) {
                    const QTransform transform = symbolic ? QTransform{2, 0, 1, 1, 100, 100}
                                                          : QTransform{1, 0, 0, 1, 100, 100};
                    canvas::SceneDocument document;
                    document.styles.append(canvas::SceneStyle{});
                    canvas::PrimitiveVector arc;
                    arc.id = 1;
                    arc.kind = canvas::PrimitiveKind::Arc;
                    arc.points = {symbolic ? QPointF{} : QPointF{100, 100}};
                    arc.radii = {40, 20};
                    arc.startDegrees = reversed ? 90 : 0;
                    arc.sweepDegrees = reversed ? -90 : 90;
                    if (symbolic) {
                        canvas::SymbolGeometrySource geometry;
                        geometry.key = 47;
                        geometry.detail.append(arc);
                        document.symbolGeometries.append(geometry);
                        canvas::SymbolInstanceSource instance;
                        instance.id = 11;
                        instance.geometryKey = 47;
                        instance.transform = transform;
                        document.symbolInstances.append(instance);
                    } else {
                        document.primitives.append(arc);
                    }
                    const auto compiled = canvas::RetainedSceneCompiler{}.compile(document);
                    QVERIFY(compiled.succeeded());
                    const auto& curves =
                        symbolic ? compiled.scene->symbolGeometries().first().detail.analyticRadials
                                 : compiled.scene->segments().analyticRadials;
                    QCOMPARE(curves.size(), 1);
                    QCOMPARE(curves.first().radiusX, qreal{40});
                    QCOMPARE(curves.first().radiusY, qreal{20});
                    shell::DrawingWorkspace workspace;
                    workspace.resize(640, 480);
                    workspace.setScene(compiled.scene);
                    workspace.setGridSnapEnabled(false);
                    workspace.setSegmentSnapKind(kind);
                    QVector<commands::CanonicalEditRequest> requests;
                    workspace.setCanonicalEditHandler([&](const auto& request) {
                        requests.append(request);
                        return true;
                    });
                    workspace.show();
                    QCoreApplication::processEvents();
                    QVERIFY(workspace.executeCommandText(QStringView{u"l"}));
                    const QPointF anchor = transform.map(QPointF{50, 0});
                    QVERIFY(workspace.executeCommandText(
                        QStringLiteral("%1,%2").arg(anchor.x()).arg(anchor.y())));
                    const QPointF expected = transform.map(QPointF{32, 12});
                    const QPointF offset = kind == commands::SnapKind::Tangent ? QPointF{1, 1}
                                           : symbolic                          ? QPointF{2, 4}
                                                                               : QPointF{2, 3};
                    auto* surface = workspace.interactionSurface();
                    const QPoint pixel = workspace.precisionViewport()
                                             .pixelPoint(expected + offset, surface->size())
                                             .toPoint();
                    QTest::mouseMove(surface, pixel);
                    QCOMPARE(requests.size(), 0);
                    QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, pixel);
                    if (requests.isEmpty()) {
                        QVERIFY(workspace.executeCommandText(QStringView{}));
                    }
                    QCOMPARE(requests.size(), 1);
                    QVERIFY((QLineF{requests.first().points.last(), expected}.length() < 1e-9));
                    QCOMPARE(workspace.dispatchedCanonicalEditCount(), quint64{1});
                }
            }
        }
    }

    void transformedSymbolArcsRespectSweepAndWorldDistance() {
        struct ArcSnapCase {
            qreal start;
            qreal sweep;
            commands::SnapKind kind;
            QPointF anchor;
            QPointF cursor;
            QPointF expected;
        };
        const QVector<ArcSnapCase> cases{
            {0, 90, commands::SnapKind::Nearest, {150, 100}, {148, 114}, {144, 112}},
            {90, -90, commands::SnapKind::Nearest, {150, 100}, {148, 114}, {144, 112}},
            {0, 90, commands::SnapKind::Nearest, {150, 100}, {140, 98}, {140, 100}},
            {315, 90, commands::SnapKind::Nearest, {150, 100}, {142, 98}, {140, 100}},
            {0, 90, commands::SnapKind::Tangent, {150, 100}, {145, 113}, {144, 112}},
            {0, -90, commands::SnapKind::Tangent, {150, 100}, {121, 89}, {120, 88}},
            {0, 90, commands::SnapKind::Tangent, {100, 100}, {145, 113}, {145, 113}}};
        for (const auto& test : cases) {
            canvas::SceneDocument document;
            document.styles.append(canvas::SceneStyle{});
            canvas::SymbolGeometrySource geometry;
            geometry.key = 46;
            canvas::PrimitiveVector arc;
            arc.id = 1;
            arc.kind = canvas::PrimitiveKind::Arc;
            arc.points = {{0, 0}};
            arc.radii = {20, 20};
            arc.startDegrees = test.start;
            arc.sweepDegrees = test.sweep;
            geometry.detail.append(arc);
            document.symbolGeometries.append(geometry);
            canvas::SymbolInstanceSource instance;
            instance.id = 10;
            instance.geometryKey = 46;
            instance.transform = QTransform{2, 0, 1, 1, 100, 100};
            document.symbolInstances.append(instance);
            const auto compiled = canvas::RetainedSceneCompiler{}.compile(document);
            QVERIFY(compiled.succeeded());
            shell::DrawingWorkspace workspace;
            workspace.resize(640, 480);
            workspace.setScene(compiled.scene);
            workspace.setGridSnapEnabled(false);
            workspace.setSegmentSnapKind(test.kind);
            QVector<commands::CanonicalEditRequest> requests;
            workspace.setCanonicalEditHandler([&](const auto& request) {
                requests.append(request);
                return true;
            });
            workspace.show();
            QCoreApplication::processEvents();
            QVERIFY(workspace.executeCommandText(QStringView{u"l"}));
            QVERIFY(workspace.executeCommandText(
                QStringLiteral("%1,%2").arg(test.anchor.x()).arg(test.anchor.y())));
            auto* surface = workspace.interactionSurface();
            const QPoint pixel =
                workspace.precisionViewport().pixelPoint(test.cursor, surface->size()).toPoint();
            QTest::mouseMove(surface, pixel);
            QCOMPARE(requests.size(), 0);
            QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, pixel);
            if (requests.isEmpty()) {
                QVERIFY(workspace.executeCommandText(QStringView{}));
            }
            QCOMPARE(requests.size(), 1);
            QVERIFY((QLineF{requests.first().points.last(), test.expected}.length() < 1e-9));
            QCOMPARE(workspace.dispatchedCanonicalEditCount(), quint64{1});
        }
    }

    void transformedSymbolEllipsesSnapInWorldMetric() {
        const QVector<QTransform> transforms{QTransform{2, 0, 0, 1, 100, 100},
                                             QTransform{2, 0, 1, 1, 100, 100},
                                             QTransform{0, 2, -1, 0, 100, 100}};
        for (const auto& transform : transforms) {
            for (const auto kind : {commands::SnapKind::Nearest, commands::SnapKind::Tangent}) {
                canvas::SceneDocument document;
                document.styles.append(canvas::SceneStyle{});
                canvas::SymbolGeometrySource geometry;
                geometry.key = 45;
                canvas::PrimitiveVector circle;
                circle.id = 1;
                circle.kind = canvas::PrimitiveKind::Circle;
                circle.points = {{0, 0}};
                circle.radii = {20, 20};
                geometry.detail.append(circle);
                document.symbolGeometries.append(geometry);
                canvas::SymbolInstanceSource instance;
                instance.id = 9;
                instance.geometryKey = 45;
                instance.transform = transform;
                document.symbolInstances.append(instance);
                const auto compiled = canvas::RetainedSceneCompiler{}.compile(document);
                QVERIFY(compiled.succeeded());
                shell::DrawingWorkspace workspace;
                workspace.resize(640, 480);
                workspace.setScene(compiled.scene);
                workspace.setGridSnapEnabled(false);
                workspace.setSegmentSnapKind(kind);
                QVector<commands::CanonicalEditRequest> requests;
                workspace.setCanonicalEditHandler([&](const auto& request) {
                    requests.append(request);
                    return true;
                });
                workspace.show();
                QCoreApplication::processEvents();
                QVERIFY(workspace.executeCommandText(QStringView{u"l"}));
                const QPointF anchor = transform.map(QPointF{25, 0});
                QVERIFY(workspace.executeCommandText(
                    QStringLiteral("%1,%2").arg(anchor.x()).arg(anchor.y())));
                const bool tangent = kind == commands::SnapKind::Tangent;
                const QPointF expected = transform.map(tangent ? QPointF{16, 12} : QPointF{20, 0});
                const QPointF cursor =
                    expected +
                    (tangent ? QPointF{1, 1} : QPointF{2 * transform.m22(), -2 * transform.m21()});
                auto* surface = workspace.interactionSurface();
                const QPoint pixel =
                    workspace.precisionViewport().pixelPoint(cursor, surface->size()).toPoint();
                QTest::mouseMove(surface, pixel);
                QCOMPARE(requests.size(), 0);
                QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, pixel);
                if (requests.isEmpty()) {
                    QVERIFY(workspace.executeCommandText(QStringView{}));
                }
                QCOMPARE(requests.size(), 1);
                QVERIFY((QLineF{requests.first().points.last(), expected}.length() < 1e-9));
                QCOMPARE(workspace.dispatchedCanonicalEditCount(), quint64{1});
            }
        }
    }

    void projectionsRespectFiniteSegmentExtents() {
        using commands::SnapKind;
        const QLineF horizontal{{0, 0}, {10, 0}};
        QCOMPARE(commands::projectSegmentSnap(horizontal, {3, 7}, SnapKind::Nearest),
                 std::optional<QPointF>(QPointF{3, 0}));
        QCOMPARE(commands::projectSegmentSnap(horizontal, {3, 7}, SnapKind::Perpendicular),
                 std::optional<QPointF>(QPointF{3, 0}));
        QCOMPARE(commands::projectSegmentSnap(horizontal, {20, 7}, SnapKind::Nearest),
                 std::optional<QPointF>(QPointF{10, 0}));
        QVERIFY(!commands::projectSegmentSnap(horizontal, {20, 7}, SnapKind::Perpendicular));
        QVERIFY(!commands::projectSegmentSnap(horizontal, {-1, 7}, SnapKind::Perpendicular));
        const QLineF diagonal{{0, 0}, {10, 10}};
        const auto diagonalFoot =
            commands::projectSegmentSnap(diagonal, {0, 10}, SnapKind::Perpendicular);
        QVERIFY(diagonalFoot);
        QVERIFY((QLineF{*diagonalFoot, QPointF{5, 5}}.length() < 1e-12));
        const auto reversed = commands::projectSegmentSnap(
            QLineF{diagonal.p2(), diagonal.p1()}, {0, 10}, SnapKind::Perpendicular);
        QVERIFY(reversed);
        QVERIFY((QLineF{*reversed, *diagonalFoot}.length() < 1e-12));
        QVERIFY(
            !commands::projectSegmentSnap(QLineF{{1, 2}, {1, 2}}, {3, 4}, SnapKind::Perpendicular));
        QVERIFY(!commands::projectSegmentSnap(
            horizontal, {std::numeric_limits<qreal>::infinity(), 0}, SnapKind::Nearest));
        QVERIFY(!commands::projectSegmentSnap(horizontal, {1, 2}, SnapKind::Endpoint));
    }

    void straightExtensionsAreBoundedAndExcludeFiniteSegments() {
        const QLineF horizontal{{0, 0}, {10, 0}};
        QCOMPARE(commands::projectLineExtensionSnap(horizontal, {-3, 2}, 4),
                 std::optional<QPointF>(QPointF{-3, 0}));
        QCOMPARE(commands::projectLineExtensionSnap(horizontal, {13, -2}, 4),
                 std::optional<QPointF>(QPointF{13, 0}));
        QVERIFY(!commands::projectLineExtensionSnap(horizontal, {5, 2}, 4));
        QVERIFY(!commands::projectLineExtensionSnap(horizontal, {15, 0}, 4));
        QVERIFY(!commands::projectLineExtensionSnap(horizontal, {13, 0}, 0));
        QVERIFY(!commands::projectLineExtensionSnap(QLineF{{1, 1}, {1, 1}}, {2, 2}, 4));
        QVERIFY(!commands::projectLineExtensionSnap(
            horizontal, {std::numeric_limits<qreal>::infinity(), 0}, 4));
    }

    void symbolSnapsFollowTransformedInternalLinesRatherThanBounds() {
        canvas::SceneDocument document;
        document.styles.append(canvas::SceneStyle{});
        canvas::SymbolGeometrySource geometry;
        geometry.key = 42;
        canvas::PrimitiveVector line;
        line.id = 1;
        line.points = {{0, 0}, {20, 0}};
        geometry.detail.append(line);
        document.symbolGeometries.append(geometry);
        canvas::SymbolInstanceSource instance;
        instance.id = 7;
        instance.geometryKey = 42;
        instance.transform.translate(100, 100);
        instance.transform.rotate(90);
        document.symbolInstances.append(instance);
        const auto compiled = canvas::RetainedSceneCompiler{}.compile(document);
        QVERIFY(compiled.succeeded());
        shell::DrawingWorkspace workspace;
        workspace.resize(640, 480);
        workspace.setScene(compiled.scene);
        workspace.setGridSnapEnabled(false);
        workspace.setSegmentSnapKind(commands::SnapKind::Nearest);
        QVector<commands::CanonicalEditRequest> requests;
        workspace.setCanonicalEditHandler([&](const auto& request) {
            requests.append(request);
            return true;
        });
        workspace.show();
        QCoreApplication::processEvents();
        QVERIFY(workspace.executeCommandText(QStringView{u"l"}));
        QVERIFY(workspace.executeCommandText(QStringView{u"120,100"}));
        auto* surface = workspace.interactionSurface();
        const QPoint pixel =
            workspace.precisionViewport().pixelPoint({103, 111}, surface->size()).toPoint();
        QTest::mouseMove(surface, pixel);
        QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, pixel);
        if (requests.isEmpty()) {
            QVERIFY(workspace.executeCommandText(QStringView{}));
        }
        QCOMPARE(requests.size(), 1);
        QCOMPARE(requests.first().points.size(), 2);
        QVERIFY((QLineF{requests.first().points.last(), QPointF{100, 111}}.length() < 1e-9));
    }

    void symbolSnapsReachLateDetailSegments() {
        canvas::SceneDocument document;
        document.styles.append(canvas::SceneStyle{});
        canvas::SymbolGeometrySource geometry;
        geometry.key = 43;
        for (int index = 1; index <= 600; ++index) {
            canvas::PrimitiveVector line;
            line.id = static_cast<canvas::SceneItemId>(index);
            line.points = index == 600 ? QVector<QPointF>{{100, 100}, {120, 100}}
                                       : QVector<QPointF>{{0, 0}, {20, 0}};
            geometry.detail.append(line);
        }
        document.symbolGeometries.append(geometry);
        canvas::SymbolInstanceSource instance;
        instance.id = 700;
        instance.geometryKey = 43;
        document.symbolInstances.append(instance);
        const auto compiled = canvas::RetainedSceneCompiler{}.compile(document);
        QVERIFY(compiled.succeeded());
        QCOMPARE(compiled.scene->symbolGeometries().first().detailIndex.recordCount(), 600);
        shell::DrawingWorkspace workspace;
        workspace.resize(640, 480);
        workspace.setScene(compiled.scene);
        workspace.setGridSnapEnabled(false);
        workspace.setSegmentSnapKind(commands::SnapKind::Nearest);
        QVector<commands::CanonicalEditRequest> requests;
        workspace.setCanonicalEditHandler([&](const auto& request) {
            requests.append(request);
            return true;
        });
        workspace.show();
        QCoreApplication::processEvents();
        QVERIFY(workspace.executeCommandText(QStringView{u"l"}));
        QVERIFY(workspace.executeCommandText(QStringView{u"100,120"}));
        auto* surface = workspace.interactionSurface();
        const QPoint pixel =
            workspace.precisionViewport().pixelPoint({110, 103}, surface->size()).toPoint();
        QTest::mouseMove(surface, pixel);
        QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, pixel);
        if (requests.isEmpty()) {
            QVERIFY(workspace.executeCommandText(QStringView{}));
        }
        QCOMPARE(requests.size(), 1);
        QCOMPARE(requests.first().points.size(), 2);
        QVERIFY((QLineF{requests.first().points.last(), QPointF{110, 100}}.length() < 1e-9));
    }

    void symbolSnapsToAnalyticInternalCircle() {
        canvas::SceneDocument document;
        document.styles.append(canvas::SceneStyle{});
        canvas::SymbolGeometrySource geometry;
        geometry.key = 44;
        canvas::PrimitiveVector circle;
        circle.id = 1;
        circle.kind = canvas::PrimitiveKind::Circle;
        circle.points = {{0, 0}};
        circle.radii = {20, 20};
        geometry.detail.append(circle);
        document.symbolGeometries.append(geometry);
        canvas::SymbolInstanceSource instance;
        instance.id = 8;
        instance.geometryKey = 44;
        instance.transform.translate(100, 100);
        instance.transform.rotate(90);
        document.symbolInstances.append(instance);
        const auto compiled = canvas::RetainedSceneCompiler{}.compile(document);
        QVERIFY(compiled.succeeded());
        shell::DrawingWorkspace workspace;
        workspace.resize(640, 480);
        workspace.setScene(compiled.scene);
        workspace.setGridSnapEnabled(false);
        workspace.setSegmentSnapKind(commands::SnapKind::Nearest);
        QVector<commands::CanonicalEditRequest> requests;
        workspace.setCanonicalEditHandler([&](const auto& request) {
            requests.append(request);
            return true;
        });
        workspace.show();
        QCoreApplication::processEvents();
        QVERIFY(workspace.executeCommandText(QStringView{u"l"}));
        QVERIFY(workspace.executeCommandText(QStringView{u"100,130"}));
        auto* surface = workspace.interactionSurface();
        const QPoint pixel =
            workspace.precisionViewport().pixelPoint({117, 111}, surface->size()).toPoint();
        QTest::mouseMove(surface, pixel);
        QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, pixel);
        if (requests.isEmpty()) {
            QVERIFY(workspace.executeCommandText(QStringView{}));
        }
        QCOMPARE(requests.size(), 1);
        QCOMPARE(requests.first().points.size(), 2);
        const QPointF snapped = requests.first().points.last();
        QVERIFY(std::abs(QLineF{snapped, QPointF{100, 100}}.length() - 20.0) < 1e-9);
        QVERIFY((QLineF{snapped, QPointF{117, 111}}.length() < 5.0));
    }

    void circularTangentsAreAnalyticAndRespectArcSweep() {
        using commands::projectCircularTangentSnap;
        const QPointF center{0, 0};
        const auto upper = projectCircularTangentSnap(center, 20, 0, 360, {-25, 0}, {-16, 12});
        const auto lower = projectCircularTangentSnap(center, 20, 0, 360, {-25, 0}, {-16, -12});
        QVERIFY(upper.has_value());
        QVERIFY(lower.has_value());
        QVERIFY((QLineF{*upper, QPointF{-16, 12}}.length() < 1e-12));
        QVERIFY((QLineF{*lower, QPointF{-16, -12}}.length() < 1e-12));
        const auto counterClockwise =
            projectCircularTangentSnap(center, 20, 120, 40, {-25, 0}, {-16, 12});
        QVERIFY(counterClockwise.has_value());
        QVERIFY(!projectCircularTangentSnap(center, 20, 0, 90, {-25, 0}, {-16, 12}));
        const auto clockwise =
            projectCircularTangentSnap(center, 20, 240, -50, {-25, 0}, {-16, -12});
        QVERIFY(clockwise.has_value());
        QVERIFY(!projectCircularTangentSnap(center, 20, 0, 360, {-10, 0}, {-16, 12}));
        QVERIFY(!projectCircularTangentSnap(center, 20, 0, 360, {-20, 0}, {-16, 12}));
        QVERIFY(!projectCircularTangentSnap(center, 0, 0, 360, {-25, 0}, {-16, 12}));
    }

    void circularNearestPointsAreExactAndArcBounded() {
        using commands::projectCircularNearestSnap;
        const auto circle = projectCircularNearestSnap({0, 0}, 20, 0, 360, {0, 30});
        QVERIFY(circle.has_value());
        QVERIFY((QLineF{*circle, QPointF{0, 20}}.length() < 1e-12));
        const auto centerTie = projectCircularNearestSnap({0, 0}, 20, 90, 360, {0, 0});
        QVERIFY(centerTie.has_value());
        QVERIFY((QLineF{*centerTie, QPointF{0, 20}}.length() < 1e-12));
        const auto arcEndpoint = projectCircularNearestSnap({0, 0}, 20, 0, 90, {-30, 0});
        QVERIFY(arcEndpoint.has_value());
        QVERIFY((QLineF{*arcEndpoint, QPointF{0, 20}}.length() < 1e-12));
    }

    void ellipticNearestAndTangentsUseAnalyticGeometry() {
        using commands::projectEllipticNearestSnap;
        using commands::projectEllipticTangentSnap;
        const QPointF center{0, 0};
        const auto top = projectEllipticNearestSnap(center, 40, 20, {0, 30});
        const auto end = projectEllipticNearestSnap(center, 40, 20, {50, 0});
        const auto interior = projectEllipticNearestSnap(center, 40, 20, {0, 0});
        QVERIFY(top && end && interior);
        QVERIFY((QLineF{*top, QPointF{0, 20}}.length() < 1e-12));
        QVERIFY((QLineF{*end, QPointF{40, 0}}.length() < 1e-12));
        QVERIFY((QLineF{*interior, QPointF{0, 20}}.length() < 1e-12));
        const auto oblique = projectEllipticNearestSnap(center, 40, 20, {32, 22});
        QVERIFY(oblique);
        const qreal equation =
            (oblique->x() / 40) * (oblique->x() / 40) + (oblique->y() / 20) * (oblique->y() / 20);
        QVERIFY(std::abs(equation - 1.0) < 1e-12);
        const auto tall = projectEllipticNearestSnap(center, 20, 40, {0, 50});
        QVERIFY(tall);
        QVERIFY((QLineF{*tall, QPointF{0, 40}}.length() < 1e-12));
        const auto tangent = projectEllipticTangentSnap(center, 40, 20, {50, 0}, {32, 12});
        QVERIFY(tangent);
        QVERIFY((QLineF{*tangent, QPointF{32, 12}}.length() < 1e-12));
        QVERIFY(!projectEllipticTangentSnap(center, 40, 20, {20, 0}, {32, 12}));
        QVERIFY(!projectEllipticNearestSnap(center, 0, 20, {1, 2}));
        QVERIFY(!projectEllipticTangentSnap(
            center, 40, 20, {std::numeric_limits<qreal>::infinity(), 0}, {32, 12}));
        canvas::SceneDocument document;
        document.styles.append(canvas::SceneStyle{});
        canvas::PrimitiveVector ellipse;
        ellipse.id = 7;
        ellipse.kind = canvas::PrimitiveKind::Ellipse;
        ellipse.points = {{0, 100}};
        ellipse.radii = QSizeF{40, 20};
        document.primitives.append(ellipse);
        const auto compiled = canvas::RetainedSceneCompiler{}.compile(document);
        QVERIFY(compiled.succeeded());
        const auto& segments = compiled.scene->segments();
        QCOMPARE(segments.analyticRadials.size(), 1);
        QCOMPARE(segments.analyticRadials.front().radiusX, qreal{40});
        QCOMPARE(segments.analyticRadials.front().radiusY, qreal{20});
        for (qsizetype index = 0; index < segments.size(); ++index) {
            QCOMPARE(segments.exactLinear[index], quint8{0});
            QCOMPARE(segments.analyticRadialIndices[index], quint32{0});
        }
        canvas::SceneDocument partialDocument;
        partialDocument.styles.append(canvas::SceneStyle{});
        ellipse.kind = canvas::PrimitiveKind::Arc;
        ellipse.sweepDegrees = 90.0;
        partialDocument.primitives.append(ellipse);
        const auto partial = canvas::RetainedSceneCompiler{}.compile(partialDocument);
        QVERIFY(partial.succeeded());
        QCOMPARE(partial.scene->segments().analyticRadials.size(), 1);
        QCOMPARE(partial.scene->segments().analyticRadials.first().radiusX, qreal{40});
        QCOMPARE(partial.scene->segments().analyticRadials.first().radiusY, qreal{20});
        QCOMPARE(partial.scene->segments().analyticRadials.first().sweepDegrees, qreal{90});
        for (const quint32 index : partial.scene->segments().analyticRadialIndices) {
            QCOMPARE(index, quint32{0});
        }
    }

    void pointerSnapsToEllipticTangent() {
        canvas::SceneDocument document;
        document.styles.append(canvas::SceneStyle{});
        canvas::PrimitiveVector ellipse;
        ellipse.id = 7;
        ellipse.kind = canvas::PrimitiveKind::Ellipse;
        ellipse.points = {{0, 100}};
        ellipse.radii = QSizeF{40, 20};
        document.primitives.append(ellipse);
        shell::DrawingWorkspace workspace;
        workspace.resize(640, 480);
        workspace.setScene(canvas::RetainedSceneCompiler{}.compile(document).scene);
        workspace.setGridSnapEnabled(false);
        workspace.setSegmentSnapKind(commands::SnapKind::Tangent);
        QVector<commands::CanonicalEditRequest> requests;
        workspace.setCanonicalEditHandler([&](const auto& request) {
            requests.append(request);
            return true;
        });
        workspace.show();
        QCoreApplication::processEvents();
        QVERIFY(workspace.executeCommandText(QStringLiteral("l")));
        QVERIFY(workspace.executeCommandText(QStringLiteral("50,100")));
        auto* surface = workspace.interactionSurface();
        const QPoint pixel =
            workspace.precisionViewport().pixelPoint({32, 112}, surface->size()).toPoint();
        QTest::mouseMove(surface, pixel);
        QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, pixel);
        if (requests.isEmpty()) {
            QVERIFY(workspace.executeCommandText(QStringView{}));
        }
        QCOMPARE(requests.size(), 1);
        QCOMPARE(requests.first().points.size(), 2);
        QVERIFY((QLineF{requests.first().points.last(), QPointF{32, 112}}.length() < 1e-10));
    }

    void explicitModeOverridesGridAndAlignmentWithoutChangingF3() {
        commands::SnapSettings settings;
        settings.segmentKind = commands::SnapKind::Perpendicular;
        const QVector<commands::SnapCandidate> candidates{
            {1, {3, 0}, commands::SnapKind::Perpendicular, {}},
            {1, {0, 0}, commands::SnapKind::Endpoint, {}}};
        const auto resolve = [&] {
            return commands::SnapResolver{}.resolve({1, 1},
                                                    QPointF{3, 7},
                                                    commands::PrecisionViewport{},
                                                    QSizeF{400, 300},
                                                    candidates,
                                                    settings);
        };
        QCOMPARE(resolve().kind, commands::SnapKind::Perpendicular);
        settings.objectEnabled = false;
        QCOMPARE(resolve().kind, commands::SnapKind::Grid);
        settings.objectEnabled = true;
        settings.segmentKind = commands::SnapKind::None;
        QVERIFY(resolve().kind != commands::SnapKind::Perpendicular);
    }

    void tessellatedCurvesAreNeverMarkedAsStraightGeometry() {
        const auto compiled = canvas::RetainedSceneCompiler{}.compile(straightAndCurvedDocument());
        QVERIFY(compiled.succeeded());
        const auto& segments = compiled.scene->segments();
        QCOMPARE(segments.exactLinear.size(), segments.size());
        for (qsizetype index = 0; index < segments.size(); ++index) {
            QCOMPARE(segments.exactLinear[index] != 0, segments.ids[index] == 1);
            QCOMPARE(segments.analyticRadialIndices[index] == canvas::noAnalyticRadialIndex,
                     segments.ids[index] == 1);
        }
        QCOMPARE(segments.analyticRadials.size(), 1);
        QCOMPARE(segments.analyticRadials.front().id, canvas::SceneItemId{2});
        QCOMPARE(segments.analyticRadials.front().center, (QPointF{0, 100}));
        QCOMPARE(segments.analyticRadials.front().radiusX, qreal{20});
        QCOMPARE(segments.analyticRadials.front().radiusY, qreal{20});
    }

    void pointerSnapsDispatchOnlyTheCompletedCanonicalEdit() {
        for (const auto kind : {commands::SnapKind::Nearest,
                                commands::SnapKind::Perpendicular,
                                commands::SnapKind::Tangent}) {
            shell::DrawingWorkspace workspace;
            workspace.resize(640, 480);
            workspace.setScene(
                canvas::RetainedSceneCompiler{}.compile(straightAndCurvedDocument()).scene);
            workspace.setGridSnapEnabled(false);
            workspace.setSegmentSnapKind(kind);
            QVector<commands::CanonicalEditRequest> requests;
            workspace.setCanonicalEditHandler([&](const auto& request) {
                requests.append(request);
                return true;
            });
            workspace.show();
            QCoreApplication::processEvents();
            QVERIFY(workspace.executeCommandText(QStringLiteral("l")));
            const QPointF anchor =
                kind == commands::SnapKind::Tangent ? QPointF{-25, 100} : QPointF{-25, 50};
            QVERIFY(workspace.executeCommandText(
                QStringLiteral("%1,%2").arg(anchor.x()).arg(anchor.y())));
            auto* surface = workspace.interactionSurface();
            const QPointF cursor =
                kind == commands::SnapKind::Tangent ? QPointF{-16, 112} : QPointF{-24, 3};
            const QPoint pixel =
                workspace.precisionViewport().pixelPoint(cursor, surface->size()).toPoint();
            QTest::mouseMove(surface, pixel);
            QCOMPARE(requests.size(), 0);
            QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, pixel);
            if (requests.isEmpty()) {
                QVERIFY(workspace.executeCommandText(QStringView{}));
            }
            QCOMPARE(requests.size(), 1);
            QCOMPARE(requests.first().points.size(), 2);
            const QPointF expected = kind == commands::SnapKind::Tangent   ? QPointF{-16, 112}
                                     : kind == commands::SnapKind::Nearest ? QPointF{-24, 0}
                                                                           : QPointF{-25, 0};
            QVERIFY((QLineF{requests.first().points.last(), expected}.length() < 1e-10));
            QCOMPARE(workspace.dispatchedCanonicalEditCount(), quint64{1});
        }
    }

    void pointerNearestSnapUsesExactCircularGeometry() {
        shell::DrawingWorkspace workspace;
        workspace.resize(640, 480);
        workspace.setScene(
            canvas::RetainedSceneCompiler{}.compile(straightAndCurvedDocument()).scene);
        workspace.setGridSnapEnabled(false);
        workspace.setSegmentSnapKind(commands::SnapKind::Nearest);
        QVector<commands::CanonicalEditRequest> requests;
        workspace.setCanonicalEditHandler([&](const auto& request) {
            requests.append(request);
            return true;
        });
        workspace.show();
        QCoreApplication::processEvents();
        QVERIFY(workspace.executeCommandText(QStringLiteral("l")));
        QVERIFY(workspace.executeCommandText(QStringLiteral("-25,100")));
        auto* surface = workspace.interactionSurface();
        const QPoint pixel =
            workspace.precisionViewport().pixelPoint({0, 122}, surface->size()).toPoint();
        QTest::mouseMove(surface, pixel);
        QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, pixel);
        if (requests.isEmpty()) {
            QVERIFY(workspace.executeCommandText(QStringView{}));
        }
        QCOMPARE(requests.size(), 1);
        QCOMPARE(requests.first().points.size(), 2);
        QVERIFY((QLineF{requests.first().points.last(), QPointF{0, 120}}.length() < 1e-12));
    }

    void menuModesAreExclusiveAndDiscoverable() {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        QSettings settings{temporary.filePath(QStringLiteral("settings.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController controller{*qApp, themeSettings};
        shell::StudioMainWindow window{controller, settings};
        auto* standard = window.commandAction(QStringView{u"view.segment-snap-off"});
        auto* nearest = window.commandAction(QStringView{u"view.segment-snap-nearest"});
        auto* perpendicular = window.commandAction(QStringView{u"view.segment-snap-perpendicular"});
        auto* tangent = window.commandAction(QStringView{u"view.segment-snap-tangent"});
        if (!(standard && nearest && perpendicular && tangent)) {
            QFAIL("Missing one or more segment snap actions");
        }
        QVERIFY(standard->isChecked());
        nearest->trigger();
        QVERIFY(nearest->isChecked() && !standard->isChecked() && !perpendicular->isChecked() &&
                !tangent->isChecked());
        perpendicular->trigger();
        QVERIFY(perpendicular->isChecked() && !standard->isChecked() && !nearest->isChecked() &&
                !tangent->isChecked());
        tangent->trigger();
        QVERIFY(tangent->isChecked() && !standard->isChecked() && !nearest->isChecked() &&
                !perpendicular->isChecked());
        standard->trigger();
        QVERIFY(standard->isChecked() && !nearest->isChecked() && !perpendicular->isChecked());
    }
};

QTEST_MAIN(SegmentSnapTests)
#include "segment_snap_tests.moc"
