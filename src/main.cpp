#include "agents/agent_bridge.h"
#include "agents/codex_driver.h"
#include "core/workspace_layout.h"
#include "platform/win_acrylic.h"
#include "terminal/pty_process.h"
#include "terminal/terminal_buffer.h"
#include "terminal/terminal_item.h"
#include "terminal/terminal_profile.h"
#include "testing/debug_server.h"
#include "ui/icon_provider.h"

#include <QDir>
#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSurfaceFormat>
#include <QTextStream>
#include <chrono>
#include <cstdio>
#include <thread>

static QString g_logDir;

static void castorMsgHandler(QtMsgType type, const QMessageLogContext &, const QString &msg)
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

// Completely headless terminal engine verification (creates ZERO window, never touches user desktop!)
static int runHeadlessTerminalSelfTest()
{
    TerminalBuffer buf(100, 30);
    auto pty = createPlatformPty();

    buf.setReplyCallback([&pty](const std::string &r) {
        pty->write(r.data(), r.size());
    });

    auto dumpText = [&buf]() {
        return buf.extractText(0, 0, 99, 29);
    };

    auto waitFor = [&](const QString &needle, int timeoutMs) -> bool {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < deadline) {
            if (dumpText().contains(needle)) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        return false;
    };

    if (!pty->start(QString(), QDir::currentPath(), 100, 30,
                    [&buf](const char *d, size_t n) { buf.feed(d, n); },
                    [](int) {})) {
        std::fprintf(stderr, "FAIL: PtyProcess::start failed\n");
        return 1;
    }

    // Wait for pwsh prompt to finish initializing
    std::this_thread::sleep_for(std::chrono::milliseconds(1800));

    // Test 1: Typing + 3x Backspace (\x7f) + Enter (\r)
    const char *cmd1 = "echo \"CASTOR_BS_OK\"XXX\x7f\x7f\x7f\r";
    pty->write(cmd1, std::strlen(cmd1));
    const bool bsOk = waitFor(QStringLiteral("CASTOR_BS_OK"), 4000) &&
                      !dumpText().contains(QStringLiteral("CASTOR_BS_OKXXX"));

    // Test 2: Blocking command + real Ctrl+C (\x03) interrupt + follow-up command
    const char *cmd2 = "ping -t 127.0.0.1\r";
    pty->write(cmd2, std::strlen(cmd2));
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    pty->sendInterrupt();
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    const char *cmd3 = "echo \"CASTOR_CTRLC_OK\"\r";
    pty->write(cmd3, std::strlen(cmd3));
    const bool ctrlCOk = waitFor(QStringLiteral("CASTOR_CTRLC_OK"), 4000);

    // Test 3: Real CLI agent binary check inside ConPTY
    const char *cmd4 = "codex --version; claude --version\r";
    pty->write(cmd4, std::strlen(cmd4));
    const bool cliOk = waitFor(QStringLiteral("codex-cli"), 5000) ||
                       waitFor(QStringLiteral("Claude Code"), 5000);

    pty->stop();

    QFile f(QDir::temp().filePath(QStringLiteral("castor_selftest_result.txt")));
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        QTextStream ts(&f);
        ts << "BACKSPACE_TEST=" << (bsOk ? "PASS" : "FAIL") << "\n";
        ts << "CTRL_C_TEST=" << (ctrlCOk ? "PASS" : "FAIL") << "\n";
        ts << "AGENT_CLI_TEST=" << (cliOk ? "PASS" : "FAIL") << "\n";
        ts << "=== SCREEN SNAPSHOT ===\n";
        ts << dumpText() << "\n";
    }

    return (bsOk && ctrlCOk) ? 0 : 2;
}

int main(int argc, char *argv[])
{
    bool checkQmlOnly = false;
    bool verifyOffscreen = false;
    quint16 debugPort = 0;
    QString dataDir;
    QString workDir;
    QString openDir;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--test-terminal") == 0) {
            return runHeadlessTerminalSelfTest();
        }
        if (std::strcmp(argv[i], "--test-codex-handshake") == 0) {
            QCoreApplication coreApp(argc, argv);
            return CodexDriver::runHandshakeSelfTest(QDir::currentPath());
        }
        if (std::strcmp(argv[i], "--check-qml") == 0) {
            checkQmlOnly = true;
        }
        if (std::strcmp(argv[i], "--verify-offscreen") == 0) {
            verifyOffscreen = true;
        }
        if (std::strcmp(argv[i], "--debug-port") == 0 && i + 1 < argc) {
            debugPort = static_cast<quint16>(std::atoi(argv[++i]));
        }
        if (std::strcmp(argv[i], "--data-dir") == 0 && i + 1 < argc) {
            dataDir = QString::fromLocal8Bit(argv[++i]);
        }
        if (std::strcmp(argv[i], "--work-dir") == 0 && i + 1 < argc) {
            workDir = QString::fromLocal8Bit(argv[++i]);
        }
        if (std::strcmp(argv[i], "--open-dir") == 0 && i + 1 < argc) {
            openDir = QString::fromLocal8Bit(argv[++i]);
        }
    }

    if (!dataDir.isEmpty()) {
        g_logDir = dataDir;
        QDir().mkpath(dataDir);
        qputenv("CASTOR_DATA_DIR", dataDir.toUtf8());
    }

