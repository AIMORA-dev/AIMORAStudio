// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/canvas/retained_scene.hpp"
#include "aimora/studio/shell/studio_shell.hpp"

#include <QApplication>
#include <QImage>
#include <QKeyEvent>
#include <QtTest/QTest>

namespace aimora::studio::shell {
class RadialGripTests final : public QObject {
    Q_OBJECT

  private slots:
    void affineAxisDraggingDispatchesOnlyAtRelease_data() {
        QTest::addColumn<int>("axis");
        QTest::newRow("first-positive") << 1;
        QTest::newRow("second-positive") << 2;
        QTest::newRow("first-negative") << -1;
        QTest::newRow("second-negative") << -2;
    }

    void affineAxisDraggingDispatchesOnlyAtRelease() {
        QFETCH(int, axis);
        canvas::SceneDocument document;
        document.styles.append(canvas::SceneStyle{});
        canvas::PrimitiveVector ellipse;
        ellipse.id = 43;
        ellipse.kind = canvas::PrimitiveKind::Ellipse;
        ellipse.points = QVector<QPointF>{QPointF{}};
        ellipse.radii = QSizeF{1.0, 1.0};
        canvas::SymbolGeometrySource geometry;
        geometry.key = 43;
        geometry.detail.append(ellipse);
        geometry.compact.append(ellipse);
        document.symbolGeometries.append(geometry);
        canvas::SymbolInstanceSource instance;
        instance.id = 43;
        instance.geometryKey = 43;
        instance.transform = QTransform{20.0, 15.0, -10.0, 10.0, 0.0, 0.0};
        document.symbolInstances.append(instance);
        const auto compiled = canvas::RetainedSceneCompiler{}.compile(document);
        QVERIFY(compiled.succeeded());
        DrawingWorkspace workspace;
        workspace.resize(400, 300);
        workspace.setScene(compiled.scene);
        workspace.setObjectSnapEnabled(false);
        workspace.setGridSnapEnabled(false);
        workspace.setOrthoEnabled(false);
        workspace.setPolarEnabled(false);
        QVector<commands::CanonicalEditRequest> requests;
        workspace.setCanonicalEditHandler([&](const commands::CanonicalEditRequest& request) {
            requests.append(request);
            return true;
        });
        workspace.show();
        QApplication::processEvents();
        QVERIFY(workspace.selectAllDrawingItems());
        auto* surface = workspace.interactionSurface();
        const QPoint center{surface->width() / 2, surface->height() / 2};
        const int sign = axis < 0 ? -1 : 1;
        const QPoint offset = (std::abs(axis) == 1 ? QPoint{20, 15} : QPoint{-10, 10}) * sign;
        const QPoint grip = center + offset;
        const QPoint destination = center + offset * 2;
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, grip);
        const QImage initial = surface->grab().toImage();
        QTest::mouseMove(surface, destination);
        QVERIFY(requests.isEmpty());
        QVERIFY(surface->grab().toImage() != initial);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, destination);
        QCOMPARE(requests.size(), 1);
        QCOMPARE(requests.first().commandId, QStringLiteral("modify.move"));
        QCOMPARE(requests.first().selectedItemIds, QVector<quint64>{43});
        QCOMPARE(requests.first().attributes.value(QStringLiteral("ellipse_axis_index")).toString(),
                 QString::number(axis));
        QCOMPARE(requests.first().points.last(), QPointF{offset * 2});
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, grip);
        QTest::mouseMove(surface, destination);
        QKeyEvent cancel{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
        QApplication::sendEvent(surface, &cancel);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, destination);
        QCOMPARE(requests.size(), 1);
    }

    void radiusDraggingDispatchesOnlyAtRelease_data() {
        QTest::addColumn<bool>("circle");
        QTest::addColumn<bool>("vertical");
        QTest::newRow("circle-horizontal") << true << false;
        QTest::newRow("circle-vertical") << true << true;
        QTest::newRow("ellipse-horizontal") << false << false;
        QTest::newRow("ellipse-vertical") << false << true;
    }

    void radiusDraggingDispatchesOnlyAtRelease() {
        QFETCH(bool, circle);
        QFETCH(bool, vertical);
        canvas::SceneDocument document;
        document.styles.append(canvas::SceneStyle{});
        canvas::PrimitiveVector primitive;
        primitive.id = 42;
        primitive.kind = circle ? canvas::PrimitiveKind::Circle : canvas::PrimitiveKind::Ellipse;
        primitive.points = QVector<QPointF>{QPointF{}};
        primitive.radii = QSizeF{20.0, circle ? 20.0 : 10.0};
        document.primitives.append(primitive);
        const auto compiled = canvas::RetainedSceneCompiler{}.compile(document);
        QVERIFY(compiled.succeeded());
        DrawingWorkspace workspace;
        workspace.resize(400, 300);
        workspace.setScene(compiled.scene);
        workspace.setObjectSnapEnabled(false);
        workspace.setGridSnapEnabled(false);
        workspace.setOrthoEnabled(false);
        workspace.setPolarEnabled(false);
        QVector<commands::CanonicalEditRequest> requests;
        workspace.setCanonicalEditHandler([&](const commands::CanonicalEditRequest& request) {
            requests.append(request);
            return true;
        });
        workspace.show();
        QApplication::processEvents();
        QVERIFY(workspace.selectAllDrawingItems());
        auto* surface = workspace.interactionSurface();
        const QPoint center{surface->width() / 2, surface->height() / 2};
        const int radius = vertical ? (circle ? 20 : 10) : 20;
        const QPoint grip = center + (vertical ? QPoint{0, radius} : QPoint{radius, 0});
        const QPoint destination =
            center + (vertical ? QPoint{0, radius * 2} : QPoint{radius * 2, 0});
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, grip);
        const QImage initialPreview = surface->grab().toImage();
        QTest::mouseMove(surface, destination);
        QVERIFY(requests.isEmpty());
        const QImage expandedPreview = surface->grab().toImage();
        QVERIFY(!initialPreview.isNull());
        QCOMPARE(expandedPreview.size(), initialPreview.size());
        QCOMPARE(expandedPreview.devicePixelRatio(), initialPreview.devicePixelRatio());
        const QPoint opposite =
            center + (vertical ? QPoint{0, -radius * 2} : QPoint{-radius * 2, 0});
        bool previewChanged = false;
        const qreal ratio = initialPreview.devicePixelRatio();
        const QPoint physicalOpposite{qRound(opposite.x() * ratio), qRound(opposite.y() * ratio)};
        const int patchRadius = qMax(1, qRound(3.0 * ratio));
        QVERIFY(initialPreview.rect().contains(
            QRect{physicalOpposite - QPoint{patchRadius, patchRadius},
                  QSize{2 * patchRadius + 1, 2 * patchRadius + 1}}));
        for (int y = physicalOpposite.y() - patchRadius; y <= physicalOpposite.y() + patchRadius;
             ++y) {
            for (int x = physicalOpposite.x() - patchRadius;
                 x <= physicalOpposite.x() + patchRadius;
                 ++x) {
                previewChanged =
                    previewChanged || initialPreview.pixel(x, y) != expandedPreview.pixel(x, y);
            }
        }
        QVERIFY2(previewChanged,
                 "The local expanded curve preview did not appear away from the pointer.");
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, destination);
        QCOMPARE(requests.size(), 1);
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, grip);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, grip);
        QCOMPARE(requests.size(), 1);
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, grip);
        QTest::mouseMove(surface, center);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, center);
        QCOMPARE(requests.size(), 1);
        const QPoint unchangedRadius =
            circle ? center - (grip - center) : grip + (vertical ? QPoint{20, 0} : QPoint{0, 20});
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, grip);
        QTest::mouseMove(surface, unchangedRadius);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, unchangedRadius);
        QCOMPARE(requests.size(), 1);
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, grip);
        QTest::mouseMove(surface, destination);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, destination);
        QCOMPARE(requests.size(), 2);
        const auto& request = requests.first();
        QCOMPARE(request.commandId, QStringLiteral("modify.scale"));
        QCOMPARE(request.selectedItemIds, QVector<quint64>{42});
        QCOMPARE(request.points, QVector<QPointF>{QPointF{}});
        if (circle) {
            QCOMPARE(request.attributes.value(QStringLiteral("factor")).toString(),
                     QStringLiteral("2"));
        } else {
            QCOMPARE(request.attributes.value(QStringLiteral("factor_x")).toString(),
                     vertical ? QStringLiteral("1") : QStringLiteral("2"));
            QCOMPARE(request.attributes.value(QStringLiteral("factor_y")).toString(),
                     vertical ? QStringLiteral("2") : QStringLiteral("1"));
        }
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, grip);
        QTest::mouseMove(surface, destination);
        QKeyEvent cancel{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
        QApplication::sendEvent(surface, &cancel);
        const QImage cancelledPreview = surface->grab().toImage();
        QCOMPARE(cancelledPreview.size(), initialPreview.size());
        QCOMPARE(cancelledPreview.devicePixelRatio(), ratio);
        for (int y = physicalOpposite.y() - patchRadius; y <= physicalOpposite.y() + patchRadius;
             ++y) {
            for (int x = physicalOpposite.x() - patchRadius;
                 x <= physicalOpposite.x() + patchRadius;
                 ++x) {
                QCOMPARE(cancelledPreview.pixel(x, y), initialPreview.pixel(x, y));
            }
        }
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, destination);
        QCOMPARE(requests.size(), 2);
    }
};
} // namespace aimora::studio::shell

QTEST_MAIN(aimora::studio::shell::RadialGripTests)
#include "radial_grip_tests.moc"
