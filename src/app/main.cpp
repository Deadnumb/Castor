#include "app/app_bootstrap.h"
#include "app/bridge/agent_bridge.h"
#include "core/storage/workspace_layout.h"
#include "platform/desktop/system_tray.h"
#include "platform/desktop/window_host.h"
#include "app/terminal/terminal_item.h"
#include "app/terminal/terminal_profile.h"
#include "app/viewer/code_document_model.h"
#include "testing/debug_server.h"
#include "testing/self_tests.h"
#include "app/ui/icon_provider.h"

#include <CLI/CLI.hpp>

#include <QDir>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QTimer>
#include <cstdint>
#include <memory>
#include <string>

namespace {

struct LaunchOptions {
    bool testTerminal = false;
    bool testCodexHandshake = false;
    bool checkQmlOnly = false;
    bool verifyOffscreen = false;
    quint16 debugPort = 0;
    QString dataDir;
    QString workDir;
    QString openDir;
};

LaunchOptions parseLaunchOptions(int argc, char *argv[])
{
    LaunchOptions opts;
    std::string dataDir, workDir, openDir;
    CLI::App cli{"Castor desktop workbench", "castor"};
    cli.allow_extras(true);
    cli.set_help_flag();
    cli.add_flag("--test-terminal", opts.testTerminal);
    cli.add_flag("--test-codex-handshake", opts.testCodexHandshake);
    cli.add_flag("--check-qml", opts.checkQmlOnly);
    cli.add_flag("--verify-offscreen", opts.verifyOffscreen);
    cli.add_option("--debug-port", opts.debugPort);
    cli.add_option("--data-dir", dataDir);
    cli.add_option("--work-dir", workDir);
    cli.add_option("--open-dir", openDir);
    try {
        cli.parse(argc, argv);
    } catch (const CLI::ParseError &) {
        // Ignore Qt-specific flags passed alongside application options.
    }
    opts.dataDir = QString::fromLocal8Bit(dataDir.c_str(), static_cast<qsizetype>(dataDir.size()));
    opts.workDir = QString::fromLocal8Bit(workDir.c_str(), static_cast<qsizetype>(workDir.size()));
    opts.openDir = QString::fromLocal8Bit(openDir.c_str(), static_cast<qsizetype>(openDir.size()));
    return opts;
}

} // namespace

