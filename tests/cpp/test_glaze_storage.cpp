#include "core/json/agent_wire.h"
#include "core/json/runtime_docs.h"
#include "core/json/storage_docs.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#define GLZ_CHECK(cond)                                                          \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                            \
        }                                                                        \
    } while (0)

namespace {

bool schemaKeysMatch(const std::string &glazeSchemaText,
                     const std::filesystem::path &schemaPath,
                     const char *label)
{
    const auto glzDoc = nlohmann::json::parse(glazeSchemaText, nullptr, false);
    if (glzDoc.is_discarded() || !glzDoc.is_object()) {
        std::fprintf(stderr, "FAIL %s: invalid Glaze schema JSON\n", label);
        return false;
    }
    if (!std::filesystem::exists(schemaPath)) {
        std::fprintf(stderr, "FAIL %s: missing schema file %s\n", label, schemaPath.string().c_str());
        return false;
    }
    std::ifstream in(schemaPath, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    const auto canonical = nlohmann::json::parse(ss.str(), nullptr, false);
    if (canonical.is_discarded() || !canonical.is_object()) {
        std::fprintf(stderr, "FAIL %s: invalid canonical schema JSON\n", label);
        return false;
    }

    const auto &canonProps = canonical.at("properties");
    const auto &glzProps = glzDoc.at("properties");
    if (canonProps.size() != glzProps.size()) {
        std::fprintf(stderr, "FAIL %s: property count mismatch (canonical=%zu glaze=%zu)\n",
                     label, canonProps.size(), glzProps.size());
        return false;
    }
    for (auto it = canonProps.begin(); it != canonProps.end(); ++it) {
        if (!glzProps.contains(it.key())) {
            std::fprintf(stderr, "FAIL %s: Glaze schema missing property '%s'\n",
                         label, it.key().c_str());
            return false;
        }
    }
    return true;
}

std::filesystem::path findRepoSchemaDir()
{
    std::filesystem::path cur = std::filesystem::current_path();
    for (int i = 0; i < 6; ++i) {
        if (std::filesystem::exists(cur / "schema" / "projects.schema.json")) {
            return cur / "schema";
        }
        if (!cur.has_parent_path()) break;
        cur = cur.parent_path();
    }
    return std::filesystem::path("schema");
}

int testStorageCodecs()
{
    // 1. projects.json round-trip + skip_null_members check.
    castor::json::ProjectRegistryDoc reg;
    reg.version = 1;
    reg.activeProjectId = "proj_01";
    reg.activeSessionId = "sess_01";
    reg.nextSessionNum = 3;
    castor::json::ProjectDoc proj;
    proj.id = "proj_01";
    proj.name = "Castor";
    proj.path = "/workspace/castor";
    proj.badgeLetter = "C";
    proj.colorIndex = 2;
    proj.branch = "main";
    proj.worktrees = std::vector<std::string>{"main", "feat/json"};
    castor::json::ProjectSessionDoc s1;
    s1.id = "sess_01";
    s1.title = "Glaze codec";
    s1.provider = "codex";
    s1.threadId = "thr_123";
    proj.sessions.push_back(s1);
    reg.projects.push_back(proj);

    const std::string projJson = castor::json::encodeProjectsJson(reg, true);
    GLZ_CHECK(!projJson.empty());
    const auto projParsed = nlohmann::json::parse(projJson, nullptr, false);
    GLZ_CHECK(projParsed.is_object());
    GLZ_CHECK(!projParsed["projects"][0].contains("icon"));
    GLZ_CHECK(!projParsed["projects"][0].contains("iconName"));
    GLZ_CHECK(!projParsed["projects"][0]["sessions"][0].contains("live"));
    GLZ_CHECK(!projParsed["projects"][0]["sessions"][0].contains("worktree"));

    castor::json::ProjectRegistryDoc regBack;
    GLZ_CHECK(castor::json::decodeProjectsJson(projJson, regBack).ok);
    GLZ_CHECK(regBack.version == 1);
    GLZ_CHECK(regBack.activeProjectId == "proj_01");
    GLZ_CHECK(regBack.nextSessionNum == 3);
    GLZ_CHECK(regBack.projects.size() == 1);
    GLZ_CHECK(regBack.projects[0].sessions.size() == 1);
    GLZ_CHECK(regBack.projects[0].sessions[0].threadId == "thr_123");
    GLZ_CHECK(!regBack.projects[0].icon.has_value());

    // 2. workspace-layout.json recursive nested split tree round-trip.
    castor::json::WorkspaceLayoutDoc layout;
    layout.version = 2;
    layout.skin = "dark";
    layout.terminalTheme = "follow";
    layout.uiFont = "Segoe UI";
    layout.uiScale = 1.1;
    layout.categoryScales = castor::json::CategoryScalesDoc{1.2, 1.0, 1.1, 0.95, 1.0};
    layout.sidebarCollapsed = false;
    layout.sidebarWidth = 260;
    layout.rightSidebarOpen = true;
    layout.rightSidebarWidth = 290;
    layout.worktreesEnabled = true;
    layout.activeGroupId = "grp-2";
    layout.nextId = 25;

    auto leafA = std::make_shared<castor::json::LayoutNodeDoc>();
    leafA->type = "group";
    leafA->id = "grp-1";
    leafA->tabIds = std::vector<std::string>{"tab_chat_21"};
    leafA->activeTabId = "tab_chat_21";

    auto leafB = std::make_shared<castor::json::LayoutNodeDoc>();
    leafB->type = "group";
    leafB->id = "grp-2";
    leafB->tabIds = std::vector<std::string>{"term_22"};
    leafB->activeTabId = "term_22";

    layout.rootNode.type = "split";
    layout.rootNode.id = "spl-23";
    layout.rootNode.orientation = "horizontal";
    layout.rootNode.ratio = 0.55;
    layout.rootNode.first = leafA;
    layout.rootNode.second = leafB;
    layout.allTabs.push_back({"tab_chat_21", "chat", "Session", "messageSquare", "", "sess_01", "/workspace/castor"});
    layout.allTabs.push_back({"term_22", "terminal", "pwsh 7", "terminal", "", "", "/workspace/castor"});

    const std::string layoutJson = castor::json::encodeWorkspaceLayoutJson(layout, true);
    GLZ_CHECK(!layoutJson.empty());
    const auto layoutParsed = nlohmann::json::parse(layoutJson, nullptr, false);
    GLZ_CHECK(layoutParsed.is_object());
    GLZ_CHECK(!layoutParsed["rootNode"].contains("tabIds"));
    GLZ_CHECK(!layoutParsed["rootNode"]["first"].contains("first"));

    castor::json::WorkspaceLayoutDoc layoutBack;
    GLZ_CHECK(castor::json::decodeWorkspaceLayoutJson(layoutJson, layoutBack).ok);
    GLZ_CHECK(layoutBack.rootNode.type == "split");
    GLZ_CHECK(layoutBack.rootNode.first && layoutBack.rootNode.first->id == "grp-1");
    GLZ_CHECK(layoutBack.rootNode.second && layoutBack.rootNode.second->id == "grp-2");
    GLZ_CHECK(std::abs(layoutBack.rootNode.ratio.value_or(0.0) - 0.55) < 1e-6);
    GLZ_CHECK(layoutBack.allTabs.size() == 2);

    // 3. sessions/*.jsonl compact single-line round-trip.
    castor::json::SessionEventDoc ev;
    ev.version = 1;
    ev.sessionId = "sess_01";
    ev.seq = 4;
    ev.ts = "2026-12-20T10:00:00.123Z";
    ev.kind = "turn.assistant.completed";
    ev.role = "assistant";
    ev.text = "Done.";
    ev.provider = "codex";
    ev.durationMs = 420;
    const std::string evLine = castor::json::encodeSessionEventJson(ev, false);
    GLZ_CHECK(!evLine.empty());
    GLZ_CHECK(evLine.find('\n') == std::string::npos);
    const auto evParsed = nlohmann::json::parse(evLine, nullptr, false);
    GLZ_CHECK(evParsed.is_object());
    GLZ_CHECK(!evParsed.contains("toolName"));
    GLZ_CHECK(!evParsed.contains("codeBody"));

    castor::json::SessionEventDoc evBack;
    GLZ_CHECK(castor::json::decodeSessionEventJson(evLine, evBack).ok);
    GLZ_CHECK(evBack.seq == 4);
    GLZ_CHECK(evBack.durationMs == 420);
    GLZ_CHECK(!evBack.toolName.has_value());

    // 4. terminal-prefs.json round-trip.
    castor::json::TerminalPrefsDoc prefs;
    prefs.version = 1;
    prefs.source = "user-override";
    prefs.shellCommand = "\"pwsh.exe\" -NoLogo";
    prefs.fontFamily = "Cascadia Mono";
    prefs.fontSizePx = 14;
    prefs.fontWeight = "normal";
    prefs.cursorShape = "block";
    const std::string prefsJson = castor::json::encodeTerminalPrefsJson(prefs, true);
    GLZ_CHECK(!prefsJson.empty());
    castor::json::TerminalPrefsDoc prefsBack;
    GLZ_CHECK(castor::json::decodeTerminalPrefsJson(prefsJson, prefsBack).ok);
    GLZ_CHECK(prefsBack.fontFamily == "Cascadia Mono");
    GLZ_CHECK(prefsBack.fontSizePx == 14);
    GLZ_CHECK(prefsBack.cursorShape == "block");

    // 5. projects.json v1 -> v2 migration + workspaces round-trip.
    const std::string legacyProjV1 = R"({
        "version": 1,
        "activeProjectId": "proj_v1",
        "activeSessionId": "",
        "projects": [
            { "id": "proj_v1", "name": "Legacy", "path": "/repo/legacy", "colorIndex": 1, "sessions": [] }
        ]
    })";
    castor::json::ProjectRegistryDoc migReg;
    GLZ_CHECK(castor::json::decodeProjectsJson(legacyProjV1, migReg).ok);
    GLZ_CHECK(migReg.version == 1);
    GLZ_CHECK(!migReg.activeWorkspaceId.has_value());
    GLZ_CHECK(migReg.projects.size() == 1 && !migReg.projects[0].workspaces.has_value());

