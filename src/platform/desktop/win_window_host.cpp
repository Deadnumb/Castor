#include "platform/desktop/window_host.h"

#include "platform/desktop/window_backdrop.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <cmath>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <commctrl.h>
#include <dwmapi.h>
#include <psapi.h>
#include <shobjidl.h>
#include <windowsx.h>

namespace castor::platform {

namespace {

// Fallback struct layout matching PROCESS_MEMORY_COUNTERS_EX2 across Windows SDK versions.
struct CastorProcessMemoryCountersEx2 {
    DWORD cb;
    DWORD PageFaultCount;
    SIZE_T PeakWorkingSetSize;
    SIZE_T WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage;
    SIZE_T QuotaPagedPoolUsage;
    SIZE_T QuotaPeakNonPagedPoolUsage;
    SIZE_T QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage;
    SIZE_T PeakPagefileUsage;
    SIZE_T PrivateUsage;
    SIZE_T PrivateWorkingSetSize;
    ULONG64 SharedCommitUsage;
};

constexpr UINT_PTR kResizeSubclassId = 1;

// Round physical dimensions to the nearest value that survives Qt's integer logical-pixel
// round-trip (qRound(phys / dpr) * dpr) so DXGI_SCALING_STRETCH never blurs or shimmers by 1px.
int snapPhysicalExtentToDpr(int phys, double dpr) {
    if (phys <= 0 || dpr <= 1.0) {
        return phys;
    }
    const int logical = static_cast<int>(std::lround(static_cast<double>(phys) / dpr));
    int snapped = static_cast<int>(std::lround(static_cast<double>(logical) * dpr));
    if (snapped < phys) {
        snapped = static_cast<int>(std::lround(static_cast<double>(logical + 1) * dpr));
    }
    return snapped > 0 ? snapped : phys;
}

// Keep interactive drag-resizing to <= 1 frame of latency without stalling the Win32 modal loop:
// snap fractional-DPI edges to exact swapchain sizes, coalesce stale mouse moves, and present
// exactly once per size step (avoiding Qt's duplicate shrink expose).
LRESULT CALLBACK castorResizeSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                          UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    auto *self = reinterpret_cast<WindowHost *>(dwRefData);
    switch (msg) {
    case WM_ENTERSIZEMOVE:
        if (self) {
            self->setInSizeMove(true);
            RECT cr{};
            if (GetClientRect(hwnd, &cr)) {
                self->setLastResizeSize(cr.right - cr.left, cr.bottom - cr.top);
            }
        }
        return DefSubclassProc(hwnd, msg, wParam, lParam);

    case WM_EXITSIZEMOVE:
        if (self) {
            self->setInSizeMove(false);
        }
        return DefSubclassProc(hwnd, msg, wParam, lParam);

    case WM_SIZING: {
        const LRESULT lr = DefSubclassProc(hwnd, msg, wParam, lParam);
        auto *rect = reinterpret_cast<RECT *>(lParam);
        const UINT dpi = GetDpiForWindow(hwnd);
        if (rect && dpi > 96) {
            const double dpr = static_cast<double>(dpi) / 96.0;
            const bool dragLeft =
                (wParam == WMSZ_LEFT || wParam == WMSZ_TOPLEFT || wParam == WMSZ_BOTTOMLEFT);
            const bool dragRight =
                (wParam == WMSZ_RIGHT || wParam == WMSZ_TOPRIGHT || wParam == WMSZ_BOTTOMRIGHT);
            const bool dragTop =
                (wParam == WMSZ_TOP || wParam == WMSZ_TOPLEFT || wParam == WMSZ_TOPRIGHT);
            const bool dragBottom =
                (wParam == WMSZ_BOTTOM || wParam == WMSZ_BOTTOMLEFT || wParam == WMSZ_BOTTOMRIGHT);
            bool adjusted = false;
            if (dragLeft || dragRight) {
                const int curW = static_cast<int>(rect->right - rect->left);
                const int snappedW = snapPhysicalExtentToDpr(curW, dpr);
                if (snappedW != curW) {
                    if (dragLeft) {
                        rect->left = rect->right - snappedW;
                    } else {
                        rect->right = rect->left + snappedW;
                    }
                    adjusted = true;
                }
            }
            if (dragTop || dragBottom) {
                const int curH = static_cast<int>(rect->bottom - rect->top);
                const int snappedH = snapPhysicalExtentToDpr(curH, dpr);
                if (snappedH != curH) {
                    if (dragTop) {
                        rect->top = rect->bottom - snappedH;
                    } else {
                        rect->bottom = rect->top + snappedH;
                    }
                    adjusted = true;
                }
            }
            if (adjusted) {
                return TRUE;
            }
        }
        return lr;
    }

    case WM_SIZE: {
        const int prevW = self ? self->lastResizeWidth() : 0;
        const int prevH = self ? self->lastResizeHeight() : 0;
        const int newW = LOWORD(lParam);
        const int newH = HIWORD(lParam);
        const LRESULT lr = DefSubclassProc(hwnd, msg, wParam, lParam);
        if (self && wParam != SIZE_MINIMIZED && newW > 0 && newH > 0) {
            self->setLastResizeSize(newW, newH);
        }
        if (self && self->inSizeMove() && wParam != SIZE_MINIMIZED && !IsIconic(hwnd) &&
            newW > 0 && newH > 0 && (newW != prevW || newH != prevH)) {
            const bool grew = (prevW <= 0 || prevH <= 0 || newW > prevW || newH > prevH);
            MSG pendingMouse{};
            const bool newerMouseQueued =
                PeekMessageW(&pendingMouse, nullptr, WM_MOUSEMOVE, WM_MOUSEMOVE, PM_NOREMOVE) !=
                FALSE;
            if (grew) {
                if (!newerMouseQueued) {
                    RedrawWindow(hwnd, nullptr, nullptr,
                                 RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE | RDW_NOFRAME);
                    self->markResizeSyncPresented();
                } else {
                    ValidateRect(hwnd, nullptr);
                }
            } else {
                // QWindowsWindow::handleGeometryChange already synthesized fireFullExpose(true)
                // when shrinking; clear the CS_HREDRAW/CS_VREDRAW dirty region so WM_PAINT does
                // not present a redundant second frame and stall the DXGI flip queue.
                ValidateRect(hwnd, nullptr);
                QCoreApplication::processEvents(
                    QEventLoop::ExcludeUserInputEvents | QEventLoop::ExcludeSocketNotifiers);
                self->markResizeSyncPresented();
            }
        }
        return lr;
    }

    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, castorResizeSubclassProc, uIdSubclass);
        return DefSubclassProc(hwnd, msg, wParam, lParam);

