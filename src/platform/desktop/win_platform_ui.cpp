#include "platform/desktop/platform_ui.h"

#include <QQuickWindow>
#include <QSGRendererInterface>

namespace castor::platform {

void configurePlatformGraphicsApi()
{
    // Use Direct3D 11 with an 8-bit alpha swapchain so Windows 11 DWM Acrylic composites cleanly.
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
}

QStringList platformUiFallbackFonts()
{
    return {
        QStringLiteral("Microsoft YaHei UI"),
        QStringLiteral("Noto Sans SC"),
        QStringLiteral("Segoe UI Variable Text"),
        QStringLiteral("Segoe UI"),
    };
}

QString platformDefaultUiFont()
{
    return QStringLiteral("Microsoft YaHei UI");
}

} // namespace castor::platform
