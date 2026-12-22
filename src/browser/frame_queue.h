#pragma once

#include "platform/browser/shared_texture_bridge.h"

#include <cstdint>
#include <vector>

namespace castor::browser {

/// One frame taken from the handoff queue. |pixels| is empty for GPU frames.
struct QueuedFrame {
    platform::browser::FrameSurface surface;
    std::vector<std::uint8_t> pixels;
};

/// Latest-frame-wins mailbox between the engine paint thread and the control channel.
///
/// Frames are superseded, never queued: only the newest frame of every tab surface is kept, so a
/// slow consumer lags by one frame instead of by the length of a backlog. Frames of a closed tab
/// are dropped before a consumer can see them.
class FrameHandoffQueue {
public:
    /// Publishes a frame. |pixels| is copied when it is not null; it must hold |bytes| bytes.
    void push(platform::browser::FrameSurface surface,
              const std::uint8_t *pixels,
              std::size_t bytes);

    /// Drains every pending frame in publication order.
    std::vector<QueuedFrame> takeAll();

    void removeTab(std::uint32_t tabId);
    void clear();

    /// Frames replaced by a newer one of the same tab surface since the start of the process.
    std::uint64_t supersededCount() const noexcept { return m_superseded; }
    std::size_t pendingCount() const noexcept { return m_pending.size(); }

private:
    std::vector<QueuedFrame> m_pending;
    std::uint64_t m_superseded = 0;
};

} // namespace castor::browser
