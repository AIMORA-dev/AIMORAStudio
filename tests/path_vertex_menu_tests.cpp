// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/shell/studio_shell.hpp"

#include <QApplication>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QTimer>
#include <QtTest/QTest>

namespace aimora::studio::shell {
namespace {
void sendPopupKey(QMenu& menu, Qt::Key key) {
    QKeyEvent press{QEvent::KeyPress, key, Qt::NoModifier};
    QApplication::sendEvent(&menu, &press);
    QKeyEvent release{QEvent::KeyRelease, key, Qt::NoModifier};
    QApplication::sendEvent(&menu, &release);
}

std::shared_ptr<const canvas::RetainedScene> pathScene(const QVector<QPointF>& points) {
    canvas::SceneDocument document;
    document.styles.append(canvas::SceneStyle{});
    canvas::PrimitiveVector path;
    path.id = 1;
    path.kind = canvas::PrimitiveKind::Polyline;
    path.points = points;
    document.primitives.append(path);
    return canvas::RetainedSceneCompiler{}.compile(document).scene;
}
} // namespace

class PathVertexMenuTests final : public QObject {
    Q_OBJECT

  private slots:
    void shiftMidpointDragMovesOneSegmentInOneReleaseTransaction() {
        DrawingWorkspace workspace;
        workspace.resize(400, 300);
        workspace.setScene(pathScene({{-60, -40}, {0, -40}, {0, 40}, {60, 40}}));
        workspace.setGridSnapEnabled(false);
        workspace.setObjectSnapEnabled(false);
        QVector<commands::CanonicalEditRequest> requests;
        workspace.setCanonicalEditHandler([&](const auto& request) {
            requests.append(request);
            return true;
        });
        workspace.show();
        QApplication::processEvents();
        QVERIFY(workspace.selectAllDrawingItems());
        auto* surface = workspace.interactionSurface();
        const QPoint center{surface->width() / 2, surface->height() / 2};
        QTest::mousePress(surface, Qt::LeftButton, Qt::ShiftModifier, center);
        QTest::mouseMove(surface, center + QPoint{20, 0});
        QCOMPARE(requests.size(), qsizetype{0});
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::ShiftModifier, center + QPoint{20, 0});
        QCOMPARE(requests.size(), qsizetype{1});
        QCOMPARE(requests.first().commandId, QStringLiteral("modify.move"));
        QCOMPARE(requests.first().attributes.value(QStringLiteral("path_segment_move_index")),
                 QJsonValue{QStringLiteral("2")});
        QCOMPARE(requests.first().selectedItemIds, QVector<quint64>{1});
    }

