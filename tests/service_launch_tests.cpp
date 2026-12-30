// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/protocol/service_process.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <cstdio>

#if defined(Q_OS_WIN)
#include <windows.h>
#elif defined(Q_OS_UNIX)
#include <cerrno>
#include <csignal>
#endif

namespace {

bool processIsAlive(qint64 pid) {
    if (pid <= 0) {
        return false;
    }
#if defined(Q_OS_WIN)
    HANDLE handle = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (handle == nullptr) {
        return false;
    }
    const DWORD waitResult = WaitForSingleObject(handle, 0);
    CloseHandle(handle);
    return waitResult == WAIT_TIMEOUT;
#elif defined(Q_OS_UNIX)
    return ::kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM;
#else
    return false;
#endif
}

} // namespace

using aimora::studio::protocol::ServiceLaunchConfiguration;
using aimora::studio::protocol::ServiceProcess;

class ServiceLaunchTests final : public QObject {
    Q_OBJECT

  private slots:
    void stopCancelsQueuedAutomaticRestart() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        ServiceLaunchConfiguration configuration;
        configuration.program = QCoreApplication::applicationFilePath();
        configuration.programArguments =
            QStringList{QStringLiteral("--exit-service-without-ready")};
        configuration.allowedRoots = QStringList{root.path()};
        configuration.startupTimeoutMs = 5000;
        configuration.maximumAutomaticRestarts = 1;
        ServiceProcess process{configuration};
        QSignalSpy restarts{&process, &ServiceProcess::restarted};
        QSignalSpy failures{&process, &ServiceProcess::failed};
        QSignalSpy states{&process, &ServiceProcess::stateChanged};
        connect(&process, &ServiceProcess::restarted, &process, &ServiceProcess::stop);
        process.start();
        QTRY_COMPARE_WITH_TIMEOUT(restarts.count(), 1, 4000);

