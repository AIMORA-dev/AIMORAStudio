// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/canvas/painter_scene_renderer.hpp"
#include "aimora/studio/canvas/retained_scene.hpp"
#include "aimora/studio/renderer/scene_surface.hpp"

#include <QApplication>
#include <QElapsedTimer>
#include <QtTest>

namespace {

[[nodiscard]] std::shared_ptr<const aimora::studio::canvas::RetainedScene> makeScene() {
    using namespace aimora::studio::canvas;

    PrimitiveVector line;
    line.id = 17;
    line.kind = PrimitiveKind::Line;
    line.points = {{-60.0, 0.0}, {60.0, 0.0}};

    SceneTextSource text;
    text.id = 18;
    text.text = QStringLiteral("BUS A");
    text.position = QPointF{-20.0, -18.0};
    text.bounds = QRectF{-24.0, -30.0, 48.0, 18.0};

    SceneDocument document;
    document.generation = 73;
    document.styles.append(SceneStyle{});
    document.primitives.append(line);
    document.texts.append(text);
    document.page = ScenePageSource{19, QRectF{-100.0, -80.0, 200.0, 160.0}, Qt::white};
    return RetainedSceneCompiler{}.compile(document).scene;
}

} // namespace

class RendererTests final : public QObject {
    Q_OBJECT

  private slots:
    void softwareSurfaceRendersAndHitTestsRetainedScene();
    void redrawRemainsEventDrivenWhenStateIsIdle();
    void overlayRepaintsReuseBoundedSceneBacking();
    void loadedDrawingRepaintsReuseGeometry();
    void sceneReplacementReleasesPriorSnapshots();
    void automaticBackendFallsBackForOffscreenRendering();
    void acceleratedSurfaceRendersOnNativeWindow();
    void acceleratedOrthogonalPathsKeepContinuousCorners();
    void acceleratedOrthogonalPathsKeepContinuousCorners_data();
    void patternedCurvesPreserveDashPhaseAndOverlayParity();
    void orthogonalPathHasSharpContinuousJoin();
    void transientPathFilteringPreservesSceneAndReusesBacking();
};

void RendererTests::transientPathFilteringPreservesSceneAndReusesBacking() {
    using aimora::studio::renderer::RendererBackend;
    using aimora::studio::renderer::SceneSurface;
    const auto scene = makeScene();
    SceneSurface surface{RendererBackend::SoftwarePainter};
    surface.resize(320, 240);
    auto palette = surface.renderPalette();
    palette.gridVisible = false;
    surface.setRenderPalette(palette);
    surface.setScene(scene);
    surface.show();
    QCoreApplication::processEvents();
    const auto original = surface.renderReferenceImage(QSize{320, 240});
    QVERIFY(original.pixelColor(160, 120).lightness() < 128);
    surface.setHiddenDrawingOwners({17});
    QCoreApplication::processEvents();
    const auto hidden = surface.renderReferenceImage(QSize{320, 240});
    QVERIFY(hidden.pixelColor(160, 120).lightness() > 224);
    QCOMPARE(surface.scene(), scene);
    QVERIFY(surface.hitTest(QPointF{160, 120}, 3.0).contains(17));
    QCOMPARE(hidden.copy(QRect{130, 75, 60, 35}), original.copy(QRect{130, 75, 60, 35}));
    const auto rebuilds = surface.statistics().softwareSceneRebuilds;
    const auto requests = surface.statistics().requestedFrames;
    for (int index = 0; index < 100; ++index) {
        surface.setHiddenDrawingOwners({17});
        QCoreApplication::processEvents();
    }
    QCOMPARE(surface.statistics().softwareSceneRebuilds, rebuilds);
    QCOMPARE(surface.statistics().requestedFrames, requests);
    surface.setHiddenDrawingOwners({});
    QCoreApplication::processEvents();
    QCOMPARE(surface.renderReferenceImage(QSize{320, 240}), original);
}

