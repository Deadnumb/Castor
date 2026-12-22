#pragma once

#include "core/storage/runtime_store.h"
#include "platform/process/process_tree.h"
#include "platform/pty/raw_pty.h"

#include "core/json/json_value.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace castor::runtime {

enum class SessionKind {
    Chat,
    Terminal,
};

struct SessionRecord {
    std::string id;
    SessionKind kind = SessionKind::Chat;
    std::string title;
    std::string projectPath;
    std::string cwd;
    std::string vendor = "openai";
    std::string status = "idle"; // idle | running | waiting | completed | failed | stopped | killed
    std::uint32_t streamId = 0;  // 0 for chat; >0 for multiplexed terminal byte streams
    std::uint64_t lastSeq = 0;
    std::int64_t createdAtMs = 0;
    std::int64_t updatedAtMs = 0;
    int cols = 120;
    int rows = 30;

    castor::json::JsonValue toJson() const;
};

struct SessionEvent {
    std::string sessionId;
    std::uint64_t seq = 0;
    std::string type;
    castor::json::JsonValue payload = castor::json::JsonValue::object();
    std::int64_t timestampMs = 0;

    castor::json::JsonValue toJson() const;
};

// Runtime-owned registry for chat and terminal sessions decoupled from any UI client.
// Provides monotonic per-session sequence numbers, bounded event replay on reconnect,
// live fan-out subscriptions, and credit-based flow control for terminal byte streams.
class SessionRegistry {
public:
    using EventCallback = std::function<void(const SessionEvent &event)>;
    using TerminalOutputCallback = std::function<void(std::uint32_t streamId, const std::uint8_t *data, std::size_t len)>;

    static constexpr std::size_t kDefaultMaxEventsPerSession = 2048;
    static constexpr std::size_t kDefaultTerminalCreditBytes = 256u * 1024u;
    static constexpr std::size_t kMaxTerminalPendingBytes = 2u * 1024u * 1024u;
    // Rolling per-stream output history kept even while sinks are attached, so a
    // UI pane re-attaching after unmount replays recent background output.
    static constexpr std::size_t kMaxReplayBufferBytes = 256u * 1024u;

    explicit SessionRegistry(castor::core::RuntimeStore *store = nullptr,
                             castor::platform::OwnershipJournal *journal = nullptr,
                             std::size_t maxEventsPerSession = kDefaultMaxEventsPerSession);
    ~SessionRegistry();

    SessionRegistry(const SessionRegistry &) = delete;
    SessionRegistry &operator=(const SessionRegistry &) = delete;

    void loadFromStore();
    void stopAll();

    SessionRecord createChatSession(std::string title,
                                    std::string projectPath = {},
                                    std::string cwd = {},
                                    std::string vendor = "openai",
                                    std::string customId = {});

    SessionRecord createTerminalSession(std::string title,
                                        std::string cwd,
                                        int cols,
                                        int rows,
                                        std::string command,
                                        bool spawnPty,
                                        std::string &errorOut,
                                        std::string customId = {});

    std::optional<SessionRecord> getSession(const std::string &sessionId) const;
    std::vector<SessionRecord> listSessions() const;
    std::size_t sessionCount() const;

    bool updateStatus(const std::string &sessionId, const std::string &status);
    bool renameSession(const std::string &sessionId, const std::string &title);
    bool stopSession(const std::string &sessionId);
    bool killSession(const std::string &sessionId);

    // Appends an event with a strictly monotonic per-session seq, persists it, and notifies subscribers.
    std::uint64_t appendEvent(const std::string &sessionId,
                              std::string type,
                              castor::json::JsonValue payload);

    std::vector<SessionEvent> replayEvents(const std::string &sessionId, std::uint64_t afterSeq) const;

