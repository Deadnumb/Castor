#include "app/app_bootstrap.h"
#include "app/bridge/agent_bridge.h"
#include "app/bridge/git_graph_model.h"
#include "app/browser/browser_surface_item.h"
#include "app/browser/browser_worker_client.h"
#include "app/terminal/terminal_item.h"
#include "app/terminal/terminal_profile.h"
#include "app/ui/icon_provider.h"
#include "app/ui/markdown_rich_decor.h"
#include "app/ui/transcript_selection_area.h"
#include "app/viewer/code_document_model.h"
#include "core/storage/workspace_layout.h"
#include "core/text/markdown_style.h"
#include "platform/desktop/system_tray.h"
#include "platform/desktop/window_backdrop.h"
#include "platform/desktop/window_host.h"
#include "testing/debug_server.h"
#include "testing/self_tests.h"

#include <QCoreApplication>
#include <QDir>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QtQml/QQmlExtensionPlugin>
#include <QQuickWindow>
#include <QTimer>
#include <memory>

#ifdef QML_MATERIAL_STATIC_DEFINE
Q_IMPORT_QML_PLUGIN(Qcm_MaterialPlugin)
Q_IMPORT_QML_PLUGIN(Qcm_Material_LayoutsPlugin)
#endif

int main(int argc, char *argv[]) {
    const castor::app::LaunchOptions opts = castor::app::parseLaunchOptions(argc, argv);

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
    qmlRegisterType<BrowserSurfaceItem>("Castor", 1, 0, "CastorBrowser");
    qmlRegisterType<CodeDocumentModel>("Castor", 1, 0, "CodeDocumentModel");
    qmlRegisterType<MarkdownRichDecor>("Castor", 1, 0, "MarkdownRichDecor");
    qmlRegisterType<TranscriptSelectionArea>("Castor", 1, 0, "TranscriptSelectionArea");
    qmlRegisterUncreatableType<TranscriptUnit>("Castor", 1, 0, "TranscriptUnit",
                                               QStringLiteral("TranscriptUnit is an attached property"));
    qmlRegisterSingletonType(QUrl(QStringLiteral("qrc:/qml/Theme.qml")), "Castor", 1, 0, "Theme");

    castor::platform::WindowHost windowHost;
    castor::platform::SystemTray systemTray;
    castor::text::MarkdownStyleController markdownStyle(opts.dataDir);
    AgentBridge agentBridge(opts.dataDir);
    QObject::connect(&markdownStyle, &castor::text::MarkdownStyleController::styleChanged,
                     &agentBridge, &AgentBridge::refreshMarkdownStyle);
    GitGraphModel gitGraphModel;
    TerminalProfile terminalPrefs(opts.dataDir);
    WorkspaceLayoutStore layoutStore(opts.dataDir);

    castor::app::applyAppUiFont(app, layoutStore.resolvedUiFont());
    QObject::connect(
        &layoutStore, &WorkspaceLayoutStore::uiFontChanged, &app,
        [&app, &layoutStore]() { castor::app::applyAppUiFont(app, layoutStore.resolvedUiFont()); });
    castor::app::BrowserWorkerClient::instance().setDataDir(opts.dataDir);
    QObject::connect(&app, &QGuiApplication::aboutToQuit, &app, []() {
        castor::app::BrowserWorkerClient::instance().shutdown();
    });
    QObject::connect(&app, &QGuiApplication::aboutToQuit, &systemTray,
                     &castor::platform::SystemTray::detachWindow);
    QObject::connect(&app, &QGuiApplication::aboutToQuit, &windowHost,
                     &castor::platform::WindowHost::detachWindow);
    auto runtimeQuitPending = std::make_shared<bool>(false);
    QObject::connect(&systemTray, &castor::platform::SystemTray::quitRuntimeRequested, &app,
                     [&app, &agentBridge, runtimeQuitPending]() {
                         if (*runtimeQuitPending)
                             return;
                         *runtimeQuitPending = true;
                         QObject::connect(&agentBridge, &AgentBridge::runtimeStopFinished, &app,
                                          &QCoreApplication::quit, Qt::SingleShotConnection);
                         QTimer::singleShot(3000, &app, &QCoreApplication::quit);
                         agentBridge.stopBackgroundRuntimeAsync();
                     });

    if (!opts.openDir.isEmpty() && QDir(opts.openDir).exists()) {
        agentBridge.openProjectFolder(opts.openDir);
    } else if (!opts.workDir.isEmpty() && QDir(opts.workDir).exists() &&
               agentBridge.workspacePath().isEmpty()) {
        agentBridge.setWorkspacePath(opts.workDir);
    }

    // Expose backend services to QML and wire the native window + optional debug bridge.
    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/"));
    engine.addImageProvider(QStringLiteral("castor-icon"), new CastorIconProvider());
    engine.rootContext()->setContextProperty(QStringLiteral("windowHost"), &windowHost);
    engine.rootContext()->setContextProperty(QStringLiteral("markdownStyle"), &markdownStyle);
    engine.rootContext()->setContextProperty(QStringLiteral("agentBridge"), &agentBridge);
    engine.rootContext()->setContextProperty(QStringLiteral("gitGraphModel"), &gitGraphModel);
    engine.rootContext()->setContextProperty(QStringLiteral("terminalPrefs"), &terminalPrefs);
    engine.rootContext()->setContextProperty(QStringLiteral("layoutStore"), &layoutStore);
    engine.rootContext()->setContextProperty(QStringLiteral("castorHeadlessCheck"),
                                             opts.checkQmlOnly);
    engine.rootContext()->setContextProperty(QStringLiteral("castorVerifyOffscreen"),
                                             opts.verifyOffscreen);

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

    castor::platform::prepareNativeWindowCreation();
    engine.load(mainQmlUrl);
    return engine.rootObjects().isEmpty() ? -1 : app.exec();
}