    migReg.version = 2;
    migReg.activeWorkspaceId = "ws-proj_v1-main";
    migReg.projects[0].workspaces = std::vector<castor::json::ProjectWorkspaceDoc>{
        {"ws-proj_v1-main", "Main", "/repo/legacy", std::string(""), std::string("main"), true},
        {"ws-proj_v1-feat", "feat", "/repo/legacy-feat", std::string("feat"), std::string("feat"), false},
    };
    const std::string migJson = castor::json::encodeProjectsJson(migReg, true);
    castor::json::ProjectRegistryDoc migBack;
    GLZ_CHECK(castor::json::decodeProjectsJson(migJson, migBack).ok);
    GLZ_CHECK(migBack.version == 2);
    GLZ_CHECK(migBack.activeWorkspaceId == "ws-proj_v1-main");
    GLZ_CHECK(migBack.projects[0].workspaces.has_value() && migBack.projects[0].workspaces->size() == 2);
    GLZ_CHECK((*migBack.projects[0].workspaces)[0].isDefault);
    GLZ_CHECK(!(*migBack.projects[0].workspaces)[1].isDefault);

    // 6. workspace-layout.json multi-workspace isolation, zoomedGroupId, and isPreview round-trip.
    castor::json::WorkspaceLayoutDoc multiLayout;
    multiLayout.version = 2;
    multiLayout.activeWorkspaceId = "ws-a";
    multiLayout.zoomedGroupId = "grp-1";
    castor::json::WorkspaceSplitLayoutDoc wsA;
    wsA.activeGroupId = "grp-1";
    wsA.zoomedGroupId = "grp-1";
    wsA.rootNode.type = "group";
    wsA.rootNode.id = "grp-1";
    wsA.rootNode.tabIds = std::vector<std::string>{"tab_file_1"};
    wsA.rootNode.activeTabId = "tab_file_1";
    wsA.allTabs.push_back({"tab_file_1", "file", "a.cpp", "code", "/repo/a.cpp", "", "/repo", true});
    castor::json::WorkspaceSplitLayoutDoc wsB;
    wsB.activeGroupId = "grp-2";
    wsB.rootNode.type = "group";
    wsB.rootNode.id = "grp-2";
    wsB.rootNode.tabIds = std::vector<std::string>{"term_2"};
    wsB.rootNode.activeTabId = "term_2";
    wsB.allTabs.push_back({"term_2", "terminal", "pwsh 7", "terminal", "", "", "/repo-b", false});
    multiLayout.rootNode = wsA.rootNode;
    multiLayout.allTabs = wsA.allTabs;
    multiLayout.layoutsByWorkspace = std::map<std::string, castor::json::WorkspaceSplitLayoutDoc>{
        {"ws-a", wsA},
        {"ws-b", wsB},
    };
    const std::string multiJson = castor::json::encodeWorkspaceLayoutJson(multiLayout, true);
    castor::json::WorkspaceLayoutDoc multiBack;
    GLZ_CHECK(castor::json::decodeWorkspaceLayoutJson(multiJson, multiBack).ok);
    GLZ_CHECK(multiBack.activeWorkspaceId == "ws-a");
    GLZ_CHECK(multiBack.zoomedGroupId == "grp-1");
    GLZ_CHECK(multiBack.layoutsByWorkspace.has_value() && multiBack.layoutsByWorkspace->size() == 2);
    GLZ_CHECK(multiBack.layoutsByWorkspace->at("ws-a").allTabs[0].isPreview == true);
    GLZ_CHECK(multiBack.layoutsByWorkspace->at("ws-b").allTabs[0].id == "term_2");

