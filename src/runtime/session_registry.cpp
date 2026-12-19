#include "runtime/session_registry.h"

#include <algorithm>
#include <chrono>
#include <utility>

namespace castor::runtime {

namespace {

std::string kindToString(SessionKind k)
{
    return (k == SessionKind::Terminal) ? "terminal" : "chat";
}

SessionKind stringToKind(const std::string &s)
{
    return (s == "terminal") ? SessionKind::Terminal : SessionKind::Chat;
}

} // namespace

nlohmann::json SessionRecord::toJson() const
{
    return {
        {"id", id},
        {"kind", kindToString(kind)},
        {"title", title},
        {"projectPath", projectPath},
        {"cwd", cwd},
        {"vendor", vendor},
        {"status", status},
        {"streamId", streamId},
        {"lastSeq", lastSeq},
        {"createdAtMs", createdAtMs},
        {"updatedAtMs", updatedAtMs},
        {"cols", cols},
        {"rows", rows},
    };
}

nlohmann::json SessionEvent::toJson() const
{
    return {
        {"sessionId", sessionId},
        {"seq", seq},
        {"type", type},
        {"payload", payload},
        {"timestampMs", timestampMs},
    };
}

SessionRegistry::SessionRegistry(castor::core::RuntimeStore *store,
                                 castor::platform::OwnershipJournal *journal,
                                 std::size_t maxEventsPerSession)
    : m_store(store)
    , m_journal(journal)
    , m_maxEventsPerSession(std::max<std::size_t>(16, maxEventsPerSession))
{
}

SessionRegistry::~SessionRegistry()
{
    stopAll();
}

std::int64_t SessionRegistry::nowMs() noexcept
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string SessionRegistry::generateSessionId(SessionKind kind)
{
    const char *prefix = (kind == SessionKind::Terminal) ? "term-" : "sess-";
    return std::string(prefix) + std::to_string(nowMs()) + "-" + std::to_string(m_nextSessionNum++);
}

void SessionRegistry::persistSessionsLocked()
{
    if (!m_store) return;
    nlohmann::json arr = nlohmann::json::array();
    for (const auto &kv : m_sessions) {
        arr.push_back(kv.second->record.toJson());
    }
    m_store->saveSessions(arr);
}

void SessionRegistry::persistEventsLocked(const SessionEntry &entry)
{
    if (!m_store) return;
    nlohmann::json arr = nlohmann::json::array();
    for (const auto &ev : entry.events) {
        arr.push_back(ev.toJson());
    }
    m_store->saveSessionEvents(entry.record.id, arr);
}

void SessionRegistry::loadFromStore()
{
    if (!m_store) return;
    const nlohmann::json arr = m_store->loadSessions();
    if (!arr.is_array()) return;

    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto &item : arr) {
        if (!item.is_object()) continue;
        const std::string id = item.value("id", std::string());
        if (id.empty() || m_sessions.count(id) > 0) continue;

        auto entry = std::make_unique<SessionEntry>();
        entry->record.id = id;
        entry->record.kind = stringToKind(item.value("kind", std::string("chat")));
        entry->record.title = item.value("title", id);
        entry->record.projectPath = item.value("projectPath", std::string());
        entry->record.cwd = item.value("cwd", std::string());
        entry->record.vendor = item.value("vendor", std::string("openai"));
        entry->record.status = item.value("status", std::string("idle"));
        entry->record.streamId = item.value("streamId", 0u);
        entry->record.lastSeq = item.value("lastSeq", static_cast<std::uint64_t>(0));
        entry->record.createdAtMs = item.value("createdAtMs", static_cast<std::int64_t>(0));
        entry->record.updatedAtMs = item.value("updatedAtMs", static_cast<std::int64_t>(0));
        entry->record.cols = item.value("cols", 120);
        entry->record.rows = item.value("rows", 30);

        if (entry->record.streamId >= m_nextStreamId) {
            m_nextStreamId = entry->record.streamId + 1;
        }
        if (entry->record.streamId > 0) {
            m_streamToSession[entry->record.streamId] = id;
        }

        const nlohmann::json eventsJson = m_store->loadSessionEvents(id);
        if (eventsJson.is_array()) {
            for (const auto &evj : eventsJson) {
                if (!evj.is_object()) continue;
                SessionEvent ev;
                ev.sessionId = id;
                ev.seq = evj.value("seq", static_cast<std::uint64_t>(0));
                ev.type = evj.value("type", std::string("event"));
                ev.payload = evj.contains("payload") ? evj["payload"] : nlohmann::json::object();
                ev.timestampMs = evj.value("timestampMs", static_cast<std::int64_t>(0));
                if (ev.seq > entry->record.lastSeq) {
                    entry->record.lastSeq = ev.seq;
                }
                entry->events.push_back(std::move(ev));
            }
            while (entry->events.size() > m_maxEventsPerSession) {
                entry->events.pop_front();
            }
        }

        m_sessions[id] = std::move(entry);
    }
}

