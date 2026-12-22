#include "browser/frame_queue.h"

#include <algorithm>
#include <utility>

namespace castor::browser {

void FrameHandoffQueue::push(platform::browser::FrameSurface surface,
                             const std::uint8_t *pixels,
                             std::size_t bytes)
{
    const auto slot = std::find_if(m_pending.begin(), m_pending.end(), [&](const QueuedFrame &f) {
        return f.surface.tabId == surface.tabId && f.surface.surface == surface.surface;
    });
    if (slot != m_pending.end()) {
        ++m_superseded;
    }
    QueuedFrame &target = slot != m_pending.end() ? *slot : m_pending.emplace_back();
    target.surface = surface;
    target.pixels.assign(pixels, pixels + (pixels != nullptr ? bytes : 0));
}

std::vector<QueuedFrame> FrameHandoffQueue::takeAll()
{
    return std::exchange(m_pending, {});
}

void FrameHandoffQueue::removeTab(std::uint32_t tabId)
{
    const auto removed = std::remove_if(m_pending.begin(), m_pending.end(), [&](const QueuedFrame &f) {
        return f.surface.tabId == tabId;
    });
    m_pending.erase(removed, m_pending.end());
}

void FrameHandoffQueue::clear()
{
    m_pending.clear();
}

} // namespace castor::browser
