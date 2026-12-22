#include "core/json/session_domain_docs.h"
#include "core/storage/session_db.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

int g_failures = 0;

void expect(bool cond, const char *what, int line)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL test_session_db.cpp:%d: %s\n", line, what);
        ++g_failures;
    }
}

#define EXPECT(cond) expect(static_cast<bool>(cond), #cond, __LINE__)

namespace fs = std::filesystem;
using castor::session_domain::JournalItemDoc;
using castor::session_domain::NoticeRecordDoc;
using castor::session_domain::ProviderHandleDoc;
using castor::session_domain::SessionRecordDoc;
using castor::session_domain::ToolCallRecordDoc;
using castor::storage::JournalEventRow;
using castor::storage::SessionDb;

fs::path scratchRoot()
{
    return fs::temp_directory_path() / "castor_session_db_tests";
}

SessionRecordDoc makeCodexRecord(const std::string &id, const std::string &projectId, const std::string &workspaceId)
{
    SessionRecordDoc rec;
    rec.schemaVersion = 1;
    rec.sessionId = id;
    rec.projectId = projectId;
    rec.workspaceId = workspaceId;
    rec.launchDirectory = "D:/work/castor";
    rec.provider = "codex";
    rec.model = "gpt-5.3-codex";
    rec.effort = "high";
    rec.permissionMode = "workspace-write";
    rec.title = "Refactor storage layer";
    rec.titleSource = "prompt";
    rec.status = "idle";
    rec.createdAtMs = 1700000000000;
    rec.updatedAtMs = 1700000100000;

    ProviderHandleDoc handle;
    handle.provider = "codex";
    handle.transport = "codex-app-server";
    handle.threadId = "thr_" + id;
    handle.boundAtMs = rec.createdAtMs;
    rec.providerHandleChain.push_back(handle);
    return rec;
}

bool sameSession(const SessionRecordDoc &a, const SessionRecordDoc &b)
{
    return a.schemaVersion == b.schemaVersion && a.sessionId == b.sessionId && a.projectId == b.projectId
        && a.workspaceId == b.workspaceId && a.launchDirectory == b.launchDirectory && a.provider == b.provider
        && a.model == b.model && a.effort == b.effort && a.permissionMode == b.permissionMode
        && a.title == b.title && a.titleSource == b.titleSource && a.status == b.status
        && a.createdAtMs == b.createdAtMs && a.updatedAtMs == b.updatedAtMs
        && a.providerHandleChain.size() == b.providerHandleChain.size()
        && std::equal(a.providerHandleChain.begin(), a.providerHandleChain.end(), b.providerHandleChain.begin(),
            [](const ProviderHandleDoc &x, const ProviderHandleDoc &y) {
                return x.provider == y.provider && x.transport == y.transport && x.agent == y.agent
                    && x.threadId == y.threadId && x.sessionId == y.sessionId && x.leafUuid == y.leafUuid
                    && x.nativeId == y.nativeId && x.resumeCursor == y.resumeCursor
                    && x.boundAtMs == y.boundAtMs;
            });
}

bool containsSession(const std::vector<SessionRecordDoc> &list, const std::string &sessionId)
{
    return std::any_of(list.begin(), list.end(),
        [&](const SessionRecordDoc &s) { return s.sessionId == sessionId; });
}