void SessionRegistry::teardownPty(SessionEntry &entry, std::uint32_t &outPid)
{
    outPid = 0;
    if (entry.pty) {
        outPid = entry.pty->processId();
        entry.pty->stop();
        entry.pty.reset();
    }
}

void SessionRegistry::stopAll()
{
    std::vector<std::unique_ptr<castor::platform::WinConPtyRaw>> ptysToStop;
    std::vector<std::uint32_t> pidsToRemove;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto &kv : m_sessions) {
            if (kv.second->pty) {
                pidsToRemove.push_back(kv.second->pty->processId());
                ptysToStop.push_back(std::move(kv.second->pty));
            }
        }
        m_subscriptions.clear();
        m_terminalSinks.clear();
    }
    for (auto &pty : ptysToStop) {
        pty->stop();
    }
    if (m_journal) {
        for (std::uint32_t pid : pidsToRemove) {
            if (pid != 0) m_journal->remove(pid);
        }
    }
}

SessionRecord SessionRegistry::createChatSession(std::string title,
                                                 std::string projectPath,
                                                 std::string cwd,
                                                 std::string vendor,
                                                 std::string customId)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const std::int64_t ts = nowMs();
    std::string id = customId.empty() ? generateSessionId(SessionKind::Chat) : std::move(customId);

    auto entry = std::make_unique<SessionEntry>();
    entry->record.id = id;
    entry->record.kind = SessionKind::Chat;
    entry->record.title = title.empty() ? "Chat" : std::move(title);
    entry->record.projectPath = std::move(projectPath);
    entry->record.cwd = std::move(cwd);
    entry->record.vendor = vendor.empty() ? "openai" : std::move(vendor);
    entry->record.status = "idle";
    entry->record.streamId = 0;
    entry->record.lastSeq = 0;
    entry->record.createdAtMs = ts;
    entry->record.updatedAtMs = ts;

    SessionRecord copy = entry->record;
    m_sessions[id] = std::move(entry);
    persistSessionsLocked();
    return copy;
}

SessionRecord SessionRegistry::createTerminalSession(std::string title,
                                                     std::string cwd,
                                                     int cols,
                                                     int rows,
                                                     std::string command,
                                                     bool spawnPty,
                                                     std::string &errorOut,
                                                     std::string customId)
{
    errorOut.clear();
    std::uint32_t streamId = 0;
    std::string id;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        id = customId.empty() ? generateSessionId(SessionKind::Terminal) : std::move(customId);
        streamId = m_nextStreamId++;
    }

    std::unique_ptr<castor::platform::WinConPtyRaw> pty;
    if (spawnPty) {
        pty = std::make_unique<castor::platform::WinConPtyRaw>();
        const bool ok = pty->start(
            command,
            cwd,
            std::max(2, cols),
            std::max(1, rows),
            [this, streamId](const std::uint8_t *data, std::size_t len) {
                pushTerminalOutput(streamId, data, len);
            },
            [this, id](int exitCode) {
                updateStatus(id, exitCode == 0 ? "completed" : "failed");
                appendEvent(id, "terminal.exit", {{"exitCode", exitCode}});
            },
            errorOut);
        if (!ok) {
            return {};
        }
        if (m_journal && pty->processId() != 0) {
            m_journal->record(pty->processId(), pty->processCreationTime(), "pty:" + id);
        }
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    const std::int64_t ts = nowMs();
    auto entry = std::make_unique<SessionEntry>();
    entry->record.id = id;
    entry->record.kind = SessionKind::Terminal;
    entry->record.title = title.empty() ? "Terminal" : std::move(title);
    entry->record.cwd = std::move(cwd);
    entry->record.vendor = "terminal";
    entry->record.status = spawnPty ? "running" : "idle";
    entry->record.streamId = streamId;
    entry->record.lastSeq = 0;
    entry->record.createdAtMs = ts;
    entry->record.updatedAtMs = ts;
    entry->record.cols = std::max(2, cols);
    entry->record.rows = std::max(1, rows);
    entry->pty = std::move(pty);

    SessionRecord copy = entry->record;
    m_streamToSession[streamId] = id;
    m_sessions[id] = std::move(entry);
    persistSessionsLocked();
    return copy;
}

