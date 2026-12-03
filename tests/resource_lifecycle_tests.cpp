// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/renderer/scene_surface.hpp"
#include "aimora/studio/shell/studio_shell.hpp"

#include <QEvent>
#include <QtTest/QTest>
#include <memory>

namespace {

[[nodiscard]] auto compileLines(quint64 generation, qsizetype count) {
    using namespace aimora::studio::canvas;
    SceneDocument document;
    document.styles.append(SceneStyle{});
    for (qsizetype index = 0; index < count; ++index) {
        PrimitiveVector line;
        line.id = generation * 10000 + static_cast<quint64>(index) + 1;
        line.kind = PrimitiveKind::Line;
        const qreal x = static_cast<qreal>(index % 50) * 3.0;
        const qreal y = static_cast<qreal>(index / 50) * 3.0;
        line.points = {{x, y}, {x + 2.0, y + 1.0}};
        document.primitives.append(line);
    }
    return RetainedSceneCompiler{}.compile(document);
}

class PaintObservation final : public QObject {
  public:
    qsizetype paints{0};

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Paint) {
            ++paints;
        }
        return QObject::eventFilter(watched, event);
    }
};

class DrawingResourceTests final : public QObject {
    Q_OBJECT

  private slots:
    void closingWorkspacesReleasesTheirFinalSnapshots() {
        for (quint64 generation = 1; generation <= 100; ++generation) {
            auto compiled = compileLines(generation, 1000);
            QVERIFY(compiled.succeeded());
            std::weak_ptr snapshot{compiled.scene};
            auto workspace = std::make_unique<aimora::studio::shell::DrawingWorkspace>();
            workspace->setScene(compiled.scene);
            compiled.scene.reset();
            QVERIFY(!snapshot.expired());
            workspace.reset();
            QVERIFY2(snapshot.expired(), "Closing a workspace retained its final scene snapshot.");
        }
    }

    void repeatedSceneReplacementRetiresSnapshotsAndKeepsWidgetCountBounded() {
        aimora::studio::shell::DrawingWorkspace workspace;
        workspace.resize(800, 600);
        workspace.show();
        auto initial = compileLines(1, 64);
        QVERIFY(initial.succeeded());
        workspace.setScene(initial.scene);
        std::weak_ptr previous{initial.scene};
        initial.scene.reset();
        QCoreApplication::processEvents();
        const qsizetype objectCount = workspace.findChildren<QObject*>().size();
        for (quint64 generation = 2; generation <= 101; ++generation) {
            auto replacement = compileLines(generation, 1000);
            QVERIFY(replacement.succeeded());
            workspace.setScene(replacement.scene);
            QVERIFY2(previous.expired(), "Replacing a scene retained its previous snapshot.");
            previous = replacement.scene;
            QCoreApplication::processEvents();
            QCOMPARE(workspace.findChildren<QObject*>().size(), objectCount);
        }
        workspace.setScene({});
        QVERIFY2(previous.expired(), "Clearing the workspace retained its last snapshot.");
        QCOMPARE(workspace.findChildren<QObject*>().size(), objectCount);
    }

    void loadedIdleWorkspaceDoesNotContinuouslyRepaint() {
        aimora::studio::shell::DrawingWorkspace workspace;
        workspace.resize(800, 600);
        auto scene = compileLines(1, 1000);
        QVERIFY(scene.succeeded());
        workspace.setScene(scene.scene);
        workspace.show();
        QTest::qWait(50);
        PaintObservation observation;
        workspace.installEventFilter(&observation);
        for (auto* widget : workspace.findChildren<QWidget*>()) {
            widget->installEventFilter(&observation);
        }
        workspace.interactionSurface()->repaint();
        QCoreApplication::processEvents();
        QVERIFY2(observation.paints > 0, "The observation did not see a requested repaint.");
        observation.paints = 0;
        QTest::qWait(200);
        QCOMPARE(observation.paints, qsizetype{0});
    }
};

} // namespace

QTEST_MAIN(DrawingResourceTests)
#include "resource_lifecycle_tests.moc"