void testSessionRecordRoundTrip()
{
    const fs::path dir = scratchRoot() / "records";
    std::error_code ec;
    fs::remove_all(dir, ec);

    SessionDb db;
    std::string err;
    EXPECT(db.open(dir / "session-domain.db", &err));
    EXPECT(db.isOpen());

    const SessionRecordDoc rec = makeCodexRecord("sess-1", "proj-a", "ws-1");
    EXPECT(db.upsertSession(rec));

    SessionRecordDoc loaded;
    EXPECT(db.loadSession("sess-1", loaded));
    EXPECT(sameSession(loaded, rec));
    EXPECT(loaded.providerHandleChain.size() == 1);
    EXPECT(loaded.providerHandleChain[0].resumeToken() == "thr_sess-1");

    const auto allProjA = db.listSessions("proj-a");
    EXPECT(allProjA.size() == 1 && containsSession(allProjA, "sess-1"));
    EXPECT(db.listSessions("proj-b").empty());
    const auto allWs1 = db.listSessions("", "ws-1");
    EXPECT(allWs1.size() == 1 && containsSession(allWs1, "sess-1"));
    EXPECT(db.listSessions("proj-a", "ws-1").size() == 1);
    EXPECT(db.listSessions("proj-a", "ws-other").empty());

    const SessionRecordDoc rec2 = makeCodexRecord("sess-2", "proj-a", "ws-2");
    EXPECT(db.upsertSession(rec2));
    EXPECT(db.listSessions("proj-a").size() == 2);
    const auto limited = db.listSessions("proj-a", "", 1);
    EXPECT(limited.size() == 1);

    const auto byNative = db.findByNativeId("thr_sess-1");
    EXPECT(byNative.has_value() && byNative->sessionId == "sess-1");
    EXPECT(!db.findByNativeId("thr_missing").has_value());

    SessionDb badDb;
    std::string badErr;
    EXPECT(!badDb.open("", &badErr));
    EXPECT(!badErr.empty());
    EXPECT(!badDb.isOpen());

    // Reopen: WAL-persisted rows and the denormalized tail token survive.
    db.close();
    EXPECT(!db.isOpen());
    SessionDb reopened;
    EXPECT(reopened.open(dir / "session-domain.db", &err));
    SessionRecordDoc restored;
    EXPECT(reopened.loadSession("sess-1", restored));
    EXPECT(sameSession(restored, rec));
    EXPECT(reopened.findByNativeId("thr_sess-1").has_value());
}

void testProviderHandleChain()
{
    const fs::path dir = scratchRoot() / "handles";
    std::error_code ec;
    fs::remove_all(dir, ec);

    SessionDb db;
    std::string err;
    EXPECT(db.open(dir / "session-domain.db", &err));

    EXPECT(db.upsertSession(makeCodexRecord("sess-chain", "proj-c", "ws-c")));

    ProviderHandleDoc claude;
    claude.provider = "claude";
    claude.transport = "claude-stream-json";
    claude.sessionId = "cc-uuid-1234";
    claude.leafUuid = "leaf-uuid-abcd";
    EXPECT(db.appendProviderHandle("sess-chain", claude));

    SessionRecordDoc afterClaude;
    EXPECT(db.loadSession("sess-chain", afterClaude));
    EXPECT(afterClaude.provider == "claude");
    EXPECT(afterClaude.providerHandleChain.size() == 2);

    const auto claudeLatest = db.latestResumeHandle("sess-chain");
    EXPECT(claudeLatest.has_value() && claudeLatest->resumeToken() == "cc-uuid-1234");
    EXPECT(claudeLatest->leafUuid == "leaf-uuid-abcd");
    const auto preferClaude = db.latestResumeHandle("sess-chain", "claude");
    EXPECT(preferClaude.has_value() && preferClaude->resumeToken() == "cc-uuid-1234");
    const auto preferCodex = db.latestResumeHandle("sess-chain", "codex");
    EXPECT(preferCodex.has_value() && preferCodex->resumeToken() == "thr_sess-chain");

    ProviderHandleDoc acp;
    acp.provider = "acp";
    acp.transport = "acp";
    acp.agent = "opencode";
    acp.nativeId = "acp-native-9";
    acp.resumeCursor = "cursor-9";
    EXPECT(db.appendProviderHandle("sess-chain", acp));

    SessionRecordDoc afterAcp;
    EXPECT(db.loadSession("sess-chain", afterAcp));
    EXPECT(afterAcp.provider == "acp");
    EXPECT(afterAcp.providerHandleChain.size() == 3);

    const auto acpLatest = db.latestResumeHandle("sess-chain");
    EXPECT(acpLatest.has_value() && acpLatest->resumeToken() == "acp-native-9");
    EXPECT(acpLatest->agent == "opencode" && acpLatest->resumeCursor == "cursor-9");

    const auto byNative = db.findByNativeId("acp-native-9");
    EXPECT(byNative.has_value() && byNative->sessionId == "sess-chain");
    EXPECT(!db.findByNativeId("thr_sess-chain").has_value());
    EXPECT(db.latestResumeHandle("sess-chain", "claude").has_value());
    EXPECT(!db.latestResumeHandle("sess-chain", "antigravity").has_value());

    // Identical tail binding deduplicates: chain stays at 3 entries.
    EXPECT(db.appendProviderHandle("sess-chain", acp));
    SessionRecordDoc deduped;
    EXPECT(db.loadSession("sess-chain", deduped));
    EXPECT(deduped.providerHandleChain.size() == 3);
    EXPECT(deduped.providerHandleChain.back().resumeToken() == "acp-native-9");

    ProviderHandleDoc empty;
    empty.provider = "codex";
    EXPECT(!db.appendProviderHandle("sess-chain", empty));
    EXPECT(!db.appendProviderHandle("sess-missing", claude));
    EXPECT(!db.latestResumeHandle("sess-missing").has_value());
}

