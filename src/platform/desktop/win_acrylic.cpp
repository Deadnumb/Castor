#include "win_acrylic.h"

#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QQuickItem>
#include <QScreen>
#include <QVariantMap>
#include <QWheelEvent>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <psapi.h>
#include <shellapi.h>
#include <shobjidl.h>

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

// Fallback struct definition in case SDK headers differ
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

namespace {

constexpr UINT kTrayIconId = 1;
constexpr UINT kTrayCallbackMsg = WM_APP + 0x42;
constexpr UINT kTrayCmdRestore = 1001;
constexpr UINT kTrayCmdQuitRuntime = 1002;
constexpr int kWheelDeltaStep = 120;
constexpr qint64 kZoomIdleResetMs = 300;

} // namespace
#endif

WinAcrylicController::WinAcrylicController(QObject *parent)
    : QObject(parent)
{
#ifdef Q_OS_WIN
    m_taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
#endif
    updateMemoryStats();

    // Coalesce high-frequency Ctrl+Wheel zoom steps into one layout update per frame.
    m_zoomCoalesceTimer.setSingleShot(true);
    m_zoomCoalesceTimer.setInterval(16);
    connect(&m_zoomCoalesceTimer, &QTimer::timeout, this, [this]() {
        const int steps = m_pendingZoomSteps;
        const QPointF pos = m_pendingZoomPos;
        m_pendingZoomSteps = 0;
        if (steps != 0) {
            emit scopedWheelZoomRequested(steps, pos.x(), pos.y());
            emit zoomRequested(steps);
        }
    });
}

WinAcrylicController::~WinAcrylicController()
{
    detachWindow();
}

void WinAcrylicController::detachWindow()
{
    m_zoomCoalesceTimer.stop();
    m_pendingZoomSteps = 0;
    m_zoomAngleAccum = 0;

    // Delete the tray icon while m_hwnd is still valid to avoid orphan taskbar entries.
    removeTrayIcon();

    if (m_window) {
        m_window->removeEventFilter(this);
        m_window = nullptr;
    }
    if (auto *app = QCoreApplication::instance()) {
        app->removeNativeEventFilter(this);
    }
    m_hwnd = 0;
}

void WinAcrylicController::attachWindow(QQuickWindow *window)
{
    if (!window) {
        return;
    }
    m_window = window;

    const bool isOffscreen = (window->x() < -2000);
    m_trayEnabled = !isOffscreen;

    // Center non-offscreen windows on the single primary monitor (never spanning multi-monitor virtual desktop).
    if (!isOffscreen) {
        if (QScreen *scr = QGuiApplication::primaryScreen()) {
            const QRect avail = scr->availableGeometry();
            const int initW = qMin(1440, qMax(1020, qRound(avail.width() * 0.86)));
            const int initH = qMin(880, qMax(640, qRound(avail.height() * 0.86)));
            const int cx = avail.x() + (avail.width() - initW) / 2;
            const int cy = avail.y() + (avail.height() - initH) / 2;
            window->setGeometry(cx, cy, initW, initH);
        }
    }

    m_hwnd = static_cast<quintptr>(window->winId());

    if (auto *app = QCoreApplication::instance()) {
        app->installNativeEventFilter(this);
    }
    window->installEventFilter(this);

    connect(window, &QWindow::windowStateChanged, this, &WinAcrylicController::syncMaximizedState);
    connect(window, &QWindow::activeChanged, this, [this]() {
        if (!m_window) return;
        setWindowActiveState(m_window->isActive());
    });

#ifdef Q_OS_WIN
    HWND hwnd = reinterpret_cast<HWND>(m_hwnd);
    if (hwnd) {
        // Restore native Win11 resizable/snap/rounded frame styles while keeping client-area full control
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        style |= WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU;
        style &= ~WS_BORDER;
        SetWindowLongPtrW(hwnd, GWL_STYLE, style);

        // Extend DWM glass across entire client area
        MARGINS margins = {-1, -1, -1, -1};
        DwmExtendFrameIntoClientArea(hwnd, &margins);

        applyDwmAttributes();

        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
#endif
    if (m_trayEnabled) {
        installTrayIcon();
    }
    syncMaximizedState();
    updateMemoryStats();
}

void WinAcrylicController::applyDwmAttributes()
{
#ifdef Q_OS_WIN
    HWND hwnd = reinterpret_cast<HWND>(m_hwnd);
    if (!hwnd) return;

    const BOOL useDark = m_darkMode ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDark, sizeof(useDark));

    const DWORD cornerPref = m_maximized ? DWMWCP_DONOTROUND : DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));

    // DWMSBT_TRANSIENTWINDOW (3) selects the Windows 11 DWM Acrylic system backdrop.
    const DWORD backdropType = DWMSBT_TRANSIENTWINDOW;
    DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdropType, sizeof(backdropType));

    updateDwmBorderColor();