        QTimer restartDeadline;
        restartDeadline.setSingleShot(true);
        QSignalSpy elapsed{&restartDeadline, &QTimer::timeout};
        restartDeadline.start(250);
        QTRY_COMPARE_WITH_TIMEOUT(elapsed.count(), 1, 2000);
        QCOMPARE(process.state(), ServiceProcess::State::Stopped);
        QCOMPARE(failures.count(), 0);
        QVERIFY(process.endpoint().isEmpty());
        qsizetype starts = 0;
        for (const QList<QVariant>& change : states) {
            if (qvariant_cast<ServiceProcess::State>(change.at(0)) ==
                ServiceProcess::State::Starting) {
                ++starts;
            }
        }
        QCOMPARE(starts, 1);
    }

    void oversizedStartupOutputIsRejected_data() {
        QTest::addColumn<bool>("terminated");
        QTest::newRow("unterminated-output") << false;
        QTest::newRow("terminated-output") << true;
    }

    void oversizedStartupOutputIsRejected() {
        QFETCH(bool, terminated);
        QTemporaryDir root;
        QVERIFY(root.isValid());
        ServiceLaunchConfiguration configuration;
        configuration.program = QCoreApplication::applicationFilePath();
        configuration.programArguments = QStringList{QStringLiteral("--oversized-startup-output")};
        if (terminated) {
            configuration.programArguments.append(QStringLiteral("--terminate-output-line"));
        }
        configuration.allowedRoots = QStringList{root.path()};
        configuration.startupTimeoutMs = 5000;
        configuration.maximumAutomaticRestarts = 0;
        QVERIFY(configuration.isValid());
        ServiceProcess process{configuration};
        QSignalSpy failures{&process, &ServiceProcess::failed};
        process.start();
        QTRY_COMPARE_WITH_TIMEOUT(process.state(), ServiceProcess::State::Failed, 4000);
        QCOMPARE(process.failureCode(), QStringLiteral("SERVICE_READY_RECORD_TOO_LARGE"));
        QTRY_VERIFY_WITH_TIMEOUT(process.endpoint().isEmpty(), 4000);
        QCOMPARE(failures.count(), 1);
        QCOMPARE(process.automaticRestartCount(), 0);
    }

    void unusedSessionCleanupIsSilent() {
        QTest::failOnWarning(QRegularExpression{QStringLiteral("QFile::remove:.*")});
        ServiceProcess process{ServiceLaunchConfiguration{}};
        process.stop();
        process.stop();
        QCOMPARE(process.state(), ServiceProcess::State::Stopped);
        QVERIFY(process.endpoint().isEmpty());
    }

    void failedLaunchPreservesErrorAndReleasesSession() {
        QTest::failOnWarning(QRegularExpression{QStringLiteral("QFile::remove:.*")});
        QTemporaryDir root;
        QVERIFY(root.isValid());
        ServiceLaunchConfiguration configuration;
        configuration.program = QDir{root.path()}.filePath(QStringLiteral("missing-service"));
        configuration.allowedRoots = QStringList{root.path()};
        configuration.startupTimeoutMs = 250;
        configuration.maximumAutomaticRestarts = 0;
        QVERIFY(configuration.isValid());

        ServiceProcess process{configuration};
        QSignalSpy failures{&process, &ServiceProcess::failed};
        process.start();
        QTRY_COMPARE_WITH_TIMEOUT(process.state(), ServiceProcess::State::Failed, 2000);
        QCOMPARE(process.failureCode(), QStringLiteral("SERVICE_PROCESS_FAILED"));
        QVERIFY(process.endpoint().isEmpty());
        QCOMPARE(failures.count(), 1);

        // Let the original startup deadline elapse: it must not replace the launch error.
        QTimer deadline;
        deadline.setSingleShot(true);
        QSignalSpy elapsed{&deadline, &QTimer::timeout};
        deadline.start(configuration.startupTimeoutMs + 100);
        QTRY_COMPARE_WITH_TIMEOUT(elapsed.count(), 1, 2000);
        QCOMPARE(failures.count(), 1);
        QCOMPARE(process.failureCode(), QStringLiteral("SERVICE_PROCESS_FAILED"));

        process.start();
        QTRY_COMPARE_WITH_TIMEOUT(failures.count(), 2, 2000);
        QCOMPARE(process.state(), ServiceProcess::State::Failed);
        QVERIFY(process.endpoint().isEmpty());
        process.stop();
        QCOMPARE(process.state(), ServiceProcess::State::Stopped);
    }

    void provisioningFailurePreventsServiceLaunch() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        ServiceLaunchConfiguration configuration;
        configuration.program = QCoreApplication::applicationFilePath();
        configuration.provisionArguments =
            QStringList{QStringLiteral("--fail-provision")};
        configuration.programArguments =
            QStringList{QStringLiteral("--exit-service-without-ready")};
        configuration.allowedRoots = QStringList{root.path()};
        configuration.provisionTimeoutMs = 5000;
        configuration.startupTimeoutMs = 5000;
        configuration.maximumAutomaticRestarts = 0;
        QVERIFY(configuration.isValid());

        ServiceProcess process{configuration};
        QSignalSpy failures{&process, &ServiceProcess::failed};
        QSignalSpy states{&process, &ServiceProcess::stateChanged};
        process.start();
        QTRY_COMPARE_WITH_TIMEOUT(process.state(), ServiceProcess::State::Failed, 4000);
        QCOMPARE(process.failureCode(), QStringLiteral("SERVICE_PROVISION_PRECOMPILE_FAILED"));
        QCOMPARE(failures.count(), 1);
        QVERIFY(process.endpoint().isEmpty());

        bool sawProvisioning = false;
        bool sawStarting = false;
        for (const QList<QVariant>& change : states) {
            const auto state = qvariant_cast<ServiceProcess::State>(change.at(0));
            sawProvisioning = sawProvisioning || state == ServiceProcess::State::Provisioning;
            sawStarting = sawStarting || state == ServiceProcess::State::Starting;
        }
        QVERIFY(sawProvisioning);
        QVERIFY(!sawStarting);
    }

    void provisioningSuccessTransitionsToStarting() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        ServiceLaunchConfiguration configuration;
        configuration.program = QCoreApplication::applicationFilePath();
        configuration.provisionArguments =
            QStringList{QStringLiteral("--succeed-provision")};
        configuration.programArguments =
            QStringList{QStringLiteral("--exit-service-without-ready")};
        configuration.allowedRoots = QStringList{root.path()};
        configuration.provisionTimeoutMs = 5000;
        configuration.startupTimeoutMs = 5000;
        configuration.maximumAutomaticRestarts = 0;
        QVERIFY(configuration.isValid());

        ServiceProcess process{configuration};
        QSignalSpy states{&process, &ServiceProcess::stateChanged};
        process.start();
        QTRY_COMPARE_WITH_TIMEOUT(process.state(), ServiceProcess::State::Failed, 4000);
        QCOMPARE(process.failureCode(), QStringLiteral("SERVICE_PROCESS_EXITED"));

        int provisionIndex = -1;
        int startingIndex = -1;
        for (int index = 0; index < states.size(); ++index) {
            const auto state = qvariant_cast<ServiceProcess::State>(states.at(index).at(0));
            if (state == ServiceProcess::State::Provisioning && provisionIndex < 0) {
                provisionIndex = index;
            }
            if (state == ServiceProcess::State::Starting && startingIndex < 0) {
                startingIndex = index;
            }
        }
        QVERIFY(provisionIndex >= 0);
        QVERIFY(startingIndex > provisionIndex);
    }

    void provisioningTimeoutFailsAndCleansSession() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        ServiceLaunchConfiguration configuration;
        configuration.program = QCoreApplication::applicationFilePath();
        configuration.provisionArguments =
            QStringList{QStringLiteral("--hang-provision")};
        configuration.programArguments =
            QStringList{QStringLiteral("--exit-service-without-ready")};
        configuration.allowedRoots = QStringList{root.path()};
        configuration.provisionTimeoutMs = 250;
        configuration.startupTimeoutMs = 5000;
        configuration.maximumAutomaticRestarts = 0;
        QVERIFY(configuration.isValid());

        ServiceProcess process{configuration};
        QSignalSpy failures{&process, &ServiceProcess::failed};
        process.start();
        QTRY_COMPARE_WITH_TIMEOUT(process.state(), ServiceProcess::State::Failed, 4000);
        QCOMPARE(process.failureCode(), QStringLiteral("SERVICE_PROVISION_TIMEOUT"));
        QCOMPARE(failures.count(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(process.endpoint().isEmpty(), 4000);
    }

    void provisioningCancellationTerminatesDescendantProcess() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString pidFilePath = root.filePath(QStringLiteral("child.pid"));

        ServiceLaunchConfiguration configuration;
        configuration.program = QCoreApplication::applicationFilePath();
        configuration.provisionArguments = QStringList{
            QStringLiteral("--hang-provision-with-child"),
            pidFilePath,
        };
        configuration.programArguments =
            QStringList{QStringLiteral("--exit-service-without-ready")};
        configuration.allowedRoots = QStringList{root.path()};
        configuration.provisionTimeoutMs = 10000;
        configuration.startupTimeoutMs = 5000;
        configuration.shutdownTimeoutMs = 500;
        configuration.maximumAutomaticRestarts = 0;
        QVERIFY(configuration.isValid());

        ServiceProcess process{configuration};
        process.start();
        QTRY_COMPARE_WITH_TIMEOUT(process.state(), ServiceProcess::State::Provisioning, 4000);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(pidFilePath), 4000);

        qint64 childPid = 0;
        QTRY_VERIFY_WITH_TIMEOUT(([&]() {
            QFile file{pidFilePath};
            if (!file.open(QIODevice::ReadOnly)) {
                return false;
            }
            bool ok = false;
            childPid = file.readAll().trimmed().toLongLong(&ok);
            return ok && childPid > 0;
        }()), 4000);
        QVERIFY(processIsAlive(childPid));

        process.stop();
        QTRY_COMPARE_WITH_TIMEOUT(process.state(), ServiceProcess::State::Stopped, 4000);
        QTRY_VERIFY_WITH_TIMEOUT(!processIsAlive(childPid), 4000);
    }

    void provisioningSplitStderrPreservesFailureCode() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        ServiceLaunchConfiguration configuration;
        configuration.program = QCoreApplication::applicationFilePath();
        configuration.provisionArguments =
            QStringList{QStringLiteral("--fail-provision-split-stderr")};
        configuration.programArguments =
            QStringList{QStringLiteral("--exit-service-without-ready")};
        configuration.allowedRoots = QStringList{root.path()};
        configuration.provisionTimeoutMs = 5000;
        configuration.startupTimeoutMs = 5000;
        configuration.maximumAutomaticRestarts = 0;
        QVERIFY(configuration.isValid());

        ServiceProcess process{configuration};
        QSignalSpy failures{&process, &ServiceProcess::failed};
        process.start();
        QTRY_COMPARE_WITH_TIMEOUT(process.state(), ServiceProcess::State::Failed, 4000);
        QCOMPARE(process.failureCode(), QStringLiteral("SERVICE_PROVISION_PRECOMPILE_FAILED"));
        QCOMPARE(failures.count(), 1);
    }

    void provisioningLateSplitStderrPreservesFailureCode() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        ServiceLaunchConfiguration configuration;
        configuration.program = QCoreApplication::applicationFilePath();
        configuration.provisionArguments =
            QStringList{QStringLiteral("--fail-provision-late-split-stderr")};
        configuration.programArguments =
            QStringList{QStringLiteral("--exit-service-without-ready")};
        configuration.allowedRoots = QStringList{root.path()};
        configuration.provisionTimeoutMs = 5000;
        configuration.startupTimeoutMs = 5000;
        configuration.maximumAutomaticRestarts = 0;
        QVERIFY(configuration.isValid());

        ServiceProcess process{configuration};
        QSignalSpy failures{&process, &ServiceProcess::failed};
        process.start();
        QTRY_COMPARE_WITH_TIMEOUT(process.state(), ServiceProcess::State::Failed, 4000);
        QCOMPARE(process.failureCode(), QStringLiteral("SERVICE_PROVISION_PRECOMPILE_FAILED"));
        QCOMPARE(failures.count(), 1);
    }

