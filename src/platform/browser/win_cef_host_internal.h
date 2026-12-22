#pragma once

// Internal to the Windows engine host. It is shared by win_cef_host.cpp, win_cef_tab_client.cpp,
// and win_cef_input.cpp only, and it is the sole header under src/platform/browser/ that pulls
// in engine and OS headers.

#include "platform/browser/cef_host.h"

#include <spdlog/spdlog.h>

// CEF headers require these macros to be fixed before the first windows.h include.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include "include/base/cef_bind.h"
#include "include/base/cef_callback.h"
#include "include/cef_app.h"
#include "include/cef_browser.h"
#include "include/cef_client.h"
#include "include/cef_command_line.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_display_handler.h"
#include "include/cef_life_span_handler.h"
#include "include/cef_load_handler.h"
#include "include/cef_render_handler.h"
#include "include/cef_request_context.h"
#include "include/cef_request_handler.h"
#include "include/cef_version.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

namespace castor::platform::browser {

/// DXGI_FORMAT_B8G8R8A8_UNORM: layout of every CPU-readback frame.
constexpr std::uint32_t kFormatB8G8R8A8 = 87;

/// Diagnostic bits that describe a fault of a tab rather than a single dropped frame.
constexpr std::uint32_t kHardDiagnostics =
    kDiagnosticSharedHandleUnavailable | kDiagnosticDeviceLost;

std::string utf8(const CefString &value);
std::int64_t nowMicros();
PaintSurface surfaceOf(CefRenderHandler::PaintElementType type) noexcept;

/// Updates |scale| from a view frame and fills the placement of a popup frame from it.
void placeFrame(CefTabGeometry geometry,
                const CefRect &popupRect,
                double &scale,
                PaintSurface surface,
                FrameSurface &frame);

/// Forwards one input event to the browser host. Runs on the engine UI thread.
void sendInputToHost(const CefRefPtr<CefBrowserHost> &host, const BrowserInputEvent &input);

/// Engine state of one tab. Touched only on the engine UI thread.
struct TabState {
    std::uint32_t tabId = 0;
    CefTabGeometry geometry;
    CefTabStatus status;
    CefRefPtr<CefBrowser> browser;
    CefRefPtr<CefClient> client;
    /// Keeps the DevTools observer of the tab registered.
    CefRefPtr<CefRegistration> devToolsObserver;
    CefRect popupRect;
    /// Physical pixels per device-independent pixel, derived from the newest view frame.
    double scale = 1.0;
    bool popupVisible = false;
    std::uint32_t generation = 0;
    std::uint32_t blockedDiagnostics = 0;
    std::uint32_t cpuReadbackFrames = 0;
    std::uint32_t gpuFrames = 0;
};

/// CefApp of the worker: fixes up the browser process command line.
class WinCefWorkerApp final : public CefApp, public CefBrowserProcessHandler {
public:
    void OnBeforeCommandLineProcessing(const CefString &process_type,
                                       CefRefPtr<CefCommandLine> command_line) override
    {
        if (!process_type.empty() || !m_disableGpu) {
            return;
        }
        command_line->AppendSwitch("disable-gpu");
        command_line->AppendSwitch("disable-gpu-compositing");
    }

    CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override { return this; }

    bool OnAlreadyRunningAppRelaunch(CefRefPtr<CefCommandLine> command_line,
                                     const CefString &current_directory) override
    {
        // The relaunching process is told to exit; the running worker keeps its state as is.
        spdlog::warn("browser worker: a second engine process tried to take the same cache directory");
        return true;
    }

    void setDisableGpu(bool disable) { m_disableGpu = disable; }

    IMPLEMENT_REFCOUNTING(WinCefWorkerApp);

private:
    bool m_disableGpu = false;
};

/// Off-screen browser engine driven from the worker's control thread.
///
/// The main thread owns the engine UI loop. Public methods only forward to that thread with
/// CefPostTask(), so every member below is touched by exactly one thread.
class WinCefHostImpl final : public CefHost {
public:
    WinCefHostImpl(CefHostObserver &observer, SharedTextureBridge *textures)
        : m_observer(observer), m_textures(textures)
    {
    }

    std::string_view engineVersion() const noexcept override;
    std::string_view chromiumVersion() const noexcept override;

    // Process main thread.
    bool initialize(const CefHostConfig &config, std::string &errorOut) override;
    void run() override;
    void shutdown() override;

    void createTab(const CefTabSpec &spec) override;
    void closeTab(std::uint32_t tabId) override;
    void navigate(std::uint32_t tabId, std::string_view url) override;
    void resize(std::uint32_t tabId, const CefTabGeometry &geometry) override;
    void sendInput(const BrowserInputEvent &event) override;
    void executeDevToolsMethod(std::uint32_t tabId, int messageId, std::string_view method) override;
    void requestShutdown(std::uint32_t closeGraceMs) override;

