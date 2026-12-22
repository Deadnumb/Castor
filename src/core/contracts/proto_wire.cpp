#include "core/contracts/proto_wire.h"

#include "core/git/libgit2_service.h"
#include "core/json/json_value.h"
#include "runtime/orchestration/orchestrator.h"
#include "runtime/session_registry.h"

#include <cstring>
#include <limits>
#include <string>

namespace castor::contracts {
namespace {

void writeU16Le(std::uint8_t *dst, std::uint16_t v) noexcept
{
    dst[0] = static_cast<std::uint8_t>(v & 0xFFu);
    dst[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
}

void writeU32Le(std::uint8_t *dst, std::uint32_t v) noexcept
{
    dst[0] = static_cast<std::uint8_t>(v & 0xFFu);
    dst[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    dst[2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    dst[3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}

} // namespace

std::vector<std::uint8_t> encodeProtoFrame(castor::protocol::FrameType type,
                                           const google::protobuf::MessageLite &message,
                                           std::uint32_t streamId,
                                           std::uint16_t extraFlags)
{
    const std::size_t payloadSize = message.ByteSizeLong();
    if (payloadSize > castor::protocol::kMaxFramePayloadBytes ||
        payloadSize > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return {};
    }

    const std::uint16_t flags = static_cast<std::uint16_t>(
        (extraFlags | kFlagProtobuf) & ~castor::protocol::kFlagRawBinary);

    std::vector<std::uint8_t> out(castor::protocol::kFrameHeaderBytes + payloadSize);
    writeU32Le(out.data(), castor::protocol::kFrameMagic);
    writeU32Le(out.data() + 4, static_cast<std::uint32_t>(payloadSize));
    writeU16Le(out.data() + 8, static_cast<std::uint16_t>(type));
    writeU16Le(out.data() + 10, flags);
    writeU32Le(out.data() + 12, streamId);

    if (payloadSize > 0) {
        if (!message.SerializeToArray(out.data() + castor::protocol::kFrameHeaderBytes,
                                      static_cast<int>(payloadSize))) {
            return {};
        }
    }
    return out;
}

bool decodeProtoFrame(const castor::protocol::Frame &frame,
                      google::protobuf::MessageLite &out)
{
    if ((frame.flags & castor::protocol::kFlagRawBinary) != 0) {
        return false;
    }
    if ((frame.flags & kFlagProtobuf) == 0) {
        return false;
    }
    if (frame.payload.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return false;
    }
    return out.ParseFromArray(frame.payload.data(), static_cast<int>(frame.payload.size()));
}

castor::v1::ControlEnvelope *createEnvelope(google::protobuf::Arena *arena,
                                            std::uint32_t streamId)
{
    auto *env = google::protobuf::Arena::Create<castor::v1::ControlEnvelope>(arena);
    env->set_protocol_version(castor::protocol::kProtocolVersion);
    env->set_stream_id(streamId);
    return env;
}

castor::v1::SessionKind toProtoSessionKind(castor::runtime::SessionKind kind) noexcept
{
    switch (kind) {
    case castor::runtime::SessionKind::Chat:
        return castor::v1::SESSION_KIND_CHAT;
    case castor::runtime::SessionKind::Terminal:
        return castor::v1::SESSION_KIND_TERMINAL;
    }
    return castor::v1::SESSION_KIND_UNSPECIFIED;
}

castor::runtime::SessionKind fromProtoSessionKind(castor::v1::SessionKind kind) noexcept
{
    if (kind == castor::v1::SESSION_KIND_TERMINAL) {
        return castor::runtime::SessionKind::Terminal;
    }
    return castor::runtime::SessionKind::Chat;
}

castor::v1::SessionStatus toProtoSessionStatus(std::string_view status) noexcept
{
    if (status == "idle") return castor::v1::SESSION_STATUS_IDLE;
    if (status == "running") return castor::v1::SESSION_STATUS_RUNNING;
    if (status == "waiting") return castor::v1::SESSION_STATUS_WAITING;
    if (status == "completed") return castor::v1::SESSION_STATUS_COMPLETED;
    if (status == "failed") return castor::v1::SESSION_STATUS_FAILED;
    if (status == "stopped") return castor::v1::SESSION_STATUS_STOPPED;
    if (status == "killed") return castor::v1::SESSION_STATUS_KILLED;
    return castor::v1::SESSION_STATUS_UNSPECIFIED;
}

std::string fromProtoSessionStatus(castor::v1::SessionStatus status)
{
    switch (status) {
    case castor::v1::SESSION_STATUS_IDLE: return "idle";
    case castor::v1::SESSION_STATUS_RUNNING: return "running";
    case castor::v1::SESSION_STATUS_WAITING: return "waiting";
    case castor::v1::SESSION_STATUS_COMPLETED: return "completed";
    case castor::v1::SESSION_STATUS_FAILED: return "failed";
    case castor::v1::SESSION_STATUS_STOPPED: return "stopped";
    case castor::v1::SESSION_STATUS_KILLED: return "killed";
    case castor::v1::SESSION_STATUS_UNSPECIFIED:
    default:
        return "idle";
    }
}

castor::v1::OrchestrationMode toProtoOrchestrationMode(castor::orchestration::OrchestrationMode mode) noexcept
{
    switch (mode) {
    case castor::orchestration::OrchestrationMode::Attached:
        return castor::v1::ORCHESTRATION_MODE_ATTACHED;
    case castor::orchestration::OrchestrationMode::Standalone:
        return castor::v1::ORCHESTRATION_MODE_STANDALONE;
    }
    return castor::v1::ORCHESTRATION_MODE_UNSPECIFIED;
}

castor::orchestration::OrchestrationMode fromProtoOrchestrationMode(castor::v1::OrchestrationMode mode) noexcept
{
    if (mode == castor::v1::ORCHESTRATION_MODE_STANDALONE) {
        return castor::orchestration::OrchestrationMode::Standalone;
    }
    return castor::orchestration::OrchestrationMode::Attached;
}

castor::v1::TaskState toProtoTaskState(castor::orchestration::TaskState state) noexcept
{
    switch (state) {
    case castor::orchestration::TaskState::Queued: return castor::v1::TASK_STATE_QUEUED;
    case castor::orchestration::TaskState::Running: return castor::v1::TASK_STATE_RUNNING;
    case castor::orchestration::TaskState::WaitingInput: return castor::v1::TASK_STATE_WAITING_INPUT;
    case castor::orchestration::TaskState::Completed: return castor::v1::TASK_STATE_COMPLETED;
    case castor::orchestration::TaskState::Failed: return castor::v1::TASK_STATE_FAILED;
    case castor::orchestration::TaskState::Stopped: return castor::v1::TASK_STATE_STOPPED;
    case castor::orchestration::TaskState::Killed: return castor::v1::TASK_STATE_KILLED;
    }
    return castor::v1::TASK_STATE_UNSPECIFIED;
}

castor::orchestration::TaskState fromProtoTaskState(castor::v1::TaskState state) noexcept
{
    switch (state) {
    case castor::v1::TASK_STATE_QUEUED: return castor::orchestration::TaskState::Queued;
    case castor::v1::TASK_STATE_RUNNING: return castor::orchestration::TaskState::Running;
    case castor::v1::TASK_STATE_WAITING_INPUT: return castor::orchestration::TaskState::WaitingInput;
    case castor::v1::TASK_STATE_COMPLETED: return castor::orchestration::TaskState::Completed;
    case castor::v1::TASK_STATE_FAILED: return castor::orchestration::TaskState::Failed;
    case castor::v1::TASK_STATE_STOPPED: return castor::orchestration::TaskState::Stopped;
    case castor::v1::TASK_STATE_KILLED: return castor::orchestration::TaskState::Killed;
    case castor::v1::TASK_STATE_UNSPECIFIED:
    default:
        return castor::orchestration::TaskState::Queued;
    }
}

void toProto(const castor::runtime::SessionRecord &src, castor::v1::SessionRecord *out)
{
    out->set_id(src.id);
    out->set_kind(toProtoSessionKind(src.kind));
    out->set_title(src.title);
    out->set_project_path(src.projectPath);
    out->set_cwd(src.cwd);
    out->set_vendor(src.vendor);
    out->set_status(toProtoSessionStatus(src.status));
    out->set_stream_id(src.streamId);
    out->set_last_seq(src.lastSeq);
    out->set_created_at_ms(src.createdAtMs);
    out->set_updated_at_ms(src.updatedAtMs);
    out->set_cols(src.cols);
    out->set_rows(src.rows);
}

castor::v1::SessionRecord *toProto(const castor::runtime::SessionRecord &src,
                                   google::protobuf::Arena *arena)
{
    auto *msg = google::protobuf::Arena::Create<castor::v1::SessionRecord>(arena);
    toProto(src, msg);
    return msg;
}

castor::runtime::SessionRecord fromProto(const castor::v1::SessionRecord &src)
{
    castor::runtime::SessionRecord rec;
    rec.id = src.id();
    rec.kind = fromProtoSessionKind(src.kind());
    rec.title = src.title();
    rec.projectPath = src.project_path();
    rec.cwd = src.cwd();
    rec.vendor = src.vendor();
    rec.status = fromProtoSessionStatus(src.status());
    rec.streamId = src.stream_id();
    rec.lastSeq = src.last_seq();
    rec.createdAtMs = src.created_at_ms();
    rec.updatedAtMs = src.updated_at_ms();
    rec.cols = src.cols();
    rec.rows = src.rows();
    return rec;
}

void toProto(const castor::runtime::SessionEvent &src, castor::v1::SessionEvent *out)
{
    out->set_session_id(src.sessionId);
    out->set_seq(src.seq);
    out->set_type(src.type);
    out->set_payload_json(src.payload.dump());
    out->set_timestamp_ms(src.timestampMs);
}

castor::v1::SessionEvent *toProto(const castor::runtime::SessionEvent &src,
                                  google::protobuf::Arena *arena)
{
    auto *msg = google::protobuf::Arena::Create<castor::v1::SessionEvent>(arena);
    toProto(src, msg);
    return msg;
}

castor::runtime::SessionEvent fromProto(const castor::v1::SessionEvent &src)
{
    castor::runtime::SessionEvent ev;
    ev.sessionId = src.session_id();
    ev.seq = src.seq();
    ev.type = src.type();
    if (!src.payload_json().empty()) {
        auto parsed = castor::json::parseJson(src.payload_json());
        ev.payload = parsed.ok ? std::move(parsed.value) : castor::json::JsonValue::object();
    } else {
        ev.payload = castor::json::JsonValue::object();
    }
    ev.timestampMs = src.timestamp_ms();
    return ev;
}

void toProto(const castor::orchestration::TaskRecord &src, castor::v1::TaskRecord *out)
{
    out->set_task_id(src.taskId);
    out->set_session_id(src.sessionId);
    out->set_parent_task_id(src.parentTaskId);
    out->set_depth(src.depth);
    out->set_mode(toProtoOrchestrationMode(src.mode));
    out->set_agent_type(src.agentType);
    out->set_cwd(src.cwd);
    out->set_prompt(src.prompt);
    out->set_state(toProtoTaskState(src.state));
    out->set_result_summary(src.resultSummary);
    out->set_error_message(src.errorMessage);
    out->set_created_at_ms(src.createdAtMs);
    out->set_updated_at_ms(src.updatedAtMs);
}

castor::v1::TaskRecord *toProto(const castor::orchestration::TaskRecord &src,
                                google::protobuf::Arena *arena)
{
    auto *msg = google::protobuf::Arena::Create<castor::v1::TaskRecord>(arena);
    toProto(src, msg);
    return msg;
}

castor::orchestration::TaskRecord fromProto(const castor::v1::TaskRecord &src)
{
    castor::orchestration::TaskRecord rec;
    rec.taskId = src.task_id();
    rec.sessionId = src.session_id();
    rec.parentTaskId = src.parent_task_id();
    rec.depth = src.depth();
    rec.mode = fromProtoOrchestrationMode(src.mode());
    rec.agentType = src.agent_type();
    rec.cwd = src.cwd();
    rec.prompt = src.prompt();
    rec.state = fromProtoTaskState(src.state());
    rec.resultSummary = src.result_summary();
    rec.errorMessage = src.error_message();
    rec.createdAtMs = src.created_at_ms();
    rec.updatedAtMs = src.updated_at_ms();
    return rec;
}

void toProto(const castor::core::GitStatusEntry &src, castor::v1::GitStatusEntry *out)
{
    out->set_path(src.path);
    out->set_index_status(src.indexStatus);
    out->set_worktree_status(src.worktreeStatus);
    out->set_staged(src.staged);
    out->set_unstaged(src.unstaged);
    out->set_untracked(src.untracked);
    out->set_conflicted(src.conflicted);
}

castor::v1::GitStatusEntry *toProto(const castor::core::GitStatusEntry &src,
                                    google::protobuf::Arena *arena)
{
    auto *msg = google::protobuf::Arena::Create<castor::v1::GitStatusEntry>(arena);
    toProto(src, msg);
    return msg;
}

castor::core::GitStatusEntry fromProto(const castor::v1::GitStatusEntry &src)
{
    castor::core::GitStatusEntry entry;
    entry.path = src.path();
    entry.indexStatus = src.index_status();
    entry.worktreeStatus = src.worktree_status();
    entry.staged = src.staged();
    entry.unstaged = src.unstaged();
    entry.untracked = src.untracked();
    entry.conflicted = src.conflicted();
    return entry;
}

void toProto(const castor::core::GitCommitInfo &src, castor::v1::GitCommitInfo *out)
{
    out->set_oid(src.oid);
    out->set_short_oid(src.shortOid);
    out->set_author(src.author);
    out->set_email(src.email);
    out->set_timestamp(src.timestamp);
    out->set_summary(src.summary);
    out->clear_parents();
    out->mutable_parents()->Reserve(static_cast<int>(src.parents.size()));
    for (const auto &parent : src.parents) {
        out->add_parents(parent);
    }
}

castor::v1::GitCommitInfo *toProto(const castor::core::GitCommitInfo &src,
                                   google::protobuf::Arena *arena)
{
    auto *msg = google::protobuf::Arena::Create<castor::v1::GitCommitInfo>(arena);
    toProto(src, msg);
    return msg;
}

castor::core::GitCommitInfo fromProto(const castor::v1::GitCommitInfo &src)
{
    castor::core::GitCommitInfo info;
    info.oid = src.oid();
    info.shortOid = src.short_oid();
    info.author = src.author();
    info.email = src.email();
    info.timestamp = src.timestamp();
    info.summary = src.summary();
    info.parents.reserve(static_cast<std::size_t>(src.parents_size()));
    for (const auto &parent : src.parents()) {
        info.parents.push_back(parent);
    }
    return info;
}

} // namespace castor::contracts
