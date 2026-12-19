#include "app/app_bootstrap.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSurfaceFormat>
#include <QTextStream>

namespace castor::app {

namespace {

QString g_logDir;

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

} // namespace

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

QString installLogHandler(const QString &dataDir)
{
    g_logDir = dataDir;
    qInstallMessageHandler(castorMsgHandler);
    const QString logDir = g_logDir.isEmpty() ? QCoreApplication::applicationDirPath() : g_logDir;
    QFile::remove(QDir(logDir).filePath(QStringLiteral("castor_qml.log")));
    return logDir;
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

} // namespace castor::app