void RendererTests::orthogonalPathHasSharpContinuousJoin() {
    using namespace aimora::studio::canvas;
    using aimora::studio::renderer::RendererBackend;
    using aimora::studio::renderer::SceneSurface;
    PrimitiveVector path;
    path.id = 21;
    path.kind = PrimitiveKind::Polyline;
    path.points = {{-40, -40}, {40, -40}, {40, 40}};
    SceneStyle stroke;
    stroke.stroke = Qt::black;
    stroke.strokeWidth = 20.0;
    SceneDocument document;
    document.styles.append(stroke);
    document.primitives.append(path);
    const auto compiled = RetainedSceneCompiler{}.compile(document);
    QVERIFY(compiled.succeeded());
    SceneSurface surface{RendererBackend::SoftwarePainter};
    auto palette = surface.renderPalette();
    palette.canvas = Qt::white;
    palette.gridVisible = false;
    surface.setRenderPalette(palette);
    surface.setScene(compiled.scene);
    const QImage image = surface.renderReferenceImage(QSize{160, 160}, 1.0);
    QVERIFY(!image.isNull());
    // Both halves of the outer corner must be filled, not just the outer tip.
    QVERIFY(image.pixelColor(127, 33).lightness() < 32);
    QVERIFY(image.pixelColor(123, 37).lightness() < 32);
    QVERIFY(image.pixelColor(132, 28).lightness() > 224);
}

void RendererTests::acceleratedOrthogonalPathsKeepContinuousCorners_data() {
    QTest::addColumn<bool>("closed");
    QTest::addColumn<bool>("separateObjects");
    QTest::newRow("open-route") << false << false;
    QTest::newRow("closed-route") << true << false;
    QTest::newRow("separate-touching-objects") << false << true;
}

void RendererTests::acceleratedOrthogonalPathsKeepContinuousCorners() {
    using namespace aimora::studio::canvas;
    using aimora::studio::renderer::RendererBackend;
    using aimora::studio::renderer::SceneSurface;
    if (QApplication::platformName() == QStringLiteral("offscreen")) {
        QSKIP("GPU corner checks require a native window.");
    }
    QFETCH(bool, closed);
    QFETCH(bool, separateObjects);
    PrimitiveVector path;
    path.id = 21;
    path.kind = PrimitiveKind::Polyline;
    path.points = {{-40, -40}, {40, -40}, {40, 40}};
    if (closed) {
        path.points.append({-40, 40});
        path.points.append(path.points.first());
    }
    SceneStyle stroke;
    stroke.stroke = Qt::black;
    stroke.strokeWidth = 20.0;
    SceneDocument document;
    document.styles.append(stroke);
    if (separateObjects) {
        PrimitiveVector independent;
        independent.id = 22;
        independent.kind = PrimitiveKind::Line;
        independent.points = {path.points[1], path.points[2]};
        document.primitives.append(independent);
        path.kind = PrimitiveKind::Line;
        path.points.removeLast();
    }
    document.primitives.append(path);
    const auto compiled = RetainedSceneCompiler{}.compile(document);
    QVERIFY(compiled.succeeded());
    SceneSurface surface{RendererBackend::AcceleratedRhi};
    surface.resize(160, 160);
    auto palette = surface.renderPalette();
    palette.canvas = Qt::white;
    palette.gridVisible = false;
    surface.setRenderPalette(palette);
    surface.setScene(compiled.scene);
    surface.show();
    QVERIFY(QTest::qWaitForWindowExposed(&surface));
    QTRY_VERIFY_WITH_TIMEOUT(surface.statistics().renderedFrames > 0, 15000);
    QCOMPARE(surface.backend(), RendererBackend::AcceleratedRhi);
    QVERIFY(surface.statistics().gpuVertexBytes > 0);
    const auto image = surface.grab().toImage().scaled(surface.size());
    QVERIFY(!image.isNull());
    SceneSurface reference{RendererBackend::SoftwarePainter};
    reference.setRenderPalette(palette);
    reference.setScene(compiled.scene);
    const auto software = reference.renderReferenceImage(surface.size());
    if (separateObjects) {
        QVERIFY(image.pixelColor(127, 33).lightness() > 224);
        QVERIFY(image.pixelColor(123, 37).lightness() > 224);
        QVERIFY(software.pixelColor(127, 33).lightness() > 224);
        QVERIFY(software.pixelColor(123, 37).lightness() > 224);
    } else {
        QVERIFY(image.pixelColor(127, 33).lightness() < 32);
        QVERIFY(image.pixelColor(123, 37).lightness() < 32);
        QVERIFY(software.pixelColor(127, 33).lightness() < 32);
        QVERIFY(software.pixelColor(123, 37).lightness() < 32);
    }
    QVERIFY(image.pixelColor(132, 28).lightness() > 224);
    if (closed) {
        QVERIFY(software.pixelColor(33, 33).lightness() < 32);
        QVERIFY(software.pixelColor(37, 37).lightness() < 32);
        QVERIFY(image.pixelColor(33, 33).lightness() < 32);
        QVERIFY(image.pixelColor(37, 37).lightness() < 32);
    }
}