    // Engine UI thread: callbacks of WinCefTabClient.
    CefTabGeometry geometryOf(std::uint32_t tabId) const;
    CefTabStatus statusOf(std::uint32_t tabId) const;
    void updateStatus(std::uint32_t tabId, const CefTabStatus &status);
    void publishCpuFrame(std::uint32_t tabId,
                         PaintSurface surface,
                         const std::uint8_t *pixels,
                         int width,
                         int height);
    void publishGpuFrame(std::uint32_t tabId, PaintSurface surface, const SharedTextureSource &source);
    void setPopupVisible(std::uint32_t tabId, bool visible);
    void setPopupRect(std::uint32_t tabId, const CefRect &rect);
    void navigateOnUi(std::uint32_t tabId, const std::string &url);
    void forwardDevToolsResult(std::uint32_t tabId, int messageId, bool success, std::string_view resultJson);
    void onBrowserClosed(int browserId);

private:
    TabState *findTab(std::uint32_t tabId);
    bool sharedTexturesEnabled() const noexcept;
    void reportBlocked(TabState &tab, std::uint32_t diagnostics);

    // Engine UI thread.
    void createTabOnUi(const CefTabSpec &spec);
    void closeTabOnUi(std::uint32_t tabId);
    void resizeOnUi(std::uint32_t tabId, CefTabGeometry geometry);
    void sendInputOnUi(const BrowserInputEvent &input);
    void executeDevToolsMethodOnUi(std::uint32_t tabId, int messageId, CefString method);
    void requestShutdownOnUi(std::uint32_t closeGraceMs);
    void forceQuitOnUi();

    CefHostObserver &m_observer;
    SharedTextureBridge *m_textures;
    CefHostConfig m_config;
    CefRefPtr<WinCefWorkerApp> m_app;
    /// Shared by every tab unless the profile is persistent. Created on the engine UI thread.
    CefRefPtr<CefRequestContext> m_memoryContext;
    std::unordered_map<std::uint32_t, std::unique_ptr<TabState>> m_tabs;
    bool m_initialized = false;
    bool m_shuttingDown = false;
    bool m_forcedQuit = false;
};

/// CefClient of one tab: paints frames and reports page state back to the worker.
class WinCefTabClient final : public CefClient,
                              public CefRenderHandler,
                              public CefLifeSpanHandler,
                              public CefLoadHandler,
                              public CefDisplayHandler,
                              public CefRequestHandler,
                              public CefDevToolsMessageObserver {
public:
    WinCefTabClient(WinCefHostImpl &host, std::uint32_t tabId) : m_host(host), m_tabId(tabId) {}

    // One object serves every handler the worker needs.
    CefRefPtr<CefRenderHandler> GetRenderHandler() override { return this; }
    CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
    CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
    CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
    CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }

    // CefRenderHandler
    void GetViewRect(CefRefPtr<CefBrowser> browser, CefRect &rect) override;
    bool GetScreenInfo(CefRefPtr<CefBrowser> browser, CefScreenInfo &screen_info) override;
    void OnPaint(CefRefPtr<CefBrowser> browser,
                 CefRenderHandler::PaintElementType type,
                 const CefRenderHandler::RectList &dirty_rects,
                 const void *buffer,
                 int width,
                 int height) override;
    void OnAcceleratedPaint(CefRefPtr<CefBrowser> browser,
                            CefRenderHandler::PaintElementType type,
                            const CefRenderHandler::RectList &dirty_rects,
                            const CefAcceleratedPaintInfo &info) override;
    void OnPopupShow(CefRefPtr<CefBrowser> browser, bool show) override;
    void OnPopupSize(CefRefPtr<CefBrowser> browser, const CefRect &rect) override;

    // CefLifeSpanHandler
    bool OnBeforePopup(CefRefPtr<CefBrowser> browser,
                       CefRefPtr<CefFrame> frame,
                       int popup_id,
                       const CefString &target_url,
                       const CefString &target_frame_name,
                       CefLifeSpanHandler::WindowOpenDisposition target_disposition,
                       bool user_gesture,
                       const CefPopupFeatures &popup_features,
                       CefWindowInfo &window_info,
                       CefRefPtr<CefClient> &client,
                       CefBrowserSettings &settings,
                       CefRefPtr<CefDictionaryValue> &extra_info,
                       bool *no_javascript_access) override;
    void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;

    // CefLoadHandler
    void OnLoadingStateChange(CefRefPtr<CefBrowser> browser,
                              bool is_loading,
                              bool can_go_back,
                              bool can_go_forward) override;
    void OnLoadError(CefRefPtr<CefBrowser> browser,
                     CefRefPtr<CefFrame> frame,
                     CefLoadHandler::ErrorCode error_code,
                     const CefString &error_text,
                     const CefString &failed_url) override;

    // CefDisplayHandler
    void OnAddressChange(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, const CefString &url) override;
    void OnTitleChange(CefRefPtr<CefBrowser> browser, const CefString &title) override;

    // CefRequestHandler
    void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                   CefRequestHandler::TerminationStatus status,
                                   int error_code,
                                   const CefString &error_string) override;

    // CefDevToolsMessageObserver
    void OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser,
                                int message_id,
                                bool success,
                                const void *result,
                                size_t result_size) override;

    IMPLEMENT_REFCOUNTING(WinCefTabClient);

private:
    WinCefHostImpl &m_host;
    std::uint32_t m_tabId;
    bool m_targetInfoRequested = false;
};

} // namespace castor::platform::browser
