// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include "runtime_paths.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>

namespace aimora::studio {

// An account ID alone cannot authorize a session. Only use the installed runtime
// next to the editor, never a project path, PATH entry or user-supplied command.
inline bool useInstalledAccount() {
    const auto local = runtimeData();
    if (!QDir::isAbsolutePath(local)) {
        return false;
    }
    QFile file{QDir{local}.filePath(QStringLiteral("AIMORA/aimora.lic"))};
    if (!file.open(QIODevice::ReadOnly) || file.size() > 2048) {
        return false;
    }
    const auto fields = file.read(2049).trimmed().split('|');
    const QRegularExpression id{QStringLiteral("^(?:[0-9]+|[ep][a-f0-9]{64})$")};
    if (fields.size() != 8 || !id.match(QString::fromLatin1(fields.at(2))).hasMatch()) {
        return false;
    }
    const auto root = runtimeRoot();
    const auto exe = root.filePath(runtimeExe());
    const auto image = root.filePath(runtimeImage());
    if (!QFileInfo::exists(exe) || !QFileInfo::exists(image)) {
        return false;
    }
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("AIMORA_STUDIO_ACCOUNT"), QString::fromLatin1(fields.at(2)));
    configureRuntime(environment);
    QProcess verifier;
    verifier.setProcessEnvironment(environment);
    verifier.setWorkingDirectory(root.absolutePath());
    verifier.start(exe, {QStringLiteral("--startup-file=no"), QStringLiteral("--history-file=no"),
                         QStringLiteral("--sysimage=") + image,
                         QStringLiteral("--project=") +
                             root.filePath(QStringLiteral("environment")),
                         QStringLiteral("-e"),
                         QStringLiteral("using AIMORA; AIMORA.require_solver(); "
                                        "@assert AIMORA.backend_metadata().licensed_runtime; "
                                        "print(AIMORA.backend_metadata().account_verified)")});
    verifier.closeWriteChannel();
    if (!verifier.waitForFinished(15000)) {
        verifier.kill();
        verifier.waitForFinished(1000);
        return false;
    }
    return verifier.exitStatus() == QProcess::NormalExit && verifier.exitCode() == 0 &&
           verifier.readAllStandardOutput() == QByteArrayLiteral("true") &&
           qputenv("AIMORA_STUDIO_ACCOUNT", fields.at(2));
}

} // namespace aimora::studio