#ifdef Q_OS_WIN
    // Configure GPU Scene Graph on D3D11 with 8-bit alpha channel for Win11 DWM Acrylic
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
#endif

    QSurfaceFormat fmt = QSurfaceFormat::defaultFormat();
    fmt.setAlphaBufferSize(8);
    fmt.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
    fmt.setSwapInterval(1);
    QSurfaceFormat::setDefaultFormat(fmt);

    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QGuiApplication app(argc, argv);
    qInstallMessageHandler(castorMsgHandler);
    const QString logDir = g_logDir.isEmpty() ? QCoreApplication::applicationDirPath() : g_logDir;
    QFile::remove(QDir(logDir).filePath(QStringLiteral("castor_qml.log")));
    app.setApplicationName(QStringLiteral("Castor"));
    app.setOrganizationName(QStringLiteral("Castor"));
    app.setWindowIcon(QIcon(QStringLiteral(":/icons/castor.png")));

    qmlRegisterType<TerminalItem>("Castor", 1, 0, "CastorTerminal");
    qmlRegisterSingletonType(QUrl(QStringLiteral("qrc:/qml/Theme.qml")), "Castor", 1, 0, "Theme");

    WinAcrylicController acrylic;
    AgentBridge agentBridge(dataDir);
    TerminalProfile terminalPrefs(dataDir);
    WorkspaceLayoutStore layoutStore(dataDir);

    auto applyAppUiFont = [&app, &layoutStore]() {
        const QString primary = layoutStore.resolvedUiFont();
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
    };
    applyAppUiFont();
    QObject::connect(&layoutStore, &WorkspaceLayoutStore::uiFontChanged, &app, applyAppUiFont);
    QObject::connect(&acrylic, &WinAcrylicController::zoomRequested, &layoutStore, &WorkspaceLayoutStore::adjustZoom);

    if (!openDir.isEmpty() && QDir(openDir).exists()) {
        agentBridge.openProjectFolder(openDir);
    } else if (!workDir.isEmpty() && QDir(workDir).exists() && agentBridge.workspacePath().isEmpty()) {
        agentBridge.setWorkspacePath(workDir);
    }

    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("castor-icon"), new CastorIconProvider());
    engine.rootContext()->setContextProperty(QStringLiteral("acrylic"), &acrylic);
    engine.rootContext()->setContextProperty(QStringLiteral("agentBridge"), &agentBridge);
    engine.rootContext()->setContextProperty(QStringLiteral("terminalPrefs"), &terminalPrefs);
    engine.rootContext()->setContextProperty(QStringLiteral("layoutStore"), &layoutStore);
    engine.rootContext()->setContextProperty(QStringLiteral("castorHeadlessCheck"), checkQmlOnly);
    engine.rootContext()->setContextProperty(QStringLiteral("castorVerifyOffscreen"), verifyOffscreen);

    std::unique_ptr<CastorDebugServer> debugServer;

    QObject::connect(
        &engine,
        &QQmlApplicationEngine::objectCreated,
        &app,
        [&acrylic, &agentBridge, &debugServer, debugPort, verifyOffscreen, dataDir, workDir](QObject *obj, const QUrl &) {
            if (!obj) {
                QCoreApplication::exit(-1);
                return;
            }
            if (auto *win = qobject_cast<QQuickWindow *>(obj)) {
                if (verifyOffscreen) {
                    win->setFlags(win->flags() | Qt::WindowDoesNotAcceptFocus);
                    win->setPosition(-3200, 100);
                }
                acrylic.attachWindow(win);
                if (debugPort > 0) {
                    debugServer = std::make_unique<CastorDebugServer>(win, &acrylic, &agentBridge, dataDir, workDir);
                    debugServer->listen(debugPort);
                }
            }
        },
        Qt::QueuedConnection);

    if (checkQmlOnly) {
        QQmlComponent comp(&engine, QUrl(QStringLiteral("qrc:/qml/Main.qml")));
        if (comp.isError()) {
            for (const auto &err : comp.errors()) {
                castorMsgHandler(QtCriticalMsg, QMessageLogContext{}, err.toString());
            }
            return 2;
        }
        QObject *rootObj = comp.create();
        if (!rootObj || comp.isError()) {
            for (const auto &err : comp.errors()) {
                castorMsgHandler(QtCriticalMsg, QMessageLogContext{}, err.toString());
            }
            delete rootObj;
            return 3;
        }
        delete rootObj;
        return 0;
    }

    engine.load(QUrl(QStringLiteral("qrc:/qml/Main.qml")));
    if (engine.rootObjects().isEmpty()) {
        return -1;
    }

    return app.exec();
}
