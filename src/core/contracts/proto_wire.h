#pragma once

#include "castor/v1/git.pb.h"
#include "castor/v1/orchestration.pb.h"
#include "castor/v1/rpc.pb.h"
#include "castor/v1/session.pb.h"
#include "core/protocol/protocol_v2.h"

#include <google/protobuf/arena.h>
#include <google/protobuf/message_lite.h>

#include <cstdint>
#include <vector>

namespace castor::runtime {
enum class SessionKind;
struct SessionRecord;
struct SessionEvent;
} // namespace castor::runtime

namespace castor::orchestration {
enum class OrchestrationMode;
enum class TaskState;
struct TaskRecord;
} // namespace castor::orchestration

namespace castor::core {
struct GitStatusEntry;
struct GitCommitInfo;
} // namespace castor::core

namespace castor::contracts {

// Wire flag marking a Protocol v2 frame whose payload is a serialized Protobuf message.
// Raw terminal byte streams keep kFlagRawBinary and bypass Protobuf encoding entirely.
inline constexpr std::uint16_t kFlagProtobuf = 1u << 2;

// Serializes a MessageLite control-plane payload directly into a Protocol v2 binary frame.
std::vector<std::uint8_t> encodeProtoFrame(castor::protocol::FrameType type,
                                           const google::protobuf::MessageLite &message,
                                           std::uint32_t streamId = 0,
                                           std::uint16_t extraFlags = castor::protocol::kFlagNone);

// Parses a Protocol v2 frame carrying kFlagProtobuf into an existing (optionally arena-owned) message.
// Rejects frames carrying kFlagRawBinary or lacking kFlagProtobuf.
bool decodeProtoFrame(const castor::protocol::Frame &frame,
                      google::protobuf::MessageLite &out);

// Allocates a ControlEnvelope on the provided Arena with protocol_version set to kProtocolVersion.
castor::v1::ControlEnvelope *createEnvelope(google::protobuf::Arena *arena,
                                            std::uint32_t streamId = 0);

// Domain <-> Protobuf enum helpers.
castor::v1::SessionKind toProtoSessionKind(castor::runtime::SessionKind kind) noexcept;
castor::runtime::SessionKind fromProtoSessionKind(castor::v1::SessionKind kind) noexcept;
castor::v1::SessionStatus toProtoSessionStatus(std::string_view status) noexcept;
std::string fromProtoSessionStatus(castor::v1::SessionStatus status);

castor::v1::OrchestrationMode toProtoOrchestrationMode(castor::orchestration::OrchestrationMode mode) noexcept;
castor::orchestration::OrchestrationMode fromProtoOrchestrationMode(castor::v1::OrchestrationMode mode) noexcept;
castor::v1::TaskState toProtoTaskState(castor::orchestration::TaskState state) noexcept;
castor::orchestration::TaskState fromProtoTaskState(castor::v1::TaskState state) noexcept;

// Zero-Qt domain <-> Protobuf converters. TaskRecord conversion omits scopedToken by design.
void toProto(const castor::runtime::SessionRecord &src, castor::v1::SessionRecord *out);
castor::v1::SessionRecord *toProto(const castor::runtime::SessionRecord &src,
                                   google::protobuf::Arena *arena);
castor::runtime::SessionRecord fromProto(const castor::v1::SessionRecord &src);

void toProto(const castor::runtime::SessionEvent &src, castor::v1::SessionEvent *out);
castor::v1::SessionEvent *toProto(const castor::runtime::SessionEvent &src,
                                  google::protobuf::Arena *arena);
castor::runtime::SessionEvent fromProto(const castor::v1::SessionEvent &src);

void toProto(const castor::orchestration::TaskRecord &src, castor::v1::TaskRecord *out);
castor::v1::TaskRecord *toProto(const castor::orchestration::TaskRecord &src,
                                google::protobuf::Arena *arena);
castor::orchestration::TaskRecord fromProto(const castor::v1::TaskRecord &src);

void toProto(const castor::core::GitStatusEntry &src, castor::v1::GitStatusEntry *out);
castor::v1::GitStatusEntry *toProto(const castor::core::GitStatusEntry &src,
                                    google::protobuf::Arena *arena);
castor::core::GitStatusEntry fromProto(const castor::v1::GitStatusEntry &src);

void toProto(const castor::core::GitCommitInfo &src, castor::v1::GitCommitInfo *out);
castor::v1::GitCommitInfo *toProto(const castor::core::GitCommitInfo &src,
                                   google::protobuf::Arena *arena);
castor::core::GitCommitInfo fromProto(const castor::v1::GitCommitInfo &src);

} // namespace castor::contracts