    // 7. Verify glz::write_json_schema<T>() property parity against schema/*.schema.json.
    const auto schemaDir = findRepoSchemaDir();
    GLZ_CHECK(schemaKeysMatch(castor::json::writeProjectsJsonSchema(false),
                              schemaDir / "projects.schema.json", "projects"));
    GLZ_CHECK(schemaKeysMatch(castor::json::writeWorkspaceLayoutJsonSchema(false),
                              schemaDir / "workspace-layout.schema.json", "workspace-layout"));
    GLZ_CHECK(schemaKeysMatch(castor::json::writeSessionEventJsonSchema(false),
                              schemaDir / "session-event.schema.json", "session-event"));
    GLZ_CHECK(schemaKeysMatch(castor::json::writeTerminalPrefsJsonSchema(false),
                              schemaDir / "terminal-prefs.schema.json", "terminal-prefs"));
    return 0;
}

int testRuntimeAndGitCodecs()
{
    castor::json::GitStatusEntryDoc st{"src/app/main.cpp", "M", " ", true, false, false, false};
    castor::json::GitStatusEntryDoc stBack;
    GLZ_CHECK(castor::json::decodeGitStatusEntry(castor::json::encodeGitStatusEntry(st), stBack).ok);
    GLZ_CHECK(stBack.path == st.path && stBack.staged && !stBack.unstaged);

    castor::json::GitCommitInfoDoc cm{"abcdef123456", "abcdef1", "Dev", "dev@local", 1700000000, "init", {"0000"}};
    castor::json::GitCommitInfoDoc cmBack;
    GLZ_CHECK(castor::json::decodeGitCommitInfo(castor::json::encodeGitCommitInfo(cm), cmBack).ok);
    GLZ_CHECK(cmBack.oid == cm.oid && cmBack.parents.size() == 1);

    castor::json::GitBranchInfoDoc br{"main", false, true, "abcdef123456"};
    castor::json::GitBranchInfoDoc brBack;
    GLZ_CHECK(castor::json::decodeGitBranchInfo(castor::json::encodeGitBranchInfo(br), brBack).ok);
    GLZ_CHECK(brBack.name == "main" && brBack.isHead);

    castor::json::GitWorktreeInfoDoc wt{"main", "/repo", "main", true, false};
    castor::json::GitWorktreeInfoDoc wtBack;
    GLZ_CHECK(castor::json::decodeGitWorktreeInfo(castor::json::encodeGitWorktreeInfo(wt), wtBack).ok);
    GLZ_CHECK(wtBack.isMain && wtBack.branch == "main");

    castor::json::SessionRecordDoc sr;
    sr.id = "sess_10";
    sr.kind = "terminal";
    sr.streamId = 3;
    sr.cols = 132;
    sr.rows = 40;
    castor::json::SessionRecordDoc srBack;
    GLZ_CHECK(castor::json::decodeSessionRecord(castor::json::encodeSessionRecord(sr), srBack).ok);
    GLZ_CHECK(srBack.streamId == 3 && srBack.cols == 132);

    castor::json::SessionEventMetaDoc sem{"sess_10", 7, "agent.delta", 1700000001, R"({"delta":"hi","n":2})"};
    castor::json::SessionEventMetaDoc semBack;
    const std::string semWire = castor::json::encodeSessionEventMeta(sem);
    GLZ_CHECK(castor::json::decodeSessionEventMeta(semWire, semBack).ok);
    GLZ_CHECK(semBack.seq == 7);
    const auto payloadObj = nlohmann::json::parse(semBack.payloadJson, nullptr, false);
    GLZ_CHECK(payloadObj.is_object() && payloadObj["delta"] == "hi" && payloadObj["n"] == 2);

    castor::json::TaskRecordDoc task;
    task.taskId = "task-1";
    task.sessionId = "sess-1";
    task.parentTaskId = "root";
    task.depth = 1;
    task.prompt = "Run checks";
    const std::string taskNoToken = castor::json::encodeTaskRecord(task);
    GLZ_CHECK(taskNoToken.find("scopedToken") == std::string::npos);
    task.scopedToken = "tok_secret";
    const std::string taskWithToken = castor::json::encodeTaskRecord(task);
    GLZ_CHECK(taskWithToken.find("tok_secret") != std::string::npos);
    castor::json::TaskRecordDoc taskBack;
    GLZ_CHECK(castor::json::decodeTaskRecord(taskNoToken, taskBack).ok);
    GLZ_CHECK(!taskBack.scopedToken.has_value());
    return 0;
}

