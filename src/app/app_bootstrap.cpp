#include "app/app_bootstrap.h"

#include <CLI/CLI.hpp>
#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/spdlog.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSurfaceFormat>
#include <memory>
#include <mutex>
#include <string>

namespace castor::app {

namespace {

constexpr const char *kQmlLoggerName = "castor_qml";

std::mutex g_logMutex;
QString g_logDir;
std::shared_ptr<spdlog::logger> g_qmlLogger;

std::shared_ptr<spdlog::logger> ensureQmlLoggerLocked() {
    if (g_qmlLogger) {
        return g_qmlLogger;
    }
    const QString dir = g_logDir.isEmpty() ? QCoreApplication::applicationDirPath() : g_logDir;
    QDir().mkpath(dir);
    const std::string logPath =
        QDir(dir).filePath(QStringLiteral("castor_qml.log")).toUtf8().toStdString();
    try {
        spdlog::drop(kQmlLoggerName);
        auto logger = spdlog::basic_logger_mt(kQmlLoggerName, logPath, false);
        logger->set_pattern("%v");
        logger->set_level(spdlog::level::warn);
        logger->flush_on(spdlog::level::warn);
        g_qmlLogger = std::move(logger);
    } catch (const spdlog::spdlog_ex &) {
        g_qmlLogger.reset();
    }
    return g_qmlLogger;
}

void castorMsgHandler(QtMsgType type, const QMessageLogContext &, const QString &msg) {
    if (type == QtDebugMsg || type == QtInfoMsg)
        return;
    std::lock_guard<std::mutex> lock(g_logMutex);
    auto logger = ensureQmlLoggerLocked();
    if (!logger)
        return;
    const QByteArray utf8 = msg.toUtf8();
    if (type == QtFatalMsg) {
        logger->critical("{}", utf8.constData());
    } else if (type == QtCriticalMsg) {
        logger->error("{}", utf8.constData());
    } else {
        logger->warn("{}", utf8.constData());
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
    QString logDir;
    {
        std::lock_guard<std::mutex> lock(g_logMutex);
        // Release any active file sink handle before removing the startup log file on Windows.
        g_qmlLogger.reset();
        spdlog::drop(kQmlLoggerName);
        g_logDir = dataDir;
        logDir = g_logDir.isEmpty() ? QCoreApplication::applicationDirPath() : g_logDir;
        QFile::remove(QDir(logDir).filePath(QStringLiteral("castor_qml.log")));
    }
    qInstallMessageHandler(castorMsgHandler);
    return logDir;
}

void applyAppUiFont(QGuiApplication &app, const QString &primary) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    QFontDatabase::setApplicationFallbackFontFamilies(
        QChar::Script_Han,
        {QStringLiteral("Microsoft YaHei UI"),
         QStringLiteral("Noto Sans SC"),
         QStringLiteral("PingFang SC")});
#endif
    const QStringList cjkSubstitutions = {
        QStringLiteral("Microsoft YaHei UI"),
        QStringLiteral("Noto Sans SC"),
    };
    const QStringList latinAndMonoFamilies = {
        QStringLiteral("Segoe UI"),
        QStringLiteral("Segoe UI Variable Text"),
        QStringLiteral("Geist"),
        QStringLiteral("Inter"),
        QStringLiteral("Cascadia Mono"),
        QStringLiteral("Consolas"),
    };
    for (const QString &fam : latinAndMonoFamilies) {
        QFont::insertSubstitutions(fam, cjkSubstitutions);
    }

    QFont uiFont(primary);
    QStringList families{primary};
#ifdef Q_OS_WIN
    const QStringList fallbacks = {
        QStringLiteral("Microsoft YaHei UI"),
        QStringLiteral("Noto Sans SC"),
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
    uiFont.setHintingPreference(QFont::PreferVerticalHinting);
    app.setFont(uiFont);
}

} // namespace castor::app
