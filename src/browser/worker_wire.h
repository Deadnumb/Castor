#pragma once

#include "browser/lifecycle.h"
#include "browser/tab_registry.h"
#include "core/json/json_value.h"
#include "core/protocol/protocol_v2.h"
#include "castor/browser/v1/browser.pb.h"

#include <google/protobuf/message_lite.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace castor::browser {

/// Generated types of the browser control-plane contract.
namespace pb = ::castor::browser::v1;

/// Version of the browser control-plane contract, carried in every envelope.
inline constexpr std::uint32_t kContractVersion = 1;

/// Protocol v2 frame type of every worker event, WorkerHello included.
inline constexpr castor::protocol::FrameType kEventFrameType = castor::protocol::FrameType::EventPush;

/// Protocol v2 frame type of every worker response.
inline constexpr castor::protocol::FrameType kResponseFrameType =
    castor::protocol::FrameType::RpcResponse;

/// Wire flag marking Protocol v2 frames whose payload is a serialized Protobuf message. It has
/// the value of castor::contracts::kFlagProtobuf, which the worker does not link.
inline constexpr std::uint16_t kFlagProtobuf = 1u << 2;

/// Builds an envelope with the contract version set.
pb::BrowserEnvelope makeEnvelope();

/// Serializes bytes into one Protocol v2 frame with a 16-byte header and |streamId|.
std::vector<std::uint8_t> encodeBytesFrame(castor::protocol::FrameType type,
                                           std::string_view payload,
                                           std::uint16_t flags = castor::protocol::kFlagNone,
                                           std::uint32_t streamId = 0);

/// Serializes a message into one Protocol v2 frame with kFlagProtobuf.
std::vector<std::uint8_t> encodeWireFrame(castor::protocol::FrameType type,
                                          const google::protobuf::MessageLite &message,
                                          std::uint16_t extraFlags = castor::protocol::kFlagNone);

/// Incremental decoder for Protocol v2 frames fed with arbitrary byte chunks.
///
/// A frame header is judged as soon as its bytes arrived, so bytes that are no frame fail while
/// they are still far from a complete one. From then on the decoder fails for good: a stream
/// cannot resume in the middle of bytes that were no frame.
class WireFrameDecoder {
public:
    void feed(const std::uint8_t *data, std::size_t len);
    /// Returns the next complete frame, or std::nullopt while none is buffered or after an error.
    std::optional<castor::protocol::Frame> popFrame();

    bool hasError() const noexcept { return m_failed; }
    const std::string &errorMessage() const noexcept { return m_error; }
    void reset();

private:
    std::vector<std::uint8_t> m_pending;
    std::size_t m_offset = 0;
    bool m_failed = false;
    std::string m_error;
};

/// Parses a frame carrying kFlagProtobuf into |out|. Returns false for every other frame.
bool decodeEnvelope(const castor::protocol::Frame &frame, pb::BrowserEnvelope &out);

/// Body of the HelloAck frame the worker answers to a Protocol v2 Hello frame.
castor::json::JsonValue makeHelloAck(std::string_view instance, std::uint32_t pid);

/// Body of the Protocol v2 Error frame that ends a session the worker refuses.
castor::json::JsonValue makeSessionError(std::string_view code, std::string message);

pb::WorkerState toProto(WorkerPhase phase) noexcept;
pb::ExitReason toProto(ExitReason reason) noexcept;
pb::TabLoadState toProto(platform::browser::CefLoadState state) noexcept;
pb::FramePath toProto(platform::browser::FrameTransport transport) noexcept;
pb::PaintSurface toProto(platform::browser::PaintSurface surface) noexcept;

pb::TabInfo toProto(const TabRecord &tab);
/// |pixels| may be null; it must hold |bytes| bytes of BGRA pixel data otherwise.
pb::FrameDescriptor toProto(const platform::browser::FrameSurface &surface,
                            const std::uint8_t *pixels,
                            std::size_t bytes);
/// Error reply to the request |requestId|.
pb::BrowserEnvelope makeError(std::uint64_t requestId, pb::BrowserErrorCode code, std::string message);

/// Converts one request into the engine-neutral input event. Returns false with a reason in
/// |errorOut| when the event names an unset variant or carries an out-of-range value.
bool fromProto(const pb::InputEvent &event,
               platform::browser::BrowserInputEvent &out,
               std::string &errorOut);

} // namespace castor::browser
