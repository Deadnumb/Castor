#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace castor::protocol {

// Little-endian wire magic "CST2" for Castor Protocol v2 binary framing.
inline constexpr std::uint32_t kFrameMagic = 0x32545343u;
inline constexpr std::uint16_t kProtocolVersion = 2;
inline constexpr std::size_t kFrameHeaderBytes = 16;
inline constexpr std::uint32_t kMaxFramePayloadBytes = 16u * 1024u * 1024u;

enum class FrameType : std::uint16_t {
    Hello = 1,
    HelloAck = 2,
    RpcRequest = 3,
    RpcResponse = 4,
    EventPush = 5,
    Subscribe = 6,
    Unsubscribe = 7,
    TerminalInput = 8,
    TerminalOutput = 9,
    TerminalResize = 10,
    FlowCredit = 11,
    ServerRequest = 12,
    ServerResponse = 13,
    Ping = 14,
    Pong = 15,
    Error = 255,
};

enum FrameFlags : std::uint16_t {
    kFlagNone = 0,
    kFlagRawBinary = 1 << 0,
    kFlagEndOfStream = 1 << 1,
};

struct FrameHeader {
    std::uint32_t magic = kFrameMagic;
    std::uint32_t payloadLen = 0;
    FrameType type = FrameType::Error;
    std::uint16_t flags = kFlagNone;
    std::uint32_t streamId = 0; // 0 = control plane; >0 = multiplexed terminal/data stream
};

struct Frame {
    FrameType type = FrameType::Error;
    std::uint16_t flags = kFlagNone;
    std::uint32_t streamId = 0;
    std::vector<std::uint8_t> payload;

    std::string payloadAsString() const
    {
        return std::string(reinterpret_cast<const char *>(payload.data()), payload.size());
    }
};

// Encodes a Protocol v2 frame into a contiguous wire buffer (16-byte LE header + payload).
std::vector<std::uint8_t> encodeFrame(const Frame &frame);
std::vector<std::uint8_t> encodeJsonFrame(FrameType type,
                                          std::string_view utf8Json,
                                          std::uint32_t streamId = 0,
                                          std::uint16_t flags = kFlagNone);
std::vector<std::uint8_t> encodeRawFrame(FrameType type,
                                         const std::uint8_t *data,
                                         std::size_t len,
                                         std::uint32_t streamId,
                                         std::uint16_t flags = kFlagRawBinary);

// Parses a 16-byte wire header. Returns std::nullopt if magic or payload length is invalid.
std::optional<FrameHeader> decodeHeader(const std::uint8_t *bytes, std::size_t len);

// Incremental stream decoder that extracts complete frames from arbitrary chunk reads.
class FrameStreamDecoder {
public:
    void feed(const std::uint8_t *data, std::size_t len);
    bool hasError() const noexcept { return m_error; }
    std::string errorMessage() const { return m_errorMsg; }
    std::optional<Frame> popFrame();
    void reset();

private:
    std::vector<std::uint8_t> m_pending;
    std::size_t m_offset = 0;
    bool m_error = false;
    std::string m_errorMsg;
};

// Constant-time string comparison over std::max(a.size(), b.size()) bytes without early exit.
bool constantTimeEquals(std::string_view a, std::string_view b) noexcept;

// Generates a cryptographically random hex capability token for authenticated IPC sessions.
std::string generateCapabilityToken(std::size_t numBytes = 24);

// Default local IPC endpoint path scoped to the current user or custom instance name.
std::string defaultLocalIpcEndpoint(std::string_view instanceName = "default");

} // namespace castor::protocol