JournalItemDoc makeRichJournalItem(const std::string &sessionId, const std::string &itemId, std::int64_t ordinal)
{
    JournalItemDoc item;
    item.sessionId = sessionId;
    item.itemId = itemId;
    item.ordinal = ordinal;
    item.revision = 1;
    item.kind = "turn.assistant";
    item.role = "assistant";
    item.provider = "claude";
    item.model = "claude-sonnet-5-5";
    item.text = "## 计划\n\n1. **重写** `storage` 层\n2. 保持 \"引号\" 与 \\ 反斜杠\n\nDone.";
    item.reasoning = "先读 session_store.cpp 再动手，注意 WAL 模式下的崩溃恢复语义。";
    item.traceIcon = "terminal";
    item.traceText = "$ xmake build castor_core";
    item.traceDuration = "12.3 s";
    item.durationMs = 12345;
    item.inputTokens = 1000;
    item.outputTokens = 250;
    item.cachedInputTokens = 800;
    item.contextWindow = 272000;
    item.createdAtMs = 1700000200000;
    item.updatedAtMs = 1700000212345;

    ToolCallRecordDoc running;
    running.id = "call-1";
    running.kind = "command";
    running.title = "Run tests";
    running.detail = "xmake test";
    running.status = "running";
    item.toolCalls.push_back(running);

    ToolCallRecordDoc completed;
    completed.id = "call-2";
    completed.kind = "search";
    completed.title = "Find WAL usages";
    completed.detail = "grep journal_mode";
    completed.output = "session_db.cpp:1 match";
    completed.status = "completed";
    completed.durationText = "1.2 s";
    completed.exitCode = 0;
    item.toolCalls.push_back(completed);

    ToolCallRecordDoc failed;
    failed.id = "call-3";
    failed.kind = "mcp";
    failed.title = "Query tickets";
    failed.output = "connection refused";
    failed.status = "failed";
    failed.durationText = "300 ms";
    failed.exitCode = 1;
    item.toolCalls.push_back(failed);

    NoticeRecordDoc warn;
    warn.severity = "warning";
    warn.text = "provider rate limited";
    warn.willRetry = true;
    item.notices.push_back(warn);

    NoticeRecordDoc info;
    info.severity = "info";
    info.text = "context compacted";
    item.notices.push_back(info);
    return item;
}