std::optional<SessionRecord> SessionRegistry::getSession(const std::string &sessionId) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_sessions.find(sessionId);
    if (it == m_sessions.end()) return std::nullopt;
    return it->second->record;
}

std::vector<SessionRecord> SessionRegistry::listSessions() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<SessionRecord> out;
    out.reserve(m_sessions.size());
    for (const auto &kv : m_sessions) {
        out.push_back(kv.second->record);
    }
    return out;
}

std::size_t SessionRegistry::sessionCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_sessions.size();
}

bool SessionRegistry::updateStatus(const std::string &sessionId, const std::string &status)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_sessions.find(sessionId);
    if (it == m_sessions.end()) return false;
    it->second->record.status = status;
    it->second->record.updatedAtMs = nowMs();
    persistSessionsLocked();
    return true;
}

bool SessionRegistry::stopSession(const std::string &sessionId)
{
    std::unique_ptr<castor::platform::WinConPtyRaw> ptyToStop;
    std::uint32_t pid = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_sessions.find(sessionId);
        if (it == m_sessions.end()) return false;
        it->second->record.status = "stopped";
        it->second->record.updatedAtMs = nowMs();
        if (it->second->pty) {
            pid = it->second->pty->processId();
            ptyToStop = std::move(it->second->pty);
        }
        persistSessionsLocked();
    }
    if (ptyToStop) {
        ptyToStop->stop();
        if (m_journal && pid != 0) m_journal->remove(pid);
    }
    appendEvent(sessionId, "session.status", {{"status", "stopped"}});
    return true;
}

bool SessionRegistry::killSession(const std::string &sessionId)
{
    std::unique_ptr<castor::platform::WinConPtyRaw> ptyToStop;
    std::uint32_t pid = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_sessions.find(sessionId);
        if (it == m_sessions.end()) return false;
        it->second->record.status = "killed";
        it->second->record.updatedAtMs = nowMs();
        if (it->second->pty) {
            pid = it->second->pty->processId();
            ptyToStop = std::move(it->second->pty);
        }
        persistSessionsLocked();
    }
    if (ptyToStop) {
        ptyToStop->stop();
        if (m_journal && pid != 0) m_journal->remove(pid);
    }
    appendEvent(sessionId, "session.status", {{"status", "killed"}});
    return true;
}

std::uint64_t SessionRegistry::appendEvent(const std::string &sessionId,
                                           std::string type,
                                           nlohmann::json payload)
{
    SessionEvent ev;
    std::vector<std::shared_ptr<Subscription>> liveTargets;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_sessions.find(sessionId);
        if (it == m_sessions.end()) return 0;

        SessionEntry &entry = *it->second;
        ev.sessionId = sessionId;
        ev.seq = ++entry.record.lastSeq;
        ev.type = std::move(type);
        ev.payload = std::move(payload);
        ev.timestampMs = nowMs();
        entry.record.updatedAtMs = ev.timestampMs;

        entry.events.push_back(ev);
        while (entry.events.size() > m_maxEventsPerSession) {
            entry.events.pop_front();
        }
        persistSessionsLocked();
        persistEventsLocked(entry);

        for (const auto &kv : m_subscriptions) {
            const auto &sub = kv.second;
            if (!sub->active || sub->sessionId != sessionId) continue;
            if (sub->replaying) {
                sub->pendingLive.push_back(ev);
            } else {
                sub->lastDeliveredSeq = ev.seq;
                liveTargets.push_back(sub);
            }
        }
    }

    for (const auto &sub : liveTargets) {
        if (sub->callback) {
            sub->callback(ev);
        }
    }
    return ev.seq;
}

std::vector<SessionEvent> SessionRegistry::replayEvents(const std::string &sessionId,
                                                        std::uint64_t afterSeq) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<SessionEvent> out;
    auto it = m_sessions.find(sessionId);
    if (it == m_sessions.end()) return out;
    for (const auto &ev : it->second->events) {
        if (ev.seq > afterSeq) {
            out.push_back(ev);
        }
    }
    return out;
}

