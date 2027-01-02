// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "activation.hpp"
#include "installed_account.hpp"
#include "licensed_study.hpp"
#include "studio_login.hpp"
#include "aimora/studio/core/application_info.hpp"
#include "aimora/studio/protocol/generated/service_protocol.hpp"
#include "aimora/studio/protocol/service_process.hpp"
#include "aimora/studio/shell/local_service_configuration.hpp"
#include "aimora/studio/shell/portable_preferences.hpp"
#include "aimora/studio/shell/studio_shell.hpp"
#include "aimora/studio/themes/theme_system.hpp"

#include <QAction>
#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QGuiApplication>
#include <QIcon>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>
#include <QToolBar>
#include <QUrl>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace {

class StudioApplication final : public QApplication {
public:
    using QApplication::QApplication;

    void setFileOpenHandler(std::function<void(QString)> handler) {
        fileOpenHandler_ = std::move(handler);
        if (!pendingFile_.isEmpty()) {
            dispatchFileOpen(std::exchange(pendingFile_, {}));
        }
    }

protected:
    bool event(QEvent* event) override {
        if (event->type() == QEvent::FileOpen) {
            const auto* fileEvent = static_cast<QFileOpenEvent*>(event);
            const QString path = fileEvent->url().isLocalFile() ? fileEvent->url().toLocalFile()
                                                               : fileEvent->file();
            if (path.endsWith(QStringLiteral(".aimora.yaml"), Qt::CaseInsensitive)) {
                if (fileOpenHandler_) {
                    dispatchFileOpen(path);
                } else {
                    pendingFile_ = path;
                }
                return true;
            }
        }
        return QApplication::event(event);
    }

private:
    void dispatchFileOpen(QString path) {
        QTimer::singleShot(0, this, [this, path = std::move(path)]() {
            fileOpenHandler_(path);
        });
    }

    QString pendingFile_;
    std::function<void(QString)> fileOpenHandler_;
};

[[nodiscard]] bool hasRawArgument(int argc, char* argv[], std::string_view argument) {
    for (int index = 1; index < argc; ++index) {
        if (std::string_view{argv[index]} == argument) {
            return true;
        }
    }
    return false;
}

int printEarlyInformation(int argc, char* argv[]) {
    using aimora::studio::core::ApplicationInfo;

    QTextStream output{stdout};
    if (hasRawArgument(argc, argv, "--architecture")) {
        output << ApplicationInfo::architectureSummary() << Qt::endl;
        return EXIT_SUCCESS;
    }
    if (hasRawArgument(argc, argv, "--version")) {
        output << ApplicationInfo::productName() << ' ' << ApplicationInfo::version() << Qt::endl;
        return EXIT_SUCCESS;
    }
    return -1;
}

