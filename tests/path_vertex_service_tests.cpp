// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/shell/drawing_scene_transport.hpp"
#include "aimora/studio/shell/local_service_configuration.hpp"
#include "aimora/studio/shell/studio_shell.hpp"

#include <QApplication>
#include <QContextMenuEvent>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QMenu>
#include <QMouseEvent>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QTest>

namespace aimora::studio::shell {
namespace {
std::optional<QJsonObject> pathRequest(protocol::ServiceClient& client,
                                       protocol::generated::Method method,
                                       const QJsonObject& parameters) {
    QEventLoop loop;
    QString requestId;
    std::optional<QJsonObject> result;
    QTimer deadline;
    deadline.setSingleShot(true);
    QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
    const auto connection = QObject::connect(&client,
                                             &protocol::ServiceClient::responseReceived,
                                             &loop,
                                             [&](const QString& id,
                                                 bool ok,
                                                 const QJsonObject& payload,
                                                 const QString& errorCode,
                                                 const QString& errorMessage) {
                                                 if (id == requestId) {
                                                     if (ok) {
                                                         result = payload;
                                                     } else {
                                                         qWarning().noquote()
                                                             << "Service request rejected:"
                                                             << errorCode << errorMessage;
                                                     }
                                                     loop.quit();
                                                 }
                                             });
    const auto failureConnection =
        QObject::connect(&client,
                         &protocol::ServiceClient::failed,
                         &loop,
                         [&](const QString& code, const QString& message) {
                             qWarning().noquote() << "Service transport failed:" << code << message;
                             loop.quit();
                         });
    const auto disconnectConnection =
        QObject::connect(&client, &protocol::ServiceClient::disconnected, &loop, [&]() {
            qWarning("Service transport disconnected during request");
            loop.quit();
        });
    requestId = client.sendRequest(method, parameters);
    if (!requestId.isEmpty()) {
        deadline.start(120000);
        loop.exec();
        if (!deadline.isActive() && !result.has_value()) {
            qWarning().noquote() << "Service request deadline reached:" << requestId;
        }
    }
    QObject::disconnect(connection);
    QObject::disconnect(failureConnection);
    QObject::disconnect(disconnectConnection);
    return result;
}
} // namespace

class PathVertexServiceTests final : public QObject {
    Q_OBJECT