    default:
        return DefSubclassProc(hwnd, msg, wParam, lParam);
    }
}

} // namespace

void WindowHost::attachNativeWindow() {
    HWND hwnd = reinterpret_cast<HWND>(m_nativeHandle);
    if (!hwnd) {
        return;
    }

    // Restore native Win11 resizable, snap, and rounded frame styles with full client-area control.
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    style |= WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU;
    style &= ~WS_BORDER;
    SetWindowLongPtrW(hwnd, GWL_STYLE, style);

    // Clear the Win32 class background brush so GDI never caches or paints white rectangles.
    SetClassLongPtrW(hwnd, GCLP_HBRBACKGROUND, 0);

    const BackdropStyle backdropStyle =
        m_pureAcrylic ? BackdropStyle::Acrylic : BackdropStyle::None;
    applyWindowBackdrop(m_nativeHandle, m_darkMode, m_maximized, m_windowActive, backdropStyle);

    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);

    SetWindowSubclass(hwnd, castorResizeSubclassProc, kResizeSubclassId,
                      reinterpret_cast<DWORD_PTR>(this));
}

void WindowHost::detachNativeWindow() {
    if (m_nativeHandle != 0) {
        HWND hwnd = reinterpret_cast<HWND>(m_nativeHandle);
        if (IsWindow(hwnd)) {
            RemoveWindowSubclass(hwnd, castorResizeSubclassProc, kResizeSubclassId);
        }
    }
    m_inSizeMove = false;
}

