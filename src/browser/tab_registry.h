#pragma once

#include "platform/browser/cef_host.h"

#include <cstdint>
#include <string>
#include <unordered_map>

namespace castor::browser {

/// Worker-side snapshot of one browser tab.
struct TabRecord {
    std::uint32_t tabId = 0;
    std::string url;
    std::string title;
    platform::browser::CefTabGeometry geometry;
    platform::browser::CefLoadState loadState = platform::browser::CefLoadState::Empty;
    /// DevTools target identifier of the page; empty until the engine reported it.
    std::string cdpTargetId;
    bool canGoBack = false;
    bool canGoForward = false;
    /// Generation of the newest frame handed off for the tab.
    std::uint64_t frameGeneration = 0;
    /// Diagnostics attached to the newest frame or to the last blocked-frame notice.
    std::uint32_t diagnostics = platform::browser::kDiagnosticNone;
};

/// Tabs of one worker process. Not synchronized: the owner serializes every access.
class TabRegistry {
public:
    /// Registers a tab. Identifiers start at 1 and are never reused inside one worker process,
    /// so a consumer cannot mistake a closed tab for a new one.
    std::uint32_t open(std::string url, platform::browser::CefTabGeometry geometry);

    TabRecord *find(std::uint32_t tabId) noexcept;
    const TabRecord *find(std::uint32_t tabId) const noexcept;

    /// Returns false when the tab is unknown.
    bool close(std::uint32_t tabId) noexcept;

    std::uint32_t size() const noexcept { return static_cast<std::uint32_t>(m_tabs.size()); }
    const std::unordered_map<std::uint32_t, TabRecord> &all() const noexcept { return m_tabs; }

private:
    std::unordered_map<std::uint32_t, TabRecord> m_tabs;
    std::uint32_t m_nextTabId = 1;
};

} // namespace castor::browser