std::uint64_t SessionRegistry::subscribe(const std::string &sessionId,
                                         std::uint64_t afterSeq,
                                         std::uint64_t ownerTag,
                                         EventCallback callback)
{
    std::shared_ptr<Subscription> sub;
    std::vector<SessionEvent> replay;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_sessions.find(sessionId);
        if (it == m_sessions.end()) {
            return 0;
        }
        for (const auto &ev : it->second->events) {
            if (ev.seq > afterSeq) {
                replay.push_back(ev);
            }
        }
        sub = std::make_shared<Subscription>();
        sub->id = m_nextSubId++;
        sub->ownerTag = ownerTag;
        sub->sessionId = sessionId;
        sub->callback = std::move(callback);
        sub->active = true;
        sub->replaying = true;
        sub->lastDeliveredSeq = afterSeq;
        m_subscriptions[sub->id] = sub;
    }

    // Deliver snapshot followed by any buffered live events without holding m_mutex,
    // ensuring strict monotonic seq order with zero gaps or duplicates.
    std::vector<SessionEvent> batch = std::move(replay);
    while (true) {
        for (const auto &ev : batch) {
            bool shouldSend = false;
            EventCallback cb;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (!sub->active) {
                    return sub->id;
                }
                if (ev.seq > sub->lastDeliveredSeq) {
                    sub->lastDeliveredSeq = ev.seq;
                    shouldSend = true;
                    cb = sub->callback;
                }
            }
            if (shouldSend && cb) {
                cb(ev);
            }
        }

        batch.clear();
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!sub->active || sub->pendingLive.empty()) {
                sub->replaying = false;
                break;
            }
            while (!sub->pendingLive.empty()) {
                batch.push_back(std::move(sub->pendingLive.front()));
                sub->pendingLive.pop_front();
            }
        }
    }

    return sub->id;
}

void SessionRegistry::unsubscribe(std::uint64_t subscriptionId)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_subscriptions.find(subscriptionId);
    if (it != m_subscriptions.end()) {
        it->second->active = false;
        m_subscriptions.erase(it);
    }
}

void SessionRegistry::unsubscribeAllForOwner(std::uint64_t ownerTag)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto it = m_subscriptions.begin(); it != m_subscriptions.end();) {
        if (it->second->ownerTag == ownerTag) {
            it->second->active = false;
            it = m_subscriptions.erase(it);
        } else {
            ++it;
        }
    }
}

void SessionRegistry::registerTerminalSink(std::uint32_t streamId,
                                           std::uint64_t ownerTag,
                                           TerminalOutputCallback callback,
                                           std::size_t initialCreditBytes)
{
    if (streamId == 0) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    auto &sinks = m_terminalSinks[streamId];
    for (auto &s : sinks) {
        if (s->ownerTag == ownerTag) {
            s->callback = std::move(callback);
            s->creditBytes = std::max<std::size_t>(s->creditBytes, initialCreditBytes);
            return;
        }
    }
    auto sink = std::make_shared<TerminalSink>();
    sink->ownerTag = ownerTag;
    sink->streamId = streamId;
    sink->callback = std::move(callback);
    sink->creditBytes = initialCreditBytes;
    sinks.push_back(std::move(sink));
}

void SessionRegistry::unregisterTerminalSink(std::uint32_t streamId, std::uint64_t ownerTag)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_terminalSinks.find(streamId);
    if (it == m_terminalSinks.end()) return;
    auto &vec = it->second;
    vec.erase(std::remove_if(vec.begin(), vec.end(), [ownerTag](const std::shared_ptr<TerminalSink> &s) {
        return s->ownerTag == ownerTag;
    }), vec.end());
    if (vec.empty()) {
        m_terminalSinks.erase(it);
    }
}

void SessionRegistry::unregisterTerminalSinksForOwner(std::uint64_t ownerTag)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto it = m_terminalSinks.begin(); it != m_terminalSinks.end();) {
        auto &vec = it->second;
        vec.erase(std::remove_if(vec.begin(), vec.end(), [ownerTag](const std::shared_ptr<TerminalSink> &s) {
            return s->ownerTag == ownerTag;
        }), vec.end());
        if (vec.empty()) {
            it = m_terminalSinks.erase(it);
        } else {
            ++it;
        }
    }
}

