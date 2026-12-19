#include "app/bridge/agent_bridge.h"
#include "core/storage/workspace_layout.h"
#include "platform/desktop/win_acrylic.h"
#include "app/terminal/terminal_item.h"
#include "app/terminal/terminal_profile.h"
#include "app/viewer/code_document_model.h"
#include "testing/debug_server.h"
#include "testing/self_tests.h"
#include "app/ui/icon_provider.h"

#include <QDir>
#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSurfaceFormat>
#include <QTextStream>
#include <QTimer>
#include <cstdlib>
#include <cstring>
#include <memory>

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

QString g_logDir;

LaunchOptions parseLaunchOptions(int argc, char *argv[])
{
    LaunchOptions opts;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--test-terminal") == 0) opts.testTerminal = true;
        else if (std::strcmp(argv[i], "--test-codex-handshake") == 0) opts.testCodexHandshake = true;
        else if (std::strcmp(argv[i], "--check-qml") == 0) opts.checkQmlOnly = true;
        else if (std::strcmp(argv[i], "--verify-offscreen") == 0) opts.verifyOffscreen = true;
        else if (std::strcmp(argv[i], "--debug-port") == 0 && i + 1 < argc) {
            opts.debugPort = static_cast<quint16>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--data-dir") == 0 && i + 1 < argc) {
            opts.dataDir = QString::fromLocal8Bit(argv[++i]);
        } else if (std::strcmp(argv[i], "--work-dir") == 0 && i + 1 < argc) {
            opts.workDir = QString::fromLocal8Bit(argv[++i]);
        } else if (std::strcmp(argv[i], "--open-dir") == 0 && i + 1 < argc) {
            opts.openDir = QString::fromLocal8Bit(argv[++i]);
        }
    }
    return opts;
}

void castorMsgHandler(QtMsgType type, const QMessageLogContext &, const QString &msg)
{
    if (type == QtDebugMsg || type == QtInfoMsg) return;
    const QString dir = g_logDir.isEmpty() ? QCoreApplication::applicationDirPath() : g_logDir;
    QDir().mkpath(dir);
    QFile f(QDir(dir).filePath(QStringLiteral("castor_qml.log")));
    if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        QTextStream ts(&f);
        ts << msg << "\n";
    }
}

void configureGraphicsAndStyle()
{
#ifdef Q_OS_WIN
    // Use Direct3D 11 with an 8-bit alpha swapchain so Windows 11 DWM Acrylic composites cleanly.
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
#endif
    QSurfaceFormat fmt = QSurfaceFormat::defaultFormat();
    fmt.setAlphaBufferSize(8);
    fmt.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
    fmt.setSwapInterval(1);
    QSurfaceFormat::setDefaultFormat(fmt);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
}

void applyAppUiFont(QGuiApplication &app, const QString &primary)
{
    QFont uiFont(primary);
    QStringList families{primary};
#ifdef Q_OS_WIN
    const QStringList fallbacks = {
        QStringLiteral("Microsoft YaHei UI"),
        QStringLiteral("Segoe UI Variable Text"),
        QStringLiteral("Segoe UI"),
    };
    for (const QString &fb : fallbacks) {
        if (!families.contains(fb, Qt::CaseInsensitive)) {
            families.append(fb);
        }
    }
#endif
    uiFont.setFamilies(families);
    uiFont.setPixelSize(14);
    uiFont.setHintingPreference(QFont::PreferFullHinting);
    app.setFont(uiFont);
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
        g_logDir = opts.dataDir;
        QDir().mkpath(opts.dataDir);
        qputenv("CASTOR_DATA_DIR", opts.dataDir.toUtf8());
    }

    configureGraphicsAndStyle();

    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("Castor"));
    app.setOrganizationName(QStringLiteral("Castor"));
    app.setWindowIcon(QIcon(QStringLiteral(":/icons/castor.png")));

    qInstallMessageHandler(castorMsgHandler);
    const QString logDir = g_logDir.isEmpty() ? QCoreApplication::applicationDirPath() : g_logDir;
    QFile::remove(QDir(logDir).filePath(QStringLiteral("castor_qml.log")));

    // Register C++ QML types and construct the core desktop controllers.
    qmlRegisterType<TerminalItem>("Castor", 1, 0, "CastorTerminal");
    qmlRegisterType<CodeDocumentModel>("Castor", 1, 0, "CodeDocumentModel");
    qmlRegisterSingletonType(QUrl(QStringLiteral("qrc:/qml/Theme.qml")), "Castor", 1, 0, "Theme");

    WinAcrylicController acrylic;
    AgentBridge agentBridge(opts.dataDir);
    TerminalProfile terminalPrefs(opts.dataDir);
    WorkspaceLayoutStore layoutStore(opts.dataDir);

    applyAppUiFont(app, layoutStore.resolvedUiFont());
    QObject::connect(&layoutStore, &WorkspaceLayoutStore::uiFontChanged, &app, [&app, &layoutStore]() {
        applyAppUiFont(app, layoutStore.resolvedUiFont());
    });
    QObject::connect(&app, &QGuiApplication::aboutToQuit, &acrylic, &WinAcrylicController::detachWindow);
    auto runtimeQuitPending = std::make_shared<bool>(false);
    QObject::connect(&acrylic, &WinAcrylicController::trayQuitRuntimeRequested, &app,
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
    engine.rootContext()->setContextProperty(QStringLiteral("acrylic"), &acrylic);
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
                acrylic.attachWindow(win);
                QObject::connect(&acrylic, &WinAcrylicController::trayRestoreRequested, win, [win]() {
                    win->showNormal();
                    win->raise();
                    win->requestActivate();
                });
                if (!opts.checkQmlOnly && !opts.verifyOffscreen) {
                    QTimer::singleShot(0, &agentBridge, &AgentBridge::ensureRuntimeDaemon);
                }
                if (opts.debugPort > 0) {
                    debugServer = std::make_unique<CastorDebugServer>(
                        win, &acrylic, &agentBridge, opts.dataDir, opts.workDir);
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