int testAgentWireCodecs()
{
    using namespace castor::json;

    // Outbound Codex requests.
    const auto initReq = nlohmann::json::parse(encodeCodexInitializeRequest(1), nullptr, false);
    GLZ_CHECK(initReq["id"] == 1 && initReq["method"] == "initialize");
    GLZ_CHECK(initReq["params"]["clientInfo"]["name"] == "castor_desktop");

    const auto initNotif = nlohmann::json::parse(encodeCodexInitializedNotification(), nullptr, false);
    GLZ_CHECK(initNotif["method"] == "initialized" && !initNotif.contains("id"));

    const auto startReq = nlohmann::json::parse(encodeCodexThreadStartRequest(2, "/repo"), nullptr, false);
    GLZ_CHECK(startReq["method"] == "thread/start" && !startReq["params"].contains("threadId"));

    const auto resumeReq = nlohmann::json::parse(encodeCodexThreadResumeRequest(3, "/repo", "thr_1"), nullptr, false);
    GLZ_CHECK(resumeReq["method"] == "thread/resume" && resumeReq["params"]["threadId"] == "thr_1");

    const auto turnReq = nlohmann::json::parse(encodeCodexTurnStartRequest(4, "thr_1", "hello"), nullptr, false);
    GLZ_CHECK(turnReq["method"] == "turn/start" && turnReq["params"]["input"][0]["text"] == "hello");

    const auto intReq = nlohmann::json::parse(encodeCodexTurnInterruptRequest(5, "thr_1", "turn_9"), nullptr, false);
    GLZ_CHECK(intReq["method"] == "turn/interrupt" && intReq["params"]["turnId"] == "turn_9");

    const auto decResp = nlohmann::json::parse(encodeCodexDeclineResponse("42"), nullptr, false);
    GLZ_CHECK(decResp["id"] == 42 && decResp["result"]["decision"] == "decline");

    // Inbound Codex frames.
    CodexIncomingFrame cf;
    GLZ_CHECK(decodeCodexIncomingLine(
        R"({"id":2,"result":{"thread":{"id":"thr_abc"},"model":"gpt-5"}})", cf).ok);
    GLZ_CHECK(cf.kind == CodexFrameKind::Response && cf.id == 2 && cf.threadId == "thr_abc" && cf.model == "gpt-5");

    GLZ_CHECK(decodeCodexIncomingLine(
        R"({"id":77,"method":"item/commandExecution/requestApproval","params":{}})", cf).ok);
    GLZ_CHECK(cf.kind == CodexFrameKind::ReverseRequest && cf.rawIdJson == "77");

    GLZ_CHECK(decodeCodexIncomingLine(
        R"({"method":"item/agentMessage/delta","params":{"turnId":"t1","delta":"Hel"}})", cf).ok);
    GLZ_CHECK(cf.kind == CodexFrameKind::AgentMessageDelta && cf.turnId == "t1" && cf.delta == "Hel");

    GLZ_CHECK(decodeCodexIncomingLine(
        R"({"method":"turn/completed","params":{"turn":{"id":"t1","status":"failed","error":{"message":"boom","additionalDetails":"401"}}}})", cf).ok);
    GLZ_CHECK(cf.kind == CodexFrameKind::TurnCompleted && cf.status == "failed" && cf.errorMessage == "boom" && cf.errorAdditionalDetails == "401");

    GLZ_CHECK(decodeCodexIncomingLine(
        R"({"method":"error","params":{"message":"rate limit","willRetry":true}})", cf).ok);
    GLZ_CHECK(cf.kind == CodexFrameKind::Error && cf.willRetry && cf.errorMessage == "rate limit");

    GLZ_CHECK(decodeCodexIncomingLine(
        R"({"method":"item/completed","params":{"item":{"type":"agentMessage","content":[{"text":"A"},{"text":"B"}]}}})", cf).ok);
    GLZ_CHECK(cf.kind == CodexFrameKind::ItemCompleted && cf.agentText == "AB");

    // Inbound Claude stream-json NDJSON frames.
    ClaudeStreamFrame cl;
    GLZ_CHECK(decodeClaudeStreamLine(
        R"({"type":"system","subtype":"init","session_id":"cs_1","model":"claude-sonnet","cwd":"/repo"})", cl).ok);
    GLZ_CHECK(cl.kind == ClaudeFrameKind::System && cl.sessionId == "cs_1" && cl.model == "claude-sonnet");

    GLZ_CHECK(decodeClaudeStreamLine(
        R"({"type":"assistant","message":{"id":"m1","model":"claude-sonnet","content":[{"type":"text","text":"Hi "},{"type":"tool_use","id":"tu1","name":"Bash","input":{"cmd":"ls"}}]}})", cl).ok);
    GLZ_CHECK(cl.kind == ClaudeFrameKind::Assistant && cl.text == "Hi " && cl.toolName == "Bash");

    GLZ_CHECK(decodeClaudeStreamLine(
        R"({"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":"world"}})", cl).ok);
    GLZ_CHECK(cl.kind == ClaudeFrameKind::ContentBlockDelta && cl.blockIndex == 0 && cl.text == "world");

    GLZ_CHECK(decodeClaudeStreamLine(
        R"({"type":"tool_use","id":"tu2","name":"Read","input":{"path":"README.md"}})", cl).ok);
    GLZ_CHECK(cl.kind == ClaudeFrameKind::ToolUse && cl.toolName == "Read");

    GLZ_CHECK(decodeClaudeStreamLine(
        R"({"type":"result","subtype":"success","session_id":"cs_1","is_error":false,"result":"OK","duration_ms":350,"num_turns":2,"total_cost_usd":0.01})", cl).ok);
    GLZ_CHECK(cl.kind == ClaudeFrameKind::Result && cl.resultText == "OK" && cl.durationMs == 350 && cl.numTurns == 2);

    return 0;
}

} // namespace

int runGlazeStorageTests()
{
    if (testStorageCodecs() != 0) return 1;
    if (testRuntimeAndGitCodecs() != 0) return 1;
    if (testAgentWireCodecs() != 0) return 1;
    std::fprintf(stdout, "PASS glaze_storage suite (storage docs + schemas + runtime/git + codex/claude wire)\n");
    return 0;
}
