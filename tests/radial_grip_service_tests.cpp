// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/shell/drawing_scene_transport.hpp"
#include "aimora/studio/shell/local_service_configuration.hpp"
#include "aimora/studio/shell/studio_shell.hpp"

#include <QApplication>
#include <QEventLoop>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QTest>

namespace aimora::studio::shell {
namespace {
std::optional<QJsonObject> requestResult(protocol::ServiceClient& client,
                                         protocol::generated::Method method,
                                         const QJsonObject& parameters,
                                         QString& diagnostic) {
    QEventLoop loop;
    QTimer deadline;
    deadline.setSingleShot(true);
    std::optional<QJsonObject> result;
    QString requestId;
    diagnostic = QStringLiteral("No service response arrived.");
    const auto connection = QObject::connect(&client,
                                             &protocol::ServiceClient::responseReceived,
                                             &loop,
                                             [&](const QString& id,
                                                 bool ok,
                                                 const QJsonObject& payload,
                                                 const QString& code,
                                                 const QString& message) {
                                                 if (id != requestId) {
                                                     return;
                                                 }
                                                 if (ok) {
                                                     result = payload;
                                                     diagnostic.clear();
                                                 } else {
                                                     diagnostic =
                                                         code + QStringLiteral(": ") + message;
                                                 }
                                                 loop.quit();
                                             });
    QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
    requestId = client.sendRequest(method, parameters);
    if (!requestId.isEmpty()) {
        deadline.start(120000);
        loop.exec();
    }
    QObject::disconnect(connection);
    return result;
}
} // namespace

class RadialGripServiceTests final : public QObject {
    Q_OBJECT

  private slots:
    void affineEllipseGripsRoundTripThroughJulia_data() {
        QTest::addColumn<int>("axis");
        QTest::newRow("affine-first-positive") << 1;
        QTest::newRow("affine-second-positive") << 2;
        QTest::newRow("affine-first-negative") << -1;
        QTest::newRow("affine-second-negative") << -2;
    }

