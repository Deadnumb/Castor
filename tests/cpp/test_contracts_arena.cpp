#include "castor/v1/git.pb.h"
#include "castor/v1/orchestration.pb.h"
#include "castor/v1/rpc.pb.h"
#include "castor/v1/session.pb.h"
#include "castor/v1/terminal_control.pb.h"
#include "castor/v1/workspace.pb.h"
#include "core/contracts/arena_pool.h"
#include "core/contracts/proto_wire.h"
#include "core/git/libgit2_service.h"
#include "core/json/json_value.h"
#include "core/protocol/protocol_v2.h"
#include "runtime/orchestration/orchestrator.h"
#include "runtime/session_registry.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#define CONTRACTS_CHECK(cond)                                                  \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                          \
        }                                                                      \
    } while (0)

namespace {

int testArenaReuseAcross10kMessages()
{
    castor::contracts::ArenaBuffer pool(64u * 1024u);
    std::uint64_t steadyAllocated = 0;

    for (int i = 0; i < 10000; ++i) {
        castor::contracts::ScopedArena scope(pool);
        auto *env = castor::contracts::createEnvelope(&scope.arena(), static_cast<std::uint32_t>(i % 8));
        auto *req = env->mutable_request();
        req->set_request_id(static_cast<std::uint64_t>(i + 1));
        req->set_method("session.read");
        auto *readReq = req->mutable_session_read();
        readReq->set_session_id("sess-arena-001");
        readReq->set_after_seq(static_cast<std::uint64_t>(i));

        CONTRACTS_CHECK(env->protocol_version() == castor::protocol::kProtocolVersion);
        CONTRACTS_CHECK(req->session_read().after_seq() == static_cast<std::uint64_t>(i));

        if (i == 100) {
            steadyAllocated = scope.spaceAllocated();
        } else if (i > 100) {
            // Resetting between iterations keeps allocation bounded within the initial block.
            CONTRACTS_CHECK(scope.spaceAllocated() <= steadyAllocated);
        }
    }

    CONTRACTS_CHECK(pool.spaceUsed() == 0);
    return 0;
}

int testAllSixDomainsRoundTrip()
{
    castor::contracts::ArenaBuffer pool(64u * 1024u);
    castor::contracts::ScopedArena scope(pool);

    // 1. session.proto domain converters + frame round-trip
    castor::runtime::SessionRecord sessionIn;
    sessionIn.id = "sess-42";
    sessionIn.kind = castor::runtime::SessionKind::Terminal;
    sessionIn.title = "Build shell";
    sessionIn.projectPath = "/workspace/castor";
    sessionIn.cwd = "/workspace/castor";
    sessionIn.vendor = "openai";
    sessionIn.status = "running";
    sessionIn.streamId = 7;
    sessionIn.lastSeq = 99;
    sessionIn.createdAtMs = 1700000000000LL;
    sessionIn.updatedAtMs = 1700000005000LL;
    sessionIn.cols = 132;
    sessionIn.rows = 40;

    auto *sessionProto = castor::contracts::toProto(sessionIn, &scope.arena());
    const auto sessionWire = castor::contracts::encodeProtoFrame(
        castor::protocol::FrameType::RpcResponse, *sessionProto, sessionIn.streamId);
    CONTRACTS_CHECK(!sessionWire.empty());

    castor::protocol::FrameStreamDecoder dec;
    dec.feed(sessionWire.data(), sessionWire.size());
    const auto sessionFrame = dec.popFrame();
    CONTRACTS_CHECK(sessionFrame.has_value());
    CONTRACTS_CHECK((sessionFrame->flags & castor::contracts::kFlagProtobuf) != 0);
    CONTRACTS_CHECK((sessionFrame->flags & castor::protocol::kFlagRawBinary) == 0);

    auto *sessionDecoded = scope.create<castor::v1::SessionRecord>();
    CONTRACTS_CHECK(castor::contracts::decodeProtoFrame(*sessionFrame, *sessionDecoded));
    const auto sessionOut = castor::contracts::fromProto(*sessionDecoded);
    CONTRACTS_CHECK(sessionOut.id == sessionIn.id);
    CONTRACTS_CHECK(sessionOut.kind == sessionIn.kind);
    CONTRACTS_CHECK(sessionOut.status == sessionIn.status);
    CONTRACTS_CHECK(sessionOut.streamId == sessionIn.streamId);
    CONTRACTS_CHECK(sessionOut.cols == sessionIn.cols);
    CONTRACTS_CHECK(sessionOut.rows == sessionIn.rows);

    castor::runtime::SessionEvent eventIn;
    eventIn.sessionId = "sess-42";
    eventIn.seq = 12;
    eventIn.type = "turn.assistant.delta";
    eventIn.payload = castor::json::JsonValue::object({{"text", "hello"}, {"tokens", 2}});
    eventIn.timestampMs = 1700000001234LL;
    auto *eventProto = castor::contracts::toProto(eventIn, &scope.arena());
    const auto eventOut = castor::contracts::fromProto(*eventProto);
    CONTRACTS_CHECK(eventOut.sessionId == eventIn.sessionId);
    CONTRACTS_CHECK(eventOut.seq == eventIn.seq);
    CONTRACTS_CHECK(eventOut.payload["text"] == "hello");

    // 2. orchestration.proto (TaskRecord omits scopedToken)
    castor::orchestration::TaskRecord taskIn;
    taskIn.taskId = "task-9";
    taskIn.sessionId = "sess-42";
    taskIn.parentTaskId = "root";
    taskIn.depth = 1;
    taskIn.mode = castor::orchestration::OrchestrationMode::Attached;
    taskIn.agentType = "codex";
    taskIn.cwd = ".";
    taskIn.prompt = "Verify proto contracts";
    taskIn.state = castor::orchestration::TaskState::WaitingInput;
    taskIn.resultSummary = "pending";
    taskIn.createdAtMs = 1700000002000LL;
    taskIn.updatedAtMs = 1700000003000LL;
    taskIn.scopedToken = "secret-token-must-not-leak";

    auto *taskProto = castor::contracts::toProto(taskIn, &scope.arena());
    std::string taskBytes;
    CONTRACTS_CHECK(taskProto->SerializeToString(&taskBytes));
    CONTRACTS_CHECK(taskBytes.find(taskIn.scopedToken) == std::string::npos);
    const auto taskOut = castor::contracts::fromProto(*taskProto);
    CONTRACTS_CHECK(taskOut.taskId == taskIn.taskId);
    CONTRACTS_CHECK(taskOut.mode == taskIn.mode);
    CONTRACTS_CHECK(taskOut.state == taskIn.state);
    CONTRACTS_CHECK(taskOut.scopedToken.empty());

    // 3. terminal_control.proto
    auto *termCreate = scope.create<castor::v1::TerminalCreateRequest>();
    termCreate->set_title("pwsh");
    termCreate->set_cols(120);
    termCreate->set_rows(30);
    termCreate->set_spawn_pty(true);
    auto *prefs = termCreate->mutable_prefs();
    prefs->set_version(1);
    prefs->set_source(castor::v1::TERMINAL_PREFS_SOURCE_USER_OVERRIDE);
    prefs->set_font_family("Cascadia Mono");
    prefs->set_font_size_px(14);
    prefs->set_font_weight(castor::v1::TERMINAL_FONT_WEIGHT_NORMAL);
    prefs->set_cursor_shape(castor::v1::TERMINAL_CURSOR_SHAPE_BLOCK);

    const auto termWire = castor::contracts::encodeProtoFrame(
        castor::protocol::FrameType::RpcRequest, *termCreate, 0);
    dec.feed(termWire.data(), termWire.size());
    const auto termFrame = dec.popFrame();
    CONTRACTS_CHECK(termFrame.has_value());
    auto *termDecoded = scope.create<castor::v1::TerminalCreateRequest>();
    CONTRACTS_CHECK(castor::contracts::decodeProtoFrame(*termFrame, *termDecoded));
    CONTRACTS_CHECK(termDecoded->prefs().font_family() == "Cascadia Mono");
    CONTRACTS_CHECK(termDecoded->prefs().cursor_shape() == castor::v1::TERMINAL_CURSOR_SHAPE_BLOCK);

    // 4. git.proto converters + frame round-trip
    castor::core::GitStatusEntry gitEntry;
    gitEntry.path = "contracts/castor/v1/git.proto";
    gitEntry.indexStatus = "A";
    gitEntry.worktreeStatus = "";
    gitEntry.staged = true;
    auto *gitEntryProto = castor::contracts::toProto(gitEntry, &scope.arena());
    const auto gitEntryOut = castor::contracts::fromProto(*gitEntryProto);
    CONTRACTS_CHECK(gitEntryOut.path == gitEntry.path);
    CONTRACTS_CHECK(gitEntryOut.staged);

    castor::core::GitCommitInfo commitIn;
    commitIn.oid = "0123456789abcdef0123456789abcdef01234567";
    commitIn.shortOid = "0123456";
    commitIn.author = "Castor";
    commitIn.email = "dev@castor.local";
    commitIn.timestamp = 1700000100LL;
    commitIn.summary = "Add proto contracts";
    commitIn.parents = {"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"};
    auto *commitProto = castor::contracts::toProto(commitIn, &scope.arena());
    const auto commitOut = castor::contracts::fromProto(*commitProto);
    CONTRACTS_CHECK(commitOut.oid == commitIn.oid);
    CONTRACTS_CHECK(commitOut.parents.size() == 1);

    // 5. workspace.proto recursive layout node round-trip
    auto *layout = scope.create<castor::v1::WorkspaceLayout>();
    layout->set_version(2);
    layout->set_skin(castor::v1::SKIN_MODE_DARK);
    layout->set_terminal_theme(castor::v1::TERMINAL_THEME_MODE_FOLLOW);
    layout->set_ui_scale(1.1);
    auto *rootSplit = layout->mutable_root_node()->mutable_split();
    rootSplit->set_id("spl-1");
    rootSplit->set_orientation(castor::v1::SPLIT_ORIENTATION_HORIZONTAL);
    rootSplit->set_ratio(0.5);
    auto *g1 = rootSplit->mutable_first()->mutable_group();
    g1->set_id("grp-1");
    g1->add_tab_ids("tab-1");
    g1->set_active_tab_id("tab-1");
    auto *g2 = rootSplit->mutable_second()->mutable_group();
    g2->set_id("grp-2");

    const auto wsWire = castor::contracts::encodeProtoFrame(
        castor::protocol::FrameType::EventPush, *layout, 0);
    dec.feed(wsWire.data(), wsWire.size());
    const auto wsFrame = dec.popFrame();
    CONTRACTS_CHECK(wsFrame.has_value());
    auto *wsDecoded = scope.create<castor::v1::WorkspaceLayout>();
    CONTRACTS_CHECK(castor::contracts::decodeProtoFrame(*wsFrame, *wsDecoded));
    CONTRACTS_CHECK(wsDecoded->root_node().has_split());
    CONTRACTS_CHECK(wsDecoded->root_node().split().first().group().id() == "grp-1");

    // 6. rpc.proto ControlEnvelope wrapping EventPush
    auto *env = castor::contracts::createEnvelope(&scope.arena(), 7);
    auto *push = env->mutable_event();
    push->set_topic("terminal.control");
    push->set_seq(55);
    auto *resize = push->mutable_terminal_resize();
    resize->set_stream_id(7);
    resize->set_cols(160);
    resize->set_rows(48);

    const auto envWire = castor::contracts::encodeProtoFrame(
        castor::protocol::FrameType::EventPush, *env, 7);
    dec.feed(envWire.data(), envWire.size());
    const auto envFrame = dec.popFrame();
    CONTRACTS_CHECK(envFrame.has_value());
    auto *envDecoded = scope.create<castor::v1::ControlEnvelope>();
    CONTRACTS_CHECK(castor::contracts::decodeProtoFrame(*envFrame, *envDecoded));
    CONTRACTS_CHECK(envDecoded->event().terminal_resize().cols() == 160);
    CONTRACTS_CHECK(envDecoded->event().terminal_resize().rows() == 48);

    return 0;
}

int testRawBinaryTerminalFrameCoexistence()
{
    castor::contracts::ArenaBuffer pool(16u * 1024u);
    castor::contracts::ScopedArena scope(pool);

    auto *credit = scope.create<castor::v1::TerminalFlowCredit>();
    credit->set_stream_id(3);
    credit->set_credit_bytes(256u * 1024u);
    const auto controlWire = castor::contracts::encodeProtoFrame(
        castor::protocol::FrameType::FlowCredit, *credit, 3);

    const std::string rawAnsi = "\x1b[32mhello raw terminal\x1b[0m\r\n";
    const auto rawWire = castor::protocol::encodeRawFrame(
        castor::protocol::FrameType::TerminalOutput,
        reinterpret_cast<const std::uint8_t *>(rawAnsi.data()),
        rawAnsi.size(),
        3,
        castor::protocol::kFlagRawBinary);

    castor::protocol::FrameStreamDecoder dec;
    dec.feed(controlWire.data(), controlWire.size());
    dec.feed(rawWire.data(), rawWire.size());

    const auto f1 = dec.popFrame();
    CONTRACTS_CHECK(f1.has_value());
    CONTRACTS_CHECK(f1->type == castor::protocol::FrameType::FlowCredit);
    CONTRACTS_CHECK((f1->flags & castor::contracts::kFlagProtobuf) != 0);
    auto *creditOut = scope.create<castor::v1::TerminalFlowCredit>();
    CONTRACTS_CHECK(castor::contracts::decodeProtoFrame(*f1, *creditOut));
    CONTRACTS_CHECK(creditOut->credit_bytes() == 256u * 1024u);

    const auto f2 = dec.popFrame();
    CONTRACTS_CHECK(f2.has_value());
    CONTRACTS_CHECK(f2->type == castor::protocol::FrameType::TerminalOutput);
    CONTRACTS_CHECK((f2->flags & castor::protocol::kFlagRawBinary) != 0);
    CONTRACTS_CHECK((f2->flags & castor::contracts::kFlagProtobuf) == 0);
    CONTRACTS_CHECK(f2->payloadAsString() == rawAnsi);

    // Raw binary frames must be rejected by decodeProtoFrame.
    auto *rejected = scope.create<castor::v1::TerminalFlowCredit>();
    CONTRACTS_CHECK(!castor::contracts::decodeProtoFrame(*f2, *rejected));
    return 0;
}

} // namespace

int runContractsArenaTests()
{
    if (testArenaReuseAcross10kMessages() != 0) return 1;
    if (testAllSixDomainsRoundTrip() != 0) return 1;
    if (testRawBinaryTerminalFrameCoexistence() != 0) return 1;
    std::fprintf(stdout, "PASS contracts_arena\n");
    return 0;
}
