// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>
#include <limits>
#include <memory>
#include <optional>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <QtCore/qt_windows.h>
#include <psapi.h>
#elif defined(Q_OS_MACOS)
#include <libproc.h>
#endif

namespace aimora::studio::shell {
namespace {
[[nodiscard]] std::optional<quint64> residentBytes(qint64 processId) {
    if (processId <= 0 || processId > std::numeric_limits<int>::max()) {
        return std::nullopt;
    }
#ifdef Q_OS_WIN
    std::unique_ptr<void, decltype(&CloseHandle)> process{
        OpenProcess(
            PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, static_cast<DWORD>(processId)),
        &CloseHandle};
    if (process == nullptr) {
        return std::nullopt;
    }
    PROCESS_MEMORY_COUNTERS counters{};
    counters.cb = sizeof(counters);
    if (GetProcessMemoryInfo(process.get(), &counters, sizeof(counters)) == FALSE) {
        return std::nullopt;
    }
    return static_cast<quint64>(counters.PeakWorkingSetSize);
#elif defined(Q_OS_MACOS)
    proc_taskinfo information{};
    constexpr int informationBytes = static_cast<int>(sizeof(information));
    if (proc_pidinfo(
            static_cast<int>(processId), PROC_PIDTASKINFO, 0, &information, informationBytes) !=
        informationBytes) {
        return std::nullopt;
    }
    return information.pti_resident_size;
#elif defined(Q_OS_LINUX)
    QFile status{QStringLiteral("/proc/%1/status").arg(processId)};
    if (!status.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }
    const auto lines = status.read(65536).split('\n');
    for (const auto& line : lines) {
        if (line.startsWith("VmRSS:")) {
            bool converted = false;
            const auto kilobytes = line.mid(6).trimmed().split(' ').first().toULongLong(&converted);
            if (converted && kilobytes <= std::numeric_limits<quint64>::max() / 1024) {
                return kilobytes * 1024;
            }
        }
    }
    return std::nullopt;
#else
    return std::nullopt;
#endif
}
} // namespace

class NativeResourceProcessTests final : public QObject {
    Q_OBJECT
  private slots:
    void resourceWorkloadReportsResidentMemory() {
        const QString executable = qEnvironmentVariable("AIMORA_NATIVE_RESOURCE_EXECUTABLE");
        QVERIFY2(!executable.isEmpty(), "The native resource workload executable is required.");
        QTemporaryDir reports;
        QVERIFY(reports.isValid());
        const QString reportPath = reports.filePath(QStringLiteral("native-resource-workload.txt"));
        QProcess workload;
        workload.setProgram(executable);
        workload.setArguments(
            QStringList{QStringLiteral("-o"), reportPath + QStringLiteral(",txt")});
        QEventLoop completion;
        QTimer sampling;
        sampling.setInterval(25);
        quint64 peakBytes = 0;
        int samples = 0;
        const auto sample = [&] {
            const auto bytes = residentBytes(workload.processId());
            if (bytes.has_value()) {
                peakBytes = std::max(peakBytes, *bytes);
                ++samples;
            }
        };
        connect(&sampling, &QTimer::timeout, &completion, sample);
        connect(&workload, &QProcess::started, &completion, [&] {
            sample();
            sampling.start();
        });
        connect(&workload, &QProcess::finished, &completion, [&] {
            sampling.stop();
            completion.quit();
        });
        connect(
            &workload, &QProcess::errorOccurred, &completion, [&](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart) {
                    completion.quit();
                }
            });
        workload.start();
        completion.exec();
        QCOMPARE(workload.error(), QProcess::UnknownError);
        QCOMPARE(workload.exitStatus(), QProcess::NormalExit);
        QCOMPARE(workload.exitCode(), 0);
        QVERIFY(samples > 0);
        QVERIFY(peakBytes > 0);
        qInfo() << "Native resource workload peak resident bytes:" << peakBytes
                << "successful samples:" << samples;
        QFile report{reportPath};
        QVERIFY(report.open(QIODevice::ReadOnly));
        const QByteArray output = report.read(1024 * 1024);
        QVERIFY2(output.contains("Totals:"), output.constData());
        QVERIFY2(output.contains("0 failed"), output.constData());
        QVERIFY2(output.contains("0 skipped"), output.constData());
        QVERIFY2(!output.contains("FAIL!"), output.constData());
    }
};
} // namespace aimora::studio::shell

QTEST_GUILESS_MAIN(aimora::studio::shell::NativeResourceProcessTests)
#include "native_resource_process_tests.moc"
