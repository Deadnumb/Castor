#include "browser/tab_registry.h"

namespace castor::browser {

std::uint32_t TabRegistry::open(std::string url, platform::browser::CefTabGeometry geometry)
{
    const std::uint32_t tabId = m_nextTabId++;
    TabRecord &record = m_tabs[tabId];
    record.tabId = tabId;
    record.url = std::move(url);
    record.geometry = geometry;
    return tabId;
}

TabRecord *TabRegistry::find(std::uint32_t tabId) noexcept
{
    const auto it = m_tabs.find(tabId);
    return it == m_tabs.end() ? nullptr : &it->second;
}

const TabRecord *TabRegistry::find(std::uint32_t tabId) const noexcept
{
    const auto it = m_tabs.find(tabId);
    return it == m_tabs.end() ? nullptr : &it->second;
}

bool TabRegistry::close(std::uint32_t tabId) noexcept
{
    return m_tabs.erase(tabId) != 0;
}

} // namespace castor::browser