#endif
}

void WinAcrylicController::updateDwmBorderColor()
{
#ifdef Q_OS_WIN
    HWND hwnd = reinterpret_cast<HWND>(m_hwnd);
    if (!hwnd) return;

    // Subtle border contrast adjustment between focused and inactive window states.
    const COLORREF borderColor = m_darkMode
        ? (m_windowActive ? RGB(0x36, 0x3F, 0x50) : RGB(0x1E, 0x23, 0x2D))
        : (m_windowActive ? RGB(0xC6, 0xCC, 0xD8) : RGB(0xDC, 0xE0, 0xE8));
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &borderColor, sizeof(borderColor));
#endif
}

void WinAcrylicController::setWindowActiveState(bool active)
{
    if (!active) {
        m_zoomAngleAccum = 0;
    }
    if (m_windowActive == active) return;
    m_windowActive = active;
    updateDwmBorderColor();
    emit windowActiveChanged();
}

void WinAcrylicController::setDarkMode(bool dark)
{
    if (m_darkMode == dark) return;
    m_darkMode = dark;
    applyDwmAttributes();
    emit darkModeChanged();
}

void WinAcrylicController::minimizeWindow()
{
#ifdef Q_OS_WIN
    if (HWND hwnd = reinterpret_cast<HWND>(m_hwnd)) {
        ShowWindow(hwnd, SW_MINIMIZE);
        return;
    }
#endif
    if (m_window) m_window->showMinimized();
}

void WinAcrylicController::toggleMaximizeWindow()
{
#ifdef Q_OS_WIN
    if (HWND hwnd = reinterpret_cast<HWND>(m_hwnd)) {
        ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
        syncMaximizedState();
        return;
    }
#endif
    if (!m_window) return;
    if (m_window->windowState() & Qt::WindowMaximized) {
        m_window->showNormal();
    } else {
        m_window->showMaximized();
    }
}

void WinAcrylicController::closeWindow()
{
    if (m_window) m_window->close();
}

void WinAcrylicController::startSystemMove()
{
    if (m_window) {
        m_window->startSystemMove();
    }
}

QString WinAcrylicController::pickFolderDialog(const QString &initialDir)
{
#ifdef Q_OS_WIN
    const HRESULT initHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool didInit = SUCCEEDED(initHr);

    QString chosen;
    IFileDialog *dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) && dlg) {
        DWORD opts = 0;
        if (SUCCEEDED(dlg->GetOptions(&opts))) {
            dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        }
        dlg->SetTitle(L"打开本地项目文件夹");
        if (!initialDir.isEmpty()) {
            const std::wstring wInit = QDir::toNativeSeparators(initialDir).toStdWString();
            IShellItem *initItem = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(wInit.c_str(), nullptr, IID_PPV_ARGS(&initItem))) && initItem) {
                dlg->SetFolder(initItem);
                initItem->Release();
            }
        }
        HWND owner = reinterpret_cast<HWND>(m_hwnd);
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
#else
    Q_UNUSED(initialDir);
    return QString();
#endif
}

bool WinAcrylicController::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_window && event) {
        if (event->type() == QEvent::KeyRelease) {
            auto *ke = static_cast<QKeyEvent *>(event);
            if (ke->key() == Qt::Key_Control) {
                m_zoomAngleAccum = 0;
            }
        } else if (event->type() == QEvent::Wheel) {
            auto *we = static_cast<QWheelEvent *>(event);
            if (!(we->modifiers() & Qt::ControlModifier)) {
                m_zoomAngleAccum = 0;
            } else {
                const int dy = we->angleDelta().y();
                if (dy != 0) {
                    if (!m_zoomLastEventTimer.isValid() || m_zoomLastEventTimer.elapsed() > kZoomIdleResetMs) {
                        m_zoomAngleAccum = 0;
                    }
                    m_zoomLastEventTimer.restart();
                    m_zoomAngleAccum += dy;
                    const int steps = m_zoomAngleAccum / kWheelDeltaStep;
                    m_zoomAngleAccum %= kWheelDeltaStep;
                    if (steps != 0) {
                        m_pendingZoomSteps += steps;
                        m_pendingZoomPos = we->position();
                        if (!m_zoomCoalesceTimer.isActive()) {
                            m_zoomCoalesceTimer.start();
                        }
                    }
                    we->accept();
                    return true;
                }
            }
        }
    }
    return QObject::eventFilter(watched, event);
}

