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
        QStringLiteral("Segoe UI Variable Text"),
        QStringLiteral("Microsoft YaHei UI"),
        QStringLiteral("Segoe UI"),
        QStringLiteral("Noto Sans SC"),
    };
}

QString platformDefaultUiFont()
{
    return QStringLiteral("Segoe UI Variable Text");
}

} // namespace castor::platform