void RendererTests::softwareSurfaceRendersAndHitTestsRetainedScene() {
    using aimora::studio::renderer::RendererBackend;
    using aimora::studio::renderer::SceneSurface;

    const auto scene = makeScene();
    QVERIFY(scene != nullptr);
    SceneSurface surface{RendererBackend::SoftwarePainter};
    surface.resize(640, 360);
    surface.setScene(scene);
    surface.show();
    QCoreApplication::processEvents();

    QCOMPARE(static_cast<int>(surface.backend()),
             static_cast<int>(RendererBackend::SoftwarePainter));
    QCOMPARE(surface.statistics().sceneGeneration, quint64{73});
    QVERIFY(surface.statistics().renderedFrames > 0);
    const QImage image = surface.renderReferenceImage(QSize{640, 360}, 2.0);
    QVERIFY(!image.isNull());
    QVERIFY(surface.hitTest(QPointF{320.0, 180.0}, 3.0).contains(17));
}

void RendererTests::redrawRemainsEventDrivenWhenStateIsIdle() {
    using aimora::studio::renderer::RendererBackend;
    using aimora::studio::renderer::SceneSurface;

    SceneSurface surface{RendererBackend::SoftwarePainter};
    surface.resize(320, 240);
    surface.setScene(makeScene());
    surface.show();
    QCoreApplication::processEvents();
    const quint64 requestedFrames = surface.statistics().requestedFrames;
    const quint64 renderedFrames = surface.statistics().renderedFrames;

    for (int iteration = 0; iteration < 5; ++iteration) {
        QCoreApplication::processEvents();
    }

    QCOMPARE(surface.statistics().requestedFrames, requestedFrames);
    QCOMPARE(surface.statistics().renderedFrames, renderedFrames);
}

void RendererTests::overlayRepaintsReuseBoundedSceneBacking() {
    using aimora::studio::renderer::RendererBackend;
    using aimora::studio::renderer::SceneSurface;

    SceneSurface surface{RendererBackend::SoftwarePainter};
    surface.resize(640, 360);
    surface.setScene(makeScene());
    surface.show();
    QCoreApplication::processEvents();
    QWidget* backing = nullptr;
    for (QWidget* child : surface.findChildren<QWidget*>()) {
        if (child->property("sceneBackingRebuildCount").isValid()) {
            backing = child;
            break;
        }
    }
    QVERIFY(backing != nullptr);
    const auto rebuilds = [backing]() {
        return backing->property("sceneBackingRebuildCount").toULongLong();
    };
    const quint64 initialRebuilds = rebuilds();
    QVERIFY(initialRebuilds > 0);
    const QImage initialImage = surface.grab().toImage();
    for (int iteration = 0; iteration < 100; ++iteration) {
        backing->repaint();
    }
    QCOMPARE(rebuilds(), initialRebuilds);
    QCOMPARE(surface.grab().toImage(), initialImage);

    auto viewport = surface.viewport();
    viewport.center += QPointF{10.0, 5.0};
    surface.setViewport(viewport);
    QCoreApplication::processEvents();
    QCOMPARE(rebuilds(), initialRebuilds + 1);
    auto palette = surface.renderPalette();
    palette.canvas = Qt::yellow;
    surface.setRenderPalette(palette);
    QCoreApplication::processEvents();
    QCOMPARE(rebuilds(), initialRebuilds + 2);
    surface.setScene(makeScene());
    QCoreApplication::processEvents();
    QCOMPARE(rebuilds(), initialRebuilds + 3);
    surface.resize(720, 400);
    QCoreApplication::processEvents();
    QCOMPARE(rebuilds(), initialRebuilds + 4);
    surface.setScene({});
    QCoreApplication::processEvents();
    QCOMPARE(rebuilds(), initialRebuilds + 5);
}

