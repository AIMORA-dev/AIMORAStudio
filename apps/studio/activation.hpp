// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include <QCoreApplication>
#include <QDialog>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QTimer>
#include <QVBoxLayout>

namespace aimora::studio {

inline QString activationAssistant() {
#ifdef Q_OS_WIN
    QDir root{QCoreApplication::applicationDirPath()};
    if (root.dirName() == QStringLiteral("bin") && !root.cdUp()) {
        return {};
    }
    const auto file = root.filePath(QStringLiteral("Activate.ps1"));
    if (QFileInfo{file}.isFile()) {
        return file;
    }
#endif
    return {};
}

inline bool activateWindows(QWidget* parent, bool renew = false) {
    const auto script = activationAssistant();
    const auto system = qEnvironmentVariable("SystemRoot");
    if (script.isEmpty() || !QDir::isAbsolutePath(system)) {
        return false;
    }
    const auto exe = QDir{system}.filePath(
        QStringLiteral("System32/WindowsPowerShell/v1.0/powershell.exe"));
    QDialog dialog{parent};
    dialog.setWindowTitle(QObject::tr("Activate AIMORA"));
    dialog.setMinimumWidth(420);
    QVBoxLayout layout{&dialog};
    QLabel message{QObject::tr("Connecting to AIMORA Center…"), &dialog};
    message.setWordWrap(true);
    layout.addWidget(&message);
    QPushButton cancel{QObject::tr("Cancel"), &dialog};
    layout.addWidget(&cancel);
    QObject::connect(&cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    QProcess assistant;
    QByteArray output;
    QObject::connect(&assistant, &QProcess::readyReadStandardOutput, &dialog, [&]() {
        output += assistant.readAllStandardOutput();
        const QRegularExpression code{QStringLiteral("Center: ([0-9A-F]{8})")};
        const auto match = code.match(QString::fromLocal8Bit(output));
        if (match.hasMatch()) {
            message.setText(QObject::tr("Approve only if your browser shows %1. "
                                        "Return here when activation finishes.")
                                .arg(match.captured(1)));
        }
    });
    QObject::connect(&assistant, &QProcess::finished, &dialog,
                     [&](int result, QProcess::ExitStatus status) {
        if (status == QProcess::NormalExit && result == 0) {
            dialog.accept();
        } else {
            dialog.reject();
        }
    });
    QStringList args{QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
                     QStringLiteral("-File"), script};
    if (renew) {
        args.append(QStringLiteral("-Renew"));
    }
    assistant.setWorkingDirectory(QFileInfo{script}.absolutePath());
    assistant.start(exe, args);
    if (!assistant.waitForStarted(5000)) {
        return false;
    }
    QTimer::singleShot(330000, &dialog, &QDialog::reject);
    const bool success = dialog.exec() == QDialog::Accepted;
    if (assistant.state() != QProcess::NotRunning) {
        assistant.kill();
        assistant.waitForFinished(2000);
    }
    return success;
}

} // namespace aimora::studio
