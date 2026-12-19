#include "core/protocol/protocol_v2.h"
#include "core/storage/runtime_store.h"
#include "platform/process/process_info.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <random>
#include <stdexcept>

namespace castor::protocol {

namespace {

inline void writeLe16(std::uint8_t *dst, std::uint16_t v) noexcept
{
    dst[0] = static_cast<std::uint8_t>(v & 0xFFu);
    dst[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
}

inline void writeLe32(std::uint8_t *dst, std::uint32_t v) noexcept
{
    dst[0] = static_cast<std::uint8_t>(v & 0xFFu);
    dst[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    dst[2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    dst[3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}

inline std::uint16_t readLe16(const std::uint8_t *src) noexcept
{
    return static_cast<std::uint16_t>(src[0]) | (static_cast<std::uint16_t>(src[1]) << 8);
}

inline std::uint32_t readLe32(const std::uint8_t *src) noexcept
{
    return static_cast<std::uint32_t>(src[0]) |
           (static_cast<std::uint32_t>(src[1]) << 8) |
           (static_cast<std::uint32_t>(src[2]) << 16) |
           (static_cast<std::uint32_t>(src[3]) << 24);
}

} // namespace

std::vector<std::uint8_t> encodeFrame(const Frame &frame)
{
    if (frame.payload.size() > kMaxFramePayloadBytes) {
        throw std::length_error("Protocol v2 frame payload exceeds maximum size");
    }
    const auto payloadLen = static_cast<std::uint32_t>(frame.payload.size());
    std::vector<std::uint8_t> out(kFrameHeaderBytes + payloadLen);
    writeLe32(out.data() + 0, kFrameMagic);
    writeLe32(out.data() + 4, payloadLen);
    writeLe16(out.data() + 8, static_cast<std::uint16_t>(frame.type));
    writeLe16(out.data() + 10, frame.flags);
    writeLe32(out.data() + 12, frame.streamId);
    if (payloadLen > 0) {
        std::memcpy(out.data() + kFrameHeaderBytes, frame.payload.data(), payloadLen);
    }
    return out;
}

std::vector<std::uint8_t> encodeJsonFrame(FrameType type,
                                          std::string_view utf8Json,
                                          std::uint32_t streamId,
                                          std::uint16_t flags)
{
    Frame f;
    f.type = type;
    f.flags = flags;
    f.streamId = streamId;
    f.payload.assign(reinterpret_cast<const std::uint8_t *>(utf8Json.data()),
                     reinterpret_cast<const std::uint8_t *>(utf8Json.data()) + utf8Json.size());
    return encodeFrame(f);
}

std::vector<std::uint8_t> encodeRawFrame(FrameType type,
                                         const std::uint8_t *data,
                                         std::size_t len,
                                         std::uint32_t streamId,
                                         std::uint16_t flags)
{
    Frame f;
    f.type = type;
    f.flags = flags;
    f.streamId = streamId;
    if (data && len > 0) {
        f.payload.assign(data, data + len);
    }
    return encodeFrame(f);
}

std::optional<FrameHeader> decodeHeader(const std::uint8_t *bytes, std::size_t len)
{
    if (!bytes || len < kFrameHeaderBytes) return std::nullopt;
    FrameHeader hdr;
    hdr.magic = readLe32(bytes + 0);
    hdr.payloadLen = readLe32(bytes + 4);
    hdr.type = static_cast<FrameType>(readLe16(bytes + 8));
    hdr.flags = readLe16(bytes + 10);
    hdr.streamId = readLe32(bytes + 12);
    if (hdr.magic != kFrameMagic || hdr.payloadLen > kMaxFramePayloadBytes) {
        return std::nullopt;
    }
    return hdr;
}

void FrameStreamDecoder::feed(const std::uint8_t *data, std::size_t len)
{
    if (m_error || !data || len == 0) return;
    if (m_offset > 0 && m_offset >= m_pending.size()) {
        m_pending.clear();
        m_offset = 0;
    } else if (m_offset > 65536) {
        m_pending.erase(m_pending.begin(), m_pending.begin() + static_cast<std::ptrdiff_t>(m_offset));
        m_offset = 0;
    }
    m_pending.insert(m_pending.end(), data, data + len);
}

std::optional<Frame> FrameStreamDecoder::popFrame()
{
    if (m_error) return std::nullopt;
    const std::size_t avail = m_pending.size() - m_offset;
    if (avail < kFrameHeaderBytes) return std::nullopt;

    const auto hdrOpt = decodeHeader(m_pending.data() + m_offset, avail);
    if (!hdrOpt.has_value()) {
        m_error = true;
        m_errorMsg = "Invalid Protocol v2 frame header magic or oversized payload";
        return std::nullopt;
    }

    const FrameHeader &hdr = *hdrOpt;
    const std::size_t total = kFrameHeaderBytes + static_cast<std::size_t>(hdr.payloadLen);
    if (avail < total) return std::nullopt;

    Frame out;
    out.type = hdr.type;
    out.flags = hdr.flags;
    out.streamId = hdr.streamId;
    if (hdr.payloadLen > 0) {
        const auto *body = m_pending.data() + m_offset + kFrameHeaderBytes;
        out.payload.assign(body, body + hdr.payloadLen);
    }
    m_offset += total;
    if (m_offset == m_pending.size()) {
        m_pending.clear();
        m_offset = 0;
    }
    return out;
}

void FrameStreamDecoder::reset()
{
    m_pending.clear();
    m_offset = 0;
    m_error = false;
    m_errorMsg.clear();
}

bool constantTimeEquals(std::string_view a, std::string_view b) noexcept
{
    const std::size_t maxLen = std::max(a.size(), b.size());
    volatile unsigned char diff = (a.size() != b.size()) ? 1u : 0u;
    for (std::size_t i = 0; i < maxLen; ++i) {
        const unsigned char ca = (i < a.size()) ? static_cast<unsigned char>(a[i]) : 0u;
        const unsigned char cb = (i < b.size()) ? static_cast<unsigned char>(b[i]) : 0u;
        diff = static_cast<unsigned char>(diff | static_cast<unsigned char>(ca ^ cb));
    }
    return diff == 0;
}

std::string generateCapabilityToken(std::size_t numBytes)
{
    std::vector<std::uint8_t> raw(numBytes, 0);
    if (!castor::platform::fillSecureRandom(raw.data(), raw.size())) {
        std::random_device rd;
        for (auto &b : raw) {
            b = static_cast<std::uint8_t>(rd() & 0xFFu);
        }
    }
    std::string hex;
    hex.reserve(numBytes * 2);
    for (std::uint8_t b : raw) {
        fmt::format_to(std::back_inserter(hex), "{:02x}", b);
    }
    return hex;
}

std::string defaultLocalIpcEndpoint(std::string_view instanceName)
{
    const std::string clean = castor::core::RuntimeStore::sanitizeKey(instanceName, "default");
    return castor::platform::localIpcEndpointPath(clean);
}

} // namespace castor::protocol
