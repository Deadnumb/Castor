#pragma once

#include <QAbstractNativeEventFilter>
#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <cstdint>

namespace castor::platform {

// Platform-neutral desktop notification-area icon bound to a top-level window.
class SystemTray : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT

  public:
    explicit SystemTray(QObject *parent = nullptr);
    ~SystemTray() override;

    void attachWindow(QQuickWindow *window);
    Q_INVOKABLE void detachWindow();
    bool isAttached() const { return m_attached; }

    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override;

  signals:
    void restoreRequested();
    void quitRuntimeRequested();

  private:
    void installTrayIcon();
    void removeTrayIcon();
    void restoreOwnerWindow();
    void showContextMenu();

    QPointer<QQuickWindow> m_window;
    std::uintptr_t m_nativeHandle = 0;
    bool m_attached = false;
    void *m_ownedIconHandle = nullptr;
    unsigned int m_taskbarCreatedMsg = 0;
};

} // namespace castor::platform
