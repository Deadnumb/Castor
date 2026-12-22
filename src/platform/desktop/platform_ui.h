#pragma once

#include <QString>
#include <QStringList>

namespace castor::platform {

// Selects the preferred hardware graphics backend for translucent window compositing.
void configurePlatformGraphicsApi();

// Returns platform-ordered fallback UI font families to append after the primary family.
QStringList platformUiFallbackFonts();

// Returns the platform default UI font family name.
QString platformDefaultUiFont();

} // namespace castor::platform
