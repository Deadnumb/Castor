#include "runtime/session_registry.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace castor::runtime {

namespace {

constexpr std::size_t kReplayFlushChunkBytes = 32u * 1024u;

void appendBoundedBytes(std::deque<std::uint8_t> &buf,
                        const std::uint8_t *data,
                        std::size_t len,
                        std::size_t maxBytes)
{
    if (len >= maxBytes) {
        buf.clear();
        const std::size_t start = len - maxBytes;
        buf.insert(buf.end(), data + start, data + len);
        return;
    }
    buf.insert(buf.end(), data, data + len);
    if (buf.size() > maxBytes) {
        const std::size_t drop = buf.size() - maxBytes;
        buf.erase(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(drop));
    }
}

} // namespace

// Rolling history is non-destructive: attaching a sink never drains it, so a
// later detach/re-attach cycle still replays the most recent window of output.
void SessionRegistry::appendReplayLocked(std::uint32_t streamId, const std::uint8_t *data, std::size_t len)
{
    if (streamId == 0 || !data || len == 0) return;
    appendBoundedBytes(m_replayBuffers[streamId], data, len, kMaxReplayBufferBytes);
}

// Feeds a non-destructive copy of the rolling snapshot to a freshly attached
// sink in bounded chunks, respecting flow credit; any surplus beyond current
// credit parks in the sink's pending queue and drains as credit is granted.
void SessionRegistry::flushReplaySnapshotToSinkLocked(TerminalSink &sink)
{
    auto bufIt = m_replayBuffers.find(sink.streamId);
    if (bufIt == m_replayBuffers.end() || bufIt->second.empty()) return;
    const std::deque<std::uint8_t> &snapshot = bufIt->second;

    std::size_t offset = 0;
    while (offset < snapshot.size() && sink.creditBytes > 0) {
        const std::size_t count = std::min(std::min(kReplayFlushChunkBytes, sink.creditBytes),
                                           snapshot.size() - offset);
        std::vector<std::uint8_t> chunk(snapshot.begin() + static_cast<std::ptrdiff_t>(offset),
                                        snapshot.begin() + static_cast<std::ptrdiff_t>(offset + count));
        sink.creditBytes -= count;
        sink.deliveryQueue.push_back(std::move(chunk));
        offset += count;
    }
    if (offset < snapshot.size()) {
        sink.pendingBytes.insert(sink.pendingBytes.end(),
                                 snapshot.begin() + static_cast<std::ptrdiff_t>(offset),
                                 snapshot.end());
        if (sink.pendingBytes.size() > kMaxTerminalPendingBytes) {
            const std::size_t drop = sink.pendingBytes.size() - kMaxTerminalPendingBytes;
            sink.pendingBytes.erase(
                sink.pendingBytes.begin(),
                sink.pendingBytes.begin() + static_cast<std::ptrdiff_t>(drop));
        }
    }
}

std::vector<std::uint8_t> SessionRegistry::terminalReplaySnapshot(std::uint32_t streamId) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_replayBuffers.find(streamId);
    if (it == m_replayBuffers.end()) return {};
    return std::vector<std::uint8_t>(it->second.begin(), it->second.end());
}

std::optional<SessionRecord> SessionRegistry::sessionForStream(std::uint32_t streamId) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_streamToSession.find(streamId);
    if (it == m_streamToSession.end()) return std::nullopt;
    auto sessIt = m_sessions.find(it->second);
    if (sessIt == m_sessions.end()) return std::nullopt;
    return sessIt->second->record;
}

bool SessionRegistry::renameSession(const std::string &sessionId, const std::string &title)
{
    if (sessionId.empty() || title.empty()) return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_sessions.find(sessionId);
    if (it == m_sessions.end()) return false;
    it->second->record.title = title;
    it->second->record.updatedAtMs = nowMs();
    persistSessionsLocked();
    return true;
}

} // namespace castor::runtime
