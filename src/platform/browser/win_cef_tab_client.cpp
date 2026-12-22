#include "platform/browser/win_cef_host_internal.h"

#include <algorithm>

namespace castor::platform::browser {

// CefRenderHandler

void WinCefTabClient::GetViewRect(CefRefPtr<CefBrowser> browser, CefRect &rect)
{
    const CefTabGeometry geometry = m_host.geometryOf(m_tabId);
    rect = CefRect(0, 0, static_cast<int>(geometry.width), static_cast<int>(geometry.height));
}

bool WinCefTabClient::GetScreenInfo(CefRefPtr<CefBrowser> browser, CefScreenInfo &screen_info)
{
    const CefTabGeometry geometry = m_host.geometryOf(m_tabId);
    if (!(geometry.deviceScaleFactor > 0.0)) {
        // Returning false lets the engine derive the factor from the primary monitor.
        return false;
    }
    const int width = static_cast<int>(geometry.width * geometry.deviceScaleFactor);
    const int height = static_cast<int>(geometry.height * geometry.deviceScaleFactor);
    screen_info.device_scale_factor = static_cast<float>(geometry.deviceScaleFactor);
    screen_info.depth = 32;
    screen_info.depth_per_component = 8;
    screen_info.is_monochrome = 0;
    screen_info.rect = CefRect(0, 0, width, height);
    screen_info.available_rect = CefRect(0, 0, width, height);
    return true;
}

void WinCefTabClient::OnPaint(CefRefPtr<CefBrowser> browser,
                              CefRenderHandler::PaintElementType type,
                              const CefRenderHandler::RectList &dirty_rects,
                              const void *buffer,
                              int width,
                              int height)
{
    m_host.publishCpuFrame(m_tabId,
                           surfaceOf(type),
                           static_cast<const std::uint8_t *>(buffer),
                           width,
                           height);
}

void WinCefTabClient::OnAcceleratedPaint(CefRefPtr<CefBrowser> browser,
                                         CefRenderHandler::PaintElementType type,
                                         const CefRenderHandler::RectList &dirty_rects,
                                         const CefAcceleratedPaintInfo &info)
{
    SharedTextureSource source;
    source.handle = static_cast<std::uint64_t>(reinterpret_cast<UINT_PTR>(info.shared_texture_handle));
    if (info.extra.visible_rect.width > 0 && info.extra.visible_rect.height > 0) {
        source.visibleX = static_cast<std::uint32_t>(std::max(info.extra.visible_rect.x, 0));
        source.visibleY = static_cast<std::uint32_t>(std::max(info.extra.visible_rect.y, 0));
        source.visibleWidth = static_cast<std::uint32_t>(info.extra.visible_rect.width);
        source.visibleHeight = static_cast<std::uint32_t>(info.extra.visible_rect.height);
    }
    source.timestampUs = nowMicros();
    m_host.publishGpuFrame(m_tabId, surfaceOf(type), source);
}

void WinCefTabClient::OnPopupShow(CefRefPtr<CefBrowser> browser, bool show)
{
    m_host.setPopupVisible(m_tabId, show);
}

void WinCefTabClient::OnPopupSize(CefRefPtr<CefBrowser> browser, const CefRect &rect)
{
    m_host.setPopupRect(m_tabId, rect);
}

// CefLifeSpanHandler

bool WinCefTabClient::OnBeforePopup(CefRefPtr<CefBrowser> browser,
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
                                    bool *no_javascript_access)
{
    // The worker hosts no popup windows. A request that the user triggered navigates the
    // requesting tab so the destination stays reachable; one without a user gesture is
    // dropped like a blocked pop-up.
    if (user_gesture) {
        m_host.navigateOnUi(m_tabId, utf8(target_url));
    }
    return true;
}

void WinCefTabClient::OnBeforeClose(CefRefPtr<CefBrowser> browser)
{
    m_host.onBrowserClosed(browser->GetIdentifier());
}

// CefLoadHandler

void WinCefTabClient::OnLoadingStateChange(CefRefPtr<CefBrowser> browser,
                                           bool is_loading,
                                           bool can_go_back,
                                           bool can_go_forward)
{
    CefTabStatus status = m_host.statusOf(m_tabId);
    status.canGoBack = can_go_back;
    status.canGoForward = can_go_forward;
    if (is_loading) {
        status.loadState = CefLoadState::Loading;
    } else if (status.loadState != CefLoadState::Failed) {
        status.loadState = CefLoadState::Loaded;
    }
    m_host.updateStatus(m_tabId, status);
    if (!is_loading && !m_targetInfoRequested) {
        // The DevTools agent of the page exists once the first navigation committed.
        m_targetInfoRequested = true;
        browser->GetHost()->ExecuteDevToolsMethod(kTabTargetInfoMessageId, "Target.getTargetInfo", nullptr);
    }
}

void WinCefTabClient::OnLoadError(CefRefPtr<CefBrowser> browser,
                                  CefRefPtr<CefFrame> frame,
                                  CefLoadHandler::ErrorCode error_code,
                                  const CefString &error_text,
                                  const CefString &failed_url)
{
    if (!frame->IsMain() || error_code == ERR_ABORTED) {
        // ERR_ABORTED reports a navigation that another one superseded, not a failure.
        return;
    }
    CefTabStatus status = m_host.statusOf(m_tabId);
    status.loadState = CefLoadState::Failed;
    m_host.updateStatus(m_tabId, status);
}

// CefDisplayHandler

void WinCefTabClient::OnAddressChange(CefRefPtr<CefBrowser> browser,
                                      CefRefPtr<CefFrame> frame,
                                      const CefString &url)
{
    if (!frame->IsMain()) {
        return;
    }
    CefTabStatus status = m_host.statusOf(m_tabId);
    status.url = utf8(url);
    m_host.updateStatus(m_tabId, status);
}

void WinCefTabClient::OnTitleChange(CefRefPtr<CefBrowser> browser, const CefString &title)
{
    CefTabStatus status = m_host.statusOf(m_tabId);
    status.title = utf8(title);
    m_host.updateStatus(m_tabId, status);
}

// CefRequestHandler

void WinCefTabClient::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                                CefRequestHandler::TerminationStatus status,
                                                int error_code,
                                                const CefString &error_string)
{
    spdlog::error("browser worker: render process of tab {} terminated (status {}, code {}: {})",
                  m_tabId,
                  static_cast<int>(status),
                  error_code,
                  utf8(error_string));
}

// CefDevToolsMessageObserver

void WinCefTabClient::OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser,
                                             int message_id,
                                             bool success,
                                             const void *result,
                                             size_t result_size)
{
    m_host.forwardDevToolsResult(m_tabId,
                                 message_id,
                                 success,
                                 std::string_view(static_cast<const char *>(result), result_size));
}

} // namespace castor::platform::browser
