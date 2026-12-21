#pragma once

#include <QAbstractNativeEventFilter>
#include <QElapsedTimer>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QQuickWindow>
#include <QString>
#include <QTimer>
#include <cstdint>

namespace castor::platform {

// Platform-neutral host managing native frameless window integration, backdrop updates,
// folder selection, Ctrl+Wheel zoom coalescing, and on-demand process memory sampling.
class WindowHost : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT
    Q_PROPERTY(bool darkMode READ darkMode WRITE setDarkMode NOTIFY darkModeChanged)
    Q_PROPERTY(bool pureAcrylic READ pureAcrylic WRITE setPureAcrylic NOTIFY pureAcrylicChanged)
    Q_PROPERTY(bool maximized READ maximized NOTIFY maximizedChanged)
    Q_PROPERTY(bool windowActive READ windowActive NOTIFY windowActiveChanged)
    Q_PROPERTY(QString memoryText READ memoryText NOTIFY memoryTextChanged)
    Q_PROPERTY(double privateWsMb READ privateWsMb NOTIFY memoryTextChanged)
    Q_PROPERTY(double privateBytesMb READ privateBytesMb NOTIFY memoryTextChanged)
    Q_PROPERTY(QString backgroundImagePath READ backgroundImagePath NOTIFY backgroundImageChanged)
    Q_PROPERTY(QString backgroundImageUrl READ backgroundImageUrl NOTIFY backgroundImageChanged)
    Q_PROPERTY(double backgroundOpacity READ backgroundOpacity WRITE setBackgroundOpacity NOTIFY backgroundOpacityChanged)

  public:
    explicit WindowHost(QObject *parent = nullptr);
    ~WindowHost() override;

    void attachWindow(QQuickWindow *window);
    Q_INVOKABLE void detachWindow();

    bool darkMode() const { return m_darkMode; }
    void setDarkMode(bool dark);

    bool pureAcrylic() const { return m_pureAcrylic; }
    void setPureAcrylic(bool enabled);

    bool maximized() const { return m_maximized; }
    bool windowActive() const { return m_windowActive; }
    QString memoryText() const { return m_memoryText; }
    double privateWsMb() const { return m_privateWsMb; }
    double privateBytesMb() const { return m_privateBytesMb; }

    QString backgroundImagePath() const { return m_backgroundImagePath; }
    QString backgroundImageUrl() const;
    double backgroundOpacity() const { return m_backgroundOpacity; }
    void setBackgroundOpacity(double opacity);

    // On-demand honest OS process memory sample without trimming working set.
    Q_INVOKABLE double samplePrivateWorkingSetMb() const;

    Q_INVOKABLE void minimizeWindow();
    Q_INVOKABLE void toggleMaximizeWindow();
    Q_INVOKABLE void closeWindow();
    Q_INVOKABLE void startSystemMove();
    Q_INVOKABLE QString pickFolderDialog(const QString &initialDir = QString());
    Q_INVOKABLE void pickBackgroundImage();
    Q_INVOKABLE void clearBackgroundImage();

    bool eventFilter(QObject *watched, QEvent *event) override;
    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override;

    bool inSizeMove() const { return m_inSizeMove; }
    void setInSizeMove(bool active) {
        m_inSizeMove = active;
        if (!active) {
            m_lastResizeSyncTimer.invalidate();
        }
    }
    int lastResizeWidth() const { return m_lastResizeWidth; }
    int lastResizeHeight() const { return m_lastResizeHeight; }
    void setLastResizeSize(int width, int height) {
        m_lastResizeWidth = width;
        m_lastResizeHeight = height;
    }
    void markResizeSyncPresented() { m_lastResizeSyncTimer.restart(); }

  signals:
    void darkModeChanged();
    void pureAcrylicChanged();
    void maximizedChanged();
    void windowActiveChanged();
    void memoryTextChanged();
    void backgroundImageChanged();
    void backgroundOpacityChanged();
    void zoomRequested(int steps);
    void scopedWheelZoomRequested(int steps, qreal x, qreal y);

  private:
    void attachNativeWindow();
    void detachNativeWindow();
    void reapplyNativeCursor();
    void setWindowActiveState(bool active);
    void updateMemoryStats();
    void syncMaximizedState();
    void scheduleWindowRepaint();
    void loadBackgroundPrefs();
    void setBackgroundImagePath(const QString &path);

    QPointer<QQuickWindow> m_window;
    std::uintptr_t m_nativeHandle = 0;
    bool m_darkMode = false;
    bool m_pureAcrylic = false;
    bool m_maximized = false;
    bool m_windowActive = true;
    bool m_wasMinimized = false;
    bool m_inSizeMove = false;
    QElapsedTimer m_lastResizeSyncTimer;
    int m_lastResizeWidth = 0;
    int m_lastResizeHeight = 0;
    QString m_backgroundImagePath;
    double m_backgroundOpacity = 0.35;
    mutable QString m_memoryText = QStringLiteral("Castor --MB");
    mutable double m_privateWsMb = 0.0;
    mutable double m_privateBytesMb = 0.0;
    QTimer m_zoomCoalesceTimer;
    QElapsedTimer m_zoomLastEventTimer;
    int m_zoomAngleAccum = 0;
    int m_pendingZoomSteps = 0;
    QPointF m_pendingZoomPos;
};

} // namespace castor::platform
