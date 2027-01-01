// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include "activation.hpp"
#include <QDateTime>
#include <QFile>
#include <QTextCursor>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QVBoxLayout>

namespace aimora::studio {

// The customer runtime performs authorization before opening the selected file.
// Keep the filename separate from the Julia program, including on paths with spaces.
inline bool prepareStudy(QProcess& child, const QDir& root, const QString& file) {
    auto env = QProcessEnvironment::systemEnvironment();
    const auto local = env.value(QStringLiteral("LOCALAPPDATA"));
    if (env.value(QStringLiteral("AIMORA_STUDIO_ACCOUNT")).isEmpty() ||
        !QDir::isAbsolutePath(local) || !QFileInfo{file}.isFile() ||
        !file.endsWith(QStringLiteral(".jl"), Qt::CaseInsensitive)) {
        return false;
    }
    env.insert(QStringLiteral("JULIA_LOAD_PATH"), QStringLiteral("@;@stdlib"));
    env.insert(QStringLiteral("JULIA_DEPOT_PATH"),
               QDir{local}.filePath(QStringLiteral("AIMORA/depot;")));
    env.insert(QStringLiteral("AIMORA_LICENSED_CHILD"), QStringLiteral("1"));
    child.setProcessEnvironment(env);
    child.setProcessChannelMode(QProcess::MergedChannels);
    child.setWorkingDirectory(root.absolutePath());
    child.setProgram(root.filePath(QStringLiteral("runtime/bin/julia.exe")));
    child.setArguments({QStringLiteral("--startup-file=no"), QStringLiteral("--history-file=no"),
        QStringLiteral("--sysimage=") + root.filePath(QStringLiteral("runtime/bin/aimora.dll")),
        QStringLiteral("--project=") + root.filePath(QStringLiteral("environment")),
        QStringLiteral("-e"),
        QStringLiteral("using AIMORA; AIMORA.require_solver(); "
                       "@assert AIMORA.backend_metadata().licensed_runtime; "
                       "@assert AIMORA.backend_metadata().account_verified; "
                       "let f = popfirst!(ARGS); cd(dirname(f)); include(f); end"),
        QStringLiteral("--"), QFileInfo{file}.absoluteFilePath()});
    return true;
}

// Only a prompt hint. The child runtime must verify every study independently.
inline bool needsActivation(const QByteArray& record, qint64 now) {
    const auto fields = record.trimmed().split('|');
    return fields.size() != 8 || fields.at(6).toLongLong() <= now;
}

inline bool checkStudyAccess(QWidget& parent) {
    const auto local = qEnvironmentVariable("LOCALAPPDATA");
    if (!QDir::isAbsolutePath(local) || qEnvironmentVariableIsEmpty("AIMORA_STUDIO_ACCOUNT")) {
        return false;
    }
    QFile file{QDir{local}.filePath(QStringLiteral("AIMORA/aimora.lic"))};
    if (file.open(QIODevice::ReadOnly) && file.size() <= 2048 &&
        !needsActivation(file.read(2049), QDateTime::currentSecsSinceEpoch())) {
        return true;
    }
    file.close();
    QMessageBox choice{&parent};
    choice.setWindowTitle(QObject::tr("Study license"));
    choice.setText(QObject::tr("Activate a new agreement or install an accepted renewal."));
    auto* activate = choice.addButton(QObject::tr("Activate AIMORA"), QMessageBox::AcceptRole);
    auto* renew = choice.addButton(QObject::tr("Install renewal"), QMessageBox::ActionRole);
    choice.addButton(QMessageBox::Cancel);
    choice.exec();
    const auto* selected = choice.clickedButton();
    return (selected == activate || selected == renew) &&
           activateWindows(&parent, selected == renew);
}

inline void runStudy(QWidget& parent, const QDir& root) {
    const auto file = QFileDialog::getOpenFileName(&parent, QObject::tr("Choose a trusted study"),
                                                  {}, QObject::tr("Julia studies (*.jl)"));
    if (file.isEmpty()) {
        return;
    }
    QMessageBox confirm{QMessageBox::Question, QObject::tr("Run licensed study"),
        QObject::tr("Run only trusted scripts. They can read or change your files."),
        QMessageBox::Ok | QMessageBox::Cancel, &parent};
    confirm.setInformativeText(file);
    confirm.setDefaultButton(QMessageBox::Cancel);
    if (confirm.exec() != QMessageBox::Ok || !checkStudyAccess(parent)) {
        return;
    }
    QProcess child;
    if (!prepareStudy(child, root, file)) {
        QMessageBox::warning(&parent, QObject::tr("Cannot start study"),
                             QObject::tr("Check the study file and sign in to AIMORA."));
        return;
    }
    QDialog dialog{&parent};
    dialog.setWindowTitle(QObject::tr("Running study"));
    dialog.resize(720, 420);
    QVBoxLayout layout{&dialog};
    QPlainTextEdit output{&dialog};
    output.setReadOnly(true);
    output.setMaximumBlockCount(3000);
    layout.addWidget(&output);
    QPushButton close{QObject::tr("Stop"), &dialog};
    layout.addWidget(&close);
    QObject::connect(&close, &QPushButton::clicked, &dialog, &QDialog::reject);
    const auto drain = [&]() {
        output.moveCursor(QTextCursor::End);
        output.insertPlainText(QString::fromUtf8(child.readAllStandardOutput()));
    };
    QObject::connect(&child, &QProcess::readyReadStandardOutput, &dialog, drain);
    QObject::connect(&child, &QProcess::finished, &dialog,
                     [&](int code, QProcess::ExitStatus status) {
        drain();
        const bool ok = code == 0 && status == QProcess::NormalExit;
        dialog.setWindowTitle(ok ? QObject::tr("Study completed") : QObject::tr("Study failed"));
        if (!ok) {
            output.appendPlainText(QObject::tr(
                "For license errors, open License to activate or install a renewal."));
        }
        close.setText(QObject::tr("Close"));
    });
    child.start();
    child.closeWriteChannel();
    if (!child.waitForStarted(5000)) {
        QMessageBox::warning(&parent, QObject::tr("Cannot start the installed runtime"),
                             child.errorString());
        return;
    }
    dialog.exec();
    if (child.state() != QProcess::NotRunning) {
        child.kill();
        child.waitForFinished(3000);
    }
}
} // namespace aimora::studio