void WinAcrylicController::syncMaximizedState()
{
    bool isMax = false;
#ifdef Q_OS_WIN
    if (HWND hwnd = reinterpret_cast<HWND>(m_hwnd)) {
        isMax = IsZoomed(hwnd) != FALSE;
    }
#else
    if (m_window) {
        isMax = (m_window->windowState() & Qt::WindowMaximized) != 0;
    }
#endif
    if (m_maximized != isMax) {
        m_maximized = isMax;
#ifdef Q_OS_WIN
        if (HWND hwnd = reinterpret_cast<HWND>(m_hwnd)) {
            const DWORD cornerPref = m_maximized ? DWMWCP_DONOTROUND : DWMWCP_ROUND;
            DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));
        }
#endif
        emit maximizedChanged();
    }
}

double WinAcrylicController::samplePrivateWorkingSetMb() const
{
#ifdef Q_OS_WIN
    CastorProcessMemoryCountersEx2 pmc2{};
    pmc2.cb = sizeof(pmc2);
    if (GetProcessMemoryInfo(GetCurrentProcess(),
                             reinterpret_cast<PPROCESS_MEMORY_COUNTERS>(&pmc2),
                             sizeof(pmc2))) {
        m_privateWsMb = static_cast<double>(pmc2.PrivateWorkingSetSize) / (1024.0 * 1024.0);
        m_privateBytesMb = static_cast<double>(pmc2.PrivateUsage) / (1024.0 * 1024.0);
        m_memoryText = QStringLiteral("%1 MB").arg(qRound(m_privateWsMb));
        return m_privateWsMb;
    }
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(),
                             reinterpret_cast<PPROCESS_MEMORY_COUNTERS>(&pmc),
                             sizeof(pmc))) {
        m_privateWsMb = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
        m_privateBytesMb = static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
        m_memoryText = QStringLiteral("%1 MB").arg(qRound(m_privateWsMb));
        return m_privateWsMb;
    }
#endif
    return m_privateWsMb;
}

void WinAcrylicController::updateMemoryStats()
{
    samplePrivateWorkingSetMb();
    emit memoryTextChanged();
}

void WinAcrylicController::installTrayIcon()
{
#ifdef Q_OS_WIN
    removeTrayIcon();
    if (!m_trayEnabled) return;
    HWND hwnd = reinterpret_cast<HWND>(m_hwnd);
    if (!hwnd) return;

    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    const int cx = GetSystemMetrics(SM_CXSMICON);
    const int cy = GetSystemMetrics(SM_CYSMICON);
    // Only LoadImageW without LR_SHARED yields an exclusive handle owned by this instance.
    bool ownsIcon = false;
    HICON icon = static_cast<HICON>(
        LoadImageW(hInst, L"IDI_ICON1", IMAGE_ICON, cx, cy, LR_DEFAULTCOLOR));
    if (icon) {
        ownsIcon = true;
    } else {
        icon = LoadIconW(hInst, L"IDI_ICON1");
        if (!icon) {
            icon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
        }
        ownsIcon = false;
    }

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kTrayCallbackMsg;
    nid.hIcon = icon;
    wcsncpy_s(nid.szTip, L"Castor", _TRUNCATE);

    if (Shell_NotifyIconW(NIM_ADD, &nid)) {
        m_trayAdded = true;
        m_trayIcon = ownsIcon ? icon : nullptr;
    } else if (ownsIcon) {
        DestroyIcon(icon);
    }
#endif
}

void WinAcrylicController::removeTrayIcon()
{
#ifdef Q_OS_WIN
    if (m_trayAdded) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = reinterpret_cast<HWND>(m_hwnd);
        nid.uID = kTrayIconId;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        m_trayAdded = false;
    }
    if (m_trayIcon) {
        DestroyIcon(static_cast<HICON>(m_trayIcon));
        m_trayIcon = nullptr;
    }
#endif
}

