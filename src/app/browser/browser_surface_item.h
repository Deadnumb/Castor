#pragma once

#include "app/browser/browser_worker_client.h"

#include <QImage>
#include <QQuickItem>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QtQml/qqmlregistration.h>
#include <atomic>
#include <cstdint>
#include <mutex>

/**
 * Interactive Qt Quick viewport rendering an out-of-process CEF tab from
 * castor-browser-worker via QSGSimpleTextureNode and forwarding mouse, wheel,
 * keyboard, IME, focus, and resize events over Protocol v2 Protobuf IPC.
 */
class BrowserSurfaceItem : public QQuickItem, public castor::app::BrowserTabSink {
    Q_OBJECT
    QML_NAMED_ELEMENT(CastorBrowser)

    Q_PROPERTY(QString initialUrl READ initialUrl WRITE setInitialUrl NOTIFY initialUrlChanged)
    Q_PROPERTY(QString url READ url NOTIFY stateChanged)
    Q_PROPERTY(QString title READ title NOTIFY stateChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY stateChanged)
    Q_PROPERTY(bool canGoBack READ canGoBack NOTIFY stateChanged)
    Q_PROPERTY(bool canGoForward READ canGoForward NOTIFY stateChanged)
    Q_PROPERTY(bool workerReady READ workerReady NOTIFY statusChanged)
    Q_PROPERTY(bool hasFrame READ hasFrame NOTIFY hasFrameChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY statusChanged)
    Q_PROPERTY(bool isActivePane READ isActivePane WRITE setIsActivePane NOTIFY isActivePaneChanged)

public:
    explicit BrowserSurfaceItem(QQuickItem *parent = nullptr);
    ~BrowserSurfaceItem() override;

    QString initialUrl() const { return m_initialUrl; }
    void setInitialUrl(const QString &url);

    QString url() const { return m_url; }
    QString title() const { return m_title; }
    bool loading() const { return m_loading; }
    bool canGoBack() const { return m_historyIndex > 0; }
    bool canGoForward() const { return m_historyIndex >= 0 && m_historyIndex + 1 < m_history.size(); }
    bool workerReady() const { return m_workerReady; }
    bool hasFrame() const { return m_hasFrame; }
    QString errorText() const { return m_errorText; }
    bool isActivePane() const { return m_isActivePane; }
    void setIsActivePane(bool active);

    Q_INVOKABLE void navigate(const QString &input);
    Q_INVOKABLE void reload();
    Q_INVOKABLE void goBack();
    Q_INVOKABLE void goForward();
    Q_INVOKABLE void focusPage();

    static QString normalizeAddressInput(const QString &rawInput);

    // BrowserTabSink
    QObject *receiverObject() override { return this; }
    void onWorkerStatus(bool ready, const QString &errorText) override;
    void onTabAssigned(std::uint32_t tabId) override;
    void onTabStateChanged(const castor::app::BrowserTabState &state) override;
    void onTabFrameFromIo(castor::app::BrowserFramePayload frame) override;
    void onTabClosedByWorker() override;

signals:
    void initialUrlChanged();
    void stateChanged();
    void statusChanged();
    void hasFrameChanged();
    void isActivePaneChanged();
    void interactionActivated();

protected:
    void componentComplete() override;
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;
    void itemChange(ItemChange change, const ItemChangeData &value) override;
    void mousePressEvent(QMouseEvent *ev) override;
    void mouseReleaseEvent(QMouseEvent *ev) override;
    void mouseDoubleClickEvent(QMouseEvent *ev) override;
    void mouseMoveEvent(QMouseEvent *ev) override;
    void hoverMoveEvent(QHoverEvent *ev) override;
    void wheelEvent(QWheelEvent *ev) override;
    void keyPressEvent(QKeyEvent *ev) override;
    void keyReleaseEvent(QKeyEvent *ev) override;
    void focusInEvent(QFocusEvent *ev) override;
    void focusOutEvent(QFocusEvent *ev) override;
    void inputMethodEvent(QInputMethodEvent *ev) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;

private slots:
    void consumePendingFrames();
    void sendDebouncedResize();

private:
    void ensureTabOpened();
    double effectiveScaleFor(int logicalW, int logicalH) const;
    std::uint32_t encodeModifiers(Qt::KeyboardModifiers mods, Qt::MouseButtons buttons) const;
    void sendMouse(castor::browser::pb::MouseEventType type,
                   Qt::MouseButton button,
                   const QPointF &pos,
                   int clickCount,
                   Qt::KeyboardModifiers mods,
                   Qt::MouseButtons buttons);
    void sendFocus(bool focused);
    void recordHistoryUrl(const QString &url);

    QString m_initialUrl = QStringLiteral("https://www.bing.com");
    QString m_url;
    QString m_title = QStringLiteral("Bing");
    QString m_errorText;
    bool m_loading = true;
    bool m_workerReady = false;
    bool m_hasFrame = false;
    bool m_isActivePane = false;
    bool m_tabOpened = false;

    std::uint64_t m_localId = 0;
    std::uint32_t m_remoteTabId = 0;
    QString m_pendingNavigateUrl;
    QStringList m_history;
    int m_historyIndex = -1;
    bool m_navigatingHistory = false;

    QTimer m_resizeTimer;
    int m_lastSentW = 0;
    int m_lastSentH = 0;
    double m_lastSentDpr = 1.0;

    // Thread-safe coalesced frame mailbox (I/O thread writes, GUI consumes, render thread uploads).
    std::mutex m_frameMutex;
    QImage m_pendingView;
    bool m_hasPendingView = false;
    QImage m_pendingPopup;
    int m_pendingPopupX = 0;
    int m_pendingPopupY = 0;
    bool m_pendingPopupCleared = false;
    bool m_hasPendingPopup = false;
    std::atomic<bool> m_frameWakePosted{false};

    QImage m_renderView;
    bool m_viewDirty = false;
    QImage m_renderPopup;
    int m_popupX = 0;
    int m_popupY = 0;
    bool m_popupVisible = false;
    bool m_popupDirty = false;
};