#if defined(Q_OS_UNIX)
    void provisioningCancellationEscalatesToSigtermIgnoringChild() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString pidFilePath = root.filePath(QStringLiteral("stubborn-child.pid"));

        ServiceLaunchConfiguration configuration;
        configuration.program = QCoreApplication::applicationFilePath();
        configuration.provisionArguments = QStringList{
            QStringLiteral("--hang-provision-with-sigterm-ignoring-child"),
            pidFilePath,
        };
        configuration.programArguments =
            QStringList{QStringLiteral("--exit-service-without-ready")};
        configuration.allowedRoots = QStringList{root.path()};
        configuration.provisionTimeoutMs = 10000;
        configuration.startupTimeoutMs = 5000;
        configuration.shutdownTimeoutMs = 250;
        configuration.maximumAutomaticRestarts = 0;
        QVERIFY(configuration.isValid());

        ServiceProcess process{configuration};
        process.start();
        QTRY_COMPARE_WITH_TIMEOUT(process.state(), ServiceProcess::State::Provisioning, 4000);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(pidFilePath), 4000);

        qint64 childPid = 0;
        QTRY_VERIFY_WITH_TIMEOUT(([&]() {
            QFile file{pidFilePath};
            if (!file.open(QIODevice::ReadOnly)) {
                return false;
            }
            bool ok = false;
            childPid = file.readAll().trimmed().toLongLong(&ok);
            return ok && childPid > 0;
        }()), 4000);
        QVERIFY(processIsAlive(childPid));

        process.stop();
        QTRY_COMPARE_WITH_TIMEOUT(process.state(), ServiceProcess::State::Stopped, 4000);
        QTRY_VERIFY_WITH_TIMEOUT(!processIsAlive(childPid), 4000);
    }

    void provisioningRepeatedStopDuringGracePeriodEscalatesToChild() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString pidFilePath = root.filePath(QStringLiteral("repeated-stop-child.pid"));

        ServiceLaunchConfiguration configuration;
        configuration.program = QCoreApplication::applicationFilePath();
        configuration.provisionArguments = QStringList{
            QStringLiteral("--hang-provision-with-sigterm-ignoring-child"),
            pidFilePath,
        };
        configuration.programArguments =
            QStringList{QStringLiteral("--exit-service-without-ready")};
        configuration.allowedRoots = QStringList{root.path()};
        configuration.provisionTimeoutMs = 10000;
        configuration.startupTimeoutMs = 5000;
        configuration.shutdownTimeoutMs = 600;
        configuration.maximumAutomaticRestarts = 0;
        QVERIFY(configuration.isValid());

        ServiceProcess process{configuration};
        QSignalSpy stoppedSpy{&process, &ServiceProcess::stopped};
        process.start();
        QTRY_COMPARE_WITH_TIMEOUT(process.state(), ServiceProcess::State::Provisioning, 4000);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(pidFilePath), 4000);

        qint64 childPid = 0;
        QTRY_VERIFY_WITH_TIMEOUT(([&]() {
            QFile file{pidFilePath};
            if (!file.open(QIODevice::ReadOnly)) {
                return false;
            }
            bool ok = false;
            childPid = file.readAll().trimmed().toLongLong(&ok);
            return ok && childPid > 0;
        }()), 4000);
        QVERIFY(processIsAlive(childPid));

        process.stop();
        QCOMPARE(process.state(), ServiceProcess::State::Stopping);
        // Wait for the parent provisioner to exit on SIGTERM while the child survives the grace period.
        QTest::qWait(150);
        QVERIFY(processIsAlive(childPid));
        QCOMPARE(process.state(), ServiceProcess::State::Stopping);
        // Repeated stop() during the surviving-child grace window must not finalize prematurely or drop SIGKILL escalation.
        process.stop();
        QCOMPARE(process.state(), ServiceProcess::State::Stopping);
        QCOMPARE(stoppedSpy.count(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(process.state(), ServiceProcess::State::Stopped, 4000);
        QCOMPARE(stoppedSpy.count(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(!processIsAlive(childPid), 4000);
    }

    void provisioningRestartDuringGracePeriodEscalatesBeforeRestarting() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString pidFilePath = root.filePath(QStringLiteral("restart-grace-child.pid"));

        ServiceLaunchConfiguration configuration;
        configuration.program = QCoreApplication::applicationFilePath();
        configuration.provisionArguments = QStringList{
            QStringLiteral("--hang-provision-with-sigterm-ignoring-child"),
            pidFilePath,
        };
        configuration.programArguments =
            QStringList{QStringLiteral("--exit-service-without-ready")};
        configuration.allowedRoots = QStringList{root.path()};
        configuration.provisionTimeoutMs = 10000;
        configuration.startupTimeoutMs = 5000;
        configuration.shutdownTimeoutMs = 600;
        configuration.maximumAutomaticRestarts = 0;
        QVERIFY(configuration.isValid());

        ServiceProcess process{configuration};
        process.start();
        QTRY_COMPARE_WITH_TIMEOUT(process.state(), ServiceProcess::State::Provisioning, 4000);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(pidFilePath), 4000);

        qint64 firstChildPid = 0;
        QTRY_VERIFY_WITH_TIMEOUT(([&]() {
            QFile file{pidFilePath};
            if (!file.open(QIODevice::ReadOnly)) {
                return false;
            }
            bool ok = false;
            firstChildPid = file.readAll().trimmed().toLongLong(&ok);
            return ok && firstChildPid > 0;
        }()), 4000);
        QVERIFY(processIsAlive(firstChildPid));

        process.stop();
        QCOMPARE(process.state(), ServiceProcess::State::Stopping);
        QTest::qWait(150);
        QVERIFY(processIsAlive(firstChildPid));
        QCOMPARE(process.state(), ServiceProcess::State::Stopping);
        QVERIFY(QFile::remove(pidFilePath));

        // Calling restart() during the surviving-child grace window must wait for escalation and kill the first child before restarting.
        process.restart();
        QCOMPARE(process.state(), ServiceProcess::State::Stopping);
        QTRY_VERIFY_WITH_TIMEOUT(!processIsAlive(firstChildPid), 4000);

        // Second provisioner starts cleanly and creates a new child.
        qint64 secondChildPid = 0;
        QTRY_VERIFY_WITH_TIMEOUT(([&]() {
            QFile file{pidFilePath};
            if (!file.open(QIODevice::ReadOnly)) {
                return false;
            }
            bool ok = false;
            secondChildPid = file.readAll().trimmed().toLongLong(&ok);
            return ok && secondChildPid > 0 && secondChildPid != firstChildPid;
        }()), 4000);
        QVERIFY(processIsAlive(secondChildPid));

        process.stop();
        QTRY_COMPARE_WITH_TIMEOUT(process.state(), ServiceProcess::State::Stopped, 4000);
        QTRY_VERIFY_WITH_TIMEOUT(!processIsAlive(secondChildPid), 4000);
    }
#endif
};

