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
#ifndef DWMSBT_NONE
#define DWMSBT_NONE 1
#endif
#ifndef DWMSBT_TRANSIENTWINDOW
#define DWMSBT_TRANSIENTWINDOW 3
#endif
#ifndef DWMWA_COLOR_NONE
#define DWMWA_COLOR_NONE 0xFFFFFFFEu
#endif

namespace castor::platform {

void updateWindowBorderColor(std::uintptr_t nativeHandle, bool darkMode, bool windowActive,
                             bool maximized) {
    HWND hwnd = reinterpret_cast<HWND>(nativeHandle);
    if (!hwnd) {
        return;
    }

    // Drop the native border while maximized so no stale 1px seam hugs monitor edges.
    const COLORREF borderColor =
        maximized ? DWMWA_COLOR_NONE
                  : (darkMode ? (windowActive ? RGB(0x28, 0x2F, 0x3A) : RGB(0x18, 0x1C, 0x24))
                              : (windowActive ? RGB(0xC6, 0xCC, 0xD8) : RGB(0xDC, 0xE0, 0xE8)));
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

    const MARGINS margins = {-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(hwnd, &margins);

    updateWindowCornerRounding(nativeHandle, maximized);

    const DWORD backdropType =
        (style == BackdropStyle::Acrylic) ? DWMSBT_TRANSIENTWINDOW : DWMSBT_NONE;
    DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdropType, sizeof(backdropType));

    updateWindowBorderColor(nativeHandle, darkMode, windowActive, maximized);
}

void refreshWindowBackdropAndFrame(std::uintptr_t nativeHandle, bool darkMode, bool maximized,
                                   bool windowActive, BackdropStyle style, bool rebuildBackdrop) {
    HWND hwnd = reinterpret_cast<HWND>(nativeHandle);
    if (!hwnd || IsIconic(hwnd)) {
        return;
    }

    if (style == BackdropStyle::Acrylic) {
        if (rebuildBackdrop) {
            // Cycle DWM backdrop type so Win11 discards the cached Acrylic surface and ghost border.
            const DWORD noneType = DWMSBT_NONE;
            DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &noneType, sizeof(noneType));
        }
        const DWORD acrylicType = DWMSBT_TRANSIENTWINDOW;
        DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &acrylicType, sizeof(acrylicType));
    } else {
        const DWORD noneType = DWMSBT_NONE;
        DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &noneType, sizeof(noneType));
    }

    const MARGINS margins = {-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(hwnd, &margins);
    updateWindowCornerRounding(nativeHandle, maximized);
    updateWindowBorderColor(nativeHandle, darkMode, windowActive, maximized);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    if (style == BackdropStyle::Acrylic && rebuildBackdrop) {
        DwmFlush();
    }
    RedrawWindow(hwnd, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE | RDW_FRAME | RDW_ALLCHILDREN);
}

} // namespace castor::platform
