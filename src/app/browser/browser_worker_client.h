#pragma once

#include "browser/worker_wire.h"

#include <QImage>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QString>
#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace castor::app {

struct BrowserTabState {
    QString url;
    QString title;
    bool loading = false;
    bool failed = false;
    bool canGoBack = false;
    bool canGoForward = false;
};

struct BrowserFramePayload {
    bool isPopup = false;
    bool cleared = false;
    int x = 0;
    int y = 0;
    QImage image;
};

/**
 * Observer implemented by each mounted BrowserSurfaceItem.
 * Frame callbacks run on the worker I/O thread so the surface can coalesce
 * frames in a lock-protected mailbox; lifecycle/state callbacks run on GUI.
 */
class BrowserTabSink {
public:
    virtual ~BrowserTabSink() = default;
    virtual QObject *receiverObject() = 0;
    virtual void onWorkerStatus(bool ready, const QString &errorText) = 0;
    virtual void onTabAssigned(std::uint32_t tabId) = 0;
    virtual void onTabStateChanged(const BrowserTabState &state) = 0;
    virtual void onTabFrameFromIo(BrowserFramePayload frame) = 0;
    virtual void onTabClosedByWorker() = 0;
};

/**
 * Lazy out-of-process CEF browser worker client shared across BrowserSurfaceItems.
 *
 * Spawns castor-browser-worker only when a browser tab is opened and relies on
 * the worker's idle grace timer + parent-PID watch so idle memory returns to zero
 * after the last browser tab closes or when Castor exits.
 */
class BrowserWorkerClient : public QObject {
    Q_OBJECT

public:
    static BrowserWorkerClient &instance();

    void setDataDir(const QString &dataDir);
    void shutdown();

    std::uint64_t openTab(BrowserTabSink *sink,
                          const QString &url,
                          std::uint32_t width,
                          std::uint32_t height,
                          double deviceScaleFactor);
    void detachTab(std::uint64_t localId, std::uint32_t remoteTabId);
    void navigateTab(std::uint32_t tabId, const QString &url);
    void resizeTab(std::uint32_t tabId,
                   std::uint32_t width,
                   std::uint32_t height,
                   double deviceScaleFactor);
    void sendInput(const castor::browser::pb::InputEvent &input);

private:
    explicit BrowserWorkerClient(QObject *parent = nullptr);
    ~BrowserWorkerClient() override;

    struct PendingCreate {
        std::uint64_t localId = 0;
        std::string url;
        std::uint32_t width = 1280;
        std::uint32_t height = 720;
        double dpr = 1.0;
    };

    struct OutboundItem {
        castor::protocol::Frame frame;
        bool isMouseMove = false;
        std::uint32_t mouseMoveTabId = 0;
    };

    struct SinkEntry {
        BrowserTabSink *sink = nullptr;
        QPointer<QObject> guard;
        std::uint32_t remoteTabId = 0;
    };

    bool ensureWorkerRunning(QString &errorOut);
    void stopIoThread();
    void runIoLoop(std::string endpoint);
    void enqueueEnvelope(const castor::browser::pb::BrowserEnvelope &env,
                         bool isMouseMove = false,
                         std::uint32_t mouseMoveTabId = 0);
    void handleIncomingEnvelope(const castor::browser::pb::BrowserEnvelope &env);
    void notifyAllSinksStatus(bool ready, const QString &errorText);

    QString resolveWorkerExecutable() const;
    QString effectiveDataDir() const;

    QString m_dataDir;
    std::unique_ptr<QProcess> m_process;
    std::uint64_t m_spawnSeq = 0;
    std::uint64_t m_nextLocalId = 1;
    std::atomic<std::uint64_t> m_nextRequestId{1};

    mutable std::mutex m_mutex;
    std::unordered_map<std::uint64_t, SinkEntry> m_sinksByLocal;
    std::unordered_map<std::uint32_t, std::uint64_t> m_localByRemote;
    std::unordered_map<std::uint64_t, std::uint64_t> m_createReqToLocal;
    std::deque<PendingCreate> m_pendingCreates;
    std::deque<OutboundItem> m_outbound;

    std::atomic<bool> m_stopRequested{false};
    std::atomic<bool> m_ioRunning{false};
    std::atomic<bool> m_engineReady{false};
    std::atomic<bool> m_processExited{true};
    std::thread m_ioThread;
};

} // namespace castor::app