void expectSameRichItem(const JournalItemDoc &got, const JournalItemDoc &want)
{
    EXPECT(got.sessionId == want.sessionId && got.itemId == want.itemId && got.ordinal == want.ordinal);
    EXPECT(got.kind == want.kind && got.role == want.role && got.provider == want.provider);
    EXPECT(got.model == want.model);
    EXPECT(got.text == want.text);
    EXPECT(got.reasoning == want.reasoning);
    EXPECT(got.traceIcon == want.traceIcon && got.traceText == want.traceText);
    EXPECT(got.traceDuration == want.traceDuration && got.durationMs == want.durationMs);
    EXPECT(got.inputTokens == want.inputTokens && got.outputTokens == want.outputTokens);
    EXPECT(got.cachedInputTokens == want.cachedInputTokens && got.contextWindow == want.contextWindow);
    EXPECT(got.toolCalls.size() == want.toolCalls.size());
    EXPECT(got.notices.size() == want.notices.size());
    for (std::size_t i = 0; i < want.toolCalls.size(); ++i) {
        const ToolCallRecordDoc &g = got.toolCalls[i];
        const ToolCallRecordDoc &w = want.toolCalls[i];
        EXPECT(g.id == w.id && g.kind == w.kind && g.title == w.title && g.detail == w.detail);
        EXPECT(g.output == w.output && g.status == w.status && g.durationText == w.durationText);
        EXPECT(g.exitCode.has_value() == w.exitCode.has_value());
        EXPECT(!w.exitCode.has_value() || g.exitCode == w.exitCode);
    }
    for (std::size_t i = 0; i < want.notices.size(); ++i) {
        EXPECT(got.notices[i].severity == want.notices[i].severity);
        EXPECT(got.notices[i].text == want.notices[i].text);
        EXPECT(got.notices[i].willRetry == want.notices[i].willRetry);
    }
}

void testJournalRoundTripAndReopen()
{
    const fs::path dir = scratchRoot() / "journal";
    std::error_code ec;
    fs::remove_all(dir, ec);

    SessionDb db;
    std::string err;
    EXPECT(db.open(dir / "session-domain.db", &err));

    SessionRecordDoc rec = makeCodexRecord("sess-j", "proj-j", "ws-j");
    rec.provider = "claude";
    EXPECT(db.upsertSession(rec));

    const JournalItemDoc rich = makeRichJournalItem("sess-j", "it-20", 20);
    const JournalItemDoc userTurn = [] {
        JournalItemDoc item;
        item.sessionId = "sess-j";
        item.itemId = "it-10";
        item.ordinal = 10;
        item.kind = "turn.user";
        item.role = "user";
        item.provider = "claude";
        item.text = "第一行\n第二行 with \"quotes\" and \\backslash";
        item.createdAtMs = 1700000190000;
        item.updatedAtMs = 1700000190000;
        return item;
    }();
    const JournalItemDoc switchItem = [] {
        JournalItemDoc item;
        item.sessionId = "sess-j";
        item.itemId = "it-30";
        item.ordinal = 30;
        item.kind = "provider.switch";
        item.role = "system";
        item.provider = "codex";
        item.model = "gpt-5.3-codex";
        item.text = "switched provider to codex";
        return item;
    }();

    // Out-of-order upserts still reload in ordinal order.
    EXPECT(db.upsertJournalItem(rich));
    EXPECT(db.upsertJournalItem(userTurn));
    EXPECT(db.upsertJournalItem(switchItem));

    const auto items = db.loadJournalItems("sess-j");
    EXPECT(items.size() == 3);
    EXPECT(items[0].itemId == "it-10" && items[1].itemId == "it-20" && items[2].itemId == "it-30");
    expectSameRichItem(items[1], rich);

    // Re-upsert bumps the stored revision and refreshes the session timestamp.
    EXPECT(db.upsertJournalItem(rich));
    const auto afterRewrite = db.loadJournalItems("sess-j");
    EXPECT(afterRewrite.size() == 3);
    const auto rewritten = std::find_if(afterRewrite.begin(), afterRewrite.end(),
        [](const JournalItemDoc &it) { return it.itemId == "it-20"; });
    EXPECT(rewritten != afterRewrite.end() && rewritten->revision == 2);
    SessionRecordDoc bumped;
    EXPECT(db.loadSession("sess-j", bumped));
    EXPECT(bumped.updatedAtMs >= rich.updatedAtMs);

    // Append-only audit log: monotonic seq + replay from a watermark.
    EXPECT(db.appendJournalEvent("sess-j", "turn.appended", R"({"itemId":"it-10"})") == 1);
    EXPECT(db.appendJournalEvent("sess-j", "turn.appended", R"({"itemId":"it-20"})") == 2);
    EXPECT(db.appendJournalEvent("sess-j", "provider.switch", R"({"provider":"codex"})") == 3);
    EXPECT(db.appendJournalEvent("sess-missing", "turn.appended", "{}") == 0);

    const auto replay = db.loadJournalEventsSince("sess-j", 1);
    EXPECT(replay.size() == 2);
    EXPECT(replay[0].seq == 2 && replay[1].seq == 3);
    EXPECT(replay[0].eventKind == "turn.appended");
    const auto firstTwo = db.loadJournalEventsSince("sess-j", 0, 2);
    EXPECT(firstTwo.size() == 2 && firstTwo[0].seq == 1 && firstTwo[1].seq == 2);
    EXPECT(firstTwo[0].payloadJson == R"({"itemId":"it-10"})");

    // Close and reopen: the full journal restores losslessly.
    db.close();
    SessionDb reopened;
    EXPECT(reopened.open(dir / "session-domain.db", &err));
    const auto restoredItems = reopened.loadJournalItems("sess-j");
    EXPECT(restoredItems.size() == 3);
    const auto restoredRich = std::find_if(restoredItems.begin(), restoredItems.end(),
        [](const JournalItemDoc &it) { return it.itemId == "it-20"; });
    EXPECT(restoredRich != restoredItems.end());
    expectSameRichItem(*restoredRich, rich);
    SessionRecordDoc restoredSession;
    EXPECT(reopened.loadSession("sess-j", restoredSession));
    const auto restoredEvents = reopened.loadJournalEventsSince("sess-j", 0);
    EXPECT(restoredEvents.size() == 3);
}

