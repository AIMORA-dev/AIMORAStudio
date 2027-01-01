// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/protocol/service_process.hpp"
#include "aimora/studio/shell/drawing_scene_transport.hpp"
#include "aimora/studio/shell/studio_shell.hpp"

#include <QAction>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonArray>
#include <QKeyEvent>
#include <QMessageBox>
#include <QMouseEvent>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSignalSpy>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <functional>

class ProjectDialogPath final : public QObject {
  public:
    explicit ProjectDialogPath(QString path) : path_{std::move(path)} {
        previousNative_ = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
        qApp->installEventFilter(this);
    }
    ~ProjectDialogPath() override {
        qApp->removeEventFilter(this);
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, previousNative_);
    }
    [[nodiscard]] int observedDialogs() const {
        return observed_;
    }

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Show) {
            if (auto* dialog = qobject_cast<QFileDialog*>(watched); dialog != nullptr) {
                ++observed_;
                dialog->selectFile(path_);
                QTimer::singleShot(
                    0, dialog, [dialog]() { static_cast<QDialog*>(dialog)->accept(); });
            }
        }
        return QObject::eventFilter(watched, event);
    }

  private:
    QString path_;
    bool previousNative_{false};
    int observed_{0};
};

class ProjectDialogServiceTests final : public QObject {
    Q_OBJECT
  private slots:
    void createSaveAndReopenThroughFileActions() {
        using namespace aimora::studio::protocol;
        class UnexpectedDialogRecorder final : public QObject {
          public:
            UnexpectedDialogRecorder() {
                qApp->installEventFilter(this);
            }
            ~UnexpectedDialogRecorder() override {
                qApp->removeEventFilter(this);
            }

          protected:
            bool eventFilter(QObject* watched, QEvent* event) override {
                if (event->type() == QEvent::Show) {
                    if (auto* message = qobject_cast<QMessageBox*>(watched)) {
                        const QByteArray diagnostic =
                            (QStringLiteral("Unexpected workflow dialog: ") + message->text())
                                .toUtf8();
                        QTest::qFail(diagnostic.constData(), __FILE__, __LINE__);
                        QTimer::singleShot(0, message, &QDialog::reject);
                    }
                }
                return QObject::eventFilter(watched, event);
            }
        } dialogRecorder;
        qInfo("Native drafting journey: create and edit");
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString projectPath = directory.filePath(QStringLiteral("Drawing.aimora.yaml"));
        const QString serviceProject = qEnvironmentVariable(
            "AIMORA_TEST_SERVICE_PROJECT", qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        ServiceLaunchConfiguration launch;
        launch.program = qEnvironmentVariable(
            "AIMORA_TEST_JULIA_EXECUTABLE", qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"));
        QVERIFY(!launch.program.isEmpty());
        QVERIFY(!serviceProject.isEmpty());
        launch.programArguments = {QStringLiteral("--startup-file=no"),
                                   QStringLiteral("--threads=1"),
                                   QStringLiteral("--project=") + serviceProject,
                                   serviceProject + QStringLiteral("/bin/aimora-service.jl")};
        launch.allowedRoots = {directory.path()};
        launch.startupTimeoutMs = 60000;
        launch.maximumAutomaticRestarts = 0;
        QSettings settings{directory.filePath(QStringLiteral("interface.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController theme{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{theme, settings};
        ServiceProcess service{launch};
        connect(&service, &ServiceProcess::ready, &window, [&window](ServiceClient* client) {
            window.bindProjectService(client);
        });
        service.start();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Ready, 60000);
        QSignalSpy responses{service.client(), &ServiceClient::responseReceived};
        const auto responseResult = [](const QSignalSpy& replies, const QString& requestId) {
            for (const auto& reply : replies) {
                if (reply.at(0).toString() == requestId && reply.at(1).toBool()) {
                    return reply.at(2).toJsonObject();
                }
            }
            return QJsonObject{};
        };
        QVERIFY(window.commandAction(QStringView{u"file.new"})->isEnabled());
        {
            ProjectDialogPath selection{projectPath};
            window.commandAction(QStringView{u"file.new"})->trigger();
            QCOMPARE(selection.observedDialogs(), 1);
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.windowTitle().contains(QStringLiteral("Drawing")), 60000);
        QTRY_COMPARE_WITH_TIMEOUT(service.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QVERIFY(!responses.isEmpty());
        const QString projectId =
            responses.first().at(2).toJsonObject().value(QStringLiteral("project_id")).toString();
        QVERIFY(!projectId.isEmpty());
        window.resize(1000, 700);
        window.show();
        QApplication::processEvents();
        auto* workspace = window.drawingWorkspace();
        workspace->setObjectSnapEnabled(false);
        workspace->setGridSnapEnabled(false);
        workspace->setOrthoEnabled(true);
        workspace->setPolarEnabled(false);
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"draw.polyline"}));
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{u"0,0"}));
        auto* draftingSurface = workspace->interactionSurface();
        const QPointF draftingCenter{draftingSurface->width() / 2.0,
                                     draftingSurface->height() / 2.0};
        const auto draftingClick = [&](QPointF scenePoint) {
            const QPointF pixel = draftingCenter + scenePoint;
            for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent event{type,
                                  pixel,
                                  QPointF{draftingSurface->mapToGlobal(pixel.toPoint())},
                                  Qt::LeftButton,
                                  type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
                                  Qt::NoModifier};
                QApplication::sendEvent(draftingSurface, &event);
            }
        };
        draftingClick({80.0, 27.0});
        QCOMPARE(service.client()->pendingRequestCount(), qsizetype{0});
        draftingClick({105.0, 80.0});
        QCOMPARE(service.client()->pendingRequestCount(), qsizetype{0});
        QVERIFY(window.drawingWorkspace()->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(window.isWindowModified(), 60000);
        workspace->setOrthoEnabled(false);
        QTRY_VERIFY_WITH_TIMEOUT(window.commandAction(QStringView{u"edit.undo"})->isEnabled(),
                                 60000);
        window.commandAction(QStringView{u"edit.undo"})->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.commandAction(QStringView{u"edit.redo"})->isEnabled(),
                                 60000);
        QTRY_COMPARE_WITH_TIMEOUT(service.client()->pendingRequestCount(), qsizetype{0}, 60000);
        window.commandAction(QStringView{u"edit.redo"})->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.isWindowModified(), 60000);
        QTRY_COMPARE_WITH_TIMEOUT(service.client()->pendingRequestCount(), qsizetype{0}, 60000);
        const auto describeScene = [&]() {
            const QString id = service.client()->sendRequest(
                generated::Method::ProjectDescribe, {{QStringLiteral("project_id"), projectId}});
            QEventLoop loop;
            QTimer deadline;
            deadline.setSingleShot(true);
            const auto connection = connect(service.client(),
                                            &ServiceClient::responseReceived,
                                            &loop,
                                            [&](const QString& replyId, bool, const QJsonObject&) {
                                                if (replyId == id) {
                                                    loop.quit();
                                                }
                                            });
            connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
            deadline.start(60000);
            loop.exec();
            disconnect(connection);
            return responseResult(responses, id).value(QStringLiteral("drawing_scene")).toObject();
        };
        auto scene = describeScene();
        QVERIFY(!scene.isEmpty());
        auto item = scene.value(QStringLiteral("items")).toArray().first().toObject();
        const QString ownerId = item.value(QStringLiteral("owner_id")).toString();
        QVERIFY(!ownerId.isEmpty());
        QVector<QPointF> expected{{0.0, 0.0}, {80.0, 0.0}, {80.0, 80.0}};
        const auto pointsJson = [](const QVector<QPointF>& points) {
            QJsonArray result;
            for (const auto& point : points) {
                result.append(QJsonArray{point.x(), point.y()});
            }
            return result;
        };
        QCOMPARE(item.value(QStringLiteral("points")).toArray(), pointsJson(expected));
        auto* surface = workspace->interactionSurface();
        const auto pointer = [&](QEvent::Type type,
                                 QPointF point,
                                 Qt::MouseButton button,
                                 Qt::MouseButtons buttons) {
            const QPointF pixel = QPointF{surface->width() / 2.0, surface->height() / 2.0} + point;
            QMouseEvent event{type,
                              pixel,
                              QPointF{surface->mapToGlobal(pixel.toPoint())},
                              button,
                              buttons,
                              Qt::NoModifier};
            QApplication::sendEvent(surface, &event);
        };
        const auto drag = [&](QPointF origin, QPointF destination) {
            if (!workspace->selectAllDrawingItems()) {
                return false;
            }
            const auto repliesBefore = responses.size();
            pointer(QEvent::MouseButtonPress, origin, Qt::LeftButton, Qt::LeftButton);
            pointer(QEvent::MouseMove, destination, Qt::NoButton, Qt::LeftButton);
            if (service.client()->pendingRequestCount() != 0 || responses.size() != repliesBefore) {
                return false;
            }
            pointer(QEvent::MouseButtonRelease, destination, Qt::LeftButton, Qt::NoButton);
            return service.client()->pendingRequestCount() == 1;
        };
        QVERIFY(drag({20.0, 0.0}, {28.0, -12.0}));
        QTRY_COMPARE_WITH_TIMEOUT(service.client()->pendingRequestCount(), qsizetype{0}, 60000);
        for (auto& point : expected) {
            point += QPointF{8.0, -12.0};
        }
        scene = describeScene();
        item.insert(QStringLiteral("points"), pointsJson(expected));
        QCOMPARE(scene.value(QStringLiteral("items")).toArray().first().toObject(), item);
        QVERIFY(drag(expected.first(), {-8.0, -20.0}));
        QTRY_COMPARE_WITH_TIMEOUT(service.client()->pendingRequestCount(), qsizetype{0}, 60000);
        expected[0] = {-8.0, -20.0};
        scene = describeScene();
        item.insert(QStringLiteral("points"), pointsJson(expected));
        QCOMPARE(scene.value(QStringLiteral("items")).toArray().first().toObject(), item);
        QVERIFY(drag(expected[1], {104.0, -28.0}));
        QTRY_COMPARE_WITH_TIMEOUT(service.client()->pendingRequestCount(), qsizetype{0}, 60000);
        expected[1] = {104.0, -28.0};
        scene = describeScene();
        item.insert(QStringLiteral("points"), pointsJson(expected));
        QCOMPARE(scene.value(QStringLiteral("items")).toArray().first().toObject(), item);
        QVERIFY(drag({48.0, -24.0}, {48.0, -40.0}));
        QTRY_COMPARE_WITH_TIMEOUT(service.client()->pendingRequestCount(), qsizetype{0}, 60000);
        expected.insert(1, {48.0, -40.0});
        scene = describeScene();
        item.insert(QStringLiteral("points"), pointsJson(expected));
        QCOMPARE(scene.value(QStringLiteral("items")).toArray().first().toObject(), item);
        const auto insertedScene = scene;
        QVERIFY(workspace->selectAllDrawingItems());
        const auto selected = workspace->selection().selectedIds();
        QCOMPARE(selected.size(), qsizetype{1});
        QVERIFY(workspace->requestPathVertexRemoval(selected.first(), 2));
        QTRY_COMPARE_WITH_TIMEOUT(service.client()->pendingRequestCount(), qsizetype{0}, 60000);
        expected.removeAt(1);
        scene = describeScene();
        item.insert(QStringLiteral("points"), pointsJson(expected));
        QCOMPARE(scene.value(QStringLiteral("items")).toArray().first().toObject(), item);
        const auto removedScene = scene;
        window.commandAction(QStringView{u"edit.undo"})->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(service.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QCOMPARE(describeScene(), insertedScene);
        window.commandAction(QStringView{u"edit.redo"})->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(service.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QCOMPARE(describeScene(), removedScene);
        QVERIFY(workspace->selectAllDrawingItems());
        const auto repliesBeforeCancel = responses.size();
        pointer(QEvent::MouseButtonPress, expected.first(), Qt::LeftButton, Qt::LeftButton);
        pointer(QEvent::MouseMove, {-24.0, -40.0}, Qt::NoButton, Qt::LeftButton);
        QKeyEvent cancel{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
        QApplication::sendEvent(surface, &cancel);
        pointer(QEvent::MouseButtonRelease, {-24.0, -40.0}, Qt::LeftButton, Qt::NoButton);
        QCOMPARE(service.client()->pendingRequestCount(), qsizetype{0});
        QCOMPARE(responses.size(), repliesBeforeCancel);
        QCOMPARE(describeScene(), removedScene);
        QVERIFY(drag(expected.first(), expected[1]));
        QTRY_COMPARE_WITH_TIMEOUT(service.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QCOMPARE(describeScene(), removedScene);
        const QPointF correctedEndpoint{-24.0, -32.0};
        pointer(QEvent::MouseButtonPress, correctedEndpoint, Qt::LeftButton, Qt::LeftButton);
        pointer(QEvent::MouseButtonRelease, correctedEndpoint, Qt::LeftButton, Qt::NoButton);
        QCOMPARE(service.client()->pendingRequestCount(), qsizetype{1});
        QTRY_COMPARE_WITH_TIMEOUT(service.client()->pendingRequestCount(), qsizetype{0}, 60000);
        expected[0] = correctedEndpoint;
        item.insert(QStringLiteral("points"), pointsJson(expected));
        const auto recoveredScene = describeScene();
        QCOMPARE(recoveredScene.value(QStringLiteral("items")).toArray().first().toObject(), item);
        window.commandAction(QStringView{u"edit.undo"})->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(service.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QCOMPARE(describeScene(), removedScene);
        window.commandAction(QStringView{u"edit.redo"})->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(service.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QCOMPARE(describeScene(), recoveredScene);
        QVERIFY(window.drawingWorkspace()->selectAllDrawingItems());
        const QString describeId = service.client()->sendRequest(
            generated::Method::ProjectDescribe, {{QStringLiteral("project_id"), projectId}});
        QVERIFY(!describeId.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(
            responseResult(responses, describeId).contains(QStringLiteral("drawing_scene")), 60000);
        const auto savedItems = responseResult(responses, describeId)
                                    .value(QStringLiteral("drawing_scene"))
                                    .toObject()
                                    .value(QStringLiteral("items"))
                                    .toArray();
        QCOMPARE(savedItems.size(), qsizetype{1});
        const auto savedItem = savedItems.first().toObject();
        QVERIFY(!savedItem.value(QStringLiteral("owner_id")).toString().isEmpty());
        const QJsonArray expectedPoints = pointsJson(expected);
        QCOMPARE(savedItem.value(QStringLiteral("points")).toArray(), expectedPoints);
        QVERIFY(window.saveDrawingProject());
        QTRY_COMPARE_WITH_TIMEOUT(service.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QVERIFY(QFileInfo::exists(projectPath));
        QVERIFY(!window.isWindowModified());
        const auto panels = window.findChildren<QDockWidget*>();
        QVERIFY(!panels.isEmpty());
        panels.first()->show();
        QApplication::processEvents();
        QHash<QString, bool> expectedPanelVisibility;
        for (auto* panel : panels) {
            QVERIFY(!panel->objectName().isEmpty());
            expectedPanelVisibility.insert(panel->objectName(), panel->isHidden());
        }
        const QByteArray expectedWindowState = window.saveState();
        const QSize expectedWindowSize = window.size();
        QVERIFY(window.close());
        aimora::studio::shell::WorkspaceSettings savedWorkspace{settings};
        QVERIFY(savedWorkspace.hasSavedLayout());
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 60000);
        service.start();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Ready, 60000);
        QSignalSpy reopenedResponses{service.client(), &ServiceClient::responseReceived};
        aimora::studio::shell::StudioMainWindow reopenedWindow{theme, settings};
        reopenedWindow.bindProjectService(service.client());
        reopenedWindow.resize(1000, 700);
        reopenedWindow.show();
        QApplication::processEvents();
        QCOMPARE(reopenedWindow.size(), expectedWindowSize);
        QCOMPARE(reopenedWindow.saveState(), expectedWindowState);
        const auto reopenedPanels = reopenedWindow.findChildren<QDockWidget*>();
        QCOMPARE(reopenedPanels.size(), panels.size());
        for (auto* panel : reopenedPanels) {
            QVERIFY(expectedPanelVisibility.contains(panel->objectName()));
            QCOMPARE(panel->isHidden(), expectedPanelVisibility.value(panel->objectName()));
        }
        QVERIFY(reopenedWindow.commandAction(QStringView{u"file.open"})->isEnabled());
        {
            ProjectDialogPath selection{projectPath};
            reopenedWindow.commandAction(QStringView{u"file.open"})->trigger();
            QCOMPARE(selection.observedDialogs(), 1);
        }
        QTRY_VERIFY_WITH_TIMEOUT(
            reopenedWindow.commandAction(QStringView{u"file.save"})->isEnabled(), 60000);
        QTRY_COMPARE_WITH_TIMEOUT(service.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QVERIFY(reopenedWindow.windowTitle().contains(QStringLiteral("Drawing")));
        QVERIFY(!reopenedWindow.isWindowModified());
        QVERIFY(reopenedWindow.drawingWorkspace()->selectAllDrawingItems());
        QVERIFY(!reopenedResponses.isEmpty());
        const auto reopened = reopenedResponses.first().at(2).toJsonObject();
        const auto reopenedItems = reopened.value(QStringLiteral("drawing_scene"))
                                       .toObject()
                                       .value(QStringLiteral("items"))
                                       .toArray();
        QCOMPARE(reopenedItems.size(), qsizetype{1});
        QCOMPARE(reopenedItems.first().toObject(), savedItem);
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), ServiceProcess::State::Stopped, 60000);
        QVERIFY(reopenedWindow.close());

        qInfo("Code-first journey: generate canonical project");

        QDir repository{serviceProject};
        QVERIFY(repository.cdUp());
        QVERIFY(repository.cdUp());
        const QString launcher = repository.filePath(QStringLiteral("bin/aimora.jl"));
        const QString model = repository.filePath(
            QStringLiteral("AIMORAResources/docs/examples/registered_bus_schematic.jl"));
        QVERIFY(QFileInfo::exists(launcher));
        QVERIFY(QFileInfo::exists(model));
        const QString generatedDirectory = directory.filePath(QStringLiteral("GeneratedNetwork"));
        const QString generatedPath = generatedDirectory + QStringLiteral("/project.aimora.yaml");
        QProcess generator;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("JULIA_NUM_THREADS"), QStringLiteral("1"));
        environment.insert(QStringLiteral("OPENBLAS_NUM_THREADS"), QStringLiteral("1"));
        generator.setProcessEnvironment(environment);
        generator.setWorkingDirectory(repository.absolutePath());
        generator.start(launch.program,
                        {QStringLiteral("--startup-file=no"),
                         QStringLiteral("--threads=1"),
                         launcher,
                         QStringLiteral("schematic"),
                         model,
                         generatedDirectory});
        QVERIFY(generator.waitForFinished(120000));
        QCOMPARE(generator.exitStatus(), QProcess::NormalExit);
        const QByteArray generationOutput =
            generator.readAllStandardOutput() + generator.readAllStandardError();
        QVERIFY2(generator.exitCode() == 0, generationOutput.constData());
        QVERIFY(generationOutput.contains("Saved editable schematic:"));
        QVERIFY(QFileInfo::exists(generatedPath));

        qInfo("Code-first journey: open generated project through native actions");

        aimora::studio::shell::StudioMainWindow modelWindow{theme, settings};
        ServiceProcess modelService{launch};
        connect(&modelService,
                &ServiceProcess::ready,
                &modelWindow,
                [&modelWindow](ServiceClient* client) { modelWindow.bindProjectService(client); });
        modelService.start();
        QTRY_COMPARE_WITH_TIMEOUT(modelService.state(), ServiceProcess::State::Ready, 60000);
        QSignalSpy modelResponses{modelService.client(), &ServiceClient::responseReceived};
        modelWindow.resize(1000, 700);
        modelWindow.show();
        {
            ProjectDialogPath selection{generatedPath};
            modelWindow.commandAction(QStringView{u"file.open"})->trigger();
            QCOMPARE(selection.observedDialogs(), 1);
        }
        QTRY_VERIFY_WITH_TIMEOUT(modelWindow.commandAction(QStringView{u"file.save"})->isEnabled(),
                                 60000);
        QTRY_COMPARE_WITH_TIMEOUT(
            modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        const auto latestScene = [](const QSignalSpy& replies) {
            QJsonObject modelScene;
            for (const auto& reply : replies) {
                const auto payload = reply.at(2).toJsonObject();
                if (reply.at(1).toBool() && payload.contains(QStringLiteral("drawing_scene"))) {
                    modelScene = payload.value(QStringLiteral("drawing_scene")).toObject();
                }
            }
            return modelScene;
        };
        const auto generatedScene = latestScene(modelResponses);
        QVERIFY(!generatedScene.isEmpty());
        const auto symbols = generatedScene.value(QStringLiteral("symbol_instances")).toArray();
        QStringList renderedOwners;
        for (const auto& value : symbols) {
            renderedOwners.append(value.toObject().value(QStringLiteral("owner_id")).toString());
        }
        renderedOwners.sort();
        const QStringList expectedOwners{QStringLiteral("bus.demo"), QStringLiteral("node.demo")};
        QCOMPARE(renderedOwners, expectedOwners);
        auto* modelWorkspace = modelWindow.drawingWorkspace();
        qInfo("Code-first journey: edit generated drawing and exercise history");
        const auto repliesBeforeModelEdit = modelResponses.size();
        QVERIFY(modelWorkspace->executeCommandText(QStringView{u"draw.polyline"}));
        QVERIFY(modelWorkspace->executeCommandText(QStringView{u"200,200"}));
        QVERIFY(modelWorkspace->executeCommandText(QStringView{u"240,200"}));
        QVERIFY(modelWorkspace->executeCommandText(QStringView{u"240,240"}));
        QVERIFY(modelWorkspace->executeCommandText(QStringView{}));
        QTRY_VERIFY_WITH_TIMEOUT(modelResponses.size() > repliesBeforeModelEdit, 60000);
        for (qsizetype index = repliesBeforeModelEdit; index < modelResponses.size(); ++index) {
            const auto& reply = modelResponses[index];
            QVERIFY2(reply.at(1).toBool(), qPrintable(reply.last().toString()));
        }
        QTRY_VERIFY_WITH_TIMEOUT(modelWindow.isWindowModified(), 60000);
        QTRY_COMPARE_WITH_TIMEOUT(
            modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        const auto modelEditedScene = latestScene(modelResponses);
        const auto generatedDrawing =
            aimora::studio::shell::decodeDrawingScene(generatedScene, Qt::black);
        QVERIFY(generatedDrawing.scene != nullptr);
        QVERIFY(generatedDrawing.scene->segments().size() > 0);
        const auto boundRouteItem = generatedDrawing.scene->segments().ids.first();
        for (const auto id : generatedDrawing.scene->segments().ids) {
            QCOMPARE(id, boundRouteItem);
        }
        const auto boundRouteOwner = generatedDrawing.ownerIds.value(boundRouteItem);
        QVERIFY(!boundRouteOwner.isEmpty());
        const auto beforeCuttingLine = modelWindow.semanticRevision();
        for (const auto& input :
             {QStringLiteral("l"), QStringLiteral("200,0"), QStringLiteral("200,200"), QString{}}) {
            QVERIFY(modelWorkspace->executeCommandText(input));
        }
        QTRY_VERIFY_WITH_TIMEOUT(modelWindow.semanticRevision() != beforeCuttingLine, 60000);
        QTRY_COMPARE_WITH_TIMEOUT(
            modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        const auto cuttingResponse = modelResponses.last().at(2).toJsonObject();
        const auto cuttingOwner =
            cuttingResponse.value(QStringLiteral("changed_owner_ids")).toArray().first().toString();
        QVERIFY(!cuttingOwner.isEmpty());
        const auto rejectionScene = latestScene(modelResponses);
        const QList<QStringList> boundAliases{
            {QStringLiteral("trim"), QStringLiteral("200,0"), QStringLiteral("1,1"), QString{}},
            {QStringLiteral("extend"), QStringLiteral("200,0"), QStringLiteral("1,1"), QString{}},
            {QStringLiteral("offset"), QStringLiteral("4,0"), QString{}},
            {QStringLiteral("brk"), QStringLiteral("0,0"), QString{}},
            {QStringLiteral("reverse"), QString{}},
            {QStringLiteral("j"), QString{}}};
        QCOMPARE(boundAliases.size(), qsizetype{6});
        for (const auto& inputs : boundAliases) {
            const bool paired = inputs.first() == QStringLiteral("trim") ||
                                inputs.first() == QStringLiteral("extend") ||
                                inputs.first() == QStringLiteral("j");
            QVERIFY(modelWorkspace->replaceSelectionForSemanticIds(
                paired ? QStringList{boundRouteOwner, cuttingOwner}
                       : QStringList{boundRouteOwner}));
            const auto beforeRejection = modelWindow.semanticRevision();
            const auto priorReplies = modelResponses.size();
            const auto priorDispatches = modelWorkspace->dispatchedCanonicalEditCount();
            const auto retainedScene = modelWorkspace->sceneSurface()->scene();
            for (const auto& input : inputs) {
                QVERIFY(modelWorkspace->executeCommandText(input));
            }
            QTRY_VERIFY_WITH_TIMEOUT(modelResponses.size() > priorReplies, 60000);
            QTRY_COMPARE_WITH_TIMEOUT(
                modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
            QVERIFY(!modelResponses.last().at(1).toBool());
            bool retainedInput = false;
            for (const auto* input : modelWindow.findChildren<QLineEdit*>()) {
                retainedInput = retainedInput || input->property("aimoraInputRejected").toBool();
            }
            QVERIFY(retainedInput);
            QCOMPARE(modelWindow.semanticRevision(), beforeRejection);
            QCOMPARE(modelWorkspace->sceneSurface()->scene(), retainedScene);
            QCOMPARE(latestScene(modelResponses), rejectionScene);
            QCOMPARE(modelWorkspace->dispatchedCanonicalEditCount(), priorDispatches + 1);
            QTest::keyClick(modelWorkspace->interactionSurface(), Qt::Key_Escape);
            QCOMPARE(modelService.client()->pendingRequestCount(), qsizetype{0});
        }
        const auto beforeRemovingCuttingLine = modelWindow.semanticRevision();
        modelWindow.commandAction(u"edit.undo")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(modelWindow.semanticRevision() != beforeRemovingCuttingLine,
                                 60000);
        QTRY_COMPARE_WITH_TIMEOUT(
            modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QCOMPARE(latestScene(modelResponses), modelEditedScene);
        qInfo(
            "Bound route MainWindow recovery: six drafting aliases rejected, seed removal exact.");
        QCOMPARE(modelEditedScene.value(QStringLiteral("symbol_instances")),
                 generatedScene.value(QStringLiteral("symbol_instances")));
        QCOMPARE(modelEditedScene.value(QStringLiteral("items")).toArray().size(),
                 generatedScene.value(QStringLiteral("items")).toArray().size() + 1);
        modelWindow.commandAction(QStringView{u"edit.undo"})->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(
            modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QCOMPARE(latestScene(modelResponses), generatedScene);
        modelWindow.commandAction(QStringView{u"edit.redo"})->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(
            modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QCOMPARE(latestScene(modelResponses), modelEditedScene);
        QVERIFY(modelWindow.saveDrawingProject());
        QTRY_COMPARE_WITH_TIMEOUT(
            modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QVERIFY(!modelWindow.isWindowModified());
        qInfo("Code-first journey: close and reopen fresh native window and service");
        QVERIFY(modelWindow.close());
        modelService.stop();
        QTRY_COMPARE_WITH_TIMEOUT(modelService.state(), ServiceProcess::State::Stopped, 60000);
        modelService.start();
        QTRY_COMPARE_WITH_TIMEOUT(modelService.state(), ServiceProcess::State::Ready, 60000);
        aimora::studio::shell::StudioMainWindow freshModelWindow{theme, settings};
        freshModelWindow.bindProjectService(modelService.client());
        QSignalSpy freshModelResponses{modelService.client(), &ServiceClient::responseReceived};
        freshModelWindow.show();
        {
            ProjectDialogPath selection{generatedPath};
            freshModelWindow.commandAction(QStringView{u"file.open"})->trigger();
            QCOMPARE(selection.observedDialogs(), 1);
        }
        QTRY_VERIFY_WITH_TIMEOUT(
            freshModelWindow.commandAction(QStringView{u"file.save"})->isEnabled(), 60000);
        QTRY_COMPARE_WITH_TIMEOUT(
            modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QCOMPARE(latestScene(freshModelResponses), modelEditedScene);
        QVERIFY(!freshModelWindow.isWindowModified());
        QVERIFY(
            freshModelWindow.property("aimoraUnsupportedDrawingOwners").toStringList().isEmpty());
        QVERIFY(freshModelWindow.property("aimoraDrawingDisplayWarning").toString().isEmpty());
        qInfo("Code-first journey: open an unresolved catalogue binding and clear its warning");
        const QDir generatedFiles{generatedDirectory};
        const QDir unsupportedFiles{directory.filePath(QStringLiteral("UnsupportedNetwork"))};
        QVERIFY(unsupportedFiles.mkpath(QStringLiteral("model")));
        QVERIFY(unsupportedFiles.mkpath(QStringLiteral("views")));
        for (const auto& relativePath : {QStringLiteral("project.aimora.yaml"),
                                         QStringLiteral("model/connections.yaml"),
                                         QStringLiteral("model/nodes.yaml"),
                                         QStringLiteral("model/ports.yaml"),
                                         QStringLiteral("views/drawings.yaml"),
                                         QStringLiteral("views/projections.yaml")}) {
            QVERIFY(QFile::copy(generatedFiles.filePath(relativePath),
                                unsupportedFiles.filePath(relativePath)));
        }
        const auto assetSection = QStringLiteral("model/assets.yaml");
        QFile originalAssets{generatedFiles.filePath(assetSection)};
        QVERIFY(originalAssets.open(QIODevice::ReadOnly));
        QByteArray unsupportedAssets = originalAssets.readAll();
        const QByteArray registeredId{"aimora://catalog/system/power.busbar@1.0.0"};
        QCOMPARE(unsupportedAssets.count(registeredId), qsizetype{1});
        unsupportedAssets.replace(registeredId, "aimora://catalog/system/power.unregistered@1.0.0");
        QFile fixtureAssets{unsupportedFiles.filePath(assetSection)};
        QVERIFY(fixtureAssets.open(QIODevice::WriteOnly));
        QCOMPARE(fixtureAssets.write(unsupportedAssets), unsupportedAssets.size());
        fixtureAssets.close();
        {
            ProjectDialogPath selection{
                unsupportedFiles.filePath(QStringLiteral("project.aimora.yaml"))};
            freshModelWindow.commandAction(QStringView{u"file.open"})->trigger();
            QCOMPARE(selection.observedDialogs(), 1);
        }
        QTRY_COMPARE_WITH_TIMEOUT(
            modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        const auto unsupportedOwners =
            freshModelWindow.property("aimoraUnsupportedDrawingOwners").toStringList();
        QCOMPARE(unsupportedOwners.size(), qsizetype{1});
        const QString limitedDisplayWarning = freshModelWindow.statusBar()->currentMessage();
        QVERIFY(limitedDisplayWarning.contains(unsupportedOwners.first()));
        const auto unsupportedScene = latestScene(freshModelResponses);
        const auto remainingSymbols =
            unsupportedScene.value(QStringLiteral("symbol_instances")).toArray();
        QCOMPARE(remainingSymbols.size(), qsizetype{1});
        QCOMPARE(remainingSymbols.first().toObject().value(QStringLiteral("owner_id")).toString(),
                 QStringLiteral("node.demo"));
        {
            ProjectDialogPath selection{projectPath};
            freshModelWindow.commandAction(QStringView{u"file.open"})->trigger();
            QCOMPARE(selection.observedDialogs(), 1);
        }
        QTRY_VERIFY_WITH_TIMEOUT(freshModelWindow.windowTitle().contains(QStringLiteral("Drawing")),
                                 60000);
        QTRY_COMPARE_WITH_TIMEOUT(
            modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QVERIFY(
            freshModelWindow.property("aimoraUnsupportedDrawingOwners").toStringList().isEmpty());
        QVERIFY(freshModelWindow.property("aimoraDrawingDisplayWarning").toString().isEmpty());
        QVERIFY(freshModelWindow.statusBar()->currentMessage() != limitedDisplayWarning);
        qInfo("Annotation journey: create, resize, double-click, history and fresh reopen");
        class AnnotationInput final : public QObject {
          public:
            AnnotationInput(QString replacement,
                            QString expectedText,
                            QString rejected = {},
                            std::function<bool()> unchangedTransport = {})
                : replacement_{std::move(replacement)}, expected_{std::move(expectedText)},
                  rejected_{std::move(rejected)},
                  unchangedTransport_{std::move(unchangedTransport)} {
                qApp->installEventFilter(this);
            }
            ~AnnotationInput() override {
                qApp->removeEventFilter(this);
            }
            int count{0};
            bool prefilled{false};
            bool retryExplained{false};
            bool retryUnsubmitted{false};

          protected:
            bool eventFilter(QObject* watched, QEvent* event) override {
                if (event->type() == QEvent::Show) {
                    if (auto* dialog = qobject_cast<QInputDialog*>(watched)) {
                        qInfo("Annotation journey: input dialog shown");
                        ++count;
                        const bool retry = count == 2 && !rejected_.isEmpty();
                        const bool matches = dialog->textValue() == (retry ? rejected_ : expected_);
                        prefilled = count == 1 ? matches : prefilled && matches;
                        if (retry) {
                            retryExplained = dialog->labelText().contains(QStringLiteral("base"));
                            retryUnsubmitted = unchangedTransport_ && unchangedTransport_();
                        }
                        QTimer::singleShot(0, dialog, [this, dialog]() {
                            qInfo("Annotation journey: accepting input dialog");
                            dialog->setTextValue(count == 1 && !rejected_.isEmpty() ? rejected_
                                                                                    : replacement_);
                            dialog->accept();
                        });
                    }
                }
                return QObject::eventFilter(watched, event);
            }

          private:
            QString replacement_;
            QString expected_;
            QString rejected_;
            std::function<bool()> unchangedTransport_;
        };
        auto* annotationWorkspace = freshModelWindow.drawingWorkspace();
        annotationWorkspace->setGridSnapEnabled(false);
        annotationWorkspace->setObjectSnapEnabled(false);
        annotationWorkspace->setOrthoEnabled(false);
        annotationWorkspace->setPolarEnabled(false);
        auto* annotationSurface = annotationWorkspace->interactionSurface();
        const auto annotationPointer = [&](QEvent::Type type,
                                           QPointF point,
                                           Qt::MouseButton button,
                                           Qt::MouseButtons buttons) {
            const auto pixel = annotationWorkspace->precisionViewport().pixelPoint(
                point, QSizeF{annotationSurface->size()});
            QMouseEvent event{type,
                              pixel,
                              QPointF{annotationSurface->mapToGlobal(pixel.toPoint())},
                              button,
                              buttons,
                              Qt::NoModifier};
            QApplication::sendEvent(annotationSurface, &event);
        };
        const QString originalNote = QStringLiteral("Original engineering paragraph\nSecond line");
        qInfo("Annotation journey: text command begins");
        QVERIFY(annotationWorkspace->executeCommandText(u"text"));
        qInfo("Annotation journey: insertion pointer begins");
        annotationPointer(QEvent::MouseButtonPress, {-100, -100}, Qt::LeftButton, Qt::LeftButton);
        annotationPointer(QEvent::MouseButtonRelease, {-100, -100}, Qt::LeftButton, Qt::NoButton);
        {
            AnnotationInput input{originalNote, {}};
            qInfo("Annotation journey: text completion begins");
            QVERIFY(annotationWorkspace->executeCommandText(QStringView{}));
            QCOMPARE(input.count, 1);
            QVERIFY(input.prefilled);
        }
        QTRY_COMPARE_WITH_TIMEOUT(
            modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        const auto noteScene = latestScene(freshModelResponses);
        qInfo("Annotation journey: creation response received");
        QString noteOwner;
        for (const auto& value : noteScene.value(QStringLiteral("items")).toArray()) {
            const auto noteRecord = value.toObject();
            if (noteRecord.value(QStringLiteral("kind")).toString() == QStringLiteral("text")) {
                noteOwner = noteRecord.value(QStringLiteral("owner_id")).toString();
                QCOMPARE(noteRecord.value(QStringLiteral("text")).toString(), originalNote);
            }
        }
        QVERIFY(!noteOwner.isEmpty());
        QVERIFY(annotationWorkspace->replaceSelectionForSemanticIds({noteOwner}));
        const auto& note = annotationWorkspace->sceneSurface()->scene()->texts().first();
        const QPointF resizeOrigin{note.bounds.right(), note.bounds.center().y()};
        const QPointF resizeDestination{note.position.x() + 90, resizeOrigin.y()};
        const auto beforeResize = freshModelResponses.size();
        annotationPointer(QEvent::MouseButtonPress, resizeOrigin, Qt::LeftButton, Qt::LeftButton);
        annotationPointer(QEvent::MouseButtonRelease, resizeOrigin, Qt::LeftButton, Qt::NoButton);
        QCOMPARE(modelService.client()->pendingRequestCount(), qsizetype{0});
        QCOMPARE(freshModelResponses.size(), beforeResize);
        annotationPointer(QEvent::MouseButtonPress, resizeOrigin, Qt::LeftButton, Qt::LeftButton);
        annotationPointer(QEvent::MouseMove, resizeDestination, Qt::NoButton, Qt::LeftButton);
        QCOMPARE(modelService.client()->pendingRequestCount(), qsizetype{0});
        QCOMPARE(freshModelResponses.size(), beforeResize);
        annotationPointer(
            QEvent::MouseButtonRelease, resizeDestination, Qt::LeftButton, Qt::NoButton);
        QCOMPARE(modelService.client()->pendingRequestCount(), qsizetype{1});
        QTRY_COMPARE_WITH_TIMEOUT(
            modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        const auto resizedScene = latestScene(freshModelResponses);
        qInfo("Annotation journey: resize response received");
        const auto noteItem = [&](const QJsonObject& annotationScene) {
            for (const auto& value : annotationScene.value(QStringLiteral("items")).toArray()) {
                const auto noteRecord = value.toObject();
                if (noteRecord.value(QStringLiteral("owner_id")).toString() == noteOwner) {
                    return noteRecord;
                }
            }
            return QJsonObject{};
        };
        auto expectedNote = noteItem(noteScene);
        expectedNote.insert(QStringLiteral("paragraph_width"), 90.0);
        QCOMPARE(noteItem(resizedScene), expectedNote);
        freshModelWindow.commandAction(u"edit.undo")->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(
            modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QCOMPARE(latestScene(freshModelResponses), noteScene);
        freshModelWindow.commandAction(u"edit.redo")->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(
            modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QCOMPARE(latestScene(freshModelResponses), resizedScene);
        QVERIFY(annotationWorkspace->replaceSelectionForSemanticIds({noteOwner}));
        const QString revisedNote =
            QStringLiteral("Revised engineering paragraph\nVoltage \\(V_{rms}=I^2\\)");
        qInfo("Annotation journey: double-click editing begins");
        {
            const auto repliesBeforeRetry = freshModelResponses.size();
            AnnotationInput input{
                revisedNote, originalNote, QStringLiteral("Prefix \\(^2\\)"), [&]() {
                    return modelService.client()->pendingRequestCount() == 0 &&
                           freshModelResponses.size() == repliesBeforeRetry;
                }};
            annotationPointer(
                QEvent::MouseButtonDblClick, {-95, -100}, Qt::LeftButton, Qt::LeftButton);
            QCOMPARE(input.count, 2);
            QVERIFY(input.prefilled);
            QVERIFY(input.retryExplained);
            QVERIFY(input.retryUnsubmitted);
        }
        QTRY_COMPARE_WITH_TIMEOUT(
            modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        const auto editedNoteScene = latestScene(freshModelResponses);
        qInfo("Annotation journey: double-click response received");
        expectedNote.insert(QStringLiteral("text"), revisedNote);
        QCOMPARE(noteItem(editedNoteScene), expectedNote);
        freshModelWindow.commandAction(u"edit.undo")->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(
            modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QCOMPARE(latestScene(freshModelResponses), resizedScene);
        freshModelWindow.commandAction(u"edit.redo")->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(
            modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QCOMPARE(latestScene(freshModelResponses), editedNoteScene);
        freshModelWindow.commandAction(u"file.save")->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(
            modelService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QVERIFY(!freshModelWindow.isWindowModified());
        modelService.stop();
        QTRY_COMPARE_WITH_TIMEOUT(modelService.state(), ServiceProcess::State::Stopped, 60000);
        ServiceProcess annotationService{launch};
        qInfo("Annotation journey: fresh Service opening begins");
        annotationService.start();
        QTRY_COMPARE_WITH_TIMEOUT(annotationService.state(), ServiceProcess::State::Ready, 60000);
        aimora::studio::shell::StudioMainWindow annotationWindow{theme, settings};
        annotationWindow.bindProjectService(annotationService.client());
        QSignalSpy annotationReplies{annotationService.client(), &ServiceClient::responseReceived};
        {
            ProjectDialogPath selection{projectPath};
            annotationWindow.commandAction(u"file.open")->trigger();
            QCOMPARE(selection.observedDialogs(), 1);
        }
        QTRY_VERIFY_WITH_TIMEOUT(annotationWindow.commandAction(u"file.save")->isEnabled(), 60000);
        QTRY_COMPARE_WITH_TIMEOUT(
            annotationService.client()->pendingRequestCount(), qsizetype{0}, 60000);
        QCOMPARE(latestScene(annotationReplies), editedNoteScene);
        QVERIFY(!annotationWindow.isWindowModified());
        annotationService.stop();
        QTRY_COMPARE_WITH_TIMEOUT(annotationService.state(), ServiceProcess::State::Stopped, 60000);

        QProcess verifier;
        qInfo("Code-first journey: fresh canonical physics and topology verification");
        verifier.setWorkingDirectory(repository.absolutePath());
        verifier.setProcessEnvironment(environment);
        const QString verifyCode = QStringLiteral(
            "using AIMORAProject, Test; trusted=Module(:TrustedNetwork); "
            "Base.include(trusted,ARGS[1]); "
            "input=Base.invokelatest(getfield(trusted,:studio_model)); "
            "opened=open_project(ARGS[2]); "
            "@test opened.value !== nothing; project=opened.value.project; "
            "@test project_physics_hash(project)==project_physics_hash(input.project); "
            "@test project.graphs.nodes==input.project.graphs.nodes; "
            "@test project.graphs.ports==input.project.graphs.ports; "
            "@test project.graphs.physical_connections==input.project.graphs.physical_connections; "
            "@test project.asset_library==input.project.asset_library; "
            "@test length(project.drawings.entities)==1; "
            "println(\"CODE_FIRST_NATIVE_EDIT_PHYSICS_VERIFIED\")");
        verifier.start(launch.program,
                       {QStringLiteral("--startup-file=no"),
                        QStringLiteral("--threads=1"),
                        QStringLiteral("--project=") +
                            repository.filePath(QStringLiteral("AIMORAPlatform/AIMORALayout")),
                        QStringLiteral("-e"),
                        verifyCode,
                        model,
                        generatedPath});
        QVERIFY(verifier.waitForFinished(120000));
        QCOMPARE(verifier.exitStatus(), QProcess::NormalExit);
        const QByteArray verificationOutput =
            verifier.readAllStandardOutput() + verifier.readAllStandardError();
        QVERIFY2(verifier.exitCode() == 0, verificationOutput.constData());
        QVERIFY(verificationOutput.contains("CODE_FIRST_NATIVE_EDIT_PHYSICS_VERIFIED"));
    }
};

QTEST_MAIN(ProjectDialogServiceTests)
#include "project_dialog_service_tests.moc"
