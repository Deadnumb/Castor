#pragma once

#include <QAbstractNativeEventFilter>
#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <QTimer>

// Manages the Windows 11 DWM Acrylic backdrop, frameless non-client hit-testing
// (WM_NCCALCSIZE / WM_NCHITTEST), system tray icon, native folder picker, and
// on-demand process memory telemetry without idle polling timers.
class WinAcrylicController : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT
    Q_PROPERTY(bool darkMode READ darkMode WRITE setDarkMode NOTIFY darkModeChanged)
    Q_PROPERTY(bool maximized READ maximized NOTIFY maximizedChanged)
    Q_PROPERTY(bool windowActive READ windowActive NOTIFY windowActiveChanged)
    Q_PROPERTY(QString memoryText READ memoryText NOTIFY memoryTextChanged)
    Q_PROPERTY(double privateWsMb READ privateWsMb NOTIFY memoryTextChanged)
    Q_PROPERTY(double privateBytesMb READ privateBytesMb NOTIFY memoryTextChanged)

public:
    explicit WinAcrylicController(QObject *parent = nullptr);
    ~WinAcrylicController() override;

    void attachWindow(QQuickWindow *window);
    Q_INVOKABLE void detachWindow();

    bool darkMode() const { return m_darkMode; }
    void setDarkMode(bool dark);

    bool maximized() const { return m_maximized; }
    bool windowActive() const { return m_windowActive; }
    QString memoryText() const { return m_memoryText; }
    double privateWsMb() const { return m_privateWsMb; }
    double privateBytesMb() const { return m_privateBytesMb; }

    // On-demand honest Win32 process memory sample (never trims working set).
    Q_INVOKABLE double samplePrivateWorkingSetMb() const;

    Q_INVOKABLE void minimizeWindow();
    Q_INVOKABLE void toggleMaximizeWindow();
    Q_INVOKABLE void closeWindow();
    Q_INVOKABLE void startSystemMove();
    Q_INVOKABLE QString pickFolderDialog(const QString &initialDir = QString());

    bool eventFilter(QObject *watched, QEvent *event) override;
    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override;

signals:
    void darkModeChanged();
    void maximizedChanged();
    void windowActiveChanged();
    void memoryTextChanged();
    void zoomRequested(int steps);
    void scopedWheelZoomRequested(int steps, qreal x, qreal y);
    void trayRestoreRequested();
    void trayQuitRuntimeRequested();

private:
    void applyDwmAttributes();
    void updateDwmBorderColor();
    void setWindowActiveState(bool active);
    void updateMemoryStats();
    void syncMaximizedState();
    void installTrayIcon();
    void removeTrayIcon();
    void restoreMainWindowFromTray();
    void showTrayContextMenu();

    QPointer<QQuickWindow> m_window;
    quintptr m_hwnd = 0;
    bool m_darkMode = false;
    bool m_maximized = false;
    bool m_windowActive = true;
    mutable QString m_memoryText = QStringLiteral("Castor --MB");
    mutable double m_privateWsMb = 0.0;
    mutable double m_privateBytesMb = 0.0;
    bool m_trayAdded = false;
    bool m_trayEnabled = true;
    void *m_trayIcon = nullptr;
    unsigned int m_taskbarCreatedMsg = 0;
    QTimer m_zoomCoalesceTimer;
    QElapsedTimer m_zoomLastEventTimer;
    int m_zoomAngleAccum = 0;
    int m_pendingZoomSteps = 0;
    QPointF m_pendingZoomPos;
};
