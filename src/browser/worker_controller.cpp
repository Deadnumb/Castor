#include "browser/worker_controller.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <string_view>
#include <utility>

namespace castor::browser {
namespace {

/// Longest window a ShutdownRequest may buy for closing tabs.
constexpr std::uint32_t kMaxCloseGraceMs = 30000;
constexpr double kMinDeviceScaleFactor = 0.25;
constexpr double kMaxDeviceScaleFactor = 8.0;

std::int64_t unixNowMilliseconds() noexcept
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

pb::BrowserEnvelope respond(std::uint64_t requestId)
{
    pb::BrowserEnvelope envelope = makeEnvelope();
    envelope.set_request_id(requestId);
    return envelope;
}

pb::BrowserEnvelope makeAck(std::uint64_t requestId)
{
    pb::BrowserEnvelope envelope = respond(requestId);
    envelope.mutable_ack()->set_ok(true);
    return envelope;
}

/// True for a device scale factor the engine accepts, 0 included.
bool deviceScaleFactorAllowed(double factor) noexcept
{
    // The comparisons reject NaN as well, which a request could carry.
    return factor == 0.0 || (factor >= kMinDeviceScaleFactor && factor <= kMaxDeviceScaleFactor);
}

/// Target identifier inside the reply of Target.getTargetInfo.
std::string targetIdOf(std::string_view resultJson)
{
    const castor::json::JsonParseResult parsed = castor::json::parseJson(resultJson);
    if (!parsed.ok) {
        return {};
    }
    const castor::json::JsonValue *info = parsed.value.find("targetInfo");
    return info == nullptr ? std::string() : info->getString("targetId");
}

} // namespace

WorkerController::WorkerController(WorkerControllerSettings settings, CefHostFactory engineFactory)
    : m_settings(std::move(settings))
    , m_engineFactory(std::move(engineFactory))
    , m_lifecycle(m_settings.idleGraceMs)
{
}

WorkerController::~WorkerController() = default;

void WorkerController::setWakeHandler(WakeHandler handler)
{
    const Lock lock(m_mutex);
    m_wakeHandler = std::move(handler);
}

void WorkerController::setExitHandler(ExitHandler handler)
{
    const Lock lock(m_mutex);
    m_exitHandler = std::move(handler);
}

bool WorkerController::startEngine(std::string &errorOut)
{
    errorOut.clear();
    {
        const Lock lock(m_mutex);
        if (m_lifecycle.onSpawned().changed) {
            announcePhaseLocked(PhaseChange{true, WorkerPhase::Dormant, WorkerPhase::Starting});
        }
    }

    std::shared_ptr<platform::browser::CefHost> engine = m_engineFactory(*this, m_settings.textures, errorOut);
    if (engine == nullptr) {
        errorOut = "no browser engine is available: " + errorOut;
    } else if (engine->initialize(m_settings.engine, errorOut)) {
        const Lock lock(m_mutex);
        m_engine = std::move(engine);
        m_engineVersion = std::string(m_engine->engineVersion());
        m_chromiumVersion = std::string(m_engine->chromiumVersion());
        announcePhaseLocked(m_lifecycle.onEngineReady(unixNowMilliseconds()));
        return true;
    }

    spdlog::error("browser worker: the browser engine cannot start: {}", errorOut);
    Lock lock(m_mutex);
    m_engine.reset();
    // No engine exists to shut down, so only the handler learns of the exit here.
    exitLocked(ExitReason::EngineFailure, 0, lock);
    return false;
}

pb::BrowserEnvelope WorkerController::makeHello() const
{
    pb::BrowserEnvelope envelope = makeEnvelope();
    const Lock lock(m_mutex);
    *envelope.mutable_worker_hello() = makeHelloLocked();
    return envelope;
}

std::optional<pb::BrowserEnvelope> WorkerController::handleRequest(const pb::BrowserEnvelope &request)
{
    const std::uint64_t requestId = request.request_id();
    Lock lock(m_mutex);
    switch (request.body_case()) {
    case pb::BrowserEnvelope::kWorkerStatus: {
        pb::BrowserEnvelope response = respond(requestId);
        *response.mutable_worker_status_response() = makeStatusLocked();
        return response;
    }
    case pb::BrowserEnvelope::kCreateTab:
        return handleCreateTab(request.create_tab(), requestId);
    case pb::BrowserEnvelope::kCloseTab:
        return handleCloseTab(request.close_tab(), requestId);
    case pb::BrowserEnvelope::kNavigate:
        return handleNavigate(request.navigate(), requestId);
    case pb::BrowserEnvelope::kResize:
        return handleResize(request.resize(), requestId);
    case pb::BrowserEnvelope::kInput:
        return handleInput(request.input());
    case pb::BrowserEnvelope::kShutdown:
        return handleShutdown(request.shutdown(), requestId, lock);
    default:
        break;
    }
    return makeError(requestId, pb::BROWSER_ERROR_CODE_INVALID_ARGUMENT, "the envelope carries no request");
}

WorkerOutgoing WorkerController::takeOutgoing()
{
    WorkerOutgoing out;
    const Lock lock(m_mutex);
    out.events = std::move(m_events);
    m_events.clear();
    out.frames = m_frames.takeAll();
    return out;
}

void WorkerController::onCdpEndpointReady(const CdpVersionInfo &info)
{
    const Lock lock(m_mutex);
    if (m_cdpReady && m_cdp.browserWsUrl == info.browserWsUrl) {
        return;
    }
    const bool first = !m_cdpReady;
    m_cdp = info;
    m_cdpReady = true;
    pb::BrowserEnvelope event = makeEnvelope();
    *event.mutable_cdp_endpoint_changed()->mutable_cdp() = makeCdpLocked();
    m_events.push_back(std::move(event));
    if (first) {
        spdlog::info("browser worker: DevTools endpoint ready at {}", m_cdp.browserWsUrl);
    }
    wakeLocked();
}

std::optional<std::chrono::steady_clock::time_point> WorkerController::idleExitDeadline() const
{
    const Lock lock(m_mutex);
    return m_idleDeadline;
}

void WorkerController::onIdleDeadlineReached()
{
    Lock lock(m_mutex);
    exitLocked(std::nullopt, platform::browser::kDefaultCloseGraceMs, lock);
}

void WorkerController::onFrame(const platform::browser::FrameSurface &frame,
                               const std::uint8_t *cpuPixels)
{
    const std::size_t bytes =
        cpuPixels == nullptr ? 0 : static_cast<std::size_t>(frame.width) * frame.height * 4u;
    if (cpuPixels == nullptr && frame.transport == platform::browser::FrameTransport::CpuReadback) {
        return;
    }
    std::string error;
    if (!platform::browser::validateFrameSurface(frame, error)) {
        const Lock lock(m_mutex);
        ++m_invalidFrames;
        if (m_invalidFrames == 1 || m_invalidFrames % 1000 == 0) {
            spdlog::error("browser worker: dropped invalid frame of tab {} ({}, occurrence {})",
                          frame.tabId,
                          error,
                          m_invalidFrames);
        }
        return;
    }

    const Lock lock(m_mutex);
    if (m_lifecycle.isExiting()) {
        return;
    }
    TabRecord *tab = m_tabs.find(frame.tabId);
    if (tab == nullptr) {
        return;
    }
    if (frame.generation > tab->frameGeneration) {
        tab->frameGeneration = frame.generation;
    }
    tab->diagnostics = frame.diagnostics;
    queueFrameLocked(frame, cpuPixels, bytes);
}

void WorkerController::onFrameBlocked(std::uint32_t tabId,
                                      std::uint32_t diagnostics,
                                      std::string_view detail)
{
    const Lock lock(m_mutex);
    TabRecord *tab = m_tabs.find(tabId);
    if (tab == nullptr || m_lifecycle.isExiting()) {
        return;
    }
    spdlog::error("browser worker: tab {} cannot publish GPU frames (diagnostics {}: {})",
                  tabId,
                  diagnostics,
                  detail);
    // A descriptor without pixels carries the flags and reaches the consumer ahead of any
    // later frame, so an empty view is never mistaken for a page that stopped painting.
    platform::browser::FrameSurface notice;
    notice.tabId = tabId;
    notice.transport = platform::browser::FrameTransport::None;
    notice.diagnostics = diagnostics;
    notice.timestampUs = std::chrono::duration_cast<std::chrono::microseconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count();
    queueFrameLocked(notice, nullptr, 0);
}

void WorkerController::onTabStatusChanged(std::uint32_t tabId,
                                          const platform::browser::CefTabStatus &status)
{
    const Lock lock(m_mutex);
    TabRecord *tab = m_tabs.find(tabId);
    if (tab == nullptr) {
        return;
    }
    if (tab->url == status.url && tab->title == status.title && tab->loadState == status.loadState &&
        tab->canGoBack == status.canGoBack && tab->canGoForward == status.canGoForward) {
        return;
    }
    tab->url = status.url;
    tab->title = status.title;
    tab->loadState = status.loadState;
    tab->canGoBack = status.canGoBack;
    tab->canGoForward = status.canGoForward;
    pushTabChangedLocked(*tab);
}

void WorkerController::onTabClosed(std::uint32_t tabId)
{
    const Lock lock(m_mutex);
    if (!m_tabs.close(tabId)) {
        return;
    }
    m_frames.removeTab(tabId);
    pb::BrowserEnvelope event = makeEnvelope();
    event.mutable_tab_closed()->set_tab_id(tabId);
    m_events.push_back(std::move(event));
    spdlog::info("browser worker: tab {} closed ({} open)", tabId, m_tabs.size());
    announcePhaseLocked(m_lifecycle.setOpenTabs(unixNowMilliseconds(), m_tabs.size()));
}

void WorkerController::onDevToolsMethodResult(std::uint32_t tabId,
                                              int messageId,
                                              bool success,
                                              std::string_view resultJson)
{
    if (messageId != platform::browser::kTabTargetInfoMessageId || !success) {
        return;
    }
    const std::string targetId = targetIdOf(resultJson);
    if (targetId.empty()) {
        return;
    }
    const Lock lock(m_mutex);
    TabRecord *tab = m_tabs.find(tabId);
    if (tab == nullptr || tab->cdpTargetId == targetId) {
        return;
    }
    tab->cdpTargetId = targetId;
    pushTabChangedLocked(*tab);
}

WorkerPhase WorkerController::phase() const
{
    const Lock lock(m_mutex);
    return m_lifecycle.phase();
}

ExitReason WorkerController::exitReason() const
{
    const Lock lock(m_mutex);
    return m_lifecycle.exitReason();
}

std::uint32_t WorkerController::openTabs() const
{
    const Lock lock(m_mutex);
    return m_lifecycle.openTabs();
}

void WorkerController::requestExit(ExitReason reason)
{
    Lock lock(m_mutex);
    exitLocked(reason, platform::browser::kDefaultCloseGraceMs, lock);
}

// Request handlers. The caller holds the mutex.

std::optional<pb::BrowserEnvelope> WorkerController::handleCreateTab(
    const pb::CreateTabRequest &request, std::uint64_t requestId)
{
    if (auto rejected = rejectWorkLocked(requestId)) {
        return rejected;
    }
    if (!deviceScaleFactorAllowed(request.device_scale_factor())) {
        return makeError(requestId,
                         pb::BROWSER_ERROR_CODE_INVALID_ARGUMENT,
                         "device scale factor must be 0 or between 0.25 and 8");
    }
    if (request.width() > platform::browser::kMaxSurfaceEdgePixels ||
        request.height() > platform::browser::kMaxSurfaceEdgePixels) {
        return makeError(requestId,
                         pb::BROWSER_ERROR_CODE_INVALID_ARGUMENT,
                         "viewport edge exceeds " + std::to_string(platform::browser::kMaxSurfaceEdgePixels) +
                             " pixels");
    }
    platform::browser::CefTabGeometry geometry;
    geometry.width = request.width();
    geometry.height = request.height();
    geometry.deviceScaleFactor = request.device_scale_factor();

    const std::uint32_t tabId = m_tabs.open(request.url(), normalizeTabGeometry(geometry));
    platform::browser::CefTabSpec spec;
    spec.tabId = tabId;
    spec.url = request.url();
    spec.geometry = m_tabs.find(tabId)->geometry;
    m_engine->createTab(spec);
    announcePhaseLocked(m_lifecycle.setOpenTabs(unixNowMilliseconds(), m_tabs.size()));

    pb::BrowserEnvelope response = respond(requestId);
    *response.mutable_create_tab_response()->mutable_tab() = toProto(*m_tabs.find(tabId));
    return response;
}

std::optional<pb::BrowserEnvelope> WorkerController::handleCloseTab(
    const pb::CloseTabRequest &request, std::uint64_t requestId)
{
    if (auto rejected = rejectWorkLocked(requestId)) {
        return rejected;
    }
    if (m_tabs.find(request.tab_id()) == nullptr) {
        return makeError(requestId,
                         pb::BROWSER_ERROR_CODE_TAB_NOT_FOUND,
                         "tab " + std::to_string(request.tab_id()) + " is not open");
    }
    // TabClosed follows once the engine finished closing the tab.
    m_engine->closeTab(request.tab_id());
    return makeAck(requestId);
}

std::optional<pb::BrowserEnvelope> WorkerController::handleNavigate(
    const pb::NavigateRequest &request, std::uint64_t requestId)
{
    if (auto rejected = rejectWorkLocked(requestId)) {
        return rejected;
    }
    if (m_tabs.find(request.tab_id()) == nullptr) {
        return makeError(requestId,
                         pb::BROWSER_ERROR_CODE_TAB_NOT_FOUND,
                         "tab " + std::to_string(request.tab_id()) + " is not open");
    }
    m_engine->navigate(request.tab_id(), request.url());
    return makeAck(requestId);
}

std::optional<pb::BrowserEnvelope> WorkerController::handleResize(const pb::ResizeRequest &request,
                                                                  std::uint64_t requestId)
{
    if (auto rejected = rejectWorkLocked(requestId)) {
        return rejected;
    }
    TabRecord *tab = m_tabs.find(request.tab_id());
    if (tab == nullptr) {
        return makeError(requestId,
                         pb::BROWSER_ERROR_CODE_TAB_NOT_FOUND,
                         "tab " + std::to_string(request.tab_id()) + " is not open");
    }
    if (!deviceScaleFactorAllowed(request.device_scale_factor())) {
        return makeError(requestId,
                         pb::BROWSER_ERROR_CODE_INVALID_ARGUMENT,
                         "device scale factor must be 0 or between 0.25 and 8");
    }
    if (request.width() > platform::browser::kMaxSurfaceEdgePixels ||
        request.height() > platform::browser::kMaxSurfaceEdgePixels) {
        return makeError(requestId,
                         pb::BROWSER_ERROR_CODE_INVALID_ARGUMENT,
                         "viewport edge exceeds " + std::to_string(platform::browser::kMaxSurfaceEdgePixels) +
                             " pixels");
    }
    platform::browser::CefTabGeometry geometry = tab->geometry;
    if (request.width() != 0) {
        geometry.width = request.width();
    }
    if (request.height() != 0) {
        geometry.height = request.height();
    }
    if (request.device_scale_factor() != 0.0) {
        geometry.deviceScaleFactor = request.device_scale_factor();
    }
    tab->geometry = normalizeTabGeometry(geometry);
    m_engine->resize(request.tab_id(), tab->geometry);
    pushTabChangedLocked(*tab);
    return makeAck(requestId);
}

std::optional<pb::BrowserEnvelope> WorkerController::handleInput(const pb::InputEvent &request)
{
    if (m_lifecycle.isExiting() || !engineReadyLocked() ||
        m_tabs.find(request.tab_id()) == nullptr) {
        return std::nullopt;
    }
    platform::browser::BrowserInputEvent event;
    std::string error;
    if (!fromProto(request, event, error)) {
        spdlog::debug("browser worker: input event of tab {} dropped: {}", request.tab_id(), error);
        return std::nullopt;
    }
    m_engine->sendInput(event);
    return std::nullopt;
}

std::optional<pb::BrowserEnvelope> WorkerController::handleShutdown(
    const pb::ShutdownRequest &request, std::uint64_t requestId, Lock &lock)
{
    pb::BrowserEnvelope response = makeAck(requestId);
    if (m_lifecycle.isExiting()) {
        // A worker that is already leaving satisfies the request.
        return response;
    }
    const std::uint32_t requested = request.timeout_ms() == 0 ? platform::browser::kDefaultCloseGraceMs
                                                              : request.timeout_ms();
    exitLocked(ExitReason::ShutdownRequested, std::min(requested, kMaxCloseGraceMs), lock);
    return response;
}

std::optional<pb::BrowserEnvelope> WorkerController::rejectWorkLocked(std::uint64_t requestId) const
{
    if (m_lifecycle.isExiting()) {
        return makeError(requestId,
                         pb::BROWSER_ERROR_CODE_SHUTTING_DOWN,
                         "the worker is shutting down");
    }
    if (!engineReadyLocked()) {
        return makeError(requestId,
                         pb::BROWSER_ERROR_CODE_WORKER_NOT_READY,
                         "the browser engine is still starting");
    }
    return std::nullopt;
}

bool WorkerController::engineReadyLocked() const noexcept
{
    return m_engine != nullptr &&
           (m_lifecycle.phase() == WorkerPhase::Active || m_lifecycle.phase() == WorkerPhase::Idle);
}

pb::WorkerHello WorkerController::makeHelloLocked() const
{
    pb::WorkerHello hello;
    hello.set_protocol_version(kContractVersion);
    hello.set_worker_pid(m_settings.processId);
    hello.set_instance(m_settings.instance);
    hello.set_state(toProto(m_lifecycle.phase()));
    hello.set_engine_version(m_engineVersion);
    hello.set_chromium_version(m_chromiumVersion);
    hello.set_shared_texture_supported(m_settings.textures != nullptr &&
                                       m_settings.engine.sharedTextures && !m_settings.engine.disableGpu);
    hello.set_idle_grace_ms(m_settings.idleGraceMs);
    hello.set_parent_pid(m_settings.parentPid);
    appendTabsLocked(hello.mutable_tabs());
    *hello.mutable_cdp() = makeCdpLocked();
    return hello;
}

pb::WorkerStatusResponse WorkerController::makeStatusLocked() const
{
    pb::WorkerStatusResponse status;
    status.set_state(toProto(m_lifecycle.phase()));
    status.set_open_tabs(m_lifecycle.openTabs());
    *status.mutable_cdp() = makeCdpLocked();
    appendTabsLocked(status.mutable_tabs());
    return status;
}

pb::WorkerStateChanged WorkerController::makeStateChangedLocked() const
{
    pb::WorkerStateChanged changed;
    changed.set_state(toProto(m_lifecycle.phase()));
    changed.set_open_tabs(m_lifecycle.openTabs());
    changed.set_idle_grace_ms(m_lifecycle.idleGraceMs());
    changed.set_idle_exit_deadline_ms(m_lifecycle.idleExitDeadlineMs());
    return changed;
}

pb::CdpEndpoint WorkerController::makeCdpLocked() const
{
    pb::CdpEndpoint cdp;
    cdp.set_host("127.0.0.1");
    cdp.set_port(m_settings.engine.remoteDebuggingPort);
    cdp.set_browser_ws_url(m_cdpReady ? m_cdp.browserWsUrl : "");
    cdp.set_ready(m_cdpReady);
    return cdp;
}

void WorkerController::appendTabsLocked(google::protobuf::RepeatedPtrField<pb::TabInfo> *out) const
{
    std::vector<const TabRecord *> tabs;
    tabs.reserve(m_tabs.size());
    for (const auto &[tabId, tab] : m_tabs.all()) {
        static_cast<void>(tabId);
        tabs.push_back(&tab);
    }
    std::sort(tabs.begin(), tabs.end(), [](const TabRecord *a, const TabRecord *b) {
        return a->tabId < b->tabId;
    });
    for (const TabRecord *tab : tabs) {
        *out->Add() = toProto(*tab);
    }
}

void WorkerController::pushTabChangedLocked(const TabRecord &tab)
{
    pb::BrowserEnvelope event = makeEnvelope();
    *event.mutable_tab_changed()->mutable_tab() = toProto(tab);
    m_events.push_back(std::move(event));
    wakeLocked();
}

void WorkerController::queueFrameLocked(const platform::browser::FrameSurface &frame,
                                        const std::uint8_t *pixels,
                                        std::size_t bytes)
{
    m_frames.push(frame, pixels, bytes);
    wakeLocked();
}

void WorkerController::announcePhaseLocked(const PhaseChange &change)
{
    if (!change.changed) {
        return;
    }
    pb::BrowserEnvelope event = makeEnvelope();
    *event.mutable_worker_state_changed() = makeStateChangedLocked();
    m_events.push_back(std::move(event));
    settleIdleDeadlineLocked();
    spdlog::info("browser worker: {} -> {} ({} tab(s) open)",
                 phaseName(change.from),
                 phaseName(change.to),
                 m_lifecycle.openTabs());
    wakeLocked();
}

void WorkerController::announceExitLocked(const PhaseChange &change)
{
    announcePhaseLocked(change);
    pb::BrowserEnvelope exiting = makeEnvelope();
    exiting.mutable_worker_exiting()->set_reason(toProto(m_lifecycle.exitReason()));
    m_events.push_back(std::move(exiting));
    // Frames of a worker that is leaving would only delay the exit events.
    m_frames.clear();
    spdlog::info("browser worker: exiting ({})", exitReasonName(m_lifecycle.exitReason()));
}

void WorkerController::settleIdleDeadlineLocked()
{
    if (m_lifecycle.phase() == WorkerPhase::Idle && !m_idleDeadline) {
        m_idleDeadline = Clock::now() + std::chrono::milliseconds(m_lifecycle.idleGraceMs());
    } else if (m_lifecycle.phase() != WorkerPhase::Idle) {
        m_idleDeadline.reset();
    }
}

void WorkerController::wakeLocked() const
{
    if (m_wakeHandler) {
        m_wakeHandler();
    }
}

void WorkerController::exitLocked(std::optional<ExitReason> reason,
                                  std::uint32_t closeGraceMs,
                                  Lock &lock)
{
    // With a reason the worker leaves now; without one it leaves only when its grace window
    // elapsed, and the lifecycle names the reason.
    const PhaseChange change = reason ? m_lifecycle.requestExit(*reason)
                                      : m_lifecycle.advance(unixNowMilliseconds());
    ExitHandler handler;
    std::shared_ptr<platform::browser::CefHost> engine;
    ExitReason exitReason = ExitReason::None;
    if (change.changed) {
        announceExitLocked(change);
        handler = m_exitHandler;
        engine = m_engine;
        exitReason = m_lifecycle.exitReason();
    } else if (m_lifecycle.phase() == WorkerPhase::Idle) {
        // The wall clock moved away from the deadline. Following it keeps the worker from
        // polling until the clock catches up.
        const std::int64_t remaining = m_lifecycle.idleExitDeadlineMs() - unixNowMilliseconds();
        m_idleDeadline = Clock::now() + std::chrono::milliseconds(std::max<std::int64_t>(remaining, 0));
        wakeLocked();
    }
    lock.unlock();

    if (!change.changed) {
        return;
    }
    if (engine) {
        engine->requestShutdown(closeGraceMs);
    }
    if (handler) {
        handler(exitReason);
    }
}

} // namespace castor::browser
