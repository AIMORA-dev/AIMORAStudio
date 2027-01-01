// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "../apps/studio/studio_login.hpp"
#include "../apps/studio/activation.hpp"
#include "../apps/studio/licensed_study.hpp"
#include <QTemporaryDir>
#include <QApplication>

namespace {
void clickChoice(const QString& text) {
    QTimer::singleShot(0, [text]() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box) {
            QApplication::exit(2);
            return;
        }
        for (auto* button : box->buttons()) {
            if (button->text() == text) {
                button->click();
                return;
            }
        }
        box->reject();
    });
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    int attempts = 0;
    bool requestedRenewal = false;
    int logins = 0;
    clickChoice(QStringLiteral("Activate AIMORA"));
    const bool authorized = aimora::studio::chooseAccess([&](bool renew) {
        ++attempts;
        requestedRenewal = renew;
        clickChoice(QStringLiteral("Sign in"));
        return false;
    }, [&]() {
        ++logins;
        return true;
    });
    if (!authorized || requestedRenewal || attempts != 1 || logins != 1) {
        return 3;
    }
    clickChoice(QStringLiteral("Activate AIMORA"));
    if (aimora::studio::chooseAccess([](bool) {
        clickChoice(QStringLiteral("Sign in"));
        return false;
    }, [] { return false; })) {
        return 4;
    }
    clickChoice(QStringLiteral("Install renewal"));
    if (!aimora::studio::chooseAccess([](bool renew) { return renew; }, [] { return false; })) {
        return 5;
    }
    qputenv("AIMORA_STUDIO_ACCOUNT", "123");
    const auto record = QByteArrayLiteral("version|id|123|research|device|1|10|sig");
    if (!aimora::studio::needsActivation({}, 5) ||
        !aimora::studio::needsActivation(record, 10) ||
        aimora::studio::needsActivation(record, 9)) {
        return 9;
    }
    qputenv("AIMORA_STUDIO_ACCOUNT", "456");
    if (!aimora::studio::needsActivation(record, 9)) return 11;
    qputenv("AIMORA_STUDIO_ACCOUNT", "123");
    QTemporaryDir root;
    QFile file{root.filePath(QStringLiteral("study with spaces.jl"))};
    if (!root.isValid() || !file.open(QIODevice::WriteOnly)) {
        return 6;
    }
    file.close();
#ifndef Q_OS_WIN
    // Exercise the real dialog and child process with a disposable assistant.
    QFile fixture{root.filePath(QStringLiteral("test assistant"))};
    if (!fixture.open(QIODevice::WriteOnly)) return 12;
    fixture.write(R"(#!/bin/sh
set -eu
test "$AIMORA_STUDIO_ACCOUNT" = 123
echo 'Confirm this code in AIMORA Center: ABCD1234'
id=abcd123400000000000000000000000000000000000000000000000000000000
echo "Open https://aimora-access.ahmelkholy.workers.dev/account#activate=$id"
if [ "$1" = renew ]; then exec sleep 4; fi
test "$1" = activate
sleep 1
)");
    fixture.close();
    if (!fixture.setPermissions(QFile::ReadOwner | QFile::ExeOwner)) return 13;
    bool linkShown = false;
    QTimer inspect;
    QObject::connect(&inspect, &QTimer::timeout, [&]() {
        auto* modal = QApplication::activeModalWidget();
        if (!modal) return;
        for (auto* label : modal->findChildren<QLabel*>()) {
            if (label->text().contains(QStringLiteral("Open AIMORA Center"))) linkShown = true;
        }
    });
    inspect.start(30);
    const auto run = [&](bool renew) {
        return aimora::studio::detail::runAssistant(nullptr, fixture.fileName(), renew);
    };
    if (!run(false) || !linkShown) return 14;
    inspect.stop();
    QTimer::singleShot(100, []() {
        auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (modal) modal->accept();
    });
    if (run(true)) return 15;
#endif
    qputenv("LOCALAPPDATA", root.path().toUtf8());
    qputenv("JULIA_LOAD_PATH", "unrelated");
    QProcess child;
    if (!aimora::studio::prepareStudy(child, QDir{root.path()}, file.fileName()) ||
        child.arguments().last() != file.fileName() ||
        child.processEnvironment().value(QStringLiteral("JULIA_LOAD_PATH")) !=
            QStringLiteral("@") + QDir::listSeparator() + QStringLiteral("@stdlib") ||
        child.program() != QDir{root.path()}.filePath(aimora::studio::runtimeExe()) ||
        !child.arguments().contains(QStringLiteral("--sysimage=") +
            QDir{root.path()}.filePath(aimora::studio::runtimeImage())) ||
        child.processEnvironment().value(QStringLiteral("AIMORA_STUDIO_ACCOUNT")) !=
            QStringLiteral("123")) {
        return 7;
    }
    const auto args = child.arguments();
    if (args.size() != 8 || args.at(4) != QStringLiteral("-L") ||
        args.at(5) != root.filePath(QStringLiteral("license-example.jl")) ||
        args.at(6) != QStringLiteral("--") || args.contains(QStringLiteral("-e"))) {
        return 10;
    }
    qunsetenv("AIMORA_STUDIO_ACCOUNT");
    if (aimora::studio::prepareStudy(child, QDir{root.path()}, file.fileName())) {
        return 8;
    }
    qputenv("AIMORA_STUDIO_ACCOUNT", "123");
    bool checked = false;
    QTimer::singleShot(0, [&checked]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) {
            QApplication::exit(2);
            return;
        }
        for (auto* button : dialog->findChildren<QPushButton*>()) {
            if (button->text() == QStringLiteral("Continue")) {
                checked = !button->isEnabled();
            }
        }
        // Even a forced dialog acceptance cannot replace a server-issued confirmation.
        dialog->accept();
    });
    return !aimora::studio::signIn() && checked ? 0 : 1;
}