void WindowHost::minimizeWindow() {
    if (HWND hwnd = reinterpret_cast<HWND>(m_nativeHandle)) {
        ShowWindow(hwnd, SW_MINIMIZE);
        return;
    }
    if (m_window) {
        m_window->showMinimized();
    }
}

void WindowHost::toggleMaximizeWindow() {
    if (HWND hwnd = reinterpret_cast<HWND>(m_nativeHandle)) {
        ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
        syncMaximizedState();
        return;
    }
    if (!m_window) {
        return;
    }
    if (m_window->windowState() & Qt::WindowMaximized) {
        m_window->showNormal();
    } else {
        m_window->showMaximized();
    }
}

void WindowHost::syncMaximizedState() {
    bool isMax = false;
    if (HWND hwnd = reinterpret_cast<HWND>(m_nativeHandle)) {
        isMax = IsZoomed(hwnd) != FALSE;
    }
    if (m_maximized != isMax) {
        m_maximized = isMax;
        const BackdropStyle backdropStyle =
            m_pureAcrylic ? BackdropStyle::Acrylic : BackdropStyle::None;
        refreshWindowBackdropAndFrame(m_nativeHandle, m_darkMode, m_maximized, m_windowActive,
                                      backdropStyle, true);
        scheduleWindowRepaint();
        emit maximizedChanged();
    }
}

void WindowHost::pickBackgroundImage() {
    const HRESULT initHr =
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool didInit = SUCCEEDED(initHr);

    QString chosen;
    IFileDialog *dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&dlg))) &&
        dlg) {
        DWORD opts = 0;
        if (SUCCEEDED(dlg->GetOptions(&opts))) {
            dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
        }
        static constexpr COMDLG_FILTERSPEC kImageFilters[] = {
            {L"Images", L"*.png;*.jpg;*.jpeg;*.webp;*.bmp"},
        };
        dlg->SetFileTypes(1, kImageFilters);
        dlg->SetTitle(L"选择背景图片");
        if (!m_backgroundImagePath.isEmpty()) {
            const QString initDir = QFileInfo(m_backgroundImagePath).absolutePath();
            const std::wstring wInit = QDir::toNativeSeparators(initDir).toStdWString();
            IShellItem *initItem = nullptr;
            if (SUCCEEDED(
                    SHCreateItemFromParsingName(wInit.c_str(), nullptr, IID_PPV_ARGS(&initItem))) &&
                initItem) {
                dlg->SetFolder(initItem);
                initItem->Release();
            }
        }
        HWND owner = reinterpret_cast<HWND>(m_nativeHandle);
        if (SUCCEEDED(dlg->Show(owner))) {
            IShellItem *item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item)) && item) {
                PWSTR pathStr = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pathStr)) && pathStr) {
                    chosen = QDir::cleanPath(QString::fromWCharArray(pathStr));
                    CoTaskMemFree(pathStr);
                }
                item->Release();
            }
        }
        dlg->Release();
    }
    if (didInit) {
        CoUninitialize();
    }
    if (!chosen.isEmpty()) {
        setBackgroundImagePath(chosen);
    }
}

QString WindowHost::pickFolderDialog(const QString &initialDir) {
    const HRESULT initHr =
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool didInit = SUCCEEDED(initHr);

    QString chosen;
    IFileDialog *dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&dlg))) &&
        dlg) {
        DWORD opts = 0;
        if (SUCCEEDED(dlg->GetOptions(&opts))) {
            dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        }
        dlg->SetTitle(L"打开本地项目文件夹");
        if (!initialDir.isEmpty()) {
            const std::wstring wInit = QDir::toNativeSeparators(initialDir).toStdWString();
            IShellItem *initItem = nullptr;
            if (SUCCEEDED(
                    SHCreateItemFromParsingName(wInit.c_str(), nullptr, IID_PPV_ARGS(&initItem))) &&
                initItem) {
                dlg->SetFolder(initItem);
                initItem->Release();
            }
        }
        HWND owner = reinterpret_cast<HWND>(m_nativeHandle);
        if (SUCCEEDED(dlg->Show(owner))) {
            IShellItem *item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item)) && item) {
                PWSTR pathStr = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pathStr)) && pathStr) {
                    chosen = QDir::cleanPath(QString::fromWCharArray(pathStr));
                    CoTaskMemFree(pathStr);
                }
                item->Release();
            }
        }
        dlg->Release();
    }
    if (didInit) {
        CoUninitialize();
    }
    return chosen;
}