void RendererTests::loadedDrawingRepaintsReuseGeometry() {
    using namespace aimora::studio::canvas;
    using aimora::studio::renderer::RendererBackend;
    using aimora::studio::renderer::SceneSurface;

    SceneDocument document;
    document.styles.append(SceneStyle{});
    for (int index = 0; index < 1000; ++index) {
        PrimitiveVector circle;
        circle.id = static_cast<SceneItemId>(index + 1);
        circle.kind = PrimitiveKind::Circle;
        circle.points = {{static_cast<qreal>((index % 40) * 20 - 400),
                          static_cast<qreal>((index / 40) * 20 - 250)}};
        circle.radii = {8.0, 8.0};
        document.primitives.append(circle);
    }
    const auto compiled = RetainedSceneCompiler{}.compile(document);
    QVERIFY(compiled.succeeded());
    SceneSurface surface{RendererBackend::SoftwarePainter};
    surface.resize(1280, 800);
    surface.setScene(compiled.scene);
    surface.show();
    QCoreApplication::processEvents();
    const quint64 rebuilds = surface.statistics().softwareSceneRebuilds;
    QVERIFY(rebuilds > 0);
    QVERIFY(surface.statistics().softwareBackingBytes > 0);
    QVERIFY(surface.statistics().softwareBackingBytes <= 64 * 1024 * 1024);
    QWidget* backing = nullptr;
    for (QWidget* child : surface.findChildren<QWidget*>()) {
        if (child->property("sceneBackingRebuildCount").isValid()) {
            backing = child;
            break;
        }
    }
    QVERIFY(backing != nullptr);
    const quint64 initialFrames = surface.statistics().renderedFrames;
    QElapsedTimer timer;
    timer.start();
    constexpr int repaintCount = 200;
    for (int iteration = 0; iteration < repaintCount; ++iteration) {
        backing->repaint();
    }
    const qint64 elapsedNanoseconds = timer.nsecsElapsed();
    QCOMPARE(surface.statistics().softwareSceneRebuilds, rebuilds);
    QCOMPARE(surface.statistics().renderedFrames, initialFrames + repaintCount);
    qInfo("1000-circle software backing: %.6f ms/repaint; %lld cached bytes",
          static_cast<double>(elapsedNanoseconds) / repaintCount / 1000000.0,
          static_cast<long long>(surface.statistics().softwareBackingBytes));
}

void RendererTests::sceneReplacementReleasesPriorSnapshots() {
    using aimora::studio::renderer::RendererBackend;
    using aimora::studio::renderer::SceneSurface;

    SceneSurface surface{RendererBackend::SoftwarePainter};
    surface.resize(320, 240);
    surface.show();
    QCoreApplication::processEvents();

    qsizetype retainedBytes = 0;
    std::weak_ptr<const aimora::studio::canvas::RetainedScene> previous;
    for (int iteration = 0; iteration < 32; ++iteration) {
        const auto next = makeScene();
        surface.setScene(next);
        QCoreApplication::processEvents();
        QVERIFY(previous.expired());
        previous = next;
        const qsizetype currentBytes = surface.statistics().cpuSceneBytes;
        QVERIFY(currentBytes > 0);
        if (iteration == 0) {
            retainedBytes = currentBytes;
        } else {
            QCOMPARE(currentBytes, retainedBytes);
        }
    }
    surface.setScene({});
    QCoreApplication::processEvents();
    QVERIFY(previous.expired());
    QCOMPARE(surface.statistics().cpuSceneBytes, qsizetype{0});
}

void RendererTests::automaticBackendFallsBackForOffscreenRendering() {
    using aimora::studio::renderer::RendererBackend;
    using aimora::studio::renderer::SceneSurface;

    SceneSurface surface{RendererBackend::Automatic};
    surface.resize(320, 240);
    surface.setScene(makeScene());
    surface.show();
    QCoreApplication::processEvents();
    QCOMPARE(static_cast<int>(surface.backend()),
             static_cast<int>(RendererBackend::SoftwarePainter));
}

