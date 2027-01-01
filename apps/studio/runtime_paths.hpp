// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <QCoreApplication>
#include <QDir>
#include <QProcessEnvironment>

namespace aimora::studio {
inline QString runtimeData() {
#ifdef Q_OS_WIN
    return qEnvironmentVariable("LOCALAPPDATA");
#elif defined(Q_OS_MACOS)
    return QDir::home().filePath(QStringLiteral("Library/Application Support"));
#else
    return QDir::home().filePath(QStringLiteral(".local/share"));
#endif
}
inline QString runtimeExe() {
#ifdef Q_OS_WIN
    return QStringLiteral("runtime/bin/julia.exe");
#else
    return QStringLiteral("runtime/bin/julia");
#endif
}
inline QString runtimeImage() {
#ifdef Q_OS_WIN
    return QStringLiteral("runtime/bin/aimora.dll");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("runtime/bin/aimora.dylib");
#else
    return QStringLiteral("runtime/bin/aimora.so");
#endif
}
inline QDir runtimeRoot() {
    QDir root{QCoreApplication::applicationDirPath()};
#ifdef Q_OS_MACOS
    if (root.dirName() == QStringLiteral("MacOS")) {
        return QDir{root.absoluteFilePath(QStringLiteral("../Resources/AIMORA"))};
    }
#endif
    if (root.dirName() == QStringLiteral("bin")) root.cdUp();
    return root;
}
inline void configureRuntime(QProcessEnvironment& env) {
    env.remove(QStringLiteral("JULIA_PROJECT"));
    env.remove(QStringLiteral("JULIA_BINDIR"));
    const auto sep = QDir::listSeparator();
    env.insert(QStringLiteral("JULIA_LOAD_PATH"),
               QStringLiteral("@") + sep + QStringLiteral("@stdlib"));
    const auto depot = QDir{runtimeData()}.filePath(QStringLiteral("AIMORA/depot"));
    env.insert(QStringLiteral("JULIA_DEPOT_PATH"), depot + sep);
}
}
