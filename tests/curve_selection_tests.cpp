// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/commands/drawing_interaction.hpp"
#include "aimora/studio/shell/studio_shell.hpp"

#include <QElapsedTimer>
#include <QtTest/QTest>

namespace {
using namespace aimora::studio::commands;

class CurveSelectionTests final : public QObject {
    Q_OBJECT

  private slots:
    void tessellationDoesNotMultiplyOwnerHandles() {
        SelectionModel selection;
        selection.replaceSelection({17});
        QVector<SelectionRecord> records;
        for (int index = 0; index < 1000; ++index) {
            records.append({17, QRectF{static_cast<qreal>(index), 0.0, 1.0, 1.0}});
        }
        QCOMPARE(selection.handles(records).size(), 8);
    }

    void analyticCurveGripsReplaceTessellationHandles() {
        SelectionModel selection;
        selection.replaceSelection({17});
        const QVector<QPointF> grips{{0.0, 0.0}, {20.0, 0.0}, {0.0, 10.0},
                                    {-20.0, 0.0}, {0.0, -10.0}};
        QVector<SelectionRecord> records;
        for (int index = 0; index < 1000; ++index) {
            records.append({17, QRectF{-20.0, -10.0, 40.0, 20.0}, grips});
        }
        const auto handles = selection.handles(records);
        QCOMPARE(handles.size(), grips.size());
        for (qsizetype index = 0; index < handles.size(); ++index) {
            QCOMPARE(handles[index].point, grips[index]);
            QCOMPARE(handles[index].kind, EditHandleKind::Grip);
        }
    }
    void curveCenterGripDispatchesOnlyOnRelease_data() {
        QTest::addColumn<int>("primitiveKind");
        QTest::newRow("circle") << static_cast<int>(aimora::studio::canvas::PrimitiveKind::Circle);
        QTest::newRow("ellipse")
            << static_cast<int>(aimora::studio::canvas::PrimitiveKind::Ellipse);
        QTest::newRow("arc") << static_cast<int>(aimora::studio::canvas::PrimitiveKind::Arc);
    }