    void minimumClosedRouteDoesNotOfferInvalidVertexRemoval() {
        DrawingWorkspace workspace;
        workspace.resize(400, 300);
        workspace.setScene(pathScene({{-40.0, 0.0}, {0.0, 0.0}, {40.0, 20.0}, {-40.0, 0.0}}));
        int requests = 0;
        workspace.setCanonicalEditHandler([&](const auto&) {
            ++requests;
            return true;
        });
        workspace.show();
        QApplication::processEvents();
        auto* surface = workspace.interactionSurface();
        const QPoint center{surface->width() / 2, surface->height() / 2};
        bool menuSeen = false;
        bool removalOffered = false;
        QTimer::singleShot(0, &workspace, [&] {
            if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
                menuSeen = true;
                for (auto* action : menu->actions()) {
                    removalOffered |= action->text() == QStringLiteral("Remove Route Vertex");
                }
                menu->close();
            }
        });
        QContextMenuEvent context{QContextMenuEvent::Mouse, center, surface->mapToGlobal(center)};
        QApplication::sendEvent(surface, &context);
        QVERIFY(menuSeen);
        QVERIFY(!removalOffered);
        QCOMPARE(requests, 0);
    }

    void nearestSelectedVertexWinsOverLowerObjectIdentity() {
        canvas::SceneDocument document;
        document.styles.append(canvas::SceneStyle{});
        for (const quint64 id : {quint64{1}, quint64{2}}) {
            canvas::PrimitiveVector path;
            path.id = id;
            path.kind = canvas::PrimitiveKind::Polyline;
            const qreal x = id == 1 ? 6.0 : 0.0;
            path.points = {{-40.0, -20.0}, {x, 0.0}, {40.0, 20.0}};
            document.primitives.append(path);
        }
        DrawingWorkspace workspace;
        workspace.resize(400, 300);
        workspace.setScene(canvas::RetainedSceneCompiler{}.compile(document).scene);
        QVector<commands::CanonicalEditRequest> requests;
        workspace.setCanonicalEditHandler([&](const auto& request) {
            requests.append(request);
            return true;
        });
        workspace.show();
        QApplication::processEvents();
        QVERIFY(workspace.selectAllDrawingItems());
        auto* surface = workspace.interactionSurface();
        const QPoint center{surface->width() / 2, surface->height() / 2};
        QTimer::singleShot(0, &workspace, [] {
            if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
                sendPopupKey(*menu, Qt::Key_Return);
            }
        });
        QContextMenuEvent context{QContextMenuEvent::Mouse, center, surface->mapToGlobal(center)};
        QApplication::sendEvent(surface, &context);
        QCOMPARE(requests.size(), qsizetype{1});
        QCOMPARE(requests.first().selectedItemIds, QVector<quint64>{2});
        QCOMPARE(requests.first().points, QVector<QPointF>({{0.0, 0.0}, {0.0, 0.0}}));
    }

    void contextInsertionStartsALocalPreviewBeforeOneCommit() {
        DrawingWorkspace workspace;
        workspace.resize(400, 300);
        workspace.setScene(pathScene({{-80.0, 0.0}, {80.0, 0.0}}));
        workspace.setGridSnapEnabled(false);
        workspace.setObjectSnapEnabled(false);
        QVector<commands::CanonicalEditRequest> requests;
        workspace.setCanonicalEditHandler([&](const auto& request) {
            requests.append(request);
            return true;
        });
        workspace.show();
        QApplication::processEvents();
        auto* surface = workspace.interactionSurface();
        const QPoint center{surface->width() / 2, surface->height() / 2};
        bool insertionSeen = false;
        QTimer::singleShot(0, &workspace, [&] {
            if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
                for (auto* action : menu->actions()) {
                    if (action->text() == QStringLiteral("Insert Route Vertex")) {
                        insertionSeen = true;
                        action->trigger();
                        menu->close();
                        return;
                    }
                }
                menu->close();
            }
        });
        const QPoint origin = center + QPoint{23, 0};
        QContextMenuEvent context{QContextMenuEvent::Mouse, origin, surface->mapToGlobal(origin)};
        QApplication::sendEvent(surface, &context);
        QVERIFY(insertionSeen);
        QCOMPARE(requests.size(), qsizetype{0});
        QTest::mouseMove(surface, center + QPoint{23, 20});
        QCOMPARE(requests.size(), qsizetype{0});
        QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, center + QPoint{23, 20});
        QCOMPARE(requests.size(), qsizetype{1});
        QCOMPARE(requests.first().attributes.value(QStringLiteral("path_segment_index")),
                 QJsonValue{QStringLiteral("1")});
        QCOMPARE(requests.first().selectedItemIds, QVector<quint64>{1});
    }

    void multipleObjectsOfferGroupingAndMoveTogether() {
        canvas::SceneDocument document;
        document.styles.append(canvas::SceneStyle{});
        for (const quint64 id : {quint64{1}, quint64{2}}) {
            canvas::PrimitiveVector line;
            line.id = id;
            const qreal y = id == 1 ? -30.0 : 30.0;
            line.points = {{-80.0, y}, {80.0, y}};
            document.primitives.append(line);
        }
        DrawingWorkspace workspace;
        workspace.resize(400, 300);
        workspace.setScene(canvas::RetainedSceneCompiler{}.compile(document).scene);
        workspace.setGridSnapEnabled(false);
        workspace.setObjectSnapEnabled(false);
        QVector<commands::CanonicalEditRequest> requests;
        workspace.setCanonicalEditHandler([&](const auto& request) {
            requests.append(request);
            return true;
        });
        QString command;
        workspace.setCommandInputHandler([&](const QString& input) { command = input; });
        workspace.show();
        QApplication::processEvents();
        QVERIFY(workspace.selectAllDrawingItems());
        auto* surface = workspace.interactionSurface();
        const QPoint center{surface->width() / 2, surface->height() / 2};
        QTimer::singleShot(0, &workspace, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (menu == nullptr) {
                return;
            }
            for (auto* action : menu->actions()) {
                if (action->text() == QStringLiteral("Group Selected Objects")) {
                    action->trigger();
                    menu->close();
                    return;
                }
            }
            menu->close();
        });
        QContextMenuEvent context{QContextMenuEvent::Mouse, center, surface->mapToGlobal(center)};
        QApplication::sendEvent(surface, &context);
        QCOMPARE(command, QStringLiteral("group.create"));
        QCOMPARE(workspace.selection().size(), qsizetype{2});
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, center + QPoint{20, -30});
        QTest::mouseMove(surface, center + QPoint{35, -45});
        QCOMPARE(requests.size(), qsizetype{0});
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, center + QPoint{35, -45});
        QCOMPARE(requests.size(), qsizetype{1});
        QCOMPARE(requests.first().selectedItemIds, QVector<quint64>({1, 2}));
        QCOMPARE(requests.first().commandId, QStringLiteral("modify.move"));
    }

    void contextMenuDispatchesOneExplicitTransaction() {
        DrawingWorkspace workspace;
        workspace.resize(400, 300);
        workspace.setScene(pathScene({{-40.0, 0.0}, {0.0, 0.0}, {40.0, 20.0}}));
        QVector<commands::CanonicalEditRequest> requests;
        workspace.setCanonicalEditHandler([&](const commands::CanonicalEditRequest& request) {
            requests.append(request);
            return true;
        });
        workspace.show();
        QApplication::processEvents();
        auto* surface = workspace.interactionSurface();
        QVERIFY(surface != nullptr);
        const QPoint center{surface->width() / 2, surface->height() / 2};
        bool menuSeen = false;
        QTimer::singleShot(0, &workspace, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (menu != nullptr) {
                menuSeen = true;
                sendPopupKey(*menu, Qt::Key_Return);
            }
        });
        QContextMenuEvent context{QContextMenuEvent::Mouse, center, surface->mapToGlobal(center)};
        QApplication::sendEvent(surface, &context);
        QVERIFY(menuSeen);
        QCOMPARE(requests.size(), qsizetype{1});
        QCOMPARE(requests.first().commandId, QStringLiteral("modify.move"));
        QCOMPARE(requests.first().selectedItemIds, QVector<quint64>{1});
        QCOMPARE(requests.first().attributes.value(QStringLiteral("path_vertex_remove_index")),
                 QJsonValue{QStringLiteral("2")});
        QCOMPARE(requests.first().points, QVector<QPointF>({{0.0, 0.0}, {0.0, 0.0}}));
    }

    void escapeLeavesSceneAndTransactionsUntouched() {
        DrawingWorkspace workspace;
        workspace.resize(400, 300);
        const auto scene = pathScene({{-40.0, 0.0}, {0.0, 0.0}, {40.0, 20.0}});
        workspace.setScene(scene);
        int requests = 0;
        workspace.setCanonicalEditHandler([&](const commands::CanonicalEditRequest&) {
            ++requests;
            return true;
        });
        workspace.show();
        QApplication::processEvents();
        auto* surface = workspace.interactionSurface();
        const QPoint center{surface->width() / 2, surface->height() / 2};
        QTimer::singleShot(0, &workspace, [] {
            if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
                sendPopupKey(*menu, Qt::Key_Escape);
            }
        });
        QContextMenuEvent context{QContextMenuEvent::Mouse, center, surface->mapToGlobal(center)};
        QApplication::sendEvent(surface, &context);
        QCOMPARE(requests, 0);
        QCOMPARE(workspace.sceneSurface()->scene(), scene);
    }

    void invalidVerticesAndMinimumClosedRoutesAreRejectedLocally() {
        DrawingWorkspace workspace;
        workspace.setScene(pathScene({{-40.0, 0.0}, {0.0, 0.0}, {40.0, 20.0}}));
        int requests = 0;
        workspace.setCanonicalEditHandler([&](const commands::CanonicalEditRequest&) {
            ++requests;
            return true;
        });
        for (const int index : {0, 1, 3, 4}) {
            QVERIFY(!workspace.requestPathVertexRemoval(1, index));
        }
        QVERIFY(!workspace.requestPathVertexRemoval(99, 2));
        workspace.setScene(pathScene({{-40.0, 0.0}, {0.0, 0.0}, {40.0, 20.0}, {-40.0, 0.0}}));
        QVERIFY(!workspace.requestPathVertexRemoval(1, 2));
        workspace.setScene(pathScene({{-40.0, 0.0}, {0.0, 0.0}, {-40.0, 0.0}, {40.0, 20.0}}));
        QVERIFY(!workspace.requestPathVertexRemoval(1, 2));
        QCOMPARE(requests, 0);
    }

    void blockMemberGripsDoNotBecomeIndependentPathEdits() {
        DrawingWorkspace workspace;
        workspace.setScene(pathScene({{-40.0, 0.0}, {0.0, 0.0}, {40.0, 20.0}}));
        workspace.setSemanticMemberIds({{1, QStringLiteral("block.member")}});
        QVERIFY(!workspace.requestPathVertexRemoval(1, 2));
    }
};
} // namespace aimora::studio::shell

QTEST_MAIN(aimora::studio::shell::PathVertexMenuTests)
#include "path_vertex_menu_tests.moc"