double WindowHost::samplePrivateWorkingSetMb() const {
    CastorProcessMemoryCountersEx2 pmc2{};
    pmc2.cb = sizeof(pmc2);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PPROCESS_MEMORY_COUNTERS>(&pmc2),
                             sizeof(pmc2))) {
        m_privateWsMb = static_cast<double>(pmc2.PrivateWorkingSetSize) / (1024.0 * 1024.0);
        m_privateBytesMb = static_cast<double>(pmc2.PrivateUsage) / (1024.0 * 1024.0);
        m_memoryText = QStringLiteral("%1 MB").arg(qRound(m_privateWsMb));
        return m_privateWsMb;
    }
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PPROCESS_MEMORY_COUNTERS>(&pmc),
                             sizeof(pmc))) {
        m_privateWsMb = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
        m_privateBytesMb = static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
        m_memoryText = QStringLiteral("%1 MB").arg(qRound(m_privateWsMb));
        return m_privateWsMb;
    }
    return m_privateWsMb;
}

bool WindowHost::nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) {
    if (eventType != "windows_generic_MSG" && eventType != "windows_dispatcher_MSG") {
        return false;
    }
    MSG *msg = static_cast<MSG *>(message);
    if (!msg || m_nativeHandle == 0 ||
        reinterpret_cast<std::uintptr_t>(msg->hwnd) != m_nativeHandle) {
        return false;
    }

    switch (msg->message) {
    case WM_NCCALCSIZE: {
        // Remove the standard frame while clamping maximized client area to monitor work area.
        // Do not clamp WM_GETMINMAXINFO::ptMaxSize on WS_THICKFRAME windows, or Windows subtracts
        // non-client frame width (~18px at 125% DPI) from the client swapchain width.
        if (msg->wParam == TRUE) {
            auto *params = reinterpret_cast<NCCALCSIZE_PARAMS *>(msg->lParam);
            if (IsZoomed(msg->hwnd)) {
                HMONITOR mon = MonitorFromWindow(msg->hwnd, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                if (mon && GetMonitorInfoW(mon, &mi)) {
                    params->rgrc[0] = mi.rcWork;
                    // Leave 1px at the bottom edge when taskbar is auto-hidden for hover-reveal.
                    if (mi.rcWork.left == mi.rcMonitor.left && mi.rcWork.top == mi.rcMonitor.top &&
                        mi.rcWork.right == mi.rcMonitor.right &&
                        mi.rcWork.bottom == mi.rcMonitor.bottom) {
                        params->rgrc[0].bottom -= 1;
                    }
                } else {
                    const UINT dpi = GetDpiForWindow(msg->hwnd);
                    const int pad = GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                    const int fx = GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) + pad;
                    const int fy = GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + pad;
                    params->rgrc[0].left += fx;
                    params->rgrc[0].right -= fx;
                    params->rgrc[0].top += fy;
                    params->rgrc[0].bottom -= fy;
                }
            }
            *result = 0;
            return true;
        }
        break;
    }

    case WM_NCHITTEST: {
        // Expose native resize borders on non-maximized windows; QML handles TitleBar drag.
        RECT winRect{};
        GetWindowRect(msg->hwnd, &winRect);
        const int x = GET_X_LPARAM(msg->lParam);
        const int y = GET_Y_LPARAM(msg->lParam);

        const UINT dpi = GetDpiForWindow(msg->hwnd);
        const qreal dpr = dpi > 0 ? (static_cast<qreal>(dpi) / 96.0) : 1.0;
        const int border = qMax(6, qRound(6.0 * dpr));

        if (!IsZoomed(msg->hwnd)) {
            const bool left = x >= winRect.left && x < winRect.left + border;
            const bool right = x <= winRect.right && x > winRect.right - border;
            const bool top = y >= winRect.top && y < winRect.top + border;
            const bool bottom = y <= winRect.bottom && y > winRect.bottom - border;

            if (top && left) {
                *result = HTTOPLEFT;
                return true;
            }
            if (top && right) {
                *result = HTTOPRIGHT;
                return true;
            }
            if (bottom && left) {
                *result = HTBOTTOMLEFT;
                return true;
            }
            if (bottom && right) {
                *result = HTBOTTOMRIGHT;
                return true;
            }
            if (left) {
                *result = HTLEFT;
                return true;
            }
            if (right) {
                *result = HTRIGHT;
                return true;
            }
            if (top) {
                *result = HTTOP;
                return true;
            }
            if (bottom) {
                *result = HTBOTTOM;
                return true;
            }
        }
        break;
    }

    case WM_ACTIVATE: {
        const bool active = LOWORD(msg->wParam) != WA_INACTIVE;
        setWindowActiveState(active);
        if (active && !IsIconic(msg->hwnd)) {
            const BackdropStyle backdropStyle =
                m_pureAcrylic ? BackdropStyle::Acrylic : BackdropStyle::None;
            refreshWindowBackdropAndFrame(m_nativeHandle, m_darkMode, m_maximized, m_windowActive,
                                          backdropStyle, false);
            scheduleWindowRepaint();
        }
        break;
    }

    case WM_SIZE: {
        if (msg->wParam == SIZE_MINIMIZED) {
            m_wasMinimized = true;
            break;
        }
        const bool restoredFromMinimized = m_wasMinimized;
        m_wasMinimized = false;
        const bool prevMax = m_maximized;
        if (msg->wParam == SIZE_MAXIMIZED || msg->wParam == SIZE_RESTORED) {
            m_maximized = (msg->wParam == SIZE_MAXIMIZED) || (IsZoomed(msg->hwnd) != FALSE);
        } else {
            syncMaximizedState();
        }
        const bool maxChanged = (m_maximized != prevMax);
        if (restoredFromMinimized || maxChanged) {
            const BackdropStyle backdropStyle =
                m_pureAcrylic ? BackdropStyle::Acrylic : BackdropStyle::None;
            refreshWindowBackdropAndFrame(m_nativeHandle, m_darkMode, m_maximized, m_windowActive,
                                          backdropStyle, true);
            scheduleWindowRepaint();
        }
        if (maxChanged) {
            emit maximizedChanged();
        }
        break;
    }

    case WM_WINDOWPOSCHANGED: {
        const auto *wp = reinterpret_cast<const WINDOWPOS *>(msg->lParam);
        if (wp && ((wp->flags & SWP_FRAMECHANGED) || !(wp->flags & SWP_NOSIZE))) {
            if (!IsIconic(msg->hwnd)) {
                syncMaximizedState();
            }
        }
        break;
    }

    case WM_EXITSIZEMOVE: {
        if (!IsIconic(msg->hwnd)) {
            const BackdropStyle backdropStyle =
                m_pureAcrylic ? BackdropStyle::Acrylic : BackdropStyle::None;
            refreshWindowBackdropAndFrame(m_nativeHandle, m_darkMode, m_maximized, m_windowActive,
                                          backdropStyle, true);
            scheduleWindowRepaint();
        }
        break;
    }

    case WM_DWMCOMPOSITIONCHANGED: {
        const BackdropStyle backdropStyle =
            m_pureAcrylic ? BackdropStyle::Acrylic : BackdropStyle::None;
        applyWindowBackdrop(m_nativeHandle, m_darkMode, m_maximized, m_windowActive, backdropStyle);
        scheduleWindowRepaint();
        break;
    }

    default:
        break;
    }

    return false;
}

} // namespace castor::platform
