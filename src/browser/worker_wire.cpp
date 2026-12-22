#include "browser/worker_wire.h"

#include <cstring>
#include <string_view>
#include <utility>

namespace castor::browser {

namespace {

void writeLe16(std::uint8_t *dst, std::uint16_t v) noexcept
{
    dst[0] = static_cast<std::uint8_t>(v & 0xFFu);
    dst[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
}

void writeLe32(std::uint8_t *dst, std::uint32_t v) noexcept
{
    dst[0] = static_cast<std::uint8_t>(v & 0xFFu);
    dst[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    dst[2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    dst[3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}

std::uint16_t readLe16(const std::uint8_t *src) noexcept
{
    return static_cast<std::uint16_t>(src[0]) | static_cast<std::uint16_t>(src[1] << 8);
}

std::uint32_t readLe32(const std::uint8_t *src) noexcept
{
    return static_cast<std::uint32_t>(src[0]) | (static_cast<std::uint32_t>(src[1]) << 8) |
           (static_cast<std::uint32_t>(src[2]) << 16) |
           (static_cast<std::uint32_t>(src[3]) << 24);
}

/// Returns why the frame that starts at |bytes| cannot be part of the protocol, or null while the
/// |available| bytes pass their checks. A check runs once its bytes arrived, so a frame is refused
/// long before it could be complete.
const char *headerFault(const std::uint8_t *bytes, std::size_t available) noexcept
{
    if (available >= 4 && readLe32(bytes + 0) != castor::protocol::kFrameMagic) {
        return "frame header is not Castor Protocol v2";
    }
    if (available >= 8 && readLe32(bytes + 4) > castor::protocol::kMaxFramePayloadBytes) {
        return "frame payload is longer than the protocol allows";
    }
    return nullptr;
}

} // namespace

pb::BrowserEnvelope makeEnvelope()
{
    pb::BrowserEnvelope envelope;
    envelope.set_protocol_version(kContractVersion);
    return envelope;
}

std::vector<std::uint8_t> encodeBytesFrame(castor::protocol::FrameType type,
                                           std::string_view payload,
                                           std::uint16_t flags,
                                           std::uint32_t streamId)
{
    std::vector<std::uint8_t> out(castor::protocol::kFrameHeaderBytes + payload.size());
    std::memcpy(out.data() + castor::protocol::kFrameHeaderBytes, payload.data(), payload.size());
    writeLe32(out.data() + 0, castor::protocol::kFrameMagic);
    writeLe32(out.data() + 4, static_cast<std::uint32_t>(payload.size()));
    writeLe16(out.data() + 8, static_cast<std::uint16_t>(type));
    writeLe16(out.data() + 10, flags);
    writeLe32(out.data() + 12, streamId);
    return out;
}

std::vector<std::uint8_t> encodeWireFrame(castor::protocol::FrameType type,
                                          const google::protobuf::MessageLite &message,
                                          std::uint16_t extraFlags)
{
    const std::size_t bodyBytes = static_cast<std::size_t>(message.ByteSizeLong());
    std::vector<std::uint8_t> out(castor::protocol::kFrameHeaderBytes + bodyBytes);
    // A buffer of ByteSizeLong() bytes always takes the message, so the result is not inspected.
    static_cast<void>(message.SerializeWithCachedSizesToArray(out.data() + castor::protocol::kFrameHeaderBytes));
    writeLe32(out.data() + 0, castor::protocol::kFrameMagic);
    writeLe32(out.data() + 4, static_cast<std::uint32_t>(bodyBytes));
    writeLe16(out.data() + 8, static_cast<std::uint16_t>(type));
    writeLe16(out.data() + 10, static_cast<std::uint16_t>(kFlagProtobuf | extraFlags));
    writeLe32(out.data() + 12, 0);
    return out;
}

void WireFrameDecoder::feed(const std::uint8_t *data, std::size_t len)
{
    if (m_failed || data == nullptr || len == 0) {
        return;
    }
    if (m_offset > 0 && m_offset >= m_pending.size()) {
        m_pending.clear();
        m_offset = 0;
    }
    m_pending.insert(m_pending.end(), data, data + len);
    const char *fault = headerFault(m_pending.data() + m_offset, m_pending.size() - m_offset);
    if (fault != nullptr) {
        // Bytes that are no frame never add up to one, so the stream is left for good.
        m_failed = true;
        m_error = fault;
    }
}

std::optional<castor::protocol::Frame> WireFrameDecoder::popFrame()
{
    if (m_failed) {
        return std::nullopt;
    }
    const std::size_t available = m_pending.size() - m_offset;
    if (available < castor::protocol::kFrameHeaderBytes) {
        return std::nullopt;
    }
    const std::uint8_t *bytes = m_pending.data() + m_offset;
    if (const char *fault = headerFault(bytes, available)) {
        m_failed = true;
        m_error = fault;
        return std::nullopt;
    }
    const std::uint32_t payloadLen = readLe32(bytes + 4);
    const std::size_t total = castor::protocol::kFrameHeaderBytes + payloadLen;
    if (available < total) {
        return std::nullopt;
    }

    castor::protocol::Frame frame;
    frame.type = static_cast<castor::protocol::FrameType>(readLe16(bytes + 8));
    frame.flags = readLe16(bytes + 10);
    frame.streamId = readLe32(bytes + 12);
    if (payloadLen > 0) {
        frame.payload.assign(bytes + castor::protocol::kFrameHeaderBytes,
                             bytes + castor::protocol::kFrameHeaderBytes + payloadLen);
    }
    m_offset += total;
    if (m_offset == m_pending.size()) {
        m_pending.clear();
        m_offset = 0;
    } else if (m_offset > 64u * 1024u) {
        // Bound the buffer while a stream keeps delivering partial frames.
        m_pending.erase(m_pending.begin(), m_pending.begin() + static_cast<std::ptrdiff_t>(m_offset));
        m_offset = 0;
    }
    return frame;
}

void WireFrameDecoder::reset()
{
    m_pending.clear();
    m_offset = 0;
    m_failed = false;
    m_error.clear();
}

bool decodeEnvelope(const castor::protocol::Frame &frame, pb::BrowserEnvelope &out)
{
    const bool protobuf = (frame.flags & kFlagProtobuf) != 0 && (frame.flags & castor::protocol::kFlagRawBinary) == 0;
    if (!protobuf) {
        return false;
    }
    return out.ParseFromArray(frame.payload.data(), static_cast<int>(frame.payload.size())) &&
           out.protocol_version() == kContractVersion;
}

castor::json::JsonValue makeHelloAck(std::string_view instance, std::uint32_t pid)
{
    return castor::json::JsonValue::object({
        {"version", castor::protocol::kProtocolVersion},
        {"server", "castor-browser-worker"},
        {"instance", instance},
        {"pid", pid},
        {"contract", kContractVersion},
    });
}

castor::json::JsonValue makeSessionError(std::string_view code, std::string message)
{
    return castor::json::JsonValue::object({
        {"code", code},
        {"message", std::move(message)},
    });
}

pb::WorkerState toProto(WorkerPhase phase) noexcept
{
    switch (phase) {
    case WorkerPhase::Starting:
        return pb::WORKER_STATE_STARTING;
    case WorkerPhase::Active:
        return pb::WORKER_STATE_ACTIVE;
    case WorkerPhase::Idle:
        return pb::WORKER_STATE_IDLE;
    case WorkerPhase::Exiting:
        return pb::WORKER_STATE_EXITING;
    case WorkerPhase::Dormant:
        break;
    }
    return pb::WORKER_STATE_UNSPECIFIED;
}

pb::ExitReason toProto(ExitReason reason) noexcept
{
    switch (reason) {
    case ExitReason::LastTabClosed:
        return pb::EXIT_REASON_LAST_TAB_CLOSED;
    case ExitReason::ShutdownRequested:
        return pb::EXIT_REASON_SHUTDOWN_REQUESTED;
    case ExitReason::EngineFailure:
        return pb::EXIT_REASON_ENGINE_FAILURE;
    case ExitReason::IdleTimeout:
        return pb::EXIT_REASON_IDLE_TIMEOUT;
    case ExitReason::ParentExited:
        return pb::EXIT_REASON_PARENT_EXITED;
    case ExitReason::None:
        break;
    }
    return pb::EXIT_REASON_UNSPECIFIED;
}

pb::TabLoadState toProto(platform::browser::CefLoadState state) noexcept
{
    switch (state) {
    case platform::browser::CefLoadState::Empty:
        return pb::TAB_LOAD_STATE_EMPTY;
    case platform::browser::CefLoadState::Loading:
        return pb::TAB_LOAD_STATE_LOADING;
    case platform::browser::CefLoadState::Loaded:
        return pb::TAB_LOAD_STATE_LOADED;
    case platform::browser::CefLoadState::Failed:
        return pb::TAB_LOAD_STATE_FAILED;
    }
    return pb::TAB_LOAD_STATE_UNSPECIFIED;
}

pb::FramePath toProto(platform::browser::FrameTransport transport) noexcept
{
    switch (transport) {
    case platform::browser::FrameTransport::SharedTexture:
        return pb::FRAME_PATH_SHARED_TEXTURE;
    case platform::browser::FrameTransport::CpuReadback:
        return pb::FRAME_PATH_CPU_READBACK;
    case platform::browser::FrameTransport::None:
        break;
    }
    return pb::FRAME_PATH_UNSPECIFIED;
}

pb::PaintSurface toProto(platform::browser::PaintSurface surface) noexcept
{
    switch (surface) {
    case platform::browser::PaintSurface::View:
        return pb::PAINT_SURFACE_VIEW;
    case platform::browser::PaintSurface::Popup:
        return pb::PAINT_SURFACE_POPUP;
    }
    return pb::PAINT_SURFACE_UNSPECIFIED;
}

pb::TabInfo toProto(const TabRecord &tab)
{
    pb::TabInfo info;
    info.set_tab_id(tab.tabId);
    info.set_url(tab.url);
    info.set_title(tab.title);
    info.set_width(tab.geometry.width);
    info.set_height(tab.geometry.height);
    info.set_device_scale_factor(tab.geometry.deviceScaleFactor);
    info.set_load_state(toProto(tab.loadState));
    info.set_cdp_target_id(tab.cdpTargetId);
    info.set_can_go_back(tab.canGoBack);
    info.set_can_go_forward(tab.canGoForward);
    info.set_frame_generation(tab.frameGeneration);
    return info;
}

pb::FrameDescriptor toProto(const platform::browser::FrameSurface &surface,
                            const std::uint8_t *pixels,
                            std::size_t bytes)
{
    pb::FrameDescriptor frame;
    frame.set_path(toProto(surface.transport));
    frame.set_tab_id(surface.tabId);
    frame.set_width(surface.width);
    frame.set_height(surface.height);
    frame.set_format(surface.format);
    frame.set_shared_handle(surface.sharedHandle);
    frame.set_buffer_index(surface.bufferIndex);
    frame.set_generation(surface.generation);
    frame.set_sync_key(surface.syncKey);
    frame.set_diagnostics(surface.diagnostics);
    frame.set_timestamp_us(surface.timestampUs);
    frame.set_surface(toProto(surface.surface));
    frame.set_x(surface.x);
    frame.set_y(surface.y);
    if (pixels != nullptr && bytes > 0) {
        frame.set_cpu_pixels(reinterpret_cast<const char *>(pixels), bytes);
    }
    return frame;
}

pb::BrowserEnvelope makeError(std::uint64_t requestId, pb::BrowserErrorCode code, std::string message)
{
    pb::BrowserEnvelope envelope = makeEnvelope();
    envelope.set_request_id(requestId);
    envelope.mutable_error()->set_code(code);
    envelope.mutable_error()->set_message(std::move(message));
    return envelope;
}

bool fromProto(const pb::InputEvent &event, platform::browser::BrowserInputEvent &out,
               std::string &errorOut)
{
    errorOut.clear();
    out.tabId = event.tab_id();
    switch (event.event_case()) {
    case pb::InputEvent::kMouseEvent: {
        const pb::MouseEvent &src = event.mouse_event();
        platform::browser::BrowserMouseEvent mouse;
        switch (src.type()) {
        case pb::MOUSE_EVENT_TYPE_MOVED:
            mouse.action = platform::browser::CefMouseAction::Moved;
            break;
        case pb::MOUSE_EVENT_TYPE_PRESSED:
            mouse.action = platform::browser::CefMouseAction::Pressed;
            break;
        case pb::MOUSE_EVENT_TYPE_RELEASED:
            mouse.action = platform::browser::CefMouseAction::Released;
            break;
        default:
            errorOut = "mouse event type is unknown";
            return false;
        }
        switch (src.button()) {
        case pb::MOUSE_BUTTON_LEFT:
            mouse.button = platform::browser::CefMouseButton::Left;
            break;
        case pb::MOUSE_BUTTON_MIDDLE:
            mouse.button = platform::browser::CefMouseButton::Middle;
            break;
        case pb::MOUSE_BUTTON_RIGHT:
            mouse.button = platform::browser::CefMouseButton::Right;
            break;
        default:
            errorOut = "mouse event button is unknown";
            return false;
        }
        mouse.x = src.x();
        mouse.y = src.y();
        mouse.clickCount = src.click_count();
        mouse.modifiers = src.modifiers();
        out.event = std::move(mouse);
        return true;
    }
    case pb::InputEvent::kWheelEvent: {
        const pb::WheelEvent &src = event.wheel_event();
        platform::browser::BrowserWheelEvent wheel;
        wheel.deltaX = src.delta_x();
        wheel.deltaY = src.delta_y();
        wheel.x = src.x();
        wheel.y = src.y();
        wheel.modifiers = src.modifiers();
        out.event = std::move(wheel);
        return true;
    }
    case pb::InputEvent::kKeyEvent: {
        const pb::KeyEvent &src = event.key_event();
        platform::browser::BrowserKeyEvent key;
        switch (src.type()) {
        case pb::KEY_EVENT_TYPE_RAW_KEYDOWN:
            key.action = platform::browser::CefKeyAction::RawKeyDown;
            break;
        case pb::KEY_EVENT_TYPE_KEYDOWN:
            key.action = platform::browser::CefKeyAction::KeyDown;
            break;
        case pb::KEY_EVENT_TYPE_KEYUP:
            key.action = platform::browser::CefKeyAction::KeyUp;
            break;
        case pb::KEY_EVENT_TYPE_CHAR:
            key.action = platform::browser::CefKeyAction::Char;
            break;
        default:
            errorOut = "key event type is unknown";
            return false;
        }
        key.modifiers = src.modifiers();
        key.key = src.key();
        key.nativeKeyCode = src.native_key_code();
        key.text = src.text();
        key.isSystemKey = src.is_system_key();
        out.event = std::move(key);
        return true;
    }
    case pb::InputEvent::kImeComposition: {
        const pb::ImeCompositionEvent &src = event.ime_composition();
        platform::browser::BrowserImeComposition composition;
        composition.text = src.text();
        composition.selectionStart = src.selection_start();
        composition.selectionEnd = src.selection_end();
        out.event = std::move(composition);
        return true;
    }
    case pb::InputEvent::kTextCommit: {
        const pb::TextCommitEvent &src = event.text_commit();
        platform::browser::BrowserTextCommit commit;
        commit.text = src.text();
        out.event = std::move(commit);
        return true;
    }
    case pb::InputEvent::kFocusEvent: {
        platform::browser::BrowserFocusChange focus;
        focus.focused = event.focus_event().focused();
        out.event = std::move(focus);
        return true;
    }
    case pb::InputEvent::EVENT_NOT_SET:
        break;
    }
    errorOut = "input event carries no event body";
    return false;
}

} // namespace castor::browser
