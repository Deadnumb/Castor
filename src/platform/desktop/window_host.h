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
    Q_PROPERTY(bool maximized READ maximized NOTIFY maximizedChanged)
    Q_PROPERTY(bool windowActive READ windowActive NOTIFY windowActiveChanged)
    Q_PROPERTY(QString memoryText READ memoryText NOTIFY memoryTextChanged)
    Q_PROPERTY(double privateWsMb READ privateWsMb NOTIFY memoryTextChanged)
    Q_PROPERTY(double privateBytesMb READ privateBytesMb NOTIFY memoryTextChanged)

  public:
    explicit WindowHost(QObject *parent = nullptr);
    ~WindowHost() override;

    void attachWindow(QQuickWindow *window);
    Q_INVOKABLE void detachWindow();

    bool darkMode() const { return m_darkMode; }
    void setDarkMode(bool dark);

    bool maximized() const { return m_maximized; }
    bool windowActive() const { return m_windowActive; }
    QString memoryText() const { return m_memoryText; }
    double privateWsMb() const { return m_privateWsMb; }
    double privateBytesMb() const { return m_privateBytesMb; }

    // On-demand honest OS process memory sample without trimming working set.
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

  private:
    void attachNativeWindow();
    void setWindowActiveState(bool active);
    void updateMemoryStats();
    void syncMaximizedState();

    QPointer<QQuickWindow> m_window;
    std::uintptr_t m_nativeHandle = 0;
    bool m_darkMode = false;
    bool m_maximized = false;
    bool m_windowActive = true;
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