void RendererTests::acceleratedSurfaceRendersOnNativeWindow() {
    using aimora::studio::renderer::RendererBackend;
    using aimora::studio::renderer::SceneSurface;

    if (QApplication::platformName() == QStringLiteral("offscreen")) {
        QSKIP("The accelerated render target needs a native window.");
    }
    SceneSurface surface{RendererBackend::AcceleratedRhi};
    surface.resize(640, 360);
    surface.setScene(makeScene());
    surface.show();
    QTRY_VERIFY_WITH_TIMEOUT(surface.statistics().renderedFrames > 0, 15000);
    QCOMPARE(surface.statistics().sceneGeneration, quint64{73});
    QCOMPARE(surface.backend(), RendererBackend::AcceleratedRhi);
    {
        QVERIFY(surface.statistics().gpuVertexBytes > 0);
        QWidget* overlay = nullptr;
        for (QWidget* child : surface.findChildren<QWidget*>()) {
            if (child->property("textBackingRebuildCount").isValid()) {
                overlay = child;
                break;
            }
        }
        QTRY_VERIFY_WITH_TIMEOUT(
            ([&]() {
                for (QWidget* candidate : surface.findChildren<QWidget*>()) {
                    if (candidate->property("textBackingRebuildCount").isValid()) {
                        overlay = candidate;
                        return true;
                    }
                }
                return false;
            })(),
            15000);
        const quint64 rebuilds = overlay->property("textBackingRebuildCount").toULongLong();
        QVERIFY(rebuilds > 0);
        const QImage original = overlay->grab().toImage();
        for (int iteration = 0; iteration < 100; ++iteration) {
            overlay->repaint();
        }
        QCOMPARE(overlay->property("textBackingRebuildCount").toULongLong(), rebuilds);
        QCOMPARE(overlay->grab().toImage(), original);
        auto viewport = surface.viewport();
        viewport.center += QPointF{5.0, 10.0};
        surface.setViewport(viewport);
        QCoreApplication::processEvents();
        QVERIFY(overlay->property("textBackingRebuildCount").toULongLong() > rebuilds);
        const quint64 viewportRebuilds = overlay->property("textBackingRebuildCount").toULongLong();
        auto palette = surface.renderPalette();
        palette.canvas = Qt::yellow;
        surface.setRenderPalette(palette);
        QCoreApplication::processEvents();
        QVERIFY(overlay->property("textBackingRebuildCount").toULongLong() > viewportRebuilds);
        surface.setScene({});
        QCoreApplication::processEvents();
        QVERIFY(overlay->property("textBackingRebuildCount").toULongLong() > rebuilds);
        qInfo("Accelerated text backing verified: unchanged repaint reuse and viewport, palette, "
              "scene-clear invalidation.");
    }
}

void RendererTests::patternedCurvesPreserveDashPhaseAndOverlayParity() {
    using namespace aimora::studio::canvas;
    RenderPalette palette;
    palette.gridVisible = false;
    palette.canvas = Qt::white;
    const auto coloredPixels = [](const QImage& image) {
        qsizetype count = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                const QColor pixel = image.pixelColor(x, y);
                if (pixel.red() > pixel.green() && pixel.red() > pixel.blue()) {
                    ++count;
                }
            }
        }
        return count;
    };
    qsizetype solidPixels = 0;
    for (const Qt::PenStyle pattern : {Qt::SolidLine, Qt::DashLine, Qt::DotLine, Qt::DashDotLine}) {
        SceneDocument document;
        SceneStyle style;
        style.stroke = Qt::red;
        style.strokeWidth = 2.0;
        style.penStyle = pattern;
        document.styles.append(style);
        PrimitiveVector circle;
        circle.id = 31;
        circle.kind = PrimitiveKind::Circle;
        circle.points = {{0.0, 0.0}};
        circle.radii = {40.0, 40.0};
        document.primitives.append(circle);
        const auto compiled = RetainedSceneCompiler{}.compile(document);
        QVERIFY(compiled.succeeded());
        const auto& scene = *compiled.scene;
        const QImage reference = PainterSceneRenderer{}.renderReferenceImage(
            scene, ViewportState{}, QSize{128, 128}, palette);
        QVERIFY(!reference.isNull());
        const qsizetype count = coloredPixels(reference);
        QVERIFY(count > 0);
        if (pattern == Qt::SolidLine) {
            solidPixels = count;
        } else {
            QVERIFY(scene.segments().dashOffsets[1] > 0.0);
            QVERIFY(count < solidPixels);
            QImage overlay{QSize{128, 128}, QImage::Format_ARGB32_Premultiplied};
            overlay.fill(Qt::white);
            QPainter painter{&overlay};
            const auto statistics =
                PainterSceneRenderer{}.render(painter,
                                              scene,
                                              ViewportState{},
                                              QSizeF{128, 128},
                                              palette,
                                              PainterRenderPass::NonSolidTextAndDiagnostics);
            painter.end();
            QCOMPARE(statistics.renderedSegments, scene.segments().size());
            QCOMPARE(overlay, reference);
        }
    }
}

QTEST_MAIN(RendererTests)

#include "renderer_tests.moc"