void testDeleteCascade()
{
    const fs::path dir = scratchRoot() / "cascade";
    std::error_code ec;
    fs::remove_all(dir, ec);

    SessionDb db;
    std::string err;
    EXPECT(db.open(dir / "session-domain.db", &err));

    for (const auto &[id, ws] : {std::pair<std::string, std::string>{"sess-del-1", "ws-a"},
             std::pair<std::string, std::string>{"sess-del-2", "ws-a"},
             std::pair<std::string, std::string>{"sess-keep", "ws-b"}}) {
        SessionRecordDoc rec = makeCodexRecord(id, "proj-del", ws);
        EXPECT(db.upsertSession(rec));
        JournalItemDoc item;
        item.sessionId = id;
        item.itemId = id + "-it-1";
        item.ordinal = 1;
        item.kind = "turn.user";
        item.role = "user";
        item.text = "hello " + id;
        EXPECT(db.upsertJournalItem(item));
        EXPECT(db.appendJournalEvent(id, "turn.appended", "{}") == 1);
    }

    EXPECT(db.deleteSession("sess-del-1"));
    SessionRecordDoc gone;
    EXPECT(!db.loadSession("sess-del-1", gone));
    EXPECT(db.loadJournalItems("sess-del-1").empty());
    EXPECT(db.loadJournalEventsSince("sess-del-1", 0).empty());
    EXPECT(!db.deleteSession("sess-del-1"));
    EXPECT(db.listSessions("proj-del").size() == 2);

    EXPECT(db.deleteWorkspaceSessions("ws-a"));
    EXPECT(!db.loadSession("sess-del-2", gone));
    EXPECT(db.loadJournalItems("sess-del-2").empty());
    EXPECT(!db.deleteWorkspaceSessions("ws-a"));

    SessionRecordDoc keep;
    EXPECT(db.loadSession("sess-keep", keep));
    EXPECT(db.loadJournalItems("sess-keep").size() == 1);
    EXPECT(db.loadJournalEventsSince("sess-keep", 0).size() == 1);
}

bool writeFile(const fs::path &path, const std::string &content)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        return false;
    }
    out << content;
    return static_cast<bool>(out);
}