int main(int argc, char *argv[])
{
    const LaunchOptions opts = parseLaunchOptions(argc, argv);

    // Early dispatch for headless CLI self-tests before bringing up any GUI stack.
    if (opts.testTerminal) {
        return castor::testing::runHeadlessTerminalSelfTest();
    }
    if (opts.testCodexHandshake) {
        QCoreApplication coreApp(argc, argv);
        return castor::testing::runCodexHandshakeSelfTest(QDir::currentPath());
    }

    if (!opts.dataDir.isEmpty()) {
        QDir().mkpath(opts.dataDir);
        qputenv("CASTOR_DATA_DIR", opts.dataDir.toUtf8());
    }

    castor::app::configureGraphicsAndStyle();

    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("Castor"));
    app.setOrganizationName(QStringLiteral("Castor"));
    app.setWindowIcon(QIcon(QStringLiteral(":/icons/castor.png")));

    const QString logDir = castor::app::installLogHandler(opts.dataDir);

    // Register C++ QML types and construct the core desktop controllers.
    qmlRegisterType<TerminalItem>("Castor", 1, 0, "CastorTerminal");
    qmlRegisterType<CodeDocumentModel>("Castor", 1, 0, "CodeDocumentModel");
    qmlRegisterSingletonType(QUrl(QStringLiteral("qrc:/qml/Theme.qml")), "Castor", 1, 0, "Theme");

    castor::platform::WindowHost windowHost;
    castor::platform::SystemTray systemTray;
    AgentBridge agentBridge(opts.dataDir);
    TerminalProfile terminalPrefs(opts.dataDir);
    WorkspaceLayoutStore layoutStore(opts.dataDir);

    castor::app::applyAppUiFont(app, layoutStore.resolvedUiFont());
    QObject::connect(&layoutStore, &WorkspaceLayoutStore::uiFontChanged, &app, [&app, &layoutStore]() {
        castor::app::applyAppUiFont(app, layoutStore.resolvedUiFont());
    });
    QObject::connect(&app, &QGuiApplication::aboutToQuit, &systemTray,
                     &castor::platform::SystemTray::detachWindow);
    QObject::connect(&app, &QGuiApplication::aboutToQuit, &windowHost,
                     &castor::platform::WindowHost::detachWindow);
    auto runtimeQuitPending = std::make_shared<bool>(false);
    QObject::connect(&systemTray, &castor::platform::SystemTray::quitRuntimeRequested, &app,
                     [&app, &agentBridge, runtimeQuitPending]() {
        if (*runtimeQuitPending) return;
        *runtimeQuitPending = true;
        QObject::connect(&agentBridge, &AgentBridge::runtimeStopFinished,
                         &app, &QCoreApplication::quit, Qt::SingleShotConnection);
        QTimer::singleShot(3000, &app, &QCoreApplication::quit);
        agentBridge.stopBackgroundRuntimeAsync();
    });

    if (!opts.openDir.isEmpty() && QDir(opts.openDir).exists()) {
        agentBridge.openProjectFolder(opts.openDir);
    } else if (!opts.workDir.isEmpty() && QDir(opts.workDir).exists() && agentBridge.workspacePath().isEmpty()) {
        agentBridge.setWorkspacePath(opts.workDir);
    }

    // Expose backend services to QML and wire the native window + optional debug bridge.
    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("castor-icon"), new CastorIconProvider());
    engine.rootContext()->setContextProperty(QStringLiteral("windowHost"), &windowHost);
    engine.rootContext()->setContextProperty(QStringLiteral("agentBridge"), &agentBridge);
    engine.rootContext()->setContextProperty(QStringLiteral("terminalPrefs"), &terminalPrefs);
    engine.rootContext()->setContextProperty(QStringLiteral("layoutStore"), &layoutStore);
    engine.rootContext()->setContextProperty(QStringLiteral("castorHeadlessCheck"), opts.checkQmlOnly);
    engine.rootContext()->setContextProperty(QStringLiteral("castorVerifyOffscreen"), opts.verifyOffscreen);

    std::unique_ptr<CastorDebugServer> debugServer;
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreated, &app,
        [&](QObject *obj, const QUrl &) {
            if (!obj) {
                QCoreApplication::exit(-1);
                return;
            }
            if (auto *win = qobject_cast<QQuickWindow *>(obj)) {
                if (opts.verifyOffscreen) {
                    win->setFlags(win->flags() | Qt::WindowDoesNotAcceptFocus);
                    win->setPosition(-3200, 100);
                }
                windowHost.attachWindow(win);
                if (!opts.checkQmlOnly && !opts.verifyOffscreen) {
                    systemTray.attachWindow(win);
                    QObject::connect(&systemTray, &castor::platform::SystemTray::restoreRequested,
                                     win, [win]() {
                        win->showNormal();
                        win->raise();
                        win->requestActivate();
                    });
                    QTimer::singleShot(0, &agentBridge, &AgentBridge::ensureRuntimeDaemon);
                }
                if (opts.debugPort > 0) {
                    debugServer = std::make_unique<CastorDebugServer>(
                        win, &windowHost, &agentBridge, opts.dataDir, opts.workDir);
                    debugServer->listen(opts.debugPort);
                }
            }
        },
        Qt::QueuedConnection);

    const QUrl mainQmlUrl(QStringLiteral("qrc:/qml/Main.qml"));
    if (opts.checkQmlOnly) {
        return castor::testing::runHeadlessQmlCheck(engine, mainQmlUrl, logDir);
    }

    engine.load(mainQmlUrl);
    return engine.rootObjects().isEmpty() ? -1 : app.exec();
}
