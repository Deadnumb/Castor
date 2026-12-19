#include "platform/desktop/system_tray.h"

#include <QCoreApplication>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <shellapi.h>

namespace castor::platform {

namespace {

constexpr UINT kTrayIconId = 1;
constexpr UINT kTrayCallbackMsg = WM_APP + 0x42;
constexpr UINT kTrayCmdRestore = 1001;
constexpr UINT kTrayCmdQuitRuntime = 1002;
constexpr int kOffscreenCoordThreshold = -2000;

} // namespace

SystemTray::SystemTray(QObject *parent) : QObject(parent) {
    m_taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
}

SystemTray::~SystemTray() { detachWindow(); }

void SystemTray::attachWindow(QQuickWindow *window) {
    detachWindow();
    if (!window || window->x() < kOffscreenCoordThreshold) {
        return;
    }

    const std::uintptr_t handle = static_cast<std::uintptr_t>(window->winId());
    if (handle == 0) {
        return;
    }

    m_window = window;
    m_nativeHandle = handle;
    if (auto *app = QCoreApplication::instance()) {
        app->installNativeEventFilter(this);
    }
    installTrayIcon();
}

void SystemTray::detachWindow() {
    // Delete the tray icon while m_nativeHandle is still valid to avoid orphan taskbar entries.
    removeTrayIcon();

    if (auto *app = QCoreApplication::instance()) {
        app->removeNativeEventFilter(this);
    }
    m_window = nullptr;
    m_nativeHandle = 0;
}

void SystemTray::installTrayIcon() {
    removeTrayIcon();
    HWND hwnd = reinterpret_cast<HWND>(m_nativeHandle);
    if (!hwnd) {
        return;
    }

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
        m_attached = true;
        m_ownedIconHandle = ownsIcon ? icon : nullptr;
    } else if (ownsIcon) {
        DestroyIcon(icon);
    }
}

void SystemTray::removeTrayIcon() {
    if (m_attached) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = reinterpret_cast<HWND>(m_nativeHandle);
        nid.uID = kTrayIconId;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        m_attached = false;
    }
    if (m_ownedIconHandle) {
        DestroyIcon(static_cast<HICON>(m_ownedIconHandle));
        m_ownedIconHandle = nullptr;
    }
}

void SystemTray::restoreOwnerWindow() {
    if (HWND hwnd = reinterpret_cast<HWND>(m_nativeHandle)) {
        if (IsIconic(hwnd)) {
            ShowWindow(hwnd, SW_RESTORE);
        } else {
            ShowWindow(hwnd, SW_SHOW);
        }
        SetForegroundWindow(hwnd);
    }
    emit restoreRequested();
}

void SystemTray::showContextMenu() {
    HWND hwnd = reinterpret_cast<HWND>(m_nativeHandle);
    if (!hwnd) {
        return;
    }

    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }

    AppendMenuW(menu, MF_STRING, kTrayCmdRestore, L"打开 Castor");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayCmdQuitRuntime, L"退出后台运行时");

    POINT pt{};
    GetCursorPos(&pt);
    // Win32 requires foregrounding the owner window so clicking outside dismisses the menu.
    SetForegroundWindow(hwnd);
    const UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x,
                                    pt.y, 0, hwnd, nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);

    if (cmd == kTrayCmdRestore) {
        restoreOwnerWindow();
    } else if (cmd == kTrayCmdQuitRuntime) {
        emit quitRuntimeRequested();
    }
}

bool SystemTray::nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) {
    if (eventType != "windows_generic_MSG" && eventType != "windows_dispatcher_MSG") {
        return false;
    }
    MSG *msg = static_cast<MSG *>(message);
    if (!msg || m_nativeHandle == 0 ||
        reinterpret_cast<std::uintptr_t>(msg->hwnd) != m_nativeHandle) {
        return false;
    }

    if (m_taskbarCreatedMsg != 0 && msg->message == m_taskbarCreatedMsg) {
        installTrayIcon();
        return false;
    }

    if (msg->message == kTrayCallbackMsg) {
        const UINT trayEvent = LOWORD(msg->lParam);
        if (trayEvent == WM_LBUTTONUP || trayEvent == WM_LBUTTONDBLCLK) {
            restoreOwnerWindow();
            *result = 0;
            return true;
        }
        if (trayEvent == WM_RBUTTONUP || trayEvent == WM_CONTEXTMENU) {
            showContextMenu();
            *result = 0;
            return true;
        }
    }

    return false;
}

} // namespace castor::platform
