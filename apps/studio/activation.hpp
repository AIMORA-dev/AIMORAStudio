// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include "runtime_paths.hpp"

#include <QCoreApplication>
#include <QDialog>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QTimer>
#include <QVBoxLayout>

namespace aimora::studio {

// A cancelled or failed activation leaves free editor sign-in available.
template <class Activate, class SignIn>
bool chooseAccess(Activate activate, SignIn signIn) {
    bool retry = false;
    for (;;) {
        QMessageBox choice;
        choice.setWindowTitle(QObject::tr("Welcome to AIMORA"));
        choice.setText(retry
            ? QObject::tr("Activation incomplete. Try again or sign in to use the free editor.")
            : QObject::tr("Activate or renew a license, or sign in to use the free editor."));
        auto* license = choice.addButton(QObject::tr("Activate AIMORA"), QMessageBox::AcceptRole);
        auto* renewal = choice.addButton(QObject::tr("Install renewal"), QMessageBox::ActionRole);
        auto* editor = choice.addButton(QObject::tr("Sign in"), QMessageBox::ActionRole);
        choice.addButton(QMessageBox::Cancel);
        choice.exec();
        if (choice.clickedButton() == editor) {
            return signIn();
        }
        const bool renew = choice.clickedButton() == renewal;
        if (!renew && choice.clickedButton() != license) {
            return false;
        }
        if (activate(renew)) {
            return true;
        }
        retry = true;
    }
}

inline QString activationAssistant() {
    const auto root = runtimeRoot();
#ifdef Q_OS_WIN
    const auto file = root.filePath(QStringLiteral("Activate.ps1"));
#else
    const auto file = root.filePath(QStringLiteral("AIMORA"));
    if (!QFileInfo{file}.isExecutable()) return {};
#endif
    return QFileInfo{file}.isFile() ? file : QString{};
}

namespace detail {
inline bool runAssistant(QWidget* parent, const QString& script, bool renew) {
    if (script.isEmpty()) return false;
#ifdef Q_OS_WIN
    const auto system = qEnvironmentVariable("SystemRoot");
    if (script.isEmpty() || !QDir::isAbsolutePath(system)) {
        return false;
    }
    const auto exe = QDir{system}.filePath(
        QStringLiteral("System32/WindowsPowerShell/v1.0/powershell.exe"));
#else
    const auto& exe = script;
#endif
    QDialog dialog{parent};
    dialog.setWindowTitle(QObject::tr("Activate AIMORA"));
    dialog.setMinimumWidth(420);
    QVBoxLayout layout{&dialog};
    QLabel message{QObject::tr("Connecting to AIMORA Center…"), &dialog};
    message.setWordWrap(true);
    layout.addWidget(&message);
    QLabel fallback{&dialog};
    fallback.setOpenExternalLinks(true);
    layout.addWidget(&fallback);
    QPushButton cancel{QObject::tr("Cancel"), &dialog};
    layout.addWidget(&cancel);
    QObject::connect(&cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    bool confirmed = false;
    QProcess assistant;
    QByteArray output;
    QByteArray diagnostics;
    QObject::connect(&assistant, &QProcess::readyReadStandardError, &dialog, [&]() {
        diagnostics += assistant.readAllStandardError();
    });
    QObject::connect(&assistant, &QProcess::readyReadStandardOutput, &dialog, [&]() {
        output += assistant.readAllStandardOutput();
        const QRegularExpression code{QStringLiteral("Center: ([0-9A-F]{8})")};
        const auto match = code.match(QString::fromLocal8Bit(output));
        if (match.hasMatch()) {
            message.setText(QObject::tr("Approve only if your browser shows %1. "
                                        "Return here when activation finishes.")
                                .arg(match.captured(1)));
            const QRegularExpression link{QStringLiteral("Open https://aimora-access"
                "\\.ahmelkholy\\.workers\\.dev/account#activate=([0-9a-f]{64})")};
            const auto url = link.match(QString::fromLocal8Bit(output));
            if (url.hasMatch() && url.captured(1).left(8).toUpper() == match.captured(1)) {
                fallback.setText(QStringLiteral("<a href=\"https://aimora-access."
                    "ahmelkholy.workers.dev/account#activate=%1\">Open AIMORA Center</a>")
                    .arg(url.captured(1)));
            }
        }
    });
    QObject::connect(&assistant, &QProcess::finished, &dialog,
                     [&](int result, QProcess::ExitStatus status) {
        if (status == QProcess::NormalExit && result == 0) {
            confirmed = true;
            dialog.accept();
        } else {
            diagnostics += assistant.readAllStandardError();
            QString reason = QObject::tr("Check the agreement and account in Center.");
            if (diagnostics.contains("PSSecurityException") ||
                diagnostics.contains("UnauthorizedAccess")) {
                reason = QObject::tr("Windows blocked the assistant. Ask your administrator "
                                     "to verify the signed package and publisher trust.");
            } else if (diagnostics.contains("clock")) {
                reason = QObject::tr("Synchronize the system clock before retrying.");
            } else if (diagnostics.contains("No later term")) {
                reason = QObject::tr("Accept your renewal in Center first.");
            } else if (diagnostics.contains("timed out") ||
                       diagnostics.contains("unavailable")) {
                reason = QObject::tr("Check your connection and start a new activation.");
            }
            fallback.clear();
            message.setText(reason);
            cancel.setText(QObject::tr("Close"));
        }
    });
#ifdef Q_OS_WIN
    QStringList args{QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
                     QStringLiteral("-ExecutionPolicy"), QStringLiteral("AllSigned"),
                     QStringLiteral("-File"), script};
    if (renew) {
        args.append(QStringLiteral("-Renew"));
    }
#else
    QStringList args{renew ? QStringLiteral("renew") : QStringLiteral("activate")};
#endif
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
    return success && confirmed;
}
} // namespace detail

inline bool activateRuntime(QWidget* parent, bool renew = false) {
    return detail::runAssistant(parent, activationAssistant(), renew);
}

} // namespace aimora::studio