  private slots:
    void nativeCanonicalEditToReferenceFrameLatency() {
        auto configuration =
            localDrawingServiceConfiguration(qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
                                             qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(configuration.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        configuration->allowedRoots = {root.path()};
        configuration->maximumAutomaticRestarts = 0;
        protocol::ServiceProcess service{*configuration};
        service.start();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), protocol::ServiceProcess::State::Ready, 120000);
        auto* client = service.client();
        QVERIFY(client != nullptr);
        const auto opened = pathRequest(
            *client,
            protocol::generated::Method::ProjectCreate,
            {{QStringLiteral("path"), root.filePath(QStringLiteral("latency.aimora.yaml"))},
             {QStringLiteral("name"), QStringLiteral("Native edit latency fixture")}});
        QVERIFY(opened.has_value());
        const auto projectId = opened->value(QStringLiteral("project_id"));
        auto revision = opened->value(QStringLiteral("revision"));
        int serial = 0;
        const auto edit = [&](const QString& operation,
                              const QJsonArray& owners,
                              const QJsonArray& points,
                              const QJsonObject& attributes = QJsonObject{}) {
            const auto response = pathRequest(*client,
                                              protocol::generated::Method::SemanticCommit,
                                              {{QStringLiteral("project_id"), projectId},
                                               {QStringLiteral("base_revision"), revision},
                                               {QStringLiteral("transaction_id"),
                                                QStringLiteral("native-latency-%1").arg(++serial)},
                                               {QStringLiteral("operation"), operation},
                                               {QStringLiteral("semantic_ids"), owners},
                                               {QStringLiteral("points"), points},
                                               {QStringLiteral("attributes"), attributes}});
            if (response.has_value()) {
                revision = response->value(QStringLiteral("revision"));
            }
            return response;
        };
        QVector<QPair<QString, QString>> owners;
        for (const auto& operation : {QStringLiteral("draw.line"),
                                      QStringLiteral("draw.polyline"),
                                      QStringLiteral("draw.circle"),
                                      QStringLiteral("draw.ellipse"),
                                      QStringLiteral("draw.text")}) {
            QJsonArray points{QJsonArray{0.0, 0.0}, QJsonArray{50.0, 20.0}};
            QJsonObject attributes;
            if (operation == QStringLiteral("draw.text")) {
                points = QJsonArray{QJsonValue{QJsonArray{0.0, 100.0}}};
                attributes.insert(QStringLiteral("text"),
                                  QStringLiteral("Engineering paragraph\nSecond line"));
            }
            const auto created = edit(operation, {}, points, attributes);
            QVERIFY(created.has_value());
            const auto changed = created->value(QStringLiteral("changed_owner_ids")).toArray();
            QCOMPARE(changed.size(), qsizetype{1});
            owners.append({operation, changed.first().toString()});
        }
        QJsonArray filler;
        for (int index = 0; index <= 250; ++index) {
            filler.append(QJsonArray{index, 200.0});
        }
        const auto filled = edit(QStringLiteral("draw.line"), {}, filler);
        QVERIFY(filled.has_value());
        const auto original = filled->value(QStringLiteral("drawing_scene")).toObject();
        QCOMPARE(original.value(QStringLiteral("items")).toArray().size(), qsizetype{255});
        DrawingWorkspace workspace;
        workspace.resize(1000, 800);
        workspace.show();
        QApplication::processEvents();
        qInfo("Latency boundary: authenticated Service request through native decode and software "
              "reference frame; not OS input/display scheduling");
        for (const auto& owner : owners) {
            QVector<qint64> samples;
            for (int sample = 0; sample < 21; ++sample) {
                QElapsedTimer timer;
                timer.start();
                const auto moved = edit(QStringLiteral("modify.move"),
                                        QJsonArray{owner.second},
                                        QJsonArray{QJsonArray{0.0, 0.0}, QJsonArray{1.0, 0.0}});
                QVERIFY(moved.has_value());
                QCOMPARE(moved->value(QStringLiteral("status")).toString(),
                         QStringLiteral("accepted"));
                const auto decoded = decodeDrawingScene(
                    moved->value(QStringLiteral("drawing_scene")).toObject(), Qt::black);
                QVERIFY(decoded.scene != nullptr);
                workspace.setScene(decoded.scene);
                workspace.setSemanticItemIds(decoded.ownerIds);
                const auto image = workspace.sceneSurface()->renderReferenceImage(workspace.size());
                QVERIFY(!image.isNull());
                if (sample > 0) {
                    samples.append(timer.nsecsElapsed());
                }
            }
            for (int undo = 0; undo < 21; ++undo) {
                const auto undone = edit(QStringLiteral("edit.undo"), {}, {});
                QVERIFY(undone.has_value());
                if (undo == 20) {
                    QCOMPARE(undone->value(QStringLiteral("drawing_scene")).toObject(), original);
                }
            }
            std::sort(samples.begin(), samples.end());
            qInfo().nospace() << "CONNECTED_EDIT family=" << owner.first
                              << " items=255 samples=20 median_ms="
                              << static_cast<double>(samples[9]) / 1e6
                              << " p95_ms=" << static_cast<double>(samples[18]) / 1e6
                              << " max_ms=" << static_cast<double>(samples.last()) / 1e6;
        }
        const auto previewScene = decodeDrawingScene(original, Qt::black);
        QVERIFY(previewScene.scene != nullptr);
        int previewRequests = 0;
        workspace.setCanonicalEditHandler([&](const auto&) {
            ++previewRequests;
            return true;
        });
        workspace.setGridSnapEnabled(false);
        workspace.setObjectSnapEnabled(false);
        workspace.setOrthoEnabled(false);
        workspace.setPolarEnabled(false);
        for (const auto& owner : owners) {
            workspace.setScene(previewScene.scene);
            workspace.setSemanticItemIds(previewScene.ownerIds);
            QVERIFY(workspace.replaceSelectionForSemanticIds({owner.second}));
            QVERIFY(workspace.executeCommandText(u"move"));
            QVERIFY(workspace.executeCommandText(u"0,0"));
            QVector<qint64> pointerSamples;
            qint64 firstPointer = 0;
            auto* previewSurface = workspace.interactionSurface();
            for (int sample = 0; sample < 21; ++sample) {
                const QPointF scenePoint{static_cast<qreal>(sample + 1),
                                         static_cast<qreal>(sample % 3)};
                const auto pixel = workspace.precisionViewport().pixelPoint(
                    scenePoint, QSizeF{previewSurface->size()});
                QMouseEvent movement{QEvent::MouseMove,
                                     pixel,
                                     QPointF{previewSurface->mapToGlobal(pixel.toPoint())},
                                     Qt::NoButton,
                                     Qt::NoButton,
                                     Qt::NoModifier};
                QElapsedTimer timer;
                timer.start();
                QApplication::sendEvent(previewSurface, &movement);
                const auto frame = workspace.grab();
                const auto elapsed = timer.nsecsElapsed();
                QVERIFY(!frame.isNull());
                if (sample == 0) {
                    firstPointer = elapsed;
                } else {
                    pointerSamples.append(elapsed);
                }
                QCOMPARE(previewRequests, 0);
                QCOMPARE(client->pendingRequestCount(), qsizetype{0});
                QCOMPARE(workspace.sceneSurface()->scene(), previewScene.scene);
            }
            QTest::keyClick(previewSurface, Qt::Key_Escape);
            QCOMPARE(previewRequests, 0);
            std::sort(pointerSamples.begin(), pointerSamples.end());
            qInfo().nospace() << "LOCAL_PREVIEW family=" << owner.first
                              << " items=255 samples=20 first_ms="
                              << static_cast<double>(firstPointer) / 1e6
                              << " median_ms=" << static_cast<double>(pointerSamples[9]) / 1e6
                              << " p95_ms=" << static_cast<double>(pointerSamples[18]) / 1e6
                              << " max_ms=" << static_cast<double>(pointerSamples.last()) / 1e6;
        }
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), protocol::ServiceProcess::State::Stopped, 10000);
    }

    void nativeGeneratedConnectionRouteBendsPreservePhysicsAndPersistence() {
        const QString julia = qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE");
        const QString serviceProject = qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT");
        QVERIFY(!julia.isEmpty() && !serviceProject.isEmpty());
        const QString workspaceRoot =
            QDir{serviceProject}.absoluteFilePath(QStringLiteral("../.."));
        const QString projectPackage =
            QDir{serviceProject}.absoluteFilePath(QStringLiteral("../AIMORAProject"));
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString output = root.filePath(QStringLiteral("network"));
        const QString path = QDir{output}.filePath(QStringLiteral("project.aimora.yaml"));
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("JULIA_NUM_THREADS"), QStringLiteral("1"));
        environment.insert(QStringLiteral("OPENBLAS_NUM_THREADS"), QStringLiteral("1"));
        QProcess generator;
        generator.setProcessEnvironment(environment);
        generator.start(julia,
                        {QStringLiteral("--startup-file=no"),
                         QDir{workspaceRoot}.filePath(QStringLiteral("bin/aimora.jl")),
                         QStringLiteral("schematic"),
                         QDir{workspaceRoot}.filePath(QStringLiteral(
                             "AIMORAResources/docs/examples/registered_bus_schematic.jl")),
                         output});
        QVERIFY(generator.waitForFinished(-1));
        QCOMPARE(generator.exitStatus(), QProcess::NormalExit);
        QCOMPARE(generator.exitCode(), 0);
        QVERIFY(QFileInfo::exists(path));
        QProcess baselineReader;
        baselineReader.setProcessEnvironment(environment);
        baselineReader.start(
            julia,
            {QStringLiteral("--startup-file=no"),
             QStringLiteral("--project=") + projectPackage,
             QStringLiteral("-e"),
             QStringLiteral(
                 "using AIMORAProject; "
                 "println(project_physics_hash(open_project(ARGS[1]).value.project).sha256)"),
             path});
        QVERIFY(baselineReader.waitForFinished(-1));
        QCOMPARE(baselineReader.exitCode(), 0);
        const QByteArray physicalHash = baselineReader.readAllStandardOutput().trimmed();
        QCOMPARE(physicalHash.size(), qsizetype{64});
        auto configuration = localDrawingServiceConfiguration(julia, serviceProject);
        QVERIFY(configuration.has_value());
        configuration->allowedRoots = {root.path()};
        configuration->maximumAutomaticRestarts = 0;
        protocol::ServiceProcess service{*configuration};
        service.start();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), protocol::ServiceProcess::State::Ready, 120000);
        auto* client = service.client();
        QVERIFY(client != nullptr);
        const auto opened = pathRequest(
            *client,
            protocol::generated::Method::ProjectOpen,
            {{QStringLiteral("path"), path}, {QStringLiteral("mode"), QStringLiteral("drafting")}});
        QVERIFY(opened.has_value());
        const auto projectId = opened->value(QStringLiteral("project_id"));
        auto revision = opened->value(QStringLiteral("revision"));
        const auto original = opened->value(QStringLiteral("drawing_scene")).toObject();
        const auto decoded = decodeDrawingScene(original, Qt::black);
        QVERIFY(decoded.scene != nullptr && decoded.scene->segments().size() > 0);
        const auto& segments = decoded.scene->segments();
        const quint64 routeId = segments.ids.first();
        const QString routeOwner = decoded.ownerIds.value(routeId);
        QVERIFY(!routeOwner.isEmpty());
        qsizetype chosenSegment = 0;
        for (qsizetype index = 0; index < segments.size(); ++index) {
            QCOMPARE(segments.ids[index], routeId);
            if (QLineF{segments.starts[index], segments.ends[index]}.length() >
                QLineF{segments.starts[chosenSegment], segments.ends[chosenSegment]}.length()) {
                chosenSegment = index;
            }
        }
        QVERIFY(
            (QLineF{segments.starts[chosenSegment], segments.ends[chosenSegment]}.length() > 40.0));
        const QPointF segmentStart = segments.starts[chosenSegment];
        const QPointF segmentEnd = segments.ends[chosenSegment];
        const QPointF midpoint = (segmentStart + segmentEnd) / 2.0;
        const QPointF bend = midpoint + (std::abs(segmentEnd.x() - segmentStart.x()) >=
                                                 std::abs(segmentEnd.y() - segmentStart.y())
                                             ? QPointF{0, 20}
                                             : QPointF{20, 0});
        DrawingWorkspace workspace;
        workspace.resize(1000, 800);
        workspace.setScene(decoded.scene);
        workspace.setSemanticItemIds(decoded.ownerIds);
        workspace.setGridSnapEnabled(false);
        workspace.setObjectSnapEnabled(false);
        workspace.setOrthoEnabled(false);
        workspace.setPolarEnabled(false);
        workspace.setCanonicalEditConfirmationRequired(true);
        QVector<commands::CanonicalEditRequest> requests;
        workspace.setCanonicalEditHandler([&](const auto& request) {
            requests.append(request);
            return true;
        });
        workspace.show();
        QApplication::processEvents();
        QVERIFY(workspace.replaceSelectionForSemanticIds({routeOwner}));
        auto* surface = workspace.interactionSurface();
        const QPointF center{surface->width() / 2.0, surface->height() / 2.0};
        const auto pointer = [&](QEvent::Type type,
                                 const QPointF& point,
                                 Qt::MouseButton button,
                                 Qt::MouseButtons buttons,
                                 Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
            const QPointF pixel = center + point;
            QMouseEvent event{type,
                              pixel,
                              QPointF{surface->mapToGlobal(pixel.toPoint())},
                              button,
                              buttons,
                              modifiers};
            QApplication::sendEvent(surface, &event);
        };
        int serial = 0;
        const auto edit = [&](const QString& operation,
                              const QJsonArray& points,
                              const QJsonObject& attributes,
                              bool selected) {
            const auto response = pathRequest(
                *client,
                protocol::generated::Method::SemanticCommit,
                {{QStringLiteral("project_id"), projectId},
                 {QStringLiteral("base_revision"), revision},
                 {QStringLiteral("transaction_id"),
                  QStringLiteral("connection-bend-%1").arg(++serial)},
                 {QStringLiteral("operation"), operation},
                 {QStringLiteral("points"), points},
                 {QStringLiteral("semantic_ids"), selected ? QJsonArray{routeOwner} : QJsonArray{}},
                 {QStringLiteral("attributes"), attributes}});
            if (response.has_value()) {
                revision = response->value(QStringLiteral("revision"));
            }
            return response;
        };
        const auto routeItem = [&](const QJsonObject& scene) {
            for (const auto& value : scene.value(QStringLiteral("items")).toArray()) {
                const auto item = value.toObject();
                if (item.value(QStringLiteral("owner_id")).toString() == routeOwner) {
                    return item;
                }
            }
            return QJsonObject{};
        };
        const auto seeded = edit(QStringLiteral("draw.line"),
                                 QJsonArray{QJsonArray{200.0, 0.0}, QJsonArray{200.0, 200.0}},
                                 {},
                                 false);
        QVERIFY(seeded.has_value());
        const auto cuttingOwner =
            seeded->value(QStringLiteral("changed_owner_ids")).toArray().first().toString();
        QVERIFY(!cuttingOwner.isEmpty());
        const auto seededScene = seeded->value(QStringLiteral("drawing_scene")).toObject();
        const auto seededDecoded = decodeDrawingScene(seededScene, Qt::black);
        QVERIFY(seededDecoded.scene != nullptr);
        workspace.setScene(seededDecoded.scene);
        workspace.setSemanticItemIds(seededDecoded.ownerIds);
        const QList<QStringList> draftingAliases{
            {QStringLiteral("trim"), QStringLiteral("200,0"), QStringLiteral("1,1"), QString{}},
            {QStringLiteral("extend"), QStringLiteral("200,0"), QStringLiteral("1,1"), QString{}},
            {QStringLiteral("offset"), QStringLiteral("4,0"), QString{}},
            {QStringLiteral("brk"), QStringLiteral("0,0"), QString{}},
            {QStringLiteral("reverse"), QString{}},
            {QStringLiteral("j"), QString{}}};
        QCOMPARE(draftingAliases.size(), qsizetype{6});
        for (const auto& inputs : draftingAliases) {
            const bool paired = inputs.first() == QStringLiteral("trim") ||
                                inputs.first() == QStringLiteral("extend") ||
                                inputs.first() == QStringLiteral("j");
            QVERIFY(workspace.replaceSelectionForSemanticIds(
                paired ? QStringList{routeOwner, cuttingOwner} : QStringList{routeOwner}));
            const auto beforeRequests = requests.size();
            const auto beforeRevision = revision;
            for (const auto& input : inputs) {
                QVERIFY(workspace.executeCommandText(input));
            }
            QCOMPARE(requests.size(), beforeRequests + 1);
            const auto& request = requests.last();
            QJsonArray selectedOwners;
            for (const auto id : request.selectedItemIds) {
                const auto owner = seededDecoded.ownerIds.value(id);
                QVERIFY(!owner.isEmpty());
                selectedOwners.append(owner);
            }
            QCOMPARE(selectedOwners.size(), paired ? qsizetype{2} : qsizetype{1});
            QJsonArray points;
            for (const auto& point : request.points) {
                points.append(QJsonArray{point.x(), point.y()});
            }
            const auto rejected =
                pathRequest(*client,
                            protocol::generated::Method::SemanticCommit,
                            {{QStringLiteral("project_id"), projectId},
                             {QStringLiteral("base_revision"), revision},
                             {QStringLiteral("transaction_id"),
                              QStringLiteral("bound-path-rejection-%1").arg(++serial)},
                             {QStringLiteral("operation"), request.commandId},
                             {QStringLiteral("semantic_ids"), selectedOwners},
                             {QStringLiteral("points"), points},
                             {QStringLiteral("attributes"), request.attributes}});
            QVERIFY(!rejected.has_value());
            workspace.resolveCanonicalEdit(false);
            QTest::keyClick(surface, Qt::Key_Escape);
            QCOMPARE(workspace.sceneSurface()->scene(), seededDecoded.scene);
            const auto unchanged = pathRequest(*client,
                                               protocol::generated::Method::ProjectDescribe,
                                               {{QStringLiteral("project_id"), projectId}});
            QVERIFY(unchanged.has_value());
            QCOMPARE(unchanged->value(QStringLiteral("revision")), beforeRevision);
            QCOMPARE(unchanged->value(QStringLiteral("drawing_scene")).toObject(), seededScene);
        }
        const auto removedSeed = edit(QStringLiteral("edit.undo"), {}, {}, false);
        QVERIFY(removedSeed.has_value());
        QCOMPARE(removedSeed->value(QStringLiteral("drawing_scene")).toObject(), original);
        workspace.setScene(decoded.scene);
        workspace.setSemanticItemIds(decoded.ownerIds);
        QVERIFY(workspace.replaceSelectionForSemanticIds({routeOwner}));
        qInfo("Bound electrical route: six native drafting aliases rejected without canonical "
              "changes.");
        QJsonObject insertedScene;
        for (const bool merge : {false, true}) {
            const QPointF origin = merge ? bend : midpoint;
            const QPointF destination = merge ? segmentStart : bend;
            const auto requestCount = requests.size();
            pointer(QEvent::MouseButtonPress, origin, Qt::LeftButton, Qt::LeftButton);
            pointer(QEvent::MouseMove, destination, Qt::NoButton, Qt::LeftButton);
            QCOMPARE(requests.size(), requestCount);
            pointer(QEvent::MouseButtonRelease, destination, Qt::LeftButton, Qt::NoButton);
            QCOMPARE(requests.size(), requestCount + 1);
            const auto request = requests.last();
            QCOMPARE(request.selectedItemIds, QVector<quint64>{routeId});
            const QString attribute =
                merge ? QStringLiteral("path_vertex_index") : QStringLiteral("path_segment_index");
            QCOMPARE(request.attributes.value(attribute).toString(),
                     QString::number(chosenSegment + (merge ? 2 : 1)));
            if (merge) {
                QVERIFY(
                    request.attributes.value(QStringLiteral("merge_adjacent_vertices")).toBool());
            }
            QJsonArray points;
            for (const auto& point : request.points) {
                points.append(QJsonArray{point.x(), point.y()});
            }
            const auto accepted = edit(request.commandId, points, request.attributes, true);
            QVERIFY(accepted.has_value());
            QCOMPARE(accepted->value(QStringLiteral("status")).toString(),
                     QStringLiteral("accepted"));
            workspace.resolveCanonicalEdit(true);
            const auto changed = accepted->value(QStringLiteral("drawing_scene")).toObject();
            if (merge) {
                QCOMPARE(changed, original);
            } else {
                auto expected = routeItem(original);
                auto expectedPoints = expected.value(QStringLiteral("points")).toArray();
                expectedPoints.insert(chosenSegment + 1, QJsonArray{bend.x(), bend.y()});
                expected.insert(QStringLiteral("points"), expectedPoints);
                QCOMPARE(routeItem(changed), expected);
                insertedScene = changed;
            }
            const auto undone = edit(QStringLiteral("edit.undo"), {}, {}, false);
            QVERIFY(undone.has_value());
            QCOMPARE(undone->value(QStringLiteral("drawing_scene")).toObject(),
                     merge ? insertedScene : original);
            const auto redone = edit(QStringLiteral("edit.redo"), {}, {}, false);
            QVERIFY(redone.has_value());
            QCOMPARE(redone->value(QStringLiteral("drawing_scene")).toObject(), changed);
            const auto replacement = decodeDrawingScene(changed, Qt::black);
            QVERIFY(replacement.scene != nullptr);
            workspace.setScene(replacement.scene);
            workspace.setSemanticItemIds(replacement.ownerIds);
            QVERIFY(workspace.replaceSelectionForSemanticIds({routeOwner}));
        }
        // Two interior bends provide a segment that may move without detaching terminals.
        const QPointF firstBend = segmentStart * 0.75 + segmentEnd * 0.25;
        const QPointF secondBend = segmentStart * 0.25 + segmentEnd * 0.75;
        const auto firstInserted =
            edit(QStringLiteral("modify.move"),
                 {QJsonArray{midpoint.x(), midpoint.y()}, QJsonArray{firstBend.x(), firstBend.y()}},
                 {{QStringLiteral("path_segment_index"), QString::number(chosenSegment + 1)}},
                 true);
        QVERIFY(firstInserted.has_value());
        const auto secondInserted = edit(
            QStringLiteral("modify.move"),
            {QJsonArray{midpoint.x(), midpoint.y()}, QJsonArray{secondBend.x(), secondBend.y()}},
            {{QStringLiteral("path_segment_index"), QString::number(chosenSegment + 2)}},
            true);
        QVERIFY(secondInserted.has_value());
        const auto segmentedScene =
            secondInserted->value(QStringLiteral("drawing_scene")).toObject();
        const auto segmented = decodeDrawingScene(segmentedScene, Qt::black);
        QVERIFY(segmented.scene != nullptr);
        workspace.setScene(segmented.scene);
        workspace.setSemanticItemIds(segmented.ownerIds);
        QVERIFY(workspace.replaceSelectionForSemanticIds({routeOwner}));
        const QPointF grabPoint = firstBend * 0.875 + secondBend * 0.125;
        const QPointF segmentDestination = grabPoint + (bend - midpoint);
        const auto beforeSegmentDrag = requests.size();
        pointer(
            QEvent::MouseButtonPress, grabPoint, Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
        pointer(
            QEvent::MouseMove, segmentDestination, Qt::NoButton, Qt::LeftButton, Qt::ShiftModifier);
        QCOMPARE(requests.size(), beforeSegmentDrag);
        pointer(QEvent::MouseButtonRelease,
                segmentDestination,
                Qt::LeftButton,
                Qt::NoButton,
                Qt::ShiftModifier);
        QCOMPARE(requests.size(), beforeSegmentDrag + 1);
        const auto segmentRequest = requests.last();
        QCOMPARE(
            segmentRequest.attributes.value(QStringLiteral("path_segment_move_index")).toString(),
            QString::number(chosenSegment + 2));
        QJsonArray segmentInput;
        for (const auto& point : segmentRequest.points) {
            segmentInput.append(QJsonArray{point.x(), point.y()});
        }
        const auto segmentAccepted =
            edit(segmentRequest.commandId, segmentInput, segmentRequest.attributes, true);
        QVERIFY(segmentAccepted.has_value());
        workspace.resolveCanonicalEdit(true);
        const auto movedScene = segmentAccepted->value(QStringLiteral("drawing_scene")).toObject();
        auto expectedSegmentItem = routeItem(segmentedScene);
        auto expectedSegmentPoints = expectedSegmentItem.value(QStringLiteral("points")).toArray();
        const QPointF delta = segmentDestination - grabPoint;
        expectedSegmentPoints[chosenSegment + 1] =
            QJsonArray{firstBend.x() + delta.x(), firstBend.y() + delta.y()};
        expectedSegmentPoints[chosenSegment + 2] =
            QJsonArray{secondBend.x() + delta.x(), secondBend.y() + delta.y()};
        expectedSegmentItem.insert(QStringLiteral("points"), expectedSegmentPoints);
        QCOMPARE(routeItem(movedScene), expectedSegmentItem);
        const auto segmentUndo = edit(QStringLiteral("edit.undo"), {}, {}, false);
        QVERIFY(segmentUndo.has_value());
        QCOMPARE(segmentUndo->value(QStringLiteral("drawing_scene")).toObject(), segmentedScene);
        const auto segmentRedo = edit(QStringLiteral("edit.redo"), {}, {}, false);
        QVERIFY(segmentRedo.has_value());
        QCOMPARE(segmentRedo->value(QStringLiteral("drawing_scene")).toObject(), movedScene);
        const auto moved = decodeDrawingScene(movedScene, Qt::black);
        QVERIFY(moved.scene != nullptr);
        workspace.setScene(moved.scene);
        workspace.setSemanticItemIds(moved.ownerIds);
        QVERIFY(workspace.replaceSelectionForSemanticIds({routeOwner}));
        const auto firstTerminal =
            routeItem(movedScene).value(QStringLiteral("points")).toArray().first().toArray();
        const QPointF terminal{firstTerminal[0].toDouble(), firstTerminal[1].toDouble()};
        const QPointF forbiddenDestination = terminal + QPointF{0, 30};
        const auto beforeRejectedDrag = requests.size();
        pointer(QEvent::MouseButtonPress, terminal, Qt::LeftButton, Qt::LeftButton);
        pointer(QEvent::MouseMove, forbiddenDestination, Qt::NoButton, Qt::LeftButton);
        QCOMPARE(requests.size(), beforeRejectedDrag);
        pointer(QEvent::MouseButtonRelease, forbiddenDestination, Qt::LeftButton, Qt::NoButton);
        QCOMPARE(requests.size(), beforeRejectedDrag + 1);
        const auto rejectedRequest = requests.last();
        QJsonArray rejectedInput;
        for (const auto& point : rejectedRequest.points) {
            rejectedInput.append(QJsonArray{point.x(), point.y()});
        }
        const auto beforeRejectedRevision = revision;
        QVERIFY(!edit(rejectedRequest.commandId, rejectedInput, rejectedRequest.attributes, true)
                     .has_value());
        QCOMPARE(revision, beforeRejectedRevision);
        workspace.resolveCanonicalEdit(false);
        QTest::keyClick(surface, Qt::Key_Escape);
        // Rejection must not add history: the next undo restores the segment, not a terminal edit.
        const auto recoveryUndo = edit(QStringLiteral("edit.undo"), {}, {}, false);
        QVERIFY(recoveryUndo.has_value());
        QCOMPARE(recoveryUndo->value(QStringLiteral("drawing_scene")).toObject(), segmentedScene);
        const auto removeSecond = edit(QStringLiteral("edit.undo"), {}, {}, false);
        QVERIFY(removeSecond.has_value());
        QCOMPARE(removeSecond->value(QStringLiteral("drawing_scene")).toObject(),
                 firstInserted->value(QStringLiteral("drawing_scene")).toObject());
        const auto removeFirst = edit(QStringLiteral("edit.undo"), {}, {}, false);
        QVERIFY(removeFirst.has_value());
        QCOMPARE(removeFirst->value(QStringLiteral("drawing_scene")).toObject(), original);
        QVERIFY(pathRequest(*client,
                            protocol::generated::Method::ProjectSave,
                            {{QStringLiteral("project_id"), projectId},
                             {QStringLiteral("base_revision"), revision}})
                    .has_value());
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), protocol::ServiceProcess::State::Stopped, 10000);
        protocol::ServiceProcess freshService{*configuration};
        freshService.start();
        QTRY_COMPARE_WITH_TIMEOUT(
            freshService.state(), protocol::ServiceProcess::State::Ready, 120000);
        const auto reopened = pathRequest(
            *freshService.client(),
            protocol::generated::Method::ProjectOpen,
            {{QStringLiteral("path"), path}, {QStringLiteral("mode"), QStringLiteral("drafting")}});
        QVERIFY(reopened.has_value());
        QCOMPARE(reopened->value(QStringLiteral("drawing_scene")).toObject(), original);
        freshService.stop();
        QTRY_COMPARE_WITH_TIMEOUT(
            freshService.state(), protocol::ServiceProcess::State::Stopped, 10000);
        QProcess verifier;
        verifier.setProcessEnvironment(environment);
        verifier.start(julia,
                       {QStringLiteral("--startup-file=no"),
                        QStringLiteral("--project=") + projectPackage,
                        QStringLiteral("-e"),
                        QStringLiteral("using AIMORAProject; "
                                       "project_physics_hash(open_project(ARGS[1]).value.project)."
                                       "sha256 == ARGS[2] || error(\"physical model changed\"); "
                                       "println(\"BOUND_ROUTE_NATIVE_PHYSICS_PRESERVED\")"),
                        path,
                        QString::fromLatin1(physicalHash)});
        QVERIFY(verifier.waitForFinished(-1));
        QCOMPARE(verifier.exitCode(), 0);
        QCOMPARE(verifier.readAllStandardOutput().trimmed(),
                 QByteArray{"BOUND_ROUTE_NATIVE_PHYSICS_PRESERVED"});
    }

    void nativeRemovalHasExactJuliaHistoryAndPersistence_data() {
        QTest::addColumn<QVector<QPointF>>("controls");
        QTest::addColumn<bool>("removable");
        QTest::newRow("open-route")
            << QVector<QPointF>{{-40.0, 0.0}, {0.0, 0.0}, {40.0, 20.0}} << true;
        QTest::newRow("closed-route")
            << QVector<QPointF>{{-40.0, 0.0}, {0.0, 0.0}, {40.0, 20.0}, {0.0, 40.0}, {-40.0, 0.0}}
            << true;
        QTest::newRow("minimum-closed-route")
            << QVector<QPointF>{{-40.0, 0.0}, {0.0, 0.0}, {40.0, 20.0}, {-40.0, 0.0}} << false;
    }

    void nativeRemovalHasExactJuliaHistoryAndPersistence() {
        QFETCH(QVector<QPointF>, controls);
        QFETCH(bool, removable);
        const auto configuration =
            localDrawingServiceConfiguration(qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
                                             qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(configuration.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto launch = *configuration;
        launch.allowedRoots = {root.path()};
        launch.maximumAutomaticRestarts = 0;
        protocol::ServiceProcess service{launch};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == protocol::ServiceProcess::State::Ready ||
                                     service.state() == protocol::ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), protocol::ServiceProcess::State::Ready);
        auto* client = service.client();
        QVERIFY(client != nullptr);
        const QString path = root.filePath(QStringLiteral("route.aimora.yaml"));
        const auto created = pathRequest(
            *client,
            protocol::generated::Method::ProjectCreate,
            {{QStringLiteral("path"), path}, {QStringLiteral("name"), QStringLiteral("Route")}});
        QVERIFY(created.has_value());
        const auto projectId = created->value(QStringLiteral("project_id"));
        auto revision = created->value(QStringLiteral("revision"));
        int serial = 0;
        const auto edit = [&](const QString& operation,
                              const QJsonArray& points,
                              const QJsonArray& owners,
                              const QJsonObject& attributes) {
            auto response = pathRequest(
                *client,
                protocol::generated::Method::SemanticCommit,
                {{QStringLiteral("project_id"), projectId},
                 {QStringLiteral("base_revision"), revision},
                 {QStringLiteral("transaction_id"), QStringLiteral("path-edit-%1").arg(++serial)},
                 {QStringLiteral("operation"), operation},
                 {QStringLiteral("points"), points},
                 {QStringLiteral("semantic_ids"), owners},
                 {QStringLiteral("attributes"), attributes}});
            if (response.has_value()) {
                revision = response->value(QStringLiteral("revision"));
            }
            return response;
        };
        QJsonArray input;
        for (const auto& point : controls) {
            input.append(QJsonArray{point.x(), point.y()});
        }
        const auto drawn = edit(QStringLiteral("draw.polyline"), input, {}, {});
        QVERIFY(drawn.has_value());
        const auto original = drawn->value(QStringLiteral("drawing_scene")).toObject();
        const auto decoded = decodeDrawingScene(original, Qt::black);
        QVERIFY(decoded.scene != nullptr);
        QCOMPARE(decoded.ownerIds.size(), qsizetype{1});
        const QString owner = decoded.ownerIds.values().first();
        DrawingWorkspace workspace;
        workspace.resize(400, 300);
        workspace.setScene(decoded.scene);
        workspace.setSemanticItemIds(decoded.ownerIds);
        QVector<commands::CanonicalEditRequest> requests;
        workspace.setCanonicalEditHandler([&](const commands::CanonicalEditRequest& request) {
            requests.append(request);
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
                if (removable) {
                    QTest::keyClick(menu, Qt::Key_Return);
                } else {
                    menu->close();
                }
            }
        });
        QContextMenuEvent context{QContextMenuEvent::Mouse, center, surface->mapToGlobal(center)};
        QApplication::sendEvent(surface, &context);
        QVERIFY(menuSeen);
        QCOMPARE(removalOffered, removable);
        if (!removable) {
            QCOMPARE(requests.size(), qsizetype{0});
            const auto unchanged = pathRequest(*client,
                                               protocol::generated::Method::ProjectDescribe,
                                               {{QStringLiteral("project_id"), projectId}});
            QVERIFY(unchanged.has_value());
            QCOMPARE(unchanged->value(QStringLiteral("revision")), revision);
            QCOMPARE(unchanged->value(QStringLiteral("drawing_scene")).toObject(), original);
            QVERIFY(pathRequest(*client,
                                protocol::generated::Method::ProjectSave,
                                {{QStringLiteral("project_id"), projectId},
                                 {QStringLiteral("base_revision"), revision}})
                        .has_value());
            const auto reopened =
                pathRequest(*client,
                            protocol::generated::Method::ProjectOpen,
                            {{QStringLiteral("path"), path},
                             {QStringLiteral("mode"), QStringLiteral("drafting")}});
            QVERIFY(reopened.has_value());
            QCOMPARE(reopened->value(QStringLiteral("drawing_scene")).toObject(), original);
            service.stop();
            QTRY_COMPARE_WITH_TIMEOUT(
                service.state(), protocol::ServiceProcess::State::Stopped, 10000);
            return;
        }
        QCOMPARE(requests.size(), qsizetype{1});
        QJsonArray points;
        for (const auto& point : requests.first().points) {
            points.append(QJsonArray{point.x(), point.y()});
        }
        const auto removed =
            edit(requests.first().commandId, points, {owner}, requests.first().attributes);
        QVERIFY(removed.has_value());
        const auto changed = removed->value(QStringLiteral("drawing_scene")).toObject();
        const auto item = changed.value(QStringLiteral("items")).toArray().first().toObject();
        QCOMPARE(item.value(QStringLiteral("owner_id")).toString(), owner);
        QJsonArray expected;
        for (qsizetype index = 0; index < controls.size(); ++index) {
            if (index != 1) {
                expected.append(QJsonArray{controls[index].x(), controls[index].y()});
            }
        }
        QCOMPARE(item.value(QStringLiteral("points")).toArray(), expected);
        const auto undone = edit(QStringLiteral("edit.undo"), {}, {}, {});
        QVERIFY(undone.has_value());
        QCOMPARE(undone->value(QStringLiteral("drawing_scene")).toObject(), original);
        const auto redone = edit(QStringLiteral("edit.redo"), {}, {}, {});
        QVERIFY(redone.has_value());
        QCOMPARE(redone->value(QStringLiteral("drawing_scene")).toObject(), changed);
        const auto saved = pathRequest(*client,
                                       protocol::generated::Method::ProjectSave,
                                       {{QStringLiteral("project_id"), projectId},
                                        {QStringLiteral("base_revision"), revision}});
        QVERIFY(saved.has_value());
        const auto reopened = pathRequest(
            *client,
            protocol::generated::Method::ProjectOpen,
            {{QStringLiteral("path"), path}, {QStringLiteral("mode"), QStringLiteral("drafting")}});
        QVERIFY(reopened.has_value());
        QCOMPARE(reopened->value(QStringLiteral("drawing_scene")).toObject(), changed);
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), protocol::ServiceProcess::State::Stopped, 10000);
    }

    void nativePathGripsRoundTrip_data() {
        QTest::addColumn<QVector<QPointF>>("controls");
        QTest::addColumn<QPointF>("origin");
        QTest::addColumn<QString>("attribute");
        QTest::addColumn<int>("gripIndex");
        QTest::addColumn<QString>("drawOperation");
        const QVector<QPointF> path{{0.0, 0.0}, {80.0, 0.0}, {80.0, 80.0}};
        const QString polyline = QStringLiteral("draw.polyline");
        const QString vertex = QStringLiteral("path_vertex_index");
        const QString insertion = QStringLiteral("path_segment_index");
        QTest::newRow("rejected-vertex-recovery")
            << path << path.first() << vertex << 1 << polyline;
        QTest::newRow("canceled-vertex-retry") << path << path.first() << vertex << 1 << polyline;
        QTest::newRow("body") << path << QPointF{20.0, 0.0} << QString{} << 0 << polyline;
        QTest::newRow("first-endpoint") << path << path.first() << vertex << 1 << polyline;
        QTest::newRow("last-endpoint") << path << path.last() << vertex << 3 << polyline;
        QTest::newRow("intermediate-vertex") << path << path[1] << vertex << 2 << polyline;
        QTest::newRow("merge-intermediate-first") << path << path[1] << vertex << 2 << polyline;
        QTest::newRow("first-breakpoint")
            << path << QPointF{40.0, 0.0} << insertion << 1 << polyline;
        QTest::newRow("second-breakpoint")
            << path << QPointF{80.0, 40.0} << insertion << 2 << polyline;
        QTest::newRow("vertex-at-bounds-center")
            << QVector<QPointF>{{0.0, 0.0}, {40.0, 40.0}, {80.0, 0.0}, {80.0, 80.0}}
            << QPointF{40.0, 40.0} << vertex << 2 << polyline;
        QTest::newRow("endpoint-near-intermediate-vertex")
            << QVector<QPointF>{{0.0, 0.0}, {80.0, 0.0}, {76.0, 4.0}} << QPointF{76.0, 4.0}
            << vertex << 3 << polyline;
        const QVector<QPointF> shortLeg{{0.0, 0.0}, {6.0, 0.0}, {6.0, 40.0}};
        QTest::newRow("short-leg-bend-overlap")
            << shortLeg << shortLeg[1] << vertex << 2 << polyline;
        QTest::newRow("short-leg-midpoint-overlap")
            << shortLeg << QPointF{3.0, 0.0} << insertion << 1 << polyline;
        QTest::newRow("short-line-endpoint-overlap")
            << QVector<QPointF>{{0.0, 0.0}, {6.0, 0.0}} << QPointF{6.0, 0.0}
            << QStringLiteral("endpoint_index") << 2 << QStringLiteral("draw.line");
        QTest::newRow("independent-line-endpoint")
            << QVector<QPointF>{{0.0, 0.0}, {80.0, 0.0}} << QPointF{80.0, 0.0}
            << QStringLiteral("endpoint_index") << 2 << QStringLiteral("draw.line");
    }

    void nativePathGripsRoundTrip() {
        QFETCH(QVector<QPointF>, controls);
        QFETCH(QPointF, origin);
        QFETCH(QString, attribute);
        QFETCH(int, gripIndex);
        QFETCH(QString, drawOperation);
        auto configuration =
            localDrawingServiceConfiguration(qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE"),
                                             qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT"));
        QVERIFY(configuration.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        configuration->allowedRoots = {root.path()};
        configuration->maximumAutomaticRestarts = 0;
        protocol::ServiceProcess service{*configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == protocol::ServiceProcess::State::Ready ||
                                     service.state() == protocol::ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), protocol::ServiceProcess::State::Ready);
        auto* client = service.client();
        QVERIFY(client != nullptr);
        const auto path = root.filePath(QStringLiteral("grips.aimora.yaml"));
        const auto created = pathRequest(*client,
                                         protocol::generated::Method::ProjectCreate,
                                         {{QStringLiteral("path"), path},
                                          {QStringLiteral("name"), QStringLiteral("Path grips")}});
        QVERIFY(created.has_value());
        const auto projectId = created->value(QStringLiteral("project_id"));
        auto revision = created->value(QStringLiteral("revision"));
        int serial = 0;
        const auto edit = [&](const QString& operation,
                              const QJsonArray& points,
                              const QJsonArray& owners,
                              const QJsonObject& attributes) {
            auto response = pathRequest(
                *client,
                protocol::generated::Method::SemanticCommit,
                {{QStringLiteral("project_id"), projectId},
                 {QStringLiteral("base_revision"), revision},
                 {QStringLiteral("transaction_id"), QStringLiteral("gesture-%1").arg(++serial)},
                 {QStringLiteral("operation"), operation},
                 {QStringLiteral("points"), points},
                 {QStringLiteral("semantic_ids"), owners},
                 {QStringLiteral("attributes"), attributes}});
            if (response.has_value()) {
                revision = response->value(QStringLiteral("revision"));
            }
            return response;
        };
        QJsonArray input;
        for (const auto& point : controls) {
            input.append(QJsonArray{point.x(), point.y()});
        }
        const auto drawn = edit(drawOperation, input, {}, {});
        QVERIFY(drawn.has_value());
        const auto original = drawn->value(QStringLiteral("drawing_scene")).toObject();
        const auto decoded = decodeDrawingScene(original, Qt::black);
        QVERIFY(decoded.scene != nullptr);
        QCOMPARE(decoded.ownerIds.size(), qsizetype{1});
        const auto owner = decoded.ownerIds.values().first();
        DrawingWorkspace workspace;
        workspace.resize(400, 300);
        workspace.setScene(decoded.scene);
        workspace.setSemanticItemIds(decoded.ownerIds);
        workspace.setObjectSnapEnabled(false);
        workspace.setGridSnapEnabled(false);
        workspace.setOrthoEnabled(false);
        workspace.setPolarEnabled(false);
        workspace.setCanonicalEditConfirmationRequired(true);
        QVector<commands::CanonicalEditRequest> requests;
        workspace.setCanonicalEditHandler([&](const commands::CanonicalEditRequest& request) {
            requests.append(request);
            return true;
        });
        workspace.show();
        QApplication::processEvents();
        auto* surface = workspace.interactionSurface();
        const QPointF center{surface->width() / 2.0, surface->height() / 2.0};
        const QString row = QString::fromLatin1(QTest::currentDataTag());
        const bool merging = row == QStringLiteral("merge-intermediate-first");
        const QPointF destination = merging ? controls.first() : origin + QPointF{8.0, -12.0};
        const bool recover = row == QStringLiteral("rejected-vertex-recovery");
        const QPointF attempted = recover ? controls[1] : destination;
        const auto pointer = [&](QEvent::Type type,
                                 const QPointF& scenePoint,
                                 Qt::MouseButton button,
                                 Qt::MouseButtons buttons) {
            const QPointF pixel = center + scenePoint;
            QMouseEvent event{type,
                              pixel,
                              QPointF{surface->mapToGlobal(pixel.toPoint())},
                              button,
                              buttons,
                              Qt::NoModifier};
            QApplication::sendEvent(surface, &event);
        };
        pointer(QEvent::MouseButtonPress, origin, Qt::LeftButton, Qt::LeftButton);
        pointer(QEvent::MouseMove, attempted, Qt::NoButton, Qt::LeftButton);
        if (row == QStringLiteral("canceled-vertex-retry")) {
            QKeyEvent cancel{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
            QApplication::sendEvent(surface, &cancel);
            pointer(QEvent::MouseButtonRelease, attempted, Qt::LeftButton, Qt::NoButton);
            QCOMPARE(requests.size(), qsizetype{0});
            QCOMPARE(workspace.sceneSurface()->scene(), decoded.scene);
            QCOMPARE(workspace.selection().size(), qsizetype{0});
            pointer(QEvent::MouseButtonPress, origin, Qt::LeftButton, Qt::LeftButton);
            pointer(QEvent::MouseMove, destination, Qt::NoButton, Qt::LeftButton);
        }
        QCOMPARE(requests.size(), qsizetype{0});
        QCOMPARE(workspace.sceneSurface()->scene(), decoded.scene);
        pointer(QEvent::MouseButtonRelease, attempted, Qt::LeftButton, Qt::NoButton);
        QCOMPARE(requests.size(), qsizetype{1});
        auto request = requests.first();
        QCOMPARE(request.commandId, QStringLiteral("modify.move"));
        if (attribute.isEmpty()) {
            QVERIFY(!request.attributes.contains(QStringLiteral("path_vertex_index")));
            QVERIFY(!request.attributes.contains(QStringLiteral("path_segment_index")));
            QVERIFY(!request.attributes.contains(QStringLiteral("endpoint_index")));
        } else {
            QCOMPARE(request.attributes.value(attribute).toString(), QString::number(gripIndex));
        }
        QJsonArray points;
        for (const auto& point : request.points) {
            points.append(QJsonArray{point.x(), point.y()});
        }
        if (recover) {
            const QString beforeRejection = revision.toString();
            const auto rejected = edit(request.commandId, points, {owner}, request.attributes);
            QVERIFY(!rejected.has_value());
            const auto unchanged = pathRequest(*client,
                                               protocol::generated::Method::ProjectDescribe,
                                               {{QStringLiteral("project_id"), projectId}});
            QVERIFY(unchanged.has_value());
            QCOMPARE(unchanged->value(QStringLiteral("revision")).toString(), beforeRejection);
            QCOMPARE(unchanged->value(QStringLiteral("drawing_scene")).toObject(), original);
            workspace.resolveCanonicalEdit(false);
            pointer(QEvent::MouseButtonPress, destination, Qt::LeftButton, Qt::LeftButton);
            pointer(QEvent::MouseButtonRelease, destination, Qt::LeftButton, Qt::NoButton);
            QCOMPARE(requests.size(), qsizetype{2});
            request = requests.last();
            QCOMPARE(request.attributes.value(attribute).toString(), QString::number(gripIndex));
            points = {};
            for (const auto& point : request.points) {
                points.append(QJsonArray{point.x(), point.y()});
            }
        }
        const auto modified = edit(request.commandId, points, {owner}, request.attributes);
        QVERIFY(modified.has_value());
        workspace.resolveCanonicalEdit(true);
        const auto changed = modified->value(QStringLiteral("drawing_scene")).toObject();
        QVector<QPointF> expected = controls;
        if (merging) {
            QVERIFY(request.attributes.value(QStringLiteral("merge_adjacent_vertices")).toBool());
            expected.removeAt(gripIndex - 1);
        } else if (attribute == QStringLiteral("path_segment_index")) {
            expected.insert(gripIndex, destination);
        } else if (!attribute.isEmpty()) {
            expected[gripIndex - 1] = destination;
        } else {
            for (auto& point : expected) {
                point += destination - origin;
            }
        }
        QJsonArray expectedPoints;
        for (const auto& point : expected) {
            expectedPoints.append(QJsonArray{point.x(), point.y()});
        }
        auto expectedItem = original.value(QStringLiteral("items")).toArray().first().toObject();
        expectedItem.insert(QStringLiteral("points"), expectedPoints);
        QCOMPARE(changed.value(QStringLiteral("items")).toArray().first().toObject(), expectedItem);
        const auto updatedScene = decodeDrawingScene(changed, Qt::black);
        QVERIFY(updatedScene.scene != nullptr);
        workspace.setScene(updatedScene.scene);
        const auto undone = edit(QStringLiteral("edit.undo"), {}, {}, {});
        QVERIFY(undone.has_value());
        QCOMPARE(undone->value(QStringLiteral("drawing_scene")).toObject(), original);
        const auto redone = edit(QStringLiteral("edit.redo"), {}, {}, {});
        QVERIFY(redone.has_value());
        QCOMPARE(redone->value(QStringLiteral("drawing_scene")).toObject(), changed);
        QVERIFY(pathRequest(*client,
                            protocol::generated::Method::ProjectSave,
                            {{QStringLiteral("project_id"), projectId},
                             {QStringLiteral("base_revision"), revision}})
                    .has_value());
        const auto reopened = pathRequest(
            *client,
            protocol::generated::Method::ProjectOpen,
            {{QStringLiteral("path"), path}, {QStringLiteral("mode"), QStringLiteral("drafting")}});
        QVERIFY(reopened.has_value());
        QCOMPARE(reopened->value(QStringLiteral("drawing_scene")).toObject(), changed);
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), protocol::ServiceProcess::State::Stopped, 10000);
    }
};
} // namespace aimora::studio::shell

QTEST_MAIN(aimora::studio::shell::PathVertexServiceTests)
#include "path_vertex_service_tests.moc"
