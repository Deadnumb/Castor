#pragma once

#include <QAbstractNativeEventFilter>
#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <QTimer>

// Manages the Windows 11 DWM Acrylic backdrop, frameless non-client hit-testing
// (WM_NCCALCSIZE / WM_NCHITTEST), native folder picker, and process memory telemetry.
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

    bool darkMode() const { return m_darkMode; }
    void setDarkMode(bool dark);

    bool maximized() const { return m_maximized; }
    bool windowActive() const { return m_windowActive; }
    QString memoryText() const { return m_memoryText; }
    double privateWsMb() const { return m_privateWsMb; }
    double privateBytesMb() const { return m_privateBytesMb; }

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

private:
    void applyDwmAttributes();
    void updateDwmBorderColor();
    void setWindowActiveState(bool active);
    void updateMemoryStats();
    void syncMaximizedState();

    QPointer<QQuickWindow> m_window;
    quintptr m_hwnd = 0;
    bool m_darkMode = false;
    bool m_maximized = false;
    bool m_windowActive = true;
    QString m_memoryText = QStringLiteral("Castor --MB");
    double m_privateWsMb = 0.0;
    double m_privateBytesMb = 0.0;
    QTimer m_memTimer;
    QTimer m_zoomCoalesceTimer;
    int m_pendingZoomSteps = 0;
};