int runServiceSmoke(const QString& program,
                    const QStringList& programArguments,
                    const QStringList& allowedRoots,
                    const QString& workerProgram,
                    const QStringList& workerArguments) {
    using aimora::studio::protocol::ServiceLaunchConfiguration;
    using aimora::studio::protocol::ServiceProcess;
    namespace generated = aimora::studio::protocol::generated;

    if (program.trimmed().isEmpty()) {
        QTextStream{stderr} << QStringLiteral("--service-smoke requires --service-program.")
                            << Qt::endl;
        return EXIT_FAILURE;
    }

    ServiceLaunchConfiguration configuration{
        .program = program,
        .programArguments = programArguments,
        .allowedRoots = allowedRoots.isEmpty() ? QStringList{QDir::currentPath()} : allowedRoots,
        .workerProgram = workerProgram,
        .workerArguments = workerArguments,
        .limits = {},
        .startupTimeoutMs = 20000,
        .shutdownTimeoutMs = 5000,
        .maximumAutomaticRestarts = 0,
    };
    ServiceProcess process{configuration};
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    timeout.setInterval(30000);

    int result = EXIT_FAILURE;
    QString pingRequestId;
    QString phase = QStringLiteral("startup");
    QElapsedTimer elapsed;
    elapsed.start();
    QObject::connect(&timeout, &QTimer::timeout, &loop, [&]() {
        result = EXIT_FAILURE;
        QTextStream{stderr} << QStringLiteral("AIMORAService smoke timed out during ") << phase
                            << QStringLiteral(" after ") << elapsed.elapsed()
                            << QStringLiteral(" ms.") << Qt::endl;
        process.stop();
        loop.quit();
    });
    QObject::connect(
        &process, &ServiceProcess::failed, &loop, [&](const QString& code, const QString& message) {
            result = EXIT_FAILURE;
            QTextStream{stderr} << QStringLiteral("AIMORAService smoke failed: ") << code
                                << QStringLiteral(": ") << message << Qt::endl;
            loop.quit();
        });
    QObject::connect(
        &process,
        &ServiceProcess::ready,
        &loop,
        [&](aimora::studio::protocol::ServiceClient* client) {
            phase = QStringLiteral("ping response");
            QTextStream{stdout} << QStringLiteral("AIMORAService authenticated after ")
                                << elapsed.elapsed() << QStringLiteral(" ms.") << Qt::endl;
            QObject::connect(
                client,
                &aimora::studio::protocol::ServiceClient::responseReceived,
                &loop,
                [&](const QString& requestId,
                    bool ok,
                    const QJsonObject& response,
                    const QString& errorCode,
                    const QString& errorMessage) {
                    if (requestId != pingRequestId) {
                        return;
                    }
                    QTextStream{stdout} << QStringLiteral("AIMORAService ping response after ")
                                        << elapsed.elapsed() << QStringLiteral(" ms.") << Qt::endl;
                    if (ok && response.value(QStringLiteral("nonce")).toString() ==
                                  QStringLiteral("aimora-studio-service-smoke")) {
                        QTextStream{stdout}
                            << QStringLiteral("AIMORAService ping accepted; waiting for shutdown.")
                            << Qt::endl;
                        result = EXIT_SUCCESS;
                    } else {
                        QTextStream{stderr} << QStringLiteral("AIMORAService ping failed: ")
                                            << errorCode << QStringLiteral(": ") << errorMessage
                                            << Qt::endl;
                    }
                    phase = QStringLiteral("shutdown");
                    process.stop();
                });
            pingRequestId = client->sendRequest(
                generated::Method::ServicePing,
                {{QStringLiteral("nonce"), QStringLiteral("aimora-studio-service-smoke")}});
            if (pingRequestId.isEmpty()) {
                QTextStream{stderr}
                    << QStringLiteral("AIMORAService ping request could not be sent.") << Qt::endl;
                process.stop();
            }
        });
    QObject::connect(&process, &ServiceProcess::stopped, &loop, [&]() {
        if (result == EXIT_SUCCESS) {
            QTextStream{stdout} << QStringLiteral("AIMORAService authenticated smoke passed after ")
                                << elapsed.elapsed() << QStringLiteral(" ms.") << Qt::endl;
        }
        loop.quit();
    });

    timeout.start();
    process.start();
    loop.exec();
    timeout.stop();
    return result;
}

} // namespace