    void curveCenterGripDispatchesOnlyOnRelease() {
        QFETCH(int, primitiveKind);
        namespace canvas = aimora::studio::canvas;
        canvas::SceneDocument document;
        document.generation = 1;
        document.styles.append(canvas::SceneStyle{});
        canvas::PrimitiveVector curve;
        curve.id = 17;
        curve.kind = static_cast<canvas::PrimitiveKind>(primitiveKind);
        curve.points = QVector<QPointF>{{0.0, 0.0}};
        curve.radii = QSizeF{20.0, curve.kind == canvas::PrimitiveKind::Ellipse ? 10.0 : 20.0};
        curve.sweepDegrees = curve.kind == canvas::PrimitiveKind::Arc ? 90.0 : 360.0;
        document.primitives.append(curve);
        const auto compiled = canvas::RetainedSceneCompiler{}.compile(document);
        QVERIFY(compiled.succeeded());
        aimora::studio::shell::DrawingWorkspace workspace;
        workspace.resize(800, 600);
        workspace.setScene(compiled.scene);
        workspace.setSemanticItemIds({{17, QStringLiteral("drawing.curve")}});
        workspace.setGridSnapEnabled(false);
        workspace.setObjectSnapEnabled(false);
        workspace.setCanonicalEditConfirmationRequired(false);
        QVERIFY(workspace.replaceSelectionForSemanticIds({QStringLiteral("drawing.curve")}));
        QVector<CanonicalEditRequest> requests;
        workspace.setCanonicalEditHandler([&requests](const CanonicalEditRequest& request) {
            requests.append(request);
            return true;
        });
        workspace.show();
        QCoreApplication::processEvents();
        QWidget* surface = workspace.interactionSurface();
        const QSizeF extent{surface->size()};
        const auto viewport = workspace.precisionViewport();
        const QPoint centerPixel = viewport.pixelPoint(QPointF{}, extent).toPoint();
        const QPoint destinationPixel = viewport.pixelPoint(QPointF{12.0, 6.0}, extent).toPoint();
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, centerPixel);
        QTest::mouseMove(surface, destinationPixel, 0);
        QVERIFY(requests.isEmpty());
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, destinationPixel);
        QCOMPARE(requests.size(), 1);
        QCOMPARE(requests.last().commandId, QStringLiteral("modify.move"));
        QCOMPARE(requests.last().semanticIds, QStringList{QStringLiteral("drawing.curve")});
        QCOMPARE(requests.last().points.first(), QPointF{});
        QCOMPARE(requests.last().points.last(), viewport.scenePoint(destinationPixel, extent));
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, centerPixel);
        QTest::keyClick(surface, Qt::Key_Escape);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, destinationPixel);
        QCOMPARE(requests.size(), 1);
        QVERIFY(workspace.replaceSelectionForSemanticIds({QStringLiteral("drawing.curve")}));
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, centerPixel);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, centerPixel);
        QCOMPARE(requests.size(), 1);
        QCOMPARE(workspace.selection().selectedIds(), QVector<quint64>{17});
        QTest::keyClick(surface, Qt::Key_Right);
        QCOMPARE(requests.size(), 2);
        QCOMPARE(requests.last().commandId, QStringLiteral("modify.move"));
        QCOMPARE(requests.last().semanticIds, QStringList{QStringLiteral("drawing.curve")});
        QCOMPARE(requests.last().points, (QVector<QPointF>{{0.0, 0.0}, {1.0, 0.0}}));
    }

    void pointerRepaintsReuseGripCache() {
        aimora::studio::shell::DrawingWorkspace workspace;
        workspace.resize(800, 600);
        workspace.show();
        QCoreApplication::processEvents();
        QWidget* surface = workspace.interactionSurface();
        surface->repaint();
        const quint64 initialRebuilds =
            surface->property("selectionGripRebuildCount").toULongLong();
        QVERIFY(initialRebuilds > 0);
        QElapsedTimer timer;
        timer.start();
        constexpr int pointerUpdates = 200;
        for (int index = 0; index < pointerUpdates; ++index) {
            QTest::mouseMove(surface, QPoint{100 + index % 200, 100 + index % 100}, 0);
            surface->repaint();
        }
        qInfo("Empty-selection pointer and repaint: %lld ns/update",
              static_cast<long long>(timer.nsecsElapsed() / pointerUpdates));
        QCOMPARE(surface->property("selectionGripRebuildCount").toULongLong(), initialRebuilds);
        auto& selection = const_cast<SelectionModel&>(workspace.selection());
        selection.replaceSelection({17});
        surface->repaint();
        QCOMPARE(surface->property("selectionGripRebuildCount").toULongLong(), initialRebuilds + 1);
        selection.clear();
        surface->repaint();
        QCOMPARE(surface->property("selectionGripRebuildCount").toULongLong(), initialRebuilds + 2);
        workspace.resize(900, 650);
        QCoreApplication::processEvents();
        surface->repaint();
        QVERIFY(surface->property("selectionGripRebuildCount").toULongLong() > initialRebuilds + 2);
    }

    void loadedCurvePointerUpdatesReuseGripCache() {
        namespace canvas = aimora::studio::canvas;
        canvas::SceneDocument document;
        document.generation = 1;
        document.styles.append(canvas::SceneStyle{});
        constexpr int curveCount = 1000;
        for (int index = 0; index < curveCount; ++index) {
            canvas::PrimitiveVector curve;
            curve.id = static_cast<quint64>(index + 1);
            curve.kind = canvas::PrimitiveKind::Circle;
            curve.points = {{static_cast<qreal>((index % 32) * 20),
                             static_cast<qreal>((index / 32) * 20)}};
            curve.radii = QSizeF{5.0, 5.0};
            curve.sweepDegrees = 360.0;
            document.primitives.append(curve);
        }
        const auto compiled = canvas::RetainedSceneCompiler{}.compile(document);
        QVERIFY(compiled.succeeded());
        aimora::studio::shell::DrawingWorkspace workspace;
        workspace.resize(800, 600);
        workspace.setScene(compiled.scene);
        workspace.setSemanticItemIds({{17, QStringLiteral("drawing.circle")}});
        QVERIFY(workspace.replaceSelectionForSemanticIds({QStringLiteral("drawing.circle")}));
        workspace.show();
        QCoreApplication::processEvents();
        QWidget* surface = workspace.interactionSurface();
        surface->repaint();
        const quint64 initialRebuilds =
            surface->property("selectionGripRebuildCount").toULongLong();
        QVERIFY(initialRebuilds > 0);
        QElapsedTimer timer;
        timer.start();
        constexpr int pointerUpdates = 200;
        for (int index = 0; index < pointerUpdates; ++index) {
            QTest::mouseMove(surface, QPoint{100 + index % 200, 100 + index % 100}, 0);
            surface->repaint();
        }
        qInfo("Loaded %d-circle pointer and overlay repaint: %lld ns/update", curveCount,
              static_cast<long long>(timer.nsecsElapsed() / pointerUpdates));
        QCOMPARE(surface->property("selectionGripRebuildCount").toULongLong(), initialRebuilds);
    }

    void canvasKeysDispatchMoveAndErase() {
        aimora::studio::shell::DrawingWorkspace workspace;
        workspace.setGridSnapEnabled(false);
        workspace.setCanonicalEditConfirmationRequired(false);
        auto& selection = const_cast<SelectionModel&>(workspace.selection());
        selection.replaceSelection({17});
        QVector<CanonicalEditRequest> requests;
        workspace.setCanonicalEditHandler([&requests](const CanonicalEditRequest& request) {
            requests.append(request);
            return true;
        });
        QTest::keyClick(workspace.interactionSurface(), Qt::Key_Right);
        QCOMPARE(requests.size(), 1);
        QCOMPARE(requests.last().commandId, QStringLiteral("modify.move"));
        QCOMPARE(requests.last().points, (QVector<QPointF>{{0.0, 0.0}, {1.0, 0.0}}));
        QCOMPARE(requests.last().selectedItemIds, QVector<quint64>{17});
        QTest::keyClick(workspace.interactionSurface(), Qt::Key_Up, Qt::ShiftModifier);
        QCOMPARE(requests.size(), 2);
        QCOMPARE(requests.last().points, (QVector<QPointF>{{0.0, 0.0}, {0.0, -10.0}}));
        QTest::keyClick(workspace.interactionSurface(), Qt::Key_Delete);
        QCOMPARE(requests.size(), 3);
        QCOMPARE(requests.last().commandId, QStringLiteral("modify.erase"));
        QCOMPARE(requests.last().selectedItemIds, QVector<quint64>{17});
    }

    void pendingCanvasEditPreventsCompetingKeyDispatch() {
        aimora::studio::shell::DrawingWorkspace workspace;
        workspace.setGridSnapEnabled(false);
        workspace.setCanonicalEditConfirmationRequired(true);
        auto& selection = const_cast<SelectionModel&>(workspace.selection());
        selection.replaceSelection({17});
        qsizetype requestCount = 0;
        workspace.setCanonicalEditHandler([&requestCount](const CanonicalEditRequest&) {
            ++requestCount;
            return true;
        });
        QTest::keyClick(workspace.interactionSurface(), Qt::Key_Right);
        QCOMPARE(requestCount, 1);
        QTest::keyClick(workspace.interactionSurface(), Qt::Key_Left);
        QTest::keyClick(workspace.interactionSurface(), Qt::Key_Delete);
        QCOMPARE(requestCount, 1);
        workspace.resolveCanonicalEdit(true);
        QTest::keyClick(workspace.interactionSurface(), Qt::Key_Delete);
        QCOMPARE(requestCount, 2);
    }
};
} // namespace

QTEST_MAIN(CurveSelectionTests)
#include "curve_selection_tests.moc"