int main(int argc, char* argv[]) {
    QCoreApplication application{argc, argv};
    if (application.arguments().contains(QStringLiteral("--succeed-provision"))) {
        return 0;
    }
    if (application.arguments().contains(QStringLiteral("--fail-provision"))) {
        const QByteArray message = "AIMORA_SERVICE_PROVISION_ERROR\tPRECOMPILE_FAILED\n";
        (void)std::fwrite(message.constData(), 1, static_cast<std::size_t>(message.size()), stderr);
        (void)std::fflush(stderr);
        return 1;
    }
    if (application.arguments().contains(QStringLiteral("--fail-provision-split-stderr"))) {
        const QByteArray part1 = "AIMORA_SERVICE_PROVISION_";
        const QByteArray part2 = "ERROR\tPRECOMPILE_FAILED\n";
        (void)std::fwrite(part1.constData(), 1, static_cast<std::size_t>(part1.size()), stderr);
        (void)std::fflush(stderr);
        QTest::qSleep(150);
        (void)std::fwrite(part2.constData(), 1, static_cast<std::size_t>(part2.size()), stderr);
        (void)std::fflush(stderr);
        return 1;
    }
    if (application.arguments().contains(QStringLiteral("--fail-provision-late-split-stderr"))) {
        const QByteArray preamble(80000, 'w');
        const QByteArray part1 = "\nAIMORA_SERVICE_PROVISION_";
        const QByteArray part2 = "ERROR\tPRECOMPILE_FAILED\tlate detail\n";
        (void)std::fwrite(preamble.constData(), 1, static_cast<std::size_t>(preamble.size()), stderr);
        (void)std::fwrite(part1.constData(), 1, static_cast<std::size_t>(part1.size()), stderr);
        (void)std::fflush(stderr);
        QTest::qSleep(150);
        (void)std::fwrite(part2.constData(), 1, static_cast<std::size_t>(part2.size()), stderr);
        (void)std::fflush(stderr);
        return 1;
    }
    if (application.arguments().contains(QStringLiteral("--hang-provision"))) {
        return application.exec();
    }
#if defined(Q_OS_UNIX)
    if (application.arguments().contains(QStringLiteral("--hang-provision-ignore-sigterm"))) {
        std::signal(SIGTERM, SIG_IGN);
        return application.exec();
    }
#endif
    const qsizetype childFlagIndex =
        application.arguments().indexOf(QStringLiteral("--hang-provision-with-child"));
    if (childFlagIndex >= 0 && childFlagIndex + 1 < application.arguments().size()) {
        const QString pidFilePath = application.arguments().at(childFlagIndex + 1);
        QProcess child;
        child.start(
            QCoreApplication::applicationFilePath(),
            QStringList{QStringLiteral("--hang-provision")}
        );
        if (!child.waitForStarted(3000)) {
            return 2;
        }
        QFile file{pidFilePath};
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            file.write(QByteArray::number(child.processId()));
            file.flush();
            file.close();
        }
        return application.exec();
    }