void WinAcrylicController::restoreMainWindowFromTray()
{
#ifdef Q_OS_WIN
    if (HWND hwnd = reinterpret_cast<HWND>(m_hwnd)) {
        if (IsIconic(hwnd)) {
            ShowWindow(hwnd, SW_RESTORE);
        } else {
            ShowWindow(hwnd, SW_SHOW);
        }
        SetForegroundWindow(hwnd);
    }
#else
    if (m_window) {
        m_window->showNormal();
        m_window->raise();
        m_window->requestActivate();
    }
#endif
    emit trayRestoreRequested();
}

void WinAcrylicController::showTrayContextMenu()
{
#ifdef Q_OS_WIN
    HWND hwnd = reinterpret_cast<HWND>(m_hwnd);
    if (!hwnd) return;

    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING, kTrayCmdRestore, L"打开 Castor");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayCmdQuitRuntime, L"退出后台运行时");

    POINT pt{};
    GetCursorPos(&pt);
    // Win32 requires foregrounding the owner window so clicking outside dismisses the menu.
    SetForegroundWindow(hwnd);
    const UINT cmd = TrackPopupMenu(menu,
                                    TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
                                    pt.x,
                                    pt.y,
                                    0,
                                    hwnd,
                                    nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);

    if (cmd == kTrayCmdRestore) {
        restoreMainWindowFromTray();
    } else if (cmd == kTrayCmdQuitRuntime) {
        emit trayQuitRuntimeRequested();
    }
#endif
}

bool WinAcrylicController::nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result)
{
#ifdef Q_OS_WIN
    if (eventType != "windows_generic_MSG" && eventType != "windows_dispatcher_MSG") {
        return false;
    }
    MSG *msg = static_cast<MSG *>(message);
    if (!msg || reinterpret_cast<quintptr>(msg->hwnd) != m_hwnd) {
        return false;
    }

    if (m_taskbarCreatedMsg != 0 && msg->message == m_taskbarCreatedMsg && m_hwnd != 0 && m_trayEnabled) {
        installTrayIcon();
        return false;
    }

    switch (msg->message) {
    case WM_NCCALCSIZE: {
        // Remove the standard frame while clamping maximized client area directly to monitor work area.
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
                    // Leave 1px at the bottom edge when taskbar is auto-hidden so hover-reveal works.
                    if (mi.rcWork.left == mi.rcMonitor.left && mi.rcWork.top == mi.rcMonitor.top &&
                        mi.rcWork.right == mi.rcMonitor.right && mi.rcWork.bottom == mi.rcMonitor.bottom) {
                        params->rgrc[0].bottom -= 1;
                    }
                } else {
                    UINT dpi = GetDpiForWindow(msg->hwnd);
                    int pad = GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                    int fx = GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) + pad;
                    int fy = GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + pad;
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
        // Expose native resize borders on non-maximized windows; QML handles titlebar drag.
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

            if (top && left) { *result = HTTOPLEFT; return true; }
            if (top && right) { *result = HTTOPRIGHT; return true; }
            if (bottom && left) { *result = HTBOTTOMLEFT; return true; }
            if (bottom && right) { *result = HTBOTTOMRIGHT; return true; }
            if (left) { *result = HTLEFT; return true; }
            if (right) { *result = HTRIGHT; return true; }
            if (top) { *result = HTTOP; return true; }
            if (bottom) { *result = HTBOTTOM; return true; }
        }

        // Let QML handle titlebar buttons and drag cleanly via startSystemMove()
        break;
    }

    case WM_ACTIVATE: {
        const bool active = LOWORD(msg->wParam) != WA_INACTIVE;
        setWindowActiveState(active);
        break;
    }

    case WM_SIZE: {
        syncMaximizedState();
        break;
    }

    case WM_DWMCOMPOSITIONCHANGED: {
        applyDwmAttributes();
        break;
    }

    case kTrayCallbackMsg: {
        const UINT trayEvent = LOWORD(msg->lParam);
        if (trayEvent == WM_LBUTTONUP || trayEvent == WM_LBUTTONDBLCLK) {
            restoreMainWindowFromTray();
            *result = 0;
            return true;
        }
        if (trayEvent == WM_RBUTTONUP || trayEvent == WM_CONTEXTMENU) {
            showTrayContextMenu();
            *result = 0;
            return true;
        }
        break;
    }

    default:
        break;
    }
#else
    Q_UNUSED(eventType);
    Q_UNUSED(message);
    Q_UNUSED(result);
#endif
    return false;
}