int main(int argc, char* argv[]) {
    using aimora::studio::core::ApplicationInfo;
    using aimora::studio::shell::StudioMainWindow;
    using aimora::studio::themes::parseThemeMode;
    using aimora::studio::themes::ThemeController;
    using aimora::studio::themes::ThemeSettings;

    const int earlyResult = printEarlyInformation(argc, argv);
    if (earlyResult >= 0) {
        return earlyResult;
    }

    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);

    StudioApplication application{argc, argv};
    const QIcon brandIcon{QStringLiteral(":/aimora/branding/aimora-mark.png")};
    if (!brandIcon.isNull()) {
        application.setWindowIcon(brandIcon);
    }
    QCoreApplication::setApplicationName(ApplicationInfo::productName());
    QCoreApplication::setApplicationVersion(ApplicationInfo::version());
    QCoreApplication::setOrganizationName(QStringLiteral("AIMORA"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("aimora.dev"));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Native AIMORAStudio drawing-first desktop shell."));
    const QCommandLineOption switchAccount{QStringLiteral("switch-account"),
        QStringLiteral("Ask for a different AIMORA account on this launch.")};
    parser.addOption(switchAccount);
    parser.addHelpOption();
    parser.addVersionOption();

    const QCommandLineOption shellSmokeOption{
        QStringList{QStringLiteral("shell-smoke")},
        QStringLiteral("Create, show, validate, and close the native shell.")};
    const QCommandLineOption serviceSmokeOption{
        QStringList{QStringLiteral("service-smoke")},
        QStringLiteral("Start and authenticate an AIMORAService process, then ping it.")};
    const QCommandLineOption serviceProgramOption{
        QStringList{QStringLiteral("service-program")},
        QStringLiteral("Executable used to start AIMORAService."),
        QStringLiteral("path")};
    const QCommandLineOption serviceArgumentOption{
        QStringList{QStringLiteral("service-argument")},
        QStringLiteral("Repeatable argument placed before AIMORAService session options."),
        QStringLiteral("argument")};
    const QCommandLineOption serviceRootOption{
        QStringList{QStringLiteral("service-root")},
        QStringLiteral("Repeatable directory accessible to AIMORAService."),
        QStringLiteral("path")};
    const QCommandLineOption workerProgramOption{
        QStringList{QStringLiteral("worker-program")},
        QStringLiteral("Trusted worker executable configured for the service."),
        QStringLiteral("path")};
    const QCommandLineOption workerArgumentOption{
        QStringList{QStringLiteral("worker-argument")},
        QStringLiteral("Repeatable argument for the trusted worker executable."),
        QStringLiteral("argument")};
    const QCommandLineOption newDrawingOption{
        QStringList{QStringLiteral("new-drawing")},
        QStringLiteral("Create and open a blank AIMORA drawing at an unused path."),
        QStringLiteral("path")};
    const QCommandLineOption resetWorkspaceOption{
        QStringList{QStringLiteral("reset-workspace")},
        QStringLiteral("Discard saved window and dock layout before startup.")};
    const QCommandLineOption windowedOption{
        QStringList{QStringLiteral("windowed")},
        QStringLiteral("Open in a normal window even when no saved layout exists.")};
    const QCommandLineOption themeOption{QStringList{QStringLiteral("theme")},
                                         QStringLiteral("Select system, light, or dark theme."),
                                         QStringLiteral("mode")};

    parser.addOption(shellSmokeOption);
    parser.addOption(serviceSmokeOption);
    parser.addOption(serviceProgramOption);
    parser.addOption(serviceArgumentOption);
    parser.addOption(serviceRootOption);
    parser.addOption(workerProgramOption);
    parser.addOption(workerArgumentOption);
    parser.addOption(resetWorkspaceOption);
    parser.addOption(newDrawingOption);
    parser.addOption(windowedOption);
    parser.addOption(themeOption);
    const QCommandLineOption settingsOption{
        QStringList{QStringLiteral("settings")},
        QStringLiteral("Portable JSON preferences file (theme, interface scale, aliases)."),
        QStringLiteral("path")};
    parser.addOption(settingsOption);
    parser.addPositionalArgument(QStringLiteral("project"),
                                 QStringLiteral("Canonical AIMORA project to open after startup."),
                                 QStringLiteral("[project]"));
    parser.process(application);

    const bool createInitialDrawing = parser.isSet(newDrawingOption);
    const bool openInitialDrawing = !parser.positionalArguments().isEmpty();
    if (parser.positionalArguments().size() > 1 || (createInitialDrawing && openInitialDrawing) ||
        ((createInitialDrawing || openInitialDrawing) &&
         (parser.isSet(shellSmokeOption) || parser.isSet(serviceSmokeOption)))) {
        QTextStream{stderr}
            << QStringLiteral("Supply at most one project file; smoke checks do not open projects.")
            << Qt::endl;
        return EXIT_FAILURE;
    }

    if (parser.isSet(serviceSmokeOption)) {
        return runServiceSmoke(parser.value(serviceProgramOption),
                               parser.values(serviceArgumentOption),
                               parser.values(serviceRootOption),
                               parser.value(workerProgramOption),
                               parser.values(workerArgumentOption));
    }

    if (!parser.isSet(shellSmokeOption)) {
        bool verified = !parser.isSet(switchAccount) &&
                        (aimora::studio::useInstalledAccount() || aimora::studio::resumeStudio());
        if (!verified && !parser.isSet(switchAccount) &&
            !aimora::studio::activationAssistant().isEmpty()) {
            verified = aimora::studio::chooseAccess([](bool renew) {
                return aimora::studio::activateRuntime(nullptr, renew) &&
                       aimora::studio::useInstalledAccount();
            }, aimora::studio::signIn);
        } else if (!verified) {
            verified = aimora::studio::signIn();
        }
        if (!verified) {
            return EXIT_FAILURE;
        }
    }

    std::unique_ptr<QTemporaryDir> smokeSettingsRoot;
    if (parser.isSet(shellSmokeOption)) {
        smokeSettingsRoot = std::make_unique<QTemporaryDir>();
        if (!smokeSettingsRoot->isValid()) {
            QTextStream{stderr} << QStringLiteral("Cannot isolate shell smoke preferences.")
                                << Qt::endl;
            return EXIT_FAILURE;
        }
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, smokeSettingsRoot->path());
    }
    QSettings settings;
    std::unique_ptr<aimora::studio::shell::PortablePreferences> portablePreferences;
    QVariantMap inheritedProjectPreferences;
    bool projectPreferencesActive = false;
    if (!parser.isSet(shellSmokeOption)) {
        const QString configDirectory =
            QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        const QString configPath =
            parser.isSet(settingsOption)
                ? QFileInfo{parser.value(settingsOption)}.absoluteFilePath()
                : QDir{configDirectory}.filePath(QStringLiteral("settings.json"));
        if (!QDir{}.mkpath(QFileInfo{configPath}.absolutePath())) {
            QTextStream{stderr} << QStringLiteral("Cannot create preferences directory.")
                                << Qt::endl;
            return EXIT_FAILURE;
        }
        portablePreferences =
            std::make_unique<aimora::studio::shell::PortablePreferences>(configPath);
        QString error;
        if (!portablePreferences->load(settings, error)) {
            QTextStream{stderr} << error << Qt::endl;
            return EXIT_FAILURE;
        }
        // Project preferences are inert data and opt-in. Explicit --settings wins.
        // Do not search parent directories or execute project-provided programs.
        const QString projectArgument = parser.positionalArguments().value(0);
        if (!parser.isSet(settingsOption) && !projectArgument.isEmpty()) {
            const QFileInfo projectInfo{projectArgument};
            const QString projectDirectory =
                projectInfo.isDir() ? projectInfo.absoluteFilePath() : projectInfo.absolutePath();
            const QString projectSettingsPath =
                QDir{projectDirectory}.filePath(QStringLiteral(".aimora/settings.json"));
            const QFileInfo projectSettingsInfo{projectSettingsPath};
            const QFileInfo projectSettingsDirectory{projectSettingsInfo.absolutePath()};
            if (projectSettingsInfo.exists()) {
                if (!projectSettingsInfo.isFile() || projectSettingsInfo.isSymLink() ||
                    projectSettingsDirectory.isSymLink()) {
                    QTextStream{stderr}
                        << QStringLiteral("Project settings must be a regular local JSON file.")
                        << Qt::endl;
                    return EXIT_FAILURE;
                }
                auto projectPreferences =
                    std::make_unique<aimora::studio::shell::PortablePreferences>(
                        projectSettingsPath);
                for (const auto& key : {QStringLiteral("appearance/theme"),
                                        QStringLiteral("interface/scalePercent"),
                                        QStringLiteral("commands/aliases")}) {
                    inheritedProjectPreferences.insert(key, settings.value(key));
                }
                if (!projectPreferences->load(settings, error)) {
                    for (auto iterator = inheritedProjectPreferences.cbegin();
                         iterator != inheritedProjectPreferences.cend();
                         ++iterator) {
                        if (iterator.value().isValid()) {
                            settings.setValue(iterator.key(), iterator.value());
                        } else {
                            settings.remove(iterator.key());
                        }
                    }
                    QTextStream{stderr} << error << Qt::endl;
                    return EXIT_FAILURE;
                }
                // Changes belong to the selected project scope, not the user file.
                portablePreferences = std::move(projectPreferences);
                projectPreferencesActive = true;
            }
        }
        QObject::connect(&application, &QCoreApplication::aboutToQuit, &application, [&]() {
            QString saveError;
            if (!portablePreferences->save(settings, saveError)) {
                QTextStream{stderr} << saveError << Qt::endl;
            }
            if (projectPreferencesActive) {
                for (auto iterator = inheritedProjectPreferences.cbegin();
                     iterator != inheritedProjectPreferences.cend();
                     ++iterator) {
                    if (iterator.value().isValid()) {
                        settings.setValue(iterator.key(), iterator.value());
                    } else {
                        settings.remove(iterator.key());
                    }
                }
                settings.sync();
            }
        });
    }
    if (parser.isSet(resetWorkspaceOption)) {
        settings.remove(QStringLiteral("workspace"));
        settings.sync();
    }

    ThemeSettings themeSettings{settings};
    ThemeController themeController{application, themeSettings};

    if (parser.isSet(themeOption)) {
        const auto requestedTheme = parseThemeMode(parser.value(themeOption));
        if (!requestedTheme.has_value()) {
            QTextStream{stderr} << QStringLiteral("Invalid theme. Use system, light, or dark.")
                                << Qt::endl;
            return EXIT_FAILURE;
        }
        themeController.setRequestedMode(*requestedTheme);
    }

    StudioMainWindow window{themeController, settings};
    if (!parser.isSet(shellSmokeOption)) {
        for (QAction* menuAction : window.menuBar()->actions()) {
            if (menuAction->menu() &&
                menuAction->text().remove(QLatin1Char('&')) == QObject::tr("Tools")) {
                auto* proposal =
                    menuAction->menu()->addAction(QObject::tr("Review AI proposal…"));
                proposal->setObjectName(QStringLiteral("aimora.review-proposal"));
                QObject::connect(proposal, &QAction::triggered, &window,
                                 &StudioMainWindow::reviewAssistantProposal);
                QAction* setup =
                    menuAction->menu()->addAction(QObject::tr("Configure AIMORA Service..."));
                QAction* editPreferences =
                    menuAction->menu()->addAction(QObject::tr("Open Settings JSON..."));
                editPreferences->setObjectName(QStringLiteral("aimora.open-settings-json"));
                editPreferences->setStatusTip(
                    QObject::tr("Edit portable preferences in your system editor; changes load on "
                                "next launch."));
                QObject::connect(editPreferences, &QAction::triggered, &window, [&]() {
                    QString error;
                    const QString path = portablePreferences->path();
                    if ((!QFileInfo::exists(path) && !portablePreferences->save(settings, error)) ||
                        !QDesktopServices::openUrl(QUrl::fromLocalFile(path))) {
                        QMessageBox::warning(
                            &window,
                            QObject::tr("Settings JSON"),
                            error.isEmpty() ? QObject::tr("No editor could open the settings file.")
                                            : error);
                    }
                });
                setup->setObjectName(QStringLiteral("aimora.configure-local-service"));
                setup->setStatusTip(QObject::tr(
                    "Choose trusted Julia and service paths for the next Studio launch."));
                QObject::connect(setup, &QAction::triggered, &window, [&]() {
                    if (parser.isSet(serviceProgramOption)) {
                        QMessageBox::information(
                            &window,
                            QObject::tr("AIMORA Service setup"),
                            QObject::tr("This launch uses explicit service command-line options. "
                                        "Change those options to select a different service."));
                        return;
                    }
                    if (aimora::studio::shell::configureLocalDrawingService(
                            window, settings, true)) {
                        QMessageBox::information(
                            &window,
                            QObject::tr("AIMORA Service setup"),
                            QObject::tr(
                                "Service paths saved. They will be used on the next Studio launch. "
                                "Your current project and service have not been changed."));
                    }
                });
                break;
            }
        }
    }
    QString pendingProjectPath;
    bool pendingProjectCreation = false;
    const QString initialProjectPath = createInitialDrawing
        ? parser.value(newDrawingOption) : parser.positionalArguments().value(0);
    std::unique_ptr<aimora::studio::protocol::ServiceProcess> projectService;
    if (!parser.isSet(shellSmokeOption)) {
        aimora::studio::protocol::ServiceLaunchConfiguration configuration;
        configuration.startupTimeoutMs = aimora::studio::shell::drawingServiceStartupTimeoutMs;
        configuration.program = parser.value(serviceProgramOption);
        configuration.programArguments = parser.values(serviceArgumentOption);
        configuration.allowedRoots = parser.values(serviceRootOption);
        if (configuration.allowedRoots.isEmpty()) {
            configuration.allowedRoots = {QDir::currentPath()};
        }
        configuration.workerProgram = parser.value(workerProgramOption);
        configuration.workerArguments = parser.values(workerArgumentOption);
        window.configureDraftCalculators(configuration, settings);
        const auto openOrCreateDrawing = [&, configuration](bool create, QString path) {
            if (!pendingProjectPath.isEmpty()) {
                return;
            }
            if (window.isWindowModified()) {
                QMessageBox::warning(
                    &window,
                    QObject::tr("Unsaved Drawing"),
                    QObject::tr(
                        "Save the current drawing before creating or opening another project."));
                return;
            }
            if (path.isEmpty()) {
                path = create ? QFileDialog::getSaveFileName(
                                    &window,
                                    QObject::tr("New AIMORA Drawing"),
                                    {},
                                    QObject::tr("AIMORA projects (*.aimora.yaml)"),
                                    nullptr,
                                    QFileDialog::DontConfirmOverwrite)
                              : QFileDialog::getOpenFileName(
                                    &window,
                                    QObject::tr("Open AIMORA Project"),
                                    {},
                                    QObject::tr("AIMORA projects (*.aimora.yaml);;All files (*)"));
            }
            if (path.isEmpty()) {
                return;
            }
            if (create && !path.endsWith(QStringLiteral(".aimora.yaml"), Qt::CaseInsensitive)) {
                path += QStringLiteral(".aimora.yaml");
            }
            const QFileInfo projectFile{path};
            if (create && (projectFile.exists() || projectFile.isSymLink())) {
                QMessageBox::warning(
                    &window,
                    QObject::tr("New Drawing"),
                    QObject::tr(
                        "Choose a new filename. New Drawing does not replace existing files."));
                return;
            }
            if (!create && !projectFile.isFile()) {
                QMessageBox::warning(
                    &window,
                    QObject::tr("Open Project"),
                    QObject::tr("The selected project file does not exist or is not a file."));
                return;
            }
            path = projectFile.absoluteFilePath();
            if (!projectService) {
                auto launch = configuration;
                if (launch.program.isEmpty()) {
                    const auto selected =
                        aimora::studio::shell::configureLocalDrawingService(window, settings);
                    if (!selected.has_value()) {
                        return;
                    }
                    launch = *selected;
                    // The user explicitly chose this project file. Limit this local
                    // service session to its directory rather than the whole workspace.
                    launch.allowedRoots = {QFileInfo{path}.absolutePath()};
                }
                projectService = std::make_unique<aimora::studio::protocol::ServiceProcess>(launch);
                QObject::connect(
                    projectService.get(),
                    &aimora::studio::protocol::ServiceProcess::ready,
                    &window,
                    [&](aimora::studio::protocol::ServiceClient* client) {
                        window.bindProjectService(client);
                        const QString pending = std::exchange(pendingProjectPath, {});
                        const bool createPending = std::exchange(pendingProjectCreation, false);
                        const bool sent =
                            pending.isEmpty() ||
                            (createPending ? window.createDrawingProject(
                                                 pending, QFileInfo{pending}.fileName().chopped(12))
                                           : window.openDrawingProject(pending));
                        if (!sent) {
                            QMessageBox::warning(
                                &window,
                                QObject::tr("Open Project"),
                                QObject::tr("The drawing open request could not be sent."));
                        }
                    });
                QObject::connect(projectService.get(),
                                 &aimora::studio::protocol::ServiceProcess::failed,
                                 &window,
                                 [&](const QString&, const QString& message) {
                                     pendingProjectPath.clear();
                                     pendingProjectCreation = false;
                                     window.bindProjectService(nullptr);
                                     QMessageBox::warning(
                                         &window, QObject::tr("AIMORA Service"), message);
                                 });
            }
            if (projectService->state() == aimora::studio::protocol::ServiceProcess::State::Ready) {
                const bool sent =
                    create
                        ? window.createDrawingProject(path, QFileInfo{path}.fileName().chopped(12))
                        : window.openDrawingProject(path);
                if (!sent) {
                    QMessageBox::warning(
                        &window,
                        QObject::tr("Open Project"),
                        QObject::tr("Wait for the current project operation to finish."));
                }
            } else {
                pendingProjectPath = std::move(path);
                pendingProjectCreation = create;
                projectService->start();
            }
        };
        window.setProjectFileActionHandler(
            [openOrCreateDrawing](bool create) { openOrCreateDrawing(create, {}); });
        application.setFileOpenHandler(
            [openOrCreateDrawing](QString path) { openOrCreateDrawing(false, std::move(path)); });
        if (!initialProjectPath.isEmpty()) {
            QTimer::singleShot(0, &window, [openOrCreateDrawing, createInitialDrawing,
                initialProjectPath]() {
                openOrCreateDrawing(createInitialDrawing, initialProjectPath);
            });
        }
    }

    if (parser.isSet(shellSmokeOption)) {
        window.resize(1280, 800);
        window.show();
        application.processEvents();

        bool panelsHidden = true;
        for (const auto* panel : window.panels()) {
            panelsHidden = panelsHidden && !panel->isVisible();
        }
        const QStringList expectedMenus{
            QStringLiteral("File"),
            QStringLiteral("Edit"),
            QStringLiteral("View"),
            QStringLiteral("Draw"),
            QStringLiteral("Modify"),
            QStringLiteral("Electrical"),
            QStringLiteral("Studies"),
            QStringLiteral("Results"),
            QStringLiteral("Output"),
            QStringLiteral("Tools"),
#ifdef Q_OS_MACOS
            QStringLiteral("Window"),
#endif
            QStringLiteral("Help"),
        };
        const bool healthy = window.isVisible() && window.menuBar() != nullptr &&
                             window.menuTitles() == expectedMenus &&
                             window.centralWidget() == window.drawingWorkspace() &&
                             window.findChildren<QToolBar*>().isEmpty() &&
                             window.catalogLibrary()->entryCount() == 16 &&
                             themeController.tokens().isValid() && panelsHidden;
        QTextStream{stdout} << (healthy ? QStringLiteral("AIMORAStudio native shell smoke passed.")
                                        : QStringLiteral("AIMORAStudio native shell smoke failed."))
                            << Qt::endl;
        window.close();
        return healthy ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (!aimora::studio::activationAssistant().isEmpty()) {
        if (auto* studies = window.findChild<QMenu*>(QStringLiteral("menu.studies"))) {
            auto* run = studies->addAction(QObject::tr("Run licensed study…"));
            QObject::connect(run, &QAction::triggered, &window, [&window]() {
                const auto assistant = aimora::studio::activationAssistant();
                if (!assistant.isEmpty()) {
                    aimora::studio::runStudy(window, QFileInfo{assistant}.absoluteDir());
                }
            });
        }
        auto* licensing = window.menuBar()->addMenu(QObject::tr("License"));
        for (const bool renew : {false, true}) {
            auto* item = licensing->addAction(renew ? QObject::tr("Install renewal")
                                                    : QObject::tr("Activate AIMORA"));
            QObject::connect(item, &QAction::triggered, &window, [&, renew]() {
                const bool ok = aimora::studio::activateRuntime(&window, renew) &&
                                aimora::studio::useInstalledAccount();
                QMessageBox::information(&window, QObject::tr("AIMORA license"),
                    ok ? QObject::tr("License verified. Restart Studio to reload services.")
                       : QObject::tr("Activation incomplete. Check your license in Center."));
            });
        }
    }

    if (window.shouldStartMaximized() && !parser.isSet(windowedOption)) {
        window.showMaximized();
    } else {
        window.show();
    }
    return application.exec();
}