#if defined(Q_OS_UNIX)
    const qsizetype stubbornChildFlagIndex = application.arguments().indexOf(
        QStringLiteral("--hang-provision-with-sigterm-ignoring-child")
    );
    if (stubbornChildFlagIndex >= 0 && stubbornChildFlagIndex + 1 < application.arguments().size()) {
        const QString pidFilePath = application.arguments().at(stubbornChildFlagIndex + 1);
        QProcess child;
        child.start(
            QCoreApplication::applicationFilePath(),
            QStringList{QStringLiteral("--hang-provision-ignore-sigterm")}
        );
        if (!child.waitForStarted(3000)) {
            return 2;
        }
        QFile file{pidFilePath};
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            file.write(QByteArray::number(child.processId()));
            file.flush();
            file.close();
        }
        return application.exec();
    }
#endif
    if (application.arguments().contains(QStringLiteral("--exit-service-without-ready"))) {
        return 0;
    }
    if (application.arguments().contains(QStringLiteral("--oversized-startup-output"))) {
        QByteArray output(65537, 'x');
        if (application.arguments().contains(QStringLiteral("--terminate-output-line"))) {
            output.append('\n');
        }
        const auto outputSize = static_cast<std::size_t>(output.size());
        if (std::fwrite(output.constData(), 1, outputSize, stdout) != outputSize ||
            std::fflush(stdout) != 0) {
            return 1;
        }
        return application.exec();
    }
    ServiceLaunchTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "service_launch_tests.moc"
