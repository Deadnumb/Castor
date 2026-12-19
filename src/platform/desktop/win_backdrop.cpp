#include "platform/desktop/window_backdrop.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <dwmapi.h>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif
#ifndef DWMWCP_DONOTROUND
#define DWMWCP_DONOTROUND 1
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif
#ifndef DWMSBT_TRANSIENTWINDOW
#define DWMSBT_TRANSIENTWINDOW 3
#endif

namespace castor::platform {

void updateWindowBorderColor(std::uintptr_t nativeHandle, bool darkMode, bool windowActive) {
    HWND hwnd = reinterpret_cast<HWND>(nativeHandle);
    if (!hwnd) {
        return;
    }

    // Subtle border contrast adjustment between focused and inactive window states.
    const COLORREF borderColor =
        darkMode ? (windowActive ? RGB(0x36, 0x3F, 0x50) : RGB(0x1E, 0x23, 0x2D))
                 : (windowActive ? RGB(0xC6, 0xCC, 0xD8) : RGB(0xDC, 0xE0, 0xE8));
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &borderColor, sizeof(borderColor));
}

void updateWindowCornerRounding(std::uintptr_t nativeHandle, bool maximized) {
    HWND hwnd = reinterpret_cast<HWND>(nativeHandle);
    if (!hwnd) {
        return;
    }

    const DWORD cornerPref = maximized ? DWMWCP_DONOTROUND : DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));
}

void applyWindowBackdrop(std::uintptr_t nativeHandle, bool darkMode, bool maximized,
                         bool windowActive, BackdropStyle style) {
    HWND hwnd = reinterpret_cast<HWND>(nativeHandle);
    if (!hwnd) {
        return;
    }

    const BOOL useDark = darkMode ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDark, sizeof(useDark));

    updateWindowCornerRounding(nativeHandle, maximized);

    if (style == BackdropStyle::Acrylic) {
        // DWMSBT_TRANSIENTWINDOW (3) selects the Windows 11 DWM Acrylic system backdrop.
        const DWORD backdropType = DWMSBT_TRANSIENTWINDOW;
        DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdropType, sizeof(backdropType));
    }

    updateWindowBorderColor(nativeHandle, darkMode, windowActive);
}

} // namespace castor::platform
