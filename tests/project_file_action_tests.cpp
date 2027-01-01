// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/protocol/service_client.hpp"
#include "aimora/studio/shell/studio_shell.hpp"

#include <QAction>
#include <QCoreApplication>
#include <QFileDialog>
#include <QJsonArray>
#include <QLocalServer>
#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QUuid>
#include <memory>

class ProjectDialogCancellation final : public QObject {
  public:
    ProjectDialogCancellation() {
        previousNativeDialogSetting_ = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
        qApp->installEventFilter(this);
    }
    ~ProjectDialogCancellation() override {
        qApp->removeEventFilter(this);
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, previousNativeDialogSetting_);
    }
    [[nodiscard]] int observedDialogs() const {
        return observedDialogs_;
    }

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Show) {
            if (auto* dialog = qobject_cast<QFileDialog*>(watched); dialog != nullptr) {
                ++observedDialogs_;
                QTimer::singleShot(0, dialog, &QDialog::reject);
            }
        }
        return QObject::eventFilter(watched, event);
    }

  private:
    bool previousNativeDialogSetting_{false};
    int observedDialogs_{0};
};

class ProjectFileActionTests final : public QObject {
    Q_OBJECT
  private slots:
    void authenticatedServiceEnablesAdvertisedProjectActions() {
        using namespace aimora::studio::protocol;
        QTemporaryDir directory;
        QSettings settings{directory.filePath(QStringLiteral("interface.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController theme{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{theme, settings};
        QLocalServer server;
        const QString endpoint = QStringLiteral("a-") +
                                 QUuid::createUuid().toString(QUuid::WithoutBraces);
        QVERIFY2(server.listen(endpoint), qPrintable(server.errorString()));
        connect(&server, &QLocalServer::newConnection, &server, [&server]() {
            auto* peer = server.nextPendingConnection();
            const auto buffer = std::make_shared<QByteArray>();
            connect(peer, &QLocalSocket::readyRead, peer, [peer, buffer]() {
                buffer->append(peer->readAll());
                const auto frame = takeFrame(*buffer);
                if (frame.status != FrameDecodeStatus::Complete || !frame.frame) {
                    return;
                }
                const auto request = decodeControlMessage(*frame.frame);
                QVERIFY(request.has_value());
                QCOMPARE(request->value(QStringLiteral("method")).toString(),
                         QStringLiteral("service.hello"));
                QJsonArray capabilities;
                for (const auto capability : generated::capabilities) {
                    capabilities.append(QString::fromLatin1(
                        capability.data(), static_cast<qsizetype>(capability.size())));
                }
                const QString protocolVersion =
                    QString::fromLatin1(generated::protocolVersion.data(),
                                        static_cast<qsizetype>(generated::protocolVersion.size()));
                const QString serviceVersion =
                    QString::fromLatin1(generated::serviceVersion.data(),
                                        static_cast<qsizetype>(generated::serviceVersion.size()));
                const QJsonObject result{{QStringLiteral("authenticated"), true},
                                         {QStringLiteral("protocol_version"), protocolVersion},
                                         {QStringLiteral("service_version"), serviceVersion},
                                         {QStringLiteral("capabilities"), capabilities}};
                const QJsonObject response{
                    {QStringLiteral("protocol_version"), protocolVersion},
                    {QStringLiteral("request_id"), request->value(QStringLiteral("request_id"))},
                    {QStringLiteral("ok"), true},
                    {QStringLiteral("result"), result}};
                const QByteArray encoded = encodeControlMessage(response);
                QCOMPARE(peer->write(encoded), static_cast<qint64>(encoded.size()));
                peer->flush();
            });
        });
        ClientConfiguration configuration;
        configuration.endpoint = endpoint;
        configuration.sessionToken = QByteArray(64, 'a');
        ServiceClient client{configuration};
        window.bindProjectService(&client);
        client.connectToService();
        QTRY_VERIFY(client.isReady());
        QVERIFY(window.commandAction(QStringView{u"file.new"})->isEnabled());
        QVERIFY(window.commandAction(QStringView{u"file.open"})->isEnabled());
        window.bindProjectService(nullptr);
        QVERIFY(!window.commandAction(QStringView{u"file.new"})->isEnabled());
        QVERIFY(!window.commandAction(QStringView{u"file.open"})->isEnabled());
        window.bindProjectService(&client);
        QVERIFY(window.commandAction(QStringView{u"file.open"})->isEnabled());
        {
            ProjectDialogCancellation cancellation;
            QCOMPARE(client.pendingRequestCount(), qsizetype{0});
            window.commandAction(QStringView{u"file.new"})->trigger();
            QCOMPARE(cancellation.observedDialogs(), 1);
            QCOMPARE(client.pendingRequestCount(), qsizetype{0});
            QVERIFY(!window.isWindowModified());
            window.commandAction(QStringView{u"file.open"})->trigger();
            QCOMPARE(cancellation.observedDialogs(), 2);
            QCOMPARE(client.pendingRequestCount(), qsizetype{0});
            QVERIFY(!window.isWindowModified());
        }
        {
            ProjectDialogCancellation cancellation;
            QList<bool> requestedOperations;
            window.setProjectFileActionHandler(
                [&requestedOperations](bool create) { requestedOperations.append(create); });
            window.commandAction(QStringView{u"file.new"})->trigger();
            window.commandAction(QStringView{u"file.open"})->trigger();
            QCOMPARE(requestedOperations, (QList<bool>{true, false}));
            QCOMPARE(cancellation.observedDialogs(), 0);
            QCOMPARE(client.pendingRequestCount(), qsizetype{0});
            window.setProjectFileActionHandler({});
        }
        client.close();
        QTRY_VERIFY(!window.commandAction(QStringView{u"file.open"})->isEnabled());
        QVERIFY(!window.commandAction(QStringView{u"file.new"})->isEnabled());
    }

    void unavailableServiceNeverEnablesProjectActions() {
        QTemporaryDir directory;
        QSettings settings{directory.filePath(QStringLiteral("interface.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController theme{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{theme, settings};
        auto* create = window.commandAction(QStringView{u"file.new"});
        auto* open = window.commandAction(QStringView{u"file.open"});
        if (create == nullptr) {
            QFAIL("Missing required test object: create");
        }
        if (open == nullptr) {
            QFAIL("Missing required test object: open");
        }
        QVERIFY(!create->isEnabled());
        QVERIFY(!open->isEnabled());
        QCOMPARE(create->shortcut(), QKeySequence{QKeySequence::New});
        QCOMPARE(open->shortcut(), QKeySequence{QKeySequence::Open});
        window.bindProjectService(nullptr);
        QVERIFY(!create->isEnabled());
        QVERIFY(!open->isEnabled());
    }

    void unreadyRebindingAndDestructionRemainSafe() {
        using namespace aimora::studio::protocol;
        QTemporaryDir directory;
        QSettings settings{directory.filePath(QStringLiteral("interface.ini")),
                           QSettings::IniFormat};
        aimora::studio::themes::ThemeSettings themeSettings{settings};
        aimora::studio::themes::ThemeController theme{*qApp, themeSettings};
        aimora::studio::shell::StudioMainWindow window{theme, settings};
        auto client = std::make_unique<ServiceClient>(ClientConfiguration{});
        for (int binding = 0; binding < 8; ++binding) {
            window.bindProjectService(client.get());
            QVERIFY(!window.commandAction(QStringView{u"file.new"})->isEnabled());
            QVERIFY(!window.commandAction(QStringView{u"file.open"})->isEnabled());
            window.bindProjectService(nullptr);
        }
        window.bindProjectService(client.get());
        client.reset();
        QCoreApplication::processEvents();
        QVERIFY(!window.commandAction(QStringView{u"file.new"})->isEnabled());
        QVERIFY(!window.commandAction(QStringView{u"file.open"})->isEnabled());
    }
};

QTEST_MAIN(ProjectFileActionTests)
#include "project_file_action_tests.moc"