void testLegacyJsonlImport()
{
    const fs::path dir = scratchRoot() / "import";
    std::error_code ec;
    fs::remove_all(dir, ec);
    const fs::path legacyDir = dir / "sessions";

    const std::string alpha = "{\"version\":1,\"sessionId\":\"legacy-alpha\",\"seq\":1,"
        "\"ts\":\"2025-11-03T09:15:02.500Z\",\"kind\":\"session.created\","
        "\"projectPath\":\"D:/work/demo\",\"provider\":\"codex\",\"threadId\":\"thr_legacy\"}\n"
        "{\"version\":1,\"sessionId\":\"legacy-alpha\",\"seq\":2,\"ts\":\"2025-11-03T09:15:10.000Z\","
        "\"kind\":\"turn.user\",\"role\":\"user\",\"text\":\"帮我重构 storage 层\"}\n"
        "{\"version\":1,\"sessionId\":\"legacy-alpha\",\"seq\":3,\"ts\":\"2025-11-03T09:15:20.000Z\","
        "\"kind\":\"turn.assistant.delta\",\"role\":\"assistant\",\"text\":\"好的，我先读\"}\n"
        "{\"version\":1,\"sessionId\":\"legacy-alpha\",\"seq\":4,\"ts\":\"2025-11-03T09:16:00.000Z\","
        "\"kind\":\"turn.assistant.completed\",\"role\":\"assistant\",\"text\":\"完成 **重构**\"}\n"
        "{\"version\":1,\"sessionId\":\"legacy-alpha\",\"seq\":5,\"ts\":\"2025-11-03T09:16:30.000Z\","
        "\"kind\":\"tool.started\",\"role\":\"tool\",\"toolName\":\"shell\",\"codeTitle\":\"Run xmake\"}\n"
        "{\"version\":1,\"sessionId\":\"legacy-alpha\",\"seq\":6,\"ts\":\"2025-11-03T09:17:00.000Z\","
        "\"kind\":\"tool.completed\",\"role\":\"tool\",\"toolName\":\"shell\",\"codeTitle\":\"Run xmake\","
        "\"codeBody\":\"[2/2] passed\",\"durationMs\":1200}\n"
        "{\"version\":1,\"sessionId\":\"legacy-alpha\",\"seq\":7,\"ts\":\"2025-11-03T09:18:00.000Z\","
        "\"kind\":\"turn.error\",\"role\":\"system\",\"text\":\"driver crashed\"}\n"
        "{\"version\":1,\"sessionId\":\"legacy-alpha\",\"seq\":8,\"ts\":\"2025-11-03T09:19:00.000Z\","
        "\"kind\":\"session.event\",\"role\":\"system\",\"text\":\"hibernated\"}\n";
    EXPECT(writeFile(legacyDir / "legacy-alpha.jsonl", alpha));

    const std::string beta = "{\"version\":1,\"sessionId\":\"legacy-beta\",\"seq\":1,"
        "\"ts\":\"2025-11-04T10:00:00.000Z\",\"kind\":\"session.created\",\"provider\":\"codex\","
        "\"threadId\":\"thr_beta\"}\n"
        "{\"version\":1,\"sessionId\":\"legacy-beta\",\"seq\":2,\"ts\":\"2025-11-04T10:01:00.000Z\","
        "\"kind\":\"turn.user\",\"role\":\"user\",\"text\":\"second transcript\",\"threadId\":\"thr_beta\"}\n";
    EXPECT(writeFile(legacyDir / "legacy-beta.jsonl", beta));
    EXPECT(writeFile(legacyDir / "broken.jsonl", "not json at all\nstill not json\n"));

    SessionDb db;
    std::string err;
    EXPECT(db.open(dir / "session-domain.db", &err));
    EXPECT(db.importLegacyJsonlDir(dir / "does-not-exist") == 0);

    EXPECT(db.importLegacyJsonlDir(legacyDir) == 2);

    SessionRecordDoc alphaRec;
    EXPECT(db.loadSession("legacy-alpha", alphaRec));
    EXPECT(alphaRec.provider == "codex");
    EXPECT(alphaRec.titleSource == "imported");
    EXPECT(alphaRec.title == "帮我重构 storage 层");
    EXPECT(alphaRec.launchDirectory == "D:/work/demo");
    EXPECT(alphaRec.projectId == "D:/work/demo");
    EXPECT(alphaRec.status == "idle");
    EXPECT(alphaRec.providerHandleChain.size() == 1);
    EXPECT(alphaRec.providerHandleChain[0].threadId == "thr_legacy");
    EXPECT(alphaRec.providerHandleChain[0].transport == "codex-app-server");
    EXPECT(alphaRec.createdAtMs > 0 && alphaRec.updatedAtMs > alphaRec.createdAtMs);
    EXPECT(db.findByNativeId("thr_beta").has_value());

    const auto alphaItems = db.loadJournalItems("legacy-alpha");
    EXPECT(alphaItems.size() == 8);
    EXPECT(alphaItems[0].kind == "system.notice" && alphaItems[0].notices.size() == 1
        && alphaItems[0].notices[0].severity == "info");
    EXPECT(alphaItems[1].kind == "turn.user" && alphaItems[1].role == "user");
    EXPECT(alphaItems[1].text == "帮我重构 storage 层");
    EXPECT(alphaItems[2].kind == "turn.assistant" && alphaItems[2].text == "好的，我先读");
    EXPECT(alphaItems[3].kind == "turn.assistant" && alphaItems[3].text == "完成 **重构**");
    EXPECT(alphaItems[4].toolCalls.size() == 1 && alphaItems[4].toolCalls[0].status == "running");
    EXPECT(alphaItems[4].toolCalls[0].title == "Run xmake");
    EXPECT(alphaItems[5].toolCalls.size() == 1 && alphaItems[5].toolCalls[0].status == "completed");
    EXPECT(alphaItems[5].toolCalls[0].detail == "[2/2] passed");
    EXPECT(alphaItems[5].toolCalls[0].durationText == "1200 ms");
    EXPECT(alphaItems[6].kind == "turn.error" && alphaItems[6].notices.size() == 1
        && alphaItems[6].notices[0].severity == "error" && alphaItems[6].notices[0].text == "driver crashed");
    EXPECT(alphaItems[7].kind == "system.notice" && alphaItems[7].text == "hibernated");
    for (std::size_t i = 0; i < alphaItems.size(); ++i) {
        EXPECT(alphaItems[i].ordinal == static_cast<std::int64_t>(i + 1));
    }

    const auto betaItems = db.loadJournalItems("legacy-beta");
    EXPECT(betaItems.size() == 2);
    SessionRecordDoc betaRec;
    EXPECT(db.loadSession("legacy-beta", betaRec));
    EXPECT(betaRec.providerHandleChain.size() == 1);
    EXPECT(!db.loadSession("broken", alphaRec));

    // Re-import is a no-op: existing sessions are never re-processed.
    const auto before = db.loadJournalItems("legacy-alpha");
    EXPECT(db.importLegacyJsonlDir(legacyDir) == 0);
    const auto after = db.loadJournalItems("legacy-alpha");
    EXPECT(after.size() == before.size());
    EXPECT(after.size() == 8 && after[1].text == before[1].text && after[5].toolCalls.size() == 1);
    EXPECT(db.listSessions().size() == 2);
}

} // namespace

void runSessionDbTests()
{
    testSessionRecordRoundTrip();
    testProviderHandleChain();
    testJournalRoundTripAndReopen();
    testDeleteCascade();
    testLegacyJsonlImport();

    std::error_code ec;
    fs::remove_all(scratchRoot(), ec);

    // The entry point is void, so failures surface through the process exit
    // code after every subtest has run.
    if (g_failures > 0) {
        std::fprintf(stderr, "FAIL session_db suite (%d assertions failed)\n", g_failures);
        std::exit(1);
    }
    std::fprintf(stdout,
        "PASS session_db suite (records + handle chain + journal + cascade + legacy import)\n");
}