void SessionRegistry::grantFlowCredit(std::uint32_t streamId, std::uint64_t ownerTag, std::size_t bytes)
{
    if (streamId == 0 || bytes == 0) return;
    std::vector<std::uint8_t> flushBuf;
    TerminalOutputCallback cb;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_terminalSinks.find(streamId);
        if (it == m_terminalSinks.end()) return;
        for (auto &sink : it->second) {
            if (sink->ownerTag != ownerTag) continue;
            const std::size_t maxCredit = 16u * 1024u * 1024u;
            sink->creditBytes = std::min(maxCredit, sink->creditBytes + bytes);
            if (!sink->pendingBytes.empty() && sink->creditBytes > 0) {
                const std::size_t take = std::min(sink->pendingBytes.size(), sink->creditBytes);
                flushBuf.assign(sink->pendingBytes.begin(),
                                sink->pendingBytes.begin() + static_cast<std::ptrdiff_t>(take));
                sink->pendingBytes.erase(sink->pendingBytes.begin(),
                                         sink->pendingBytes.begin() + static_cast<std::ptrdiff_t>(take));
                sink->creditBytes -= take;
                cb = sink->callback;
            }
            break;
        }
    }
    if (cb && !flushBuf.empty()) {
        cb(streamId, flushBuf.data(), flushBuf.size());
    }
}

void SessionRegistry::pushTerminalOutput(std::uint32_t streamId, const std::uint8_t *data, std::size_t len)
{
    if (streamId == 0 || !data || len == 0) return;
    struct Dispatch {
        TerminalOutputCallback cb;
        std::vector<std::uint8_t> bytes;
    };
    std::vector<Dispatch> dispatches;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_terminalSinks.find(streamId);
        if (it == m_terminalSinks.end()) return;
        for (auto &sink : it->second) {
            std::size_t sendLen = 0;
            if (sink->pendingBytes.empty() && sink->creditBytes > 0) {
                sendLen = std::min(len, sink->creditBytes);
                sink->creditBytes -= sendLen;
                dispatches.push_back(Dispatch{
                    sink->callback,
                    std::vector<std::uint8_t>(data, data + sendLen),
                });
            }
            if (sendLen < len) {
                const std::size_t rem = len - sendLen;
                sink->pendingBytes.insert(sink->pendingBytes.end(), data + sendLen, data + len);
                if (sink->pendingBytes.size() > kMaxTerminalPendingBytes) {
                    const std::size_t drop = sink->pendingBytes.size() - kMaxTerminalPendingBytes;
                    sink->pendingBytes.erase(sink->pendingBytes.begin(),
                                             sink->pendingBytes.begin() + static_cast<std::ptrdiff_t>(drop));
                }
                (void)rem;
            }
        }
    }
    for (const auto &d : dispatches) {
        if (d.cb && !d.bytes.empty()) {
            d.cb(streamId, d.bytes.data(), d.bytes.size());
        }
    }
}

std::size_t SessionRegistry::writeTerminalInput(std::uint32_t streamId, const std::uint8_t *data, std::size_t len)
{
    if (streamId == 0 || !data || len == 0) return 0;
    std::lock_guard<std::mutex> lock(m_mutex);
    auto mapIt = m_streamToSession.find(streamId);
    if (mapIt == m_streamToSession.end()) return 0;
    auto sessIt = m_sessions.find(mapIt->second);
    if (sessIt == m_sessions.end() || !sessIt->second->pty) return 0;
    return sessIt->second->pty->write(data, len);
}

bool SessionRegistry::resizeTerminal(std::uint32_t streamId, int cols, int rows)
{
    if (streamId == 0) return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    auto mapIt = m_streamToSession.find(streamId);
    if (mapIt == m_streamToSession.end()) return false;
    auto sessIt = m_sessions.find(mapIt->second);
    if (sessIt == m_sessions.end()) return false;
    sessIt->second->record.cols = std::max(2, cols);
    sessIt->second->record.rows = std::max(1, rows);
    sessIt->second->record.updatedAtMs = nowMs();
    if (sessIt->second->pty) {
        sessIt->second->pty->resize(sessIt->second->record.cols, sessIt->second->record.rows);
    }
    persistSessionsLocked();
    return true;
}

std::optional<std::uint32_t> SessionRegistry::streamIdForSession(const std::string &sessionId) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_sessions.find(sessionId);
    if (it == m_sessions.end() || it->second->record.streamId == 0) return std::nullopt;
    return it->second->record.streamId;
}

} // namespace castor::runtime
