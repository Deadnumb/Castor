#include "platform/desktop/platform_ui.h"
#include "platform/desktop/system_tray.h"
#include "platform/desktop/window_backdrop.h"
#include "platform/desktop/window_host.h"

#include <QGuiApplication>

namespace castor::platform {

void configurePlatformGraphicsApi() {}

QStringList platformUiFallbackFonts() { return {}; }

QString platformDefaultUiFont() {
    const QString fam = QGuiApplication::font().family().trimmed();
    return fam.isEmpty() ? QStringLiteral("Sans Serif") : fam;
}

void prepareNativeWindowCreation() {}

void cleanupAfterNativeWindowCreation() {}

void applyWindowBackdrop(std::uintptr_t nativeHandle, bool darkMode, bool maximized,
                         bool windowActive, BackdropStyle style) {
    (void)nativeHandle;
    (void)darkMode;
    (void)maximized;
    (void)windowActive;
    (void)style;
}

void updateWindowBorderColor(std::uintptr_t nativeHandle, bool darkMode, bool windowActive,
                             bool maximized) {
    (void)nativeHandle;
    (void)darkMode;
    (void)windowActive;
    (void)maximized;
}

void updateWindowCornerRounding(std::uintptr_t nativeHandle, bool maximized) {
    (void)nativeHandle;
    (void)maximized;
}

void refreshWindowBackdropAndFrame(std::uintptr_t nativeHandle, bool darkMode, bool maximized,
                                   bool windowActive, BackdropStyle style, bool rebuildBackdrop) {
    (void)nativeHandle;
    (void)darkMode;
    (void)maximized;
    (void)windowActive;
    (void)style;
    (void)rebuildBackdrop;
}

SystemTray::SystemTray(QObject *parent) : QObject(parent) {}

SystemTray::~SystemTray() { detachWindow(); }

void SystemTray::attachWindow(QQuickWindow *window) { (void)window; }

void SystemTray::detachWindow() {
    m_window = nullptr;
    m_nativeHandle = 0;
    m_attached = false;
}

bool SystemTray::nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) {
    (void)eventType;
    (void)message;
    (void)result;
    return false;
}

void SystemTray::installTrayIcon() {}
void SystemTray::removeTrayIcon() {}
void SystemTray::restoreOwnerWindow() {}
void SystemTray::showContextMenu() {}

void WindowHost::attachNativeWindow() {}

void WindowHost::detachNativeWindow() {}

void WindowHost::reapplyNativeCursor() {}

void WindowHost::minimizeWindow() {
    if (m_window) {
        m_window->showMinimized();
    }
}

void WindowHost::toggleMaximizeWindow() {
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
    if (m_window) {
        isMax = (m_window->windowState() & Qt::WindowMaximized) != 0;
    }
    if (m_maximized != isMax) {
        m_maximized = isMax;
        emit maximizedChanged();
    }
}

QString WindowHost::pickFolderDialog(const QString &initialDir) {
    (void)initialDir;
    return QString();
}

void WindowHost::pickBackgroundImage() {}

double WindowHost::samplePrivateWorkingSetMb() const { return m_privateWsMb; }

bool WindowHost::nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) {
    (void)eventType;
    (void)message;
    (void)result;
    return false;
}

} // namespace castor::platform
