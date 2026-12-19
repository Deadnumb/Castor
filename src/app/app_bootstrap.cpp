#include "app/app_bootstrap.h"

#include <CLI/CLI.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSurfaceFormat>
#include <QTextStream>
#include <string>

namespace castor::app {

namespace {

QString g_logDir;

void castorMsgHandler(QtMsgType type, const QMessageLogContext &, const QString &msg) {
    if (type == QtDebugMsg || type == QtInfoMsg)
        return;
    const QString dir = g_logDir.isEmpty() ? QCoreApplication::applicationDirPath() : g_logDir;
    QDir().mkpath(dir);
    QFile f(QDir(dir).filePath(QStringLiteral("castor_qml.log")));
    if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        QTextStream ts(&f);
        ts << msg << "\n";
    }
}

} // namespace

LaunchOptions parseLaunchOptions(int argc, char *argv[]) {
    LaunchOptions opts;
    std::string dataDir;
    std::string workDir;
    std::string openDir;
    CLI::App cli{"Castor AI Agent Orchestrator", "castor"};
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

void configureGraphicsAndStyle() {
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

QString installLogHandler(const QString &dataDir) {
    g_logDir = dataDir;
    qInstallMessageHandler(castorMsgHandler);
    const QString logDir = g_logDir.isEmpty() ? QCoreApplication::applicationDirPath() : g_logDir;
    QFile::remove(QDir(logDir).filePath(QStringLiteral("castor_qml.log")));
    return logDir;
}

void applyAppUiFont(QGuiApplication &app, const QString &primary) {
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

} // namespace castor::app
