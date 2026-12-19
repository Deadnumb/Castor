#pragma once

#include <QString>

class QGuiApplication;

namespace castor::app {

// Configure the graphics backend, alpha swapchain format, and Quick Controls style before QGuiApplication startup.
void configureGraphicsAndStyle();

// Install the Qt warning/critical file logger for castor_qml.log and return the active log directory.
QString installLogHandler(const QString &dataDir);

// Apply the resolved UI font with platform fallback families to the application.
void applyAppUiFont(QGuiApplication &app, const QString &primary);

} // namespace castor::app
