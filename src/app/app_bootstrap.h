#pragma once

#include <QString>
#include <QtGlobal>

class QGuiApplication;

namespace castor::app {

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

// Parse Castor desktop CLI flags while allowing Qt-specific arguments to pass through.
LaunchOptions parseLaunchOptions(int argc, char *argv[]);

// Configure the graphics backend, alpha swapchain format, and Quick Controls style before
// QGuiApplication startup.
void configureGraphicsAndStyle();

// Install the Qt warning/critical file logger for castor_qml.log and return the active log
// directory.
QString installLogHandler(const QString &dataDir);

// Apply the resolved UI font with platform fallback families to the application.
void applyAppUiFont(QGuiApplication &app, const QString &primary);

} // namespace castor::app