    // Replays all buffered events with seq > afterSeq and then streams live events in strict seq order.
    std::uint64_t subscribe(const std::string &sessionId,
                            std::uint64_t afterSeq,
                            std::uint64_t ownerTag,
                            EventCallback callback);
    void unsubscribe(std::uint64_t subscriptionId);
    void unsubscribeAllForOwner(std::uint64_t ownerTag);

    // Registers a multiplexed raw binary output sink for a terminal stream with credit-based flow control.
    void registerTerminalSink(std::uint32_t streamId,
                              std::uint64_t ownerTag,
                              TerminalOutputCallback callback,
                              std::size_t initialCreditBytes = kDefaultTerminalCreditBytes);
    void unregisterTerminalSink(std::uint32_t streamId, std::uint64_t ownerTag);
    void unregisterTerminalSinksForOwner(std::uint64_t ownerTag);
    void grantFlowCredit(std::uint32_t streamId, std::uint64_t ownerTag, std::size_t bytes);

    void pushTerminalOutput(std::uint32_t streamId, const std::uint8_t *data, std::size_t len);
    std::size_t writeTerminalInput(std::uint32_t streamId, const std::uint8_t *data, std::size_t len);
    bool resizeTerminal(std::uint32_t streamId, int cols, int rows);
    std::optional<std::uint32_t> streamIdForSession(const std::string &sessionId) const;
    std::optional<SessionRecord> sessionForStream(std::uint32_t streamId) const;

    // Copy of the bounded rolling replay buffer for a terminal stream (oldest first).
    std::vector<std::uint8_t> terminalReplaySnapshot(std::uint32_t streamId) const;

private:
    struct Subscription {
        std::uint64_t id = 0;
        std::uint64_t ownerTag = 0;
        std::string sessionId;
        EventCallback callback;
        bool active = true;
        bool replaying = false;
        std::uint64_t lastDeliveredSeq = 0;
        std::deque<SessionEvent> pendingLive;
    };

    struct TerminalSink {
        std::uint64_t ownerTag = 0;
        std::uint32_t streamId = 0;
        TerminalOutputCallback callback;
        std::size_t creditBytes = kDefaultTerminalCreditBytes;
        std::deque<std::uint8_t> pendingBytes;
        std::deque<std::vector<std::uint8_t>> deliveryQueue;
        std::shared_ptr<std::mutex> deliveryMutex = std::make_shared<std::mutex>();
        bool active = true;
    };

    struct SessionEntry {
        SessionRecord record;
        std::deque<SessionEvent> events;
        std::shared_ptr<castor::platform::RawPty> pty;
    };

    static std::int64_t nowMs() noexcept;
    std::string generateSessionId(SessionKind kind);
    void persistSessionsLocked();
    void persistEventsLocked(const SessionEntry &entry);
    bool terminateSession(const std::string &sessionId, const char *finalStatus);
    void drainTerminalSink(std::uint32_t streamId, const std::shared_ptr<TerminalSink> &sink);
    void appendReplayLocked(std::uint32_t streamId, const std::uint8_t *data, std::size_t len);
    void flushReplaySnapshotToSinkLocked(TerminalSink &sink);

    castor::core::RuntimeStore *m_store = nullptr;
    castor::platform::OwnershipJournal *m_journal = nullptr;
    std::size_t m_maxEventsPerSession = kDefaultMaxEventsPerSession;

    mutable std::mutex m_mutex;
    std::map<std::string, std::unique_ptr<SessionEntry>> m_sessions;
    std::map<std::uint32_t, std::string> m_streamToSession;
    std::map<std::uint64_t, std::shared_ptr<Subscription>> m_subscriptions;
    std::map<std::uint32_t, std::vector<std::shared_ptr<TerminalSink>>> m_terminalSinks;
    std::map<std::uint32_t, std::deque<std::uint8_t>> m_replayBuffers;

    std::uint64_t m_nextSessionNum = 1;
    std::uint32_t m_nextStreamId = 1;
    std::uint64_t m_nextSubId = 1;
};

} // namespace castor::runtime
