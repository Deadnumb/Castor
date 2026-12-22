#include "platform/browser/win_cef_host_internal.h"
#include "platform/process/process_info.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>

namespace castor::platform::browser {
namespace {

std::string chromiumVersionString()
{
    return std::to_string(CHROME_VERSION_MAJOR) + "." + std::to_string(CHROME_VERSION_MINOR) + "." +
           std::to_string(CHROME_VERSION_BUILD) + "." + std::to_string(CHROME_VERSION_PATCH);
}

} // namespace

std::string utf8(const CefString &value)
{
    return value.ToString();
}

std::int64_t nowMicros()
{
    using namespace std::chrono;
    return duration_cast<microseconds>(system_clock::now().time_since_epoch()).count();
}

PaintSurface surfaceOf(CefRenderHandler::PaintElementType type) noexcept
{
    return type == PET_POPUP ? PaintSurface::Popup : PaintSurface::View;
}

void placeFrame(CefTabGeometry geometry, const CefRect &popupRect, double &scale, PaintSurface surface,
                FrameSurface &frame)
{
    if (surface == PaintSurface::View) {
        scale = static_cast<double>(frame.width) / static_cast<double>(geometry.width);
        return;
    }
    frame.x = static_cast<std::int32_t>(popupRect.x * scale);
    frame.y = static_cast<std::int32_t>(popupRect.y * scale);
}

std::string_view WinCefHostImpl::engineVersion() const noexcept
{
    return CEF_VERSION;
}

std::string_view WinCefHostImpl::chromiumVersion() const noexcept
{
    static const std::string kVersion = chromiumVersionString();
    return kVersion;
}

bool WinCefHostImpl::initialize(const CefHostConfig &config, std::string &errorOut)
{
    if (config.rootCacheDir.empty()) {
        // The engine default directory is shared with every other engine process on the
        // machine, and its single-instance lock would couple unrelated workers.
        errorOut = "the engine needs a root cache directory of its own";
        return false;
    }
    m_config = config;

    CefSettings settings;
    settings.no_sandbox = true;
    settings.windowless_rendering_enabled = true;
    settings.command_line_args_disabled = true;
    settings.log_severity = LOGSEVERITY_WARNING;
    settings.remote_debugging_port = static_cast<int>(config.remoteDebuggingPort);
    CefString(&settings.root_cache_path) = config.rootCacheDir;
    if (config.persistentProfile) {
        // The engine keeps the profile of its global context in a child of the root directory.
        CefString(&settings.cache_path) = config.rootCacheDir;
    }
    CefString(&settings.log_file) = config.logFile;
    CefString(&settings.locale) = config.locale;

    m_app = new WinCefWorkerApp();
    m_app->setDisableGpu(config.disableGpu);
    CefMainArgs args(::GetModuleHandleW(nullptr));
    if (!CefInitialize(args, settings, m_app.get(), nullptr)) {
        m_app = nullptr;
        errorOut = "CefInitialize failed with engine exit code " + std::to_string(CefGetExitCode());
        return false;
    }
    m_initialized = true;
    spdlog::info("browser worker: engine {} (Chromium {}) ready, shared textures {}", CEF_VERSION,
                 chromiumVersion(), sharedTexturesEnabled() ? "requested" : "off");
    return true;
}

void WinCefHostImpl::run()
{
    if (m_initialized) {
        CefRunMessageLoop();
    }
}

void WinCefHostImpl::shutdown()
{
    if (!m_initialized) {
        m_tabs.clear();
        return;
    }
    m_tabs.clear();
    // The context must go while the engine is still loaded.
    m_memoryContext = nullptr;
    m_initialized = false;
    if (m_forcedQuit) {
        // Tabs that survived the grace period still hold engine threads; releasing the
        // engine under them is not safe, and the process has nothing left to flush.
        spdlog::warn("browser worker: leaving without engine release because tabs did not close");
        std::_Exit(0);
    }
    CefShutdown();
    m_app = nullptr;
}

void WinCefHostImpl::createTab(const CefTabSpec &spec)
{
    if (spec.tabId == 0) {
        return;
    }
    CefPostTask(TID_UI, base::BindOnce(&WinCefHostImpl::createTabOnUi, base::Unretained(this), spec));
}

void WinCefHostImpl::closeTab(std::uint32_t tabId)
{
    CefPostTask(TID_UI, base::BindOnce(&WinCefHostImpl::closeTabOnUi, base::Unretained(this), tabId));
}

void WinCefHostImpl::navigate(std::uint32_t tabId, std::string_view url)
{
    CefPostTask(TID_UI,
                base::BindOnce(&WinCefHostImpl::navigateOnUi,
                               base::Unretained(this),
                               tabId,
                               std::string(url)));
}

void WinCefHostImpl::resize(std::uint32_t tabId, const CefTabGeometry &geometry)
{
    CefPostTask(TID_UI,
                base::BindOnce(&WinCefHostImpl::resizeOnUi,
                               base::Unretained(this),
                               tabId,
                               normalizeTabGeometry(geometry)));
}

void WinCefHostImpl::sendInput(const BrowserInputEvent &event)
{
    CefPostTask(TID_UI, base::BindOnce(&WinCefHostImpl::sendInputOnUi, base::Unretained(this), event));
}

void WinCefHostImpl::executeDevToolsMethod(std::uint32_t tabId, int messageId, std::string_view method)
{
    CefPostTask(TID_UI,
                base::BindOnce(&WinCefHostImpl::executeDevToolsMethodOnUi,
                               base::Unretained(this),
                               tabId,
                               messageId,
                               CefString(std::string(method))));
}

void WinCefHostImpl::requestShutdown(std::uint32_t closeGraceMs)
{
    CefPostTask(
        TID_UI,
        base::BindOnce(&WinCefHostImpl::requestShutdownOnUi, base::Unretained(this), closeGraceMs));
}

CefTabGeometry WinCefHostImpl::geometryOf(std::uint32_t tabId) const
{
    const auto it = m_tabs.find(tabId);
    return it == m_tabs.end() ? CefTabGeometry{} : it->second->geometry;
}

CefTabStatus WinCefHostImpl::statusOf(std::uint32_t tabId) const
{
    const auto it = m_tabs.find(tabId);
    return it == m_tabs.end() ? CefTabStatus{} : it->second->status;
}

void WinCefHostImpl::updateStatus(std::uint32_t tabId, const CefTabStatus &status)
{
    TabState *tab = findTab(tabId);
    if (tab == nullptr) {
        return;
    }
    tab->status = status;
    m_observer.onTabStatusChanged(tabId, status);
}

void WinCefHostImpl::publishCpuFrame(std::uint32_t tabId,
                                     PaintSurface surface,
                                     const std::uint8_t *pixels,
                                     int width,
                                     int height)
{
    TabState *tab = findTab(tabId);
    if (tab == nullptr || pixels == nullptr || width <= 0 || height <= 0) {
        return;
    }

    FrameSurface frame;
    frame.tabId = tabId;
    frame.surface = surface;
    frame.transport = FrameTransport::CpuReadback;
    frame.width = static_cast<std::uint32_t>(width);
    frame.height = static_cast<std::uint32_t>(height);
    frame.format = kFormatB8G8R8A8;
    frame.diagnostics = kDiagnosticCpuReadback;
    frame.timestampUs = nowMicros();
    // The flags name the one reason that applies, so a consumer can tell a configuration from
    // a machine that failed to provide hardware compositing.
    if (m_config.disableGpu) {
        frame.diagnostics |= kDiagnosticGpuAccelerationDisabled;
    } else if (m_config.sharedTextures) {
        frame.diagnostics |= m_textures == nullptr ? kDiagnosticSharedHandleUnavailable
                                                   : kDiagnosticGpuCompositingInactive;
    }
    if ((frame.diagnostics & kDiagnosticGpuCompositingInactive) != 0 && tab->cpuReadbackFrames == 0) {
        spdlog::warn("browser worker: tab {} delivers CPU readback frames although shared "
                     "textures were requested; hardware compositing is inactive",
                     tabId);
    }
    placeFrame(tab->geometry, tab->popupRect, tab->scale, surface, frame);
    frame.generation = ++tab->generation;
    ++tab->cpuReadbackFrames;
    tab->blockedDiagnostics = 0;
    m_observer.onFrame(frame, pixels);
}

void WinCefHostImpl::publishGpuFrame(std::uint32_t tabId,
                                     PaintSurface surface,
                                     const SharedTextureSource &source)
{
    TabState *tab = findTab(tabId);
    if (tab == nullptr || m_textures == nullptr) {
        return;
    }
    FrameSurface frame;
    if (!m_textures->publishFrame(tabId, surface, source, frame)) {
        reportBlocked(*tab, frame.diagnostics);
        return;
    }
    placeFrame(tab->geometry, tab->popupRect, tab->scale, surface, frame);
    frame.generation = ++tab->generation;
    tab->blockedDiagnostics = 0;
    ++tab->gpuFrames;
    if (tab->gpuFrames == 1 && surface == PaintSurface::View) {
        spdlog::info("browser worker: tab {} delivers shared texture frames ({} x {})",
                     tabId,
                     frame.width,
                     frame.height);
    }
    m_observer.onFrame(frame, nullptr);
}

void WinCefHostImpl::setPopupVisible(std::uint32_t tabId, bool visible)
{
    TabState *tab = findTab(tabId);
    if (tab == nullptr || tab->popupVisible == visible) {
        return;
    }
    tab->popupVisible = visible;
    if (visible) {
        return;
    }
    if (m_textures != nullptr) {
        m_textures->releaseSurface(tabId, PaintSurface::Popup);
    }
    // A popup descriptor without pixels tells the consumer to drop the overlay.
    FrameSurface withdrawn;
    withdrawn.tabId = tabId;
    withdrawn.surface = PaintSurface::Popup;
    withdrawn.transport = FrameTransport::None;
    withdrawn.timestampUs = nowMicros();
    withdrawn.generation = ++tab->generation;
    m_observer.onFrame(withdrawn, nullptr);
}

void WinCefHostImpl::setPopupRect(std::uint32_t tabId, const CefRect &rect)
{
    TabState *tab = findTab(tabId);
    if (tab != nullptr) {
        tab->popupRect = rect;
    }
}

void WinCefHostImpl::navigateOnUi(std::uint32_t tabId, const std::string &url)
{
    TabState *tab = findTab(tabId);
    if (tab != nullptr && tab->browser != nullptr && !m_shuttingDown) {
        tab->browser->GetMainFrame()->LoadURL(CefString(url));
    }
}

void WinCefHostImpl::forwardDevToolsResult(std::uint32_t tabId,
                                           int messageId,
                                           bool success,
                                           std::string_view resultJson)
{
    m_observer.onDevToolsMethodResult(tabId, messageId, success, resultJson);
}

void WinCefHostImpl::onBrowserClosed(int browserId)
{
    const auto it = std::find_if(m_tabs.begin(), m_tabs.end(), [browserId](const auto &entry) {
        return entry.second->browser != nullptr &&
               entry.second->browser->GetIdentifier() == browserId;
    });
    if (it == m_tabs.end()) {
        return;
    }
    // The worker learns of the closed tab before anything else can fail here.
    m_observer.onTabClosed(it->first);
    if (m_textures != nullptr) {
        m_textures->releaseTab(it->first);
    }
    m_tabs.erase(it);
    if (m_shuttingDown && m_tabs.empty()) {
        CefQuitMessageLoop();
    }
}

TabState *WinCefHostImpl::findTab(std::uint32_t tabId)
{
    const auto it = m_tabs.find(tabId);
    return it == m_tabs.end() ? nullptr : it->second.get();
}

bool WinCefHostImpl::sharedTexturesEnabled() const noexcept
{
    return m_textures != nullptr && m_config.sharedTextures && !m_config.disableGpu;
}

void WinCefHostImpl::reportBlocked(TabState &tab, std::uint32_t diagnostics)
{
    const std::uint32_t hard = diagnostics & kHardDiagnostics;
    if (hard == 0 || tab.blockedDiagnostics == hard) {
        // Busy slots are logged by the bridge with a stride and are not a state of the tab.
        return;
    }
    tab.blockedDiagnostics = hard;
    spdlog::error("browser worker: tab {} cannot publish shared texture frames (diagnostics {})",
                  tab.tabId,
                  hard);
    m_observer.onFrameBlocked(tab.tabId, hard, "the worker cannot publish GPU frames");
}

void WinCefHostImpl::createTabOnUi(const CefTabSpec &spec)
{
    if (m_shuttingDown || m_tabs.count(spec.tabId) != 0) {
        return;
    }
    CefRefPtr<WinCefTabClient> client = new WinCefTabClient(*this, spec.tabId);
    auto state = std::make_unique<TabState>();
    state->tabId = spec.tabId;
    state->geometry = normalizeTabGeometry(spec.geometry);
    state->status.url = spec.url;
    state->client = client;

    CefWindowInfo windowInfo;
    windowInfo.SetAsWindowless(kNullWindowHandle);
    windowInfo.shared_texture_enabled = sharedTexturesEnabled();
    CefBrowserSettings browserSettings;
    browserSettings.windowless_frame_rate =
        static_cast<int>(std::clamp(m_config.frameRate, 1u, 240u));

    // The state must exist before creation: engine callbacks start inside CreateBrowserSync.
    m_tabs.emplace(spec.tabId, std::move(state));
    const std::string url = spec.url.empty() ? std::string("about:blank") : spec.url;
    // Without a persistent profile every tab shares one context that keeps its storage in memory.
    // The global context is documented to do the same while its cache path is empty, but the
    // engine still wrote history, cookies, and web storage to disk in that mode.
    CefRefPtr<CefRequestContext> context;
    if (!m_config.persistentProfile) {
        if (m_memoryContext == nullptr) {
            CefRequestContextSettings contextSettings;
            m_memoryContext = CefRequestContext::CreateContext(contextSettings, nullptr);
        }
        context = m_memoryContext;
        if (context == nullptr) {
            spdlog::error("browser worker: engine refused to create the in-memory context of tab {}",
                          spec.tabId);
            m_tabs.erase(spec.tabId);
            m_observer.onTabClosed(spec.tabId);
            return;
        }
    }
    CefRefPtr<CefBrowser> browser =
        CefBrowserHost::CreateBrowserSync(windowInfo,
                                          client,
                                          CefString(url),
                                          browserSettings,
                                          nullptr,
                                          context);
    if (browser == nullptr) {
        spdlog::error("browser worker: engine refused to create tab {}", spec.tabId);
        m_tabs.erase(spec.tabId);
        m_observer.onTabClosed(spec.tabId);
        return;
    }
    TabState &tab = *m_tabs[spec.tabId];
    tab.browser = browser;
    // Method results arrive only while the observer registration is alive.
    tab.devToolsObserver = browser->GetHost()->AddDevToolsMessageObserver(client);
}

void WinCefHostImpl::closeTabOnUi(std::uint32_t tabId)
{
    TabState *tab = findTab(tabId);
    if (tab == nullptr || tab->browser == nullptr) {
        m_tabs.erase(tabId);
        m_observer.onTabClosed(tabId);
        return;
    }
    // Forced close skips unload handlers: the shell, not the page, owns the tab.
    tab->browser->GetHost()->CloseBrowser(true);
}

void WinCefHostImpl::resizeOnUi(std::uint32_t tabId, CefTabGeometry geometry)
{
    TabState *tab = findTab(tabId);
    if (tab == nullptr || tab->browser == nullptr) {
        return;
    }
    tab->geometry = geometry;
    spdlog::debug("browser worker: tab {} resized to {} x {}", tabId, geometry.width, geometry.height);
    CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
    host->WasResized();
    if (geometry.deviceScaleFactor > 0.0) {
        host->NotifyScreenInfoChanged();
    }
}

void WinCefHostImpl::sendInputOnUi(const BrowserInputEvent &input)
{
    TabState *tab = findTab(input.tabId);
    if (tab == nullptr || tab->browser == nullptr) {
        return;
    }
    sendInputToHost(tab->browser->GetHost(), input);
}

void WinCefHostImpl::executeDevToolsMethodOnUi(std::uint32_t tabId, int messageId, CefString method)
{
    TabState *tab = findTab(tabId);
    if (tab == nullptr || tab->browser == nullptr) {
        return;
    }
    tab->browser->GetHost()->ExecuteDevToolsMethod(messageId, method, nullptr);
}

void WinCefHostImpl::requestShutdownOnUi(std::uint32_t closeGraceMs)
{
    if (m_shuttingDown) {
        return;
    }
    m_shuttingDown = true;
    // Closing may complete a tab synchronously, which erases it from the map.
    std::vector<CefRefPtr<CefBrowser>> browsers;
    for (auto &[tabId, tab] : m_tabs) {
        if (tab->browser != nullptr) {
            browsers.push_back(tab->browser);
        }
    }
    for (const auto &browser : browsers) {
        browser->GetHost()->CloseBrowser(true);
    }
    if (m_tabs.empty()) {
        CefQuitMessageLoop();
        return;
    }
    CefPostDelayedTask(TID_UI, base::BindOnce(&WinCefHostImpl::forceQuitOnUi, base::Unretained(this)),
                       static_cast<std::int64_t>(closeGraceMs));
}

void WinCefHostImpl::forceQuitOnUi()
{
    spdlog::warn("browser worker: {} tab(s) did not close in time; stopping the engine anyway",
                 m_tabs.size());
    m_forcedQuit = true;
    CefQuitMessageLoop();
}

int runCefSubprocessIfRequested(int argc, char *argv[])
{
    // Windows engine processes read their command line from the OS, not from argc/argv.
    static_cast<void>(argc);
    static_cast<void>(argv);
    CefMainArgs args(::GetModuleHandleW(nullptr));
    return CefExecuteProcess(args, nullptr, nullptr);
}

std::unique_ptr<CefHost> createCefHost(CefHostObserver &observer,
                                       SharedTextureBridge *textures,
                                       std::string &errorOut)
{
    errorOut.clear();
    return std::make_unique<WinCefHostImpl>(observer, textures);
}

std::string browserWorkerEndpoint(std::string_view instance)
{
    return std::string(R"(\\.\pipe\castor-browser-)") + castor::platform::currentUserName() + "-" +
           std::string(instance);
}

std::uint32_t currentProcessId() noexcept
{
    return castor::platform::currentPid();
}

} // namespace castor::platform::browser
