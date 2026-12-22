#pragma once

#include "browser/cdp_endpoint.h"
#include "browser/frame_queue.h"
#include "browser/lifecycle.h"
#include "browser/tab_registry.h"
#include "browser/worker_wire.h"
#include "platform/browser/cef_host.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace castor::browser {

/// Creates the browser engine of the process; tests substitute a fake.
using CefHostFactory = std::function<std::unique_ptr<platform::browser::CefHost>(
    platform::browser::CefHostObserver &observer,
    platform::browser::SharedTextureBridge *textures,
    std::string &errorOut)>;

/// Settings that shape the controller. |textures| belongs to the application and outlives it.
struct WorkerControllerSettings {
    std::string instance;
    /// Identifier of the worker process itself, reported in WorkerHello.
    std::uint32_t processId = 0;
    std::uint32_t parentPid = 0;
    std::uint32_t idleGraceMs = 15000;
    platform::browser::SharedTextureBridge *textures = nullptr;
    platform::browser::CefHostConfig engine;
};

/// Messages and frames the control channel has to deliver since the last drain.
struct WorkerOutgoing {
    std::vector<pb::BrowserEnvelope> events;
    std::vector<QueuedFrame> frames;
};

/// Turns engine callbacks and control-channel requests into lifecycle decisions and contract
/// messages. It owns the tab table and the exit decision.
///
/// Threads: the engine calls the CefHostObserver methods on its UI thread, the control channel
/// calls the request and drain methods on its own thread, and startEngine() runs on the process
/// main thread. One mutex orders every access, and nothing blocks while it is held.
class WorkerController final : public platform::browser::CefHostObserver {
public:
    /// Called from any thread whenever events or frames are pending or the idle deadline moved.
    using WakeHandler = std::function<void()>;
    /// Called once, on the thread that decided the exit, after the exit events were queued and
    /// the engine was asked to shut down.
    using ExitHandler = std::function<void(ExitReason)>;

    /// The process installs its engine through |engineFactory|; the controller stays free of
    /// platform calls, so it links and runs on a fake engine.
    explicit WorkerController(WorkerControllerSettings settings, CefHostFactory engineFactory);
    ~WorkerController() override;

    /// Both handlers must be installed before any other method is called.
    void setWakeHandler(WakeHandler handler);
    void setExitHandler(ExitHandler handler);

    // Process main thread. Returns false with a reason when the engine cannot start; the
    // controller has then queued its exit events.
    bool startEngine(std::string &errorOut);
    /// The engine, valid only after startEngine() returned true. The main thread calls run()
    /// and shutdown() on it and nothing else.
    platform::browser::CefHost &engine() const noexcept { return *m_engine; }

    // Control-channel thread.
    pb::BrowserEnvelope makeHello() const;
    /// Handles one request. Returns std::nullopt for InputEvent, which is one-way.
    std::optional<pb::BrowserEnvelope> handleRequest(const pb::BrowserEnvelope &request);
    WorkerOutgoing takeOutgoing();
    /// Publishes the endpoint of the CDP discovery as CdpEndpointChanged.
    void onCdpEndpointReady(const CdpVersionInfo &info);
    /// Steady-clock instant at which an Idle worker exits; std::nullopt in every other phase.
    std::optional<std::chrono::steady_clock::time_point> idleExitDeadline() const;
    /// Applies the grace window; a worker whose deadline elapsed exits on the calling thread.
    void onIdleDeadlineReached();

    // platform::browser::CefHostObserver, engine UI thread.
    void onFrame(const platform::browser::FrameSurface &frame,
                 const std::uint8_t *cpuPixels) override;
    void onFrameBlocked(std::uint32_t tabId,
                        std::uint32_t diagnostics,
                        std::string_view detail) override;
    void onTabStatusChanged(std::uint32_t tabId,
                            const platform::browser::CefTabStatus &status) override;
    void onTabClosed(std::uint32_t tabId) override;
    void onDevToolsMethodResult(std::uint32_t tabId,
                                int messageId,
                                bool success,
                                std::string_view resultJson) override;

    WorkerPhase phase() const;
    ExitReason exitReason() const;
    std::uint32_t openTabs() const;
    /// Applies an outside stop request, such as a console interrupt or a parent that went away.
    void requestExit(ExitReason reason);

private:
    using Lock = std::unique_lock<std::mutex>;
    using Clock = std::chrono::steady_clock;

    std::optional<pb::BrowserEnvelope> handleCreateTab(const pb::CreateTabRequest &request,
                                                       std::uint64_t requestId);
    std::optional<pb::BrowserEnvelope> handleCloseTab(const pb::CloseTabRequest &request,
                                                      std::uint64_t requestId);
    std::optional<pb::BrowserEnvelope> handleNavigate(const pb::NavigateRequest &request,
                                                      std::uint64_t requestId);
    std::optional<pb::BrowserEnvelope> handleResize(const pb::ResizeRequest &request,
                                                    std::uint64_t requestId);
    std::optional<pb::BrowserEnvelope> handleInput(const pb::InputEvent &request);
    /// Builds the Ack of ShutdownRequest and starts the exit.
    std::optional<pb::BrowserEnvelope> handleShutdown(const pb::ShutdownRequest &request,
                                                      std::uint64_t requestId,
                                                      Lock &lock);

    /// Error reply unless the worker takes tab work; std::nullopt when it does.
    std::optional<pb::BrowserEnvelope> rejectWorkLocked(std::uint64_t requestId) const;
    bool engineReadyLocked() const noexcept;
    pb::WorkerHello makeHelloLocked() const;
    pb::WorkerStatusResponse makeStatusLocked() const;
    pb::WorkerStateChanged makeStateChangedLocked() const;
    pb::CdpEndpoint makeCdpLocked() const;
    /// Appends the tab table in ascending identifier order.
    void appendTabsLocked(google::protobuf::RepeatedPtrField<pb::TabInfo> *out) const;
    void pushTabChangedLocked(const TabRecord &tab);
    void announcePhaseLocked(const PhaseChange &change);
    /// Publishes the phase change into Exiting and the WorkerExiting event that follows it.
    void announceExitLocked(const PhaseChange &change);
    void queueFrameLocked(const platform::browser::FrameSurface &frame,
                          const std::uint8_t *pixels,
                          std::size_t bytes);
    /// Sets the steady-clock deadline while the worker is Idle and clears it otherwise.
    void settleIdleDeadlineLocked();
    void wakeLocked() const;
    /// Moves the worker to Exiting, or to Idle when the grace window elapsed, and starts the
    /// engine shutdown. Releases |lock| before it returns.
    void exitLocked(std::optional<ExitReason> reason, std::uint32_t closeGraceMs, Lock &lock);

    const WorkerControllerSettings m_settings;
    const CefHostFactory m_engineFactory;

    mutable std::mutex m_mutex;
    std::shared_ptr<platform::browser::CefHost> m_engine;
    WorkerLifecycle m_lifecycle;
    TabRegistry m_tabs;
    FrameHandoffQueue m_frames;
    std::vector<pb::BrowserEnvelope> m_events;
    CdpVersionInfo m_cdp;
    std::optional<Clock::time_point> m_idleDeadline;
    std::string m_engineVersion;
    std::string m_chromiumVersion;
    WakeHandler m_wakeHandler;
    ExitHandler m_exitHandler;
    bool m_cdpReady = false;
    std::uint64_t m_invalidFrames = 0;
};

} // namespace castor::browser