    void affineEllipseGripsRoundTripThroughJulia() {
        const QString program = qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE");
        const QString project = qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT");
        QVERIFY2(!program.isEmpty() && !project.isEmpty(),
                 "Real Julia configuration is mandatory for affine ellipse qualification.");
        QFETCH(int, axis);
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto configuration = localDrawingServiceConfiguration(program, project);
        QVERIFY(configuration.has_value());
        configuration->maximumAutomaticRestarts = 0;
        configuration->allowedRoots = QStringList{root.path()};
        protocol::ServiceProcess service{*configuration};
        service.start();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), protocol::ServiceProcess::State::Ready, 120000);
        auto* client = service.client();
        QVERIFY(client != nullptr);
        QString diagnostic;
        const QString path = root.filePath(QStringLiteral("ellipse-axes.aimora.yaml"));
        const auto created = requestResult(
            *client,
            protocol::generated::Method::ProjectCreate,
            QJsonObject{{QStringLiteral("path"), path},
                        {QStringLiteral("name"), QStringLiteral("Rotated ellipse grips")}},
            diagnostic);
        QVERIFY2(created.has_value(), qPrintable(diagnostic));
        const QString projectId = created->value(QStringLiteral("project_id")).toString();
        QJsonValue revision = created->value(QStringLiteral("revision"));
        int serial = 0;
        auto edit = [&](const QString& operation,
                        const QJsonArray& points,
                        const QJsonArray& owners,
                        const QJsonObject& attributes) {
            const auto result =
                requestResult(*client,
                              protocol::generated::Method::SemanticCommit,
                              QJsonObject{{QStringLiteral("project_id"), projectId},
                                          {QStringLiteral("base_revision"), revision},
                                          {QStringLiteral("transaction_id"),
                                           QStringLiteral("ellipse-axis-edit-%1").arg(++serial)},
                                          {QStringLiteral("operation"), operation},
                                          {QStringLiteral("points"), points},
                                          {QStringLiteral("semantic_ids"), owners},
                                          {QStringLiteral("attributes"), attributes}},
                              diagnostic);
            if (result.has_value()) {
                revision = result->value(QStringLiteral("revision"));
            }
            return result;
        };
        const auto drawn = edit(QStringLiteral("draw.ellipse"),
                                QJsonArray{QJsonArray{-20.0, -10.0}, QJsonArray{20.0, 10.0}},
                                {},
                                {});
        QVERIFY2(drawn.has_value(), qPrintable(diagnostic));
        const auto initial =
            decodeDrawingScene(drawn->value(QStringLiteral("drawing_scene")).toObject(), Qt::black);
        QCOMPARE(initial.ownerIds.size(), qsizetype{1});
        const QString owner = initial.ownerIds.values().front();
        const auto rotated =
            edit(QStringLiteral("modify.rotate"),
                 QJsonArray{QJsonValue{QJsonArray{0.0, 0.0}}},
                 QJsonArray{owner},
                 QJsonObject{{QStringLiteral("angle_degrees"), QStringLiteral("45")}});
        QVERIFY2(rotated.has_value(), qPrintable(diagnostic));
        const QJsonObject original = rotated->value(QStringLiteral("drawing_scene")).toObject();
        const auto decoded = decodeDrawingScene(original, Qt::black);
        QVERIFY(decoded.scene != nullptr);
        const QJsonArray axes = original.value(QStringLiteral("items"))
                                    .toArray()
                                    .first()
                                    .toObject()
                                    .value(QStringLiteral("ellipse_bounds"))
                                    .toArray();
        QCOMPARE(axes.size(), 3);
        const auto point = [](const QJsonValue& value) {
            const auto coordinates = value.toArray();
            return QPointF{coordinates[0].toDouble(), coordinates[1].toDouble()};
        };
        const QPointF ellipseCenter = point(axes[0]);
        const QPointF positive = point(axes[axis < 0 ? -axis : axis]);
        const QPointF origin = axis < 0 ? ellipseCenter * 2.0 - positive : positive;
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
        const QPoint center{surface->width() / 2, surface->height() / 2};
        const QPoint grip = center + origin.toPoint();
        const QPoint finish = center + (origin * 2.0).toPoint();
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, grip);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, grip);
        QVERIFY(requests.isEmpty());
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, grip);
        QTest::mouseMove(surface, finish);
        QVERIFY(requests.isEmpty());
        QCOMPARE(workspace.sceneSurface()->scene(), decoded.scene);
        QKeyEvent escape{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
        QApplication::sendEvent(surface, &escape);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, finish);
        QVERIFY(requests.isEmpty());
        QCOMPARE(workspace.selection().size(), qsizetype{0});
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, grip);
        QTest::mouseMove(surface, center);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, center);
        QCOMPARE(requests.size(), qsizetype{1});
        QCOMPARE(requests.first().commandId, QStringLiteral("modify.move"));
        QCOMPARE(requests.first().attributes.value(QStringLiteral("ellipse_axis_index")).toString(),
                 QString::number(axis));
        const auto submit = [&](const commands::CanonicalEditRequest& request) {
            QJsonArray points;
            for (const auto& coordinate : request.points) {
                points.append(QJsonArray{coordinate.x(), coordinate.y()});
            }
            return edit(request.commandId, points, QJsonArray{owner}, request.attributes);
        };
        QVERIFY(!submit(requests.first()).has_value());
        workspace.resolveCanonicalEdit(false);
        requests.clear();
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, finish);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, finish);
        QCOMPARE(requests.size(), qsizetype{1});
        QCOMPARE(requests.first().attributes.value(QStringLiteral("ellipse_axis_index")).toString(),
                 QString::number(axis));
        const auto accepted = submit(requests.first());
        QVERIFY2(accepted.has_value(), qPrintable(diagnostic));
        const QJsonObject changed = accepted->value(QStringLiteral("drawing_scene")).toObject();
        const QJsonArray changedAxes = changed.value(QStringLiteral("items"))
                                           .toArray()
                                           .first()
                                           .toObject()
                                           .value(QStringLiteral("ellipse_bounds"))
                                           .toArray();
        QCOMPARE(changedAxes[0], axes[0]);
        const int index = axis < 0 ? -axis : axis;
        QCOMPARE(changedAxes[3 - index], axes[3 - index]);
        const QPointF destination = QPointF{finish - center};
        QCOMPARE(point(changedAxes[index]),
                 axis < 0 ? ellipseCenter * 2.0 - destination : destination);
        const auto undone = edit(QStringLiteral("edit.undo"), {}, {}, {});
        QVERIFY2(undone.has_value(), qPrintable(diagnostic));
        QCOMPARE(undone->value(QStringLiteral("drawing_scene")).toObject(), original);
        const auto redone = edit(QStringLiteral("edit.redo"), {}, {}, {});
        QVERIFY2(redone.has_value(), qPrintable(diagnostic));
        QCOMPARE(redone->value(QStringLiteral("drawing_scene")).toObject(), changed);
        const auto saved = requestResult(*client,
                                         protocol::generated::Method::ProjectSave,
                                         QJsonObject{{QStringLiteral("project_id"), projectId},
                                                     {QStringLiteral("base_revision"), revision}},
                                         diagnostic);
        QVERIFY2(saved.has_value(), qPrintable(diagnostic));
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(
            service.state(), protocol::ServiceProcess::State::Stopped, 120000);
        protocol::ServiceProcess fresh{*configuration};
        fresh.start();
        QTRY_COMPARE_WITH_TIMEOUT(fresh.state(), protocol::ServiceProcess::State::Ready, 120000);
        QVERIFY(fresh.client() != nullptr);
        const auto reopened =
            requestResult(*fresh.client(),
                          protocol::generated::Method::ProjectOpen,
                          QJsonObject{{QStringLiteral("path"), path},
                                      {QStringLiteral("mode"), QStringLiteral("drafting")}},
                          diagnostic);
        QVERIFY2(reopened.has_value(), qPrintable(diagnostic));
        QCOMPARE(reopened->value(QStringLiteral("drawing_scene")).toObject(), changed);
        fresh.stop();
        QTRY_COMPARE_WITH_TIMEOUT(fresh.state(), protocol::ServiceProcess::State::Stopped, 120000);
    }

    void arcPointRequestsRoundTripThroughJulia() {
        const QString program = qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE");
        const QString project = qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT");
        if (program.isEmpty() || project.isEmpty()) {
            QSKIP("Julia service configuration is required for connected qualification.");
        }
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto configuration = localDrawingServiceConfiguration(program, project);
        QVERIFY(configuration.has_value());
        configuration->maximumAutomaticRestarts = 0;
        configuration->allowedRoots = QStringList{root.path()};
        protocol::ServiceProcess service{*configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == protocol::ServiceProcess::State::Ready ||
                                     service.state() == protocol::ServiceProcess::State::Failed,
                                 120000);
        QCOMPARE(service.state(), protocol::ServiceProcess::State::Ready);
        auto* client = service.client();
        QVERIFY(client != nullptr);
        QString diagnostic;
        const QString path = root.filePath(QStringLiteral("arc-points.aimora.yaml"));
        const auto created = requestResult(
            *client,
            protocol::generated::Method::ProjectCreate,
            QJsonObject{{QStringLiteral("path"), path},
                        {QStringLiteral("name"), QStringLiteral("Arc point editing")}},
            diagnostic);
        QVERIFY2(created.has_value(), qPrintable(diagnostic));
        const QString projectId = created->value(QStringLiteral("project_id")).toString();
        QJsonValue revision = created->value(QStringLiteral("revision"));
        int serial = 0;
        auto edit = [&](const QString& operation,
                        const QJsonArray& points,
                        const QJsonArray& owners,
                        const QJsonObject& attributes) {
            const auto result =
                requestResult(*client,
                              protocol::generated::Method::SemanticCommit,
                              QJsonObject{{QStringLiteral("project_id"), projectId},
                                          {QStringLiteral("base_revision"), revision},
                                          {QStringLiteral("transaction_id"),
                                           QStringLiteral("arc-point-edit-%1").arg(++serial)},
                                          {QStringLiteral("operation"), operation},
                                          {QStringLiteral("points"), points},
                                          {QStringLiteral("semantic_ids"), owners},
                                          {QStringLiteral("attributes"), attributes}},
                              diagnostic);
            if (result.has_value()) {
                revision = result->value(QStringLiteral("revision"));
            }
            return result;
        };
        const std::array<QPointF, 3> controls{
            QPointF{-20.0, 0.0}, QPointF{8.0, -18.0}, QPointF{20.0, 0.0}};
        const auto drawn =
            edit(QStringLiteral("draw.arc"),
                 QJsonArray{QJsonArray{-20.0, 0.0}, QJsonArray{8.0, -18.0}, QJsonArray{20.0, 0.0}},
                 {},
                 {});
        QVERIFY2(drawn.has_value(), qPrintable(diagnostic));
        const QJsonObject original = drawn->value(QStringLiteral("drawing_scene")).toObject();
        const auto decoded = decodeDrawingScene(original, Qt::black);
        QVERIFY(decoded.scene != nullptr);
        QCOMPARE(decoded.ownerIds.size(), qsizetype{1});
        const QString owner = decoded.ownerIds.values().value(0);
        QVERIFY(!owner.isEmpty());
        const quint64 itemId = decoded.ownerIds.keys().value(0);
        QJsonObject lastSavedScene;
        for (int index = 1; index <= 3; ++index) {
            DrawingWorkspace workspace;
            workspace.resize(400, 300);
            workspace.setScene(decoded.scene);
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
            static_cast<void>(workspace.selectAllDrawingItems());
            const QPointF origin = controls[static_cast<std::size_t>(index - 1)];
            const QPointF destination = origin + QPointF{3.25, -4.5};
            auto* surface = workspace.childAt(QPoint{200, 150});
            QVERIFY(surface != nullptr);
            for (const int key : {Qt::Key_Right, Qt::Key_Delete}) {
                QKeyEvent keyboardEdit{QEvent::KeyPress, key, Qt::NoModifier};
                QApplication::sendEvent(surface, &keyboardEdit);
                QCOMPARE(requests.size(), qsizetype{1});
                const auto keyboardRequest = requests.first();
                QCOMPARE(keyboardRequest.selectedItemIds, QVector<quint64>{itemId});
                QJsonArray keyboardPoints;
                for (const auto& point : keyboardRequest.points) {
                    keyboardPoints.append(QJsonArray{point.x(), point.y()});
                }
                const auto keyboardChanged = edit(keyboardRequest.commandId,
                                                  keyboardPoints,
                                                  QJsonArray{owner},
                                                  keyboardRequest.attributes);
                QVERIFY2(keyboardChanged.has_value(), qPrintable(diagnostic));
                QVERIFY(keyboardChanged->value(QStringLiteral("drawing_scene")).toObject() !=
                        original);
                const auto keyboardUndone = edit(QStringLiteral("edit.undo"), {}, {}, {});
                QVERIFY2(keyboardUndone.has_value(), qPrintable(diagnostic));
                QCOMPARE(keyboardUndone->value(QStringLiteral("drawing_scene")).toObject(),
                         original);
                workspace.setScene(decoded.scene);
                static_cast<void>(workspace.selectAllDrawingItems());
                requests.clear();
            }
            const QPoint center{surface->width() / 2, surface->height() / 2};
            const QPoint start = center + origin.toPoint();
            const QPoint finish = center + destination.toPoint();
            const auto pointerEvent = [&](QEvent::Type type,
                                          const QPoint& position,
                                          Qt::MouseButton button,
                                          Qt::MouseButtons buttons) {
                QMouseEvent event{type,
                                  QPointF{position},
                                  QPointF{surface->mapToGlobal(position)},
                                  button,
                                  buttons,
                                  Qt::NoModifier};
                QApplication::sendEvent(surface, &event);
            };
            workspace.setCanonicalEditConfirmationRequired(true);
            const QImage beforeMove = surface->grab().toImage();
            QVERIFY(workspace.executeCommandText(QStringView{u"move"}));
            pointerEvent(QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
            pointerEvent(QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton);
            const QPoint moveDestination = center + QPoint{40, 40};
            pointerEvent(QEvent::MouseMove, moveDestination, Qt::NoButton, Qt::NoButton);
            const QImage moving = surface->grab().toImage();
            const qreal ratio = moving.devicePixelRatio();
            const QPoint throughPreview = center + controls[1].toPoint() + QPoint{40, 40};
            const QRect previewPatch{qRound(static_cast<qreal>(throughPreview.x() - 3) * ratio),
                                     qRound(static_cast<qreal>(throughPreview.y() - 3) * ratio),
                                     qRound(6.0 * ratio),
                                     qRound(6.0 * ratio)};
            QVERIFY(moving.rect().contains(previewPatch));
            QVERIFY(beforeMove.copy(previewPatch) != moving.copy(previewPatch));
            QCOMPARE(workspace.sceneSurface()->scene(), decoded.scene);
            QCOMPARE(requests.size(), qsizetype{0});
            QKeyEvent cancelMove{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
            QApplication::sendEvent(surface, &cancelMove);
            static_cast<void>(workspace.selectAllDrawingItems());
            QCOMPARE(surface->grab().toImage().copy(previewPatch), beforeMove.copy(previewPatch));
            const QPoint invalidDestination =
                center + controls[static_cast<std::size_t>(index % 3)].toPoint();
            pointerEvent(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
            pointerEvent(QEvent::MouseMove, invalidDestination, Qt::NoButton, Qt::LeftButton);
            pointerEvent(
                QEvent::MouseButtonRelease, invalidDestination, Qt::LeftButton, Qt::NoButton);
            QCOMPARE(requests.size(), qsizetype{1});
            QJsonArray invalidPoints;
            for (const auto& point : requests.first().points) {
                invalidPoints.append(QJsonArray{point.x(), point.y()});
            }
            const auto rejected = edit(requests.first().commandId,
                                       invalidPoints,
                                       QJsonArray{owner},
                                       requests.first().attributes);
            QVERIFY(!rejected.has_value());
            workspace.resolveCanonicalEdit(false);
            requests.clear();
            pointerEvent(QEvent::MouseButtonPress, finish, Qt::LeftButton, Qt::LeftButton);
            pointerEvent(QEvent::MouseButtonRelease, finish, Qt::LeftButton, Qt::NoButton);
            QCOMPARE(requests.size(), qsizetype{1});
            QCOMPARE(requests.first().points,
                     QVector<QPointF>({origin, QPointF{destination.toPoint()}}));
            QJsonArray recoveredPoints;
            for (const auto& point : requests.first().points) {
                recoveredPoints.append(QJsonArray{point.x(), point.y()});
            }
            const auto recovered = edit(requests.first().commandId,
                                        recoveredPoints,
                                        QJsonArray{owner},
                                        requests.first().attributes);
            QVERIFY2(recovered.has_value(), qPrintable(diagnostic));
            const auto recoveryUndone = edit(QStringLiteral("edit.undo"), {}, {}, {});
            QVERIFY2(recoveryUndone.has_value(), qPrintable(diagnostic));
            QCOMPARE(recoveryUndone->value(QStringLiteral("drawing_scene")).toObject(), original);
            workspace.resolveCanonicalEdit(true);
            workspace.setCanonicalEditConfirmationRequired(false);
            workspace.setScene(decoded.scene);
            static_cast<void>(workspace.selectAllDrawingItems());
            requests.clear();
            pointerEvent(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
            pointerEvent(QEvent::MouseButtonRelease, start, Qt::LeftButton, Qt::NoButton);
            QCOMPARE(requests.size(), qsizetype{0});
            pointerEvent(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
            pointerEvent(QEvent::MouseMove, finish, Qt::NoButton, Qt::LeftButton);
            QKeyEvent escape{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
            QApplication::sendEvent(surface, &escape);
            pointerEvent(QEvent::MouseButtonRelease, finish, Qt::LeftButton, Qt::NoButton);
            QCOMPARE(requests.size(), qsizetype{0});
            static_cast<void>(workspace.selectAllDrawingItems());
            pointerEvent(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
            pointerEvent(QEvent::MouseMove, finish, Qt::NoButton, Qt::LeftButton);
            QCOMPARE(requests.size(), qsizetype{0});
            pointerEvent(QEvent::MouseButtonRelease, finish, Qt::LeftButton, Qt::NoButton);
            QCOMPARE(requests.size(), qsizetype{1});
            const auto& request = requests.first();
            QCOMPARE(request.points, QVector<QPointF>({origin, QPointF{destination.toPoint()}}));
            QCOMPARE(request.selectedItemIds, QVector<quint64>{itemId});
            QCOMPARE(request.attributes.value(QStringLiteral("arc_point_index")).toString(),
                     QString::number(index));
            QJsonArray points;
            for (const auto& point : request.points) {
                points.append(QJsonArray{point.x(), point.y()});
            }
            const auto changed =
                edit(request.commandId, points, QJsonArray{owner}, request.attributes);
            QVERIFY2(changed.has_value(), qPrintable(diagnostic));
            const QJsonObject accepted = changed->value(QStringLiteral("drawing_scene")).toObject();
            QVERIFY(accepted != original);
            const auto changedScene = decodeDrawingScene(accepted, Qt::black);
            QVERIFY(changedScene.scene != nullptr);
            QCOMPARE(changedScene.ownerIds, decoded.ownerIds);
            QCOMPARE(changedScene.scene->segments().analyticRadials.size(), qsizetype{1});
            auto expected = controls;
            expected[static_cast<std::size_t>(index - 1)] = request.points.last();
            QCOMPARE(changedScene.scene->segments().analyticRadials.first().definingPoints,
                     expected);
            const auto undone = edit(QStringLiteral("edit.undo"), {}, {}, {});
            QVERIFY2(undone.has_value(), qPrintable(diagnostic));
            QCOMPARE(undone->value(QStringLiteral("drawing_scene")).toObject(), original);
            const auto redone = edit(QStringLiteral("edit.redo"), {}, {}, {});
            QVERIFY2(redone.has_value(), qPrintable(diagnostic));
            QCOMPARE(redone->value(QStringLiteral("drawing_scene")).toObject(), accepted);
            const auto saved =
                requestResult(*client,
                              protocol::generated::Method::ProjectSave,
                              QJsonObject{{QStringLiteral("project_id"), projectId},
                                          {QStringLiteral("base_revision"), revision}},
                              diagnostic);
            QVERIFY2(saved.has_value(), qPrintable(diagnostic));
            lastSavedScene = accepted;
            const auto restored = edit(QStringLiteral("edit.undo"), {}, {}, {});
            QVERIFY2(restored.has_value(), qPrintable(diagnostic));
            QCOMPARE(restored->value(QStringLiteral("drawing_scene")).toObject(), original);
        }
        const auto closed = requestResult(*client,
                                          protocol::generated::Method::ProjectClose,
                                          QJsonObject{{QStringLiteral("project_id"), projectId}},
                                          diagnostic);
        QVERIFY2(closed.has_value(), qPrintable(diagnostic));
        const auto reopened =
            requestResult(*client,
                          protocol::generated::Method::ProjectOpen,
                          QJsonObject{{QStringLiteral("path"), path},
                                      {QStringLiteral("mode"), QStringLiteral("drafting")}},
                          diagnostic);
        QVERIFY2(reopened.has_value(), qPrintable(diagnostic));
        QCOMPARE(reopened->value(QStringLiteral("drawing_scene")).toObject(), lastSavedScene);
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), protocol::ServiceProcess::State::Stopped, 10000);
    }

    void mouseRadiusEditsRoundTripThroughJulia_data() {
        QTest::addColumn<bool>("circle");
        QTest::addColumn<bool>("vertical");
        QTest::newRow("circle-horizontal") << true << false;
        QTest::newRow("circle-vertical") << true << true;
        QTest::newRow("ellipse-horizontal") << false << false;
        QTest::newRow("ellipse-vertical") << false << true;
    }

    void mouseRadiusEditsRoundTripThroughJulia() {
        QFETCH(bool, circle);
        QFETCH(bool, vertical);
        const QString program = qEnvironmentVariable("AIMORA_NATIVE_JULIA_EXECUTABLE");
        const QString project = qEnvironmentVariable("AIMORA_NATIVE_SERVICE_PROJECT");
        if (program.isEmpty() || project.isEmpty()) {
            QSKIP(
                "Set the native Julia executable and service project for connected qualification.");
        }
        auto configuration = localDrawingServiceConfiguration(program, project);
        QVERIFY(configuration.has_value());
        QTemporaryDir root;
        QVERIFY(root.isValid());
        configuration->allowedRoots = QStringList{root.path()};
        configuration->maximumAutomaticRestarts = 0;
        protocol::ServiceProcess service{*configuration};
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.state() == protocol::ServiceProcess::State::Ready ||
                                     service.state() == protocol::ServiceProcess::State::Failed,
                                 120000);
        QVERIFY2(service.state() == protocol::ServiceProcess::State::Ready,
                 qPrintable(service.failureMessage()));
        auto* client = service.client();
        QVERIFY(client != nullptr);
        QString diagnostic;
        const QString path = root.filePath(QStringLiteral("radius.aimora.yaml"));
        const auto created =
            requestResult(*client,
                          protocol::generated::Method::ProjectCreate,
                          {{QStringLiteral("path"), path},
                           {QStringLiteral("name"), QStringLiteral("Radius editing")}},
                          diagnostic);
        QVERIFY2(created.has_value(), qPrintable(diagnostic));
        const QString projectId = created->value(QStringLiteral("project_id")).toString();
        QJsonValue revision = created->value(QStringLiteral("revision"));
        int serial = 0;
        const auto edit = [&](const QString& operation,
                              const QJsonArray& points,
                              const QJsonArray& owners,
                              const QJsonObject& attributes) {
            ++serial;
            auto result = requestResult(
                *client,
                protocol::generated::Method::SemanticCommit,
                {{QStringLiteral("project_id"), projectId},
                 {QStringLiteral("base_revision"), revision},
                 {QStringLiteral("transaction_id"), QStringLiteral("radius-edit-%1").arg(serial)},
                 {QStringLiteral("operation"), operation},
                 {QStringLiteral("points"), points},
                 {QStringLiteral("semantic_ids"), owners},
                 {QStringLiteral("attributes"), attributes}},
                diagnostic);
            if (result.has_value()) {
                revision = result->value(QStringLiteral("revision"));
            }
            return result;
        };
        const QJsonArray definingPoints =
            circle ? QJsonArray{QJsonArray{0.0, 0.0}, QJsonArray{20.0, 0.0}}
                   : QJsonArray{QJsonArray{-20.0, -10.0}, QJsonArray{20.0, 10.0}};
        const auto drawn =
            edit(circle ? QStringLiteral("draw.circle") : QStringLiteral("draw.ellipse"),
                 definingPoints,
                 {},
                 {});
        QVERIFY2(drawn.has_value(), qPrintable(diagnostic));
        const QJsonObject original = drawn->value(QStringLiteral("drawing_scene")).toObject();
        const auto decoded = decodeDrawingScene(original, Qt::black);
        QVERIFY2(decoded.error.isEmpty(), qPrintable(decoded.error));
        QVERIFY(decoded.scene != nullptr);
        QCOMPARE(decoded.ownerIds.size(), 1);
        const QString owner = decoded.ownerIds.values().value(0);
        QVERIFY(!owner.isEmpty());
        DrawingWorkspace workspace;
        workspace.resize(400, 300);
        workspace.setScene(decoded.scene);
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
        auto* surface = workspace.interactionSurface();
        const QPoint center{surface->width() / 2, surface->height() / 2};
        const int radius = vertical ? (circle ? 20 : 10) : 20;
        const QPoint grip = center + (vertical ? QPoint{0, radius} : QPoint{radius, 0});
        const QPoint destination =
            center + (vertical ? QPoint{0, radius * 2} : QPoint{radius * 2, 0});
        QCOMPARE(workspace.selection().size(), qsizetype{0});
        QString rejection;
        workspace.setEditRejectionHandler([&](const QString& message) { rejection = message; });
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, grip);
        QTest::mouseMove(surface, center);
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, center);
        QVERIFY(requests.isEmpty());
        QVERIFY(rejection.contains(circle ? QStringLiteral("positive radius")
                                         : QStringLiteral("positive radii")));
        QCOMPARE(workspace.sceneSurface()->scene(), decoded.scene);
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, grip);
        QTest::mouseMove(surface, destination);
        QVERIFY(requests.isEmpty());
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, destination);
        QCOMPARE(requests.size(), 1);
        QJsonArray points;
        for (const auto& point : requests.first().points) {
            points.append(QJsonArray{point.x(), point.y()});
        }
        const auto resized = edit(
            requests.first().commandId, points, QJsonArray{owner}, requests.first().attributes);
        QVERIFY2(resized.has_value(), qPrintable(diagnostic));
        QCOMPARE(resized->value(QStringLiteral("status")).toString(), QStringLiteral("accepted"));
        const QJsonObject accepted = resized->value(QStringLiteral("drawing_scene")).toObject();
        QVERIFY(accepted != original);
        const auto resizedScene = decodeDrawingScene(accepted, Qt::black);
        QVERIFY2(resizedScene.error.isEmpty(), qPrintable(resizedScene.error));
        QCOMPARE(resizedScene.ownerIds, decoded.ownerIds);
        QCOMPARE(resizedScene.scene->segments().analyticRadials.size(), 1);
        const auto& radial = resizedScene.scene->segments().analyticRadials.first();
        QCOMPARE(radial.center, QPointF{});
        QCOMPARE(radial.radiusX, circle || !vertical ? 40.0 : 20.0);
        QCOMPARE(radial.radiusY, circle ? 40.0 : vertical ? 20.0 : 10.0);
        const auto undone = edit(QStringLiteral("edit.undo"), {}, {}, {});
        QVERIFY2(undone.has_value(), qPrintable(diagnostic));
        QCOMPARE(undone->value(QStringLiteral("drawing_scene")).toObject(), original);
        const auto redone = edit(QStringLiteral("edit.redo"), {}, {}, {});
        QVERIFY2(redone.has_value(), qPrintable(diagnostic));
        QCOMPARE(redone->value(QStringLiteral("drawing_scene")).toObject(), accepted);
        const auto saved = requestResult(*client,
                                         protocol::generated::Method::ProjectSave,
                                         {{QStringLiteral("project_id"), projectId},
                                          {QStringLiteral("base_revision"), revision}},
                                         diagnostic);
        QVERIFY2(saved.has_value(), qPrintable(diagnostic));
        const auto closed = requestResult(*client,
                                          protocol::generated::Method::ProjectClose,
                                          {{QStringLiteral("project_id"), projectId}},
                                          diagnostic);
        QVERIFY2(closed.has_value(), qPrintable(diagnostic));
        const auto reopened = requestResult(
            *client,
            protocol::generated::Method::ProjectOpen,
            {{QStringLiteral("path"), path}, {QStringLiteral("mode"), QStringLiteral("drafting")}},
            diagnostic);
        QVERIFY2(reopened.has_value(), qPrintable(diagnostic));
        QCOMPARE(reopened->value(QStringLiteral("drawing_scene")).toObject(), accepted);
        service.stop();
        QTRY_COMPARE_WITH_TIMEOUT(service.state(), protocol::ServiceProcess::State::Stopped, 10000);
    }
};
} // namespace aimora::studio::shell

QTEST_MAIN(aimora::studio::shell::RadialGripServiceTests)
#include "radial_grip_service_tests.moc"
