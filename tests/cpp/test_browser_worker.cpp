// Unit tests of the browser worker core: contract wire format, frame handoff, lifecycle, tab
// registry, configuration, and the controller against a fake engine.
#include "browser/cdp_endpoint.h"
#include "browser/frame_queue.h"
#include "browser/lifecycle.h"
#include "browser/tab_registry.h"
#include "browser/worker_config.h"
#include "browser/worker_controller.h"
#include "browser/worker_wire.h"
#include "platform/browser/cef_host.h"
#include "platform/browser/shared_texture_bridge.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#define CASTOR_CHECK(cond)                                                     \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                          \
        }                                                                      \
    } while (0)

namespace {

using castor::browser::ExitReason;
using castor::browser::WorkerController;
using castor::browser::WorkerControllerSettings;
using castor::browser::WorkerPhase;
using castor::protocol::FrameType;
namespace pb = castor::browser::pb;
namespace platform_browser = castor::platform::browser;
using platform_browser::CefHost;
using platform_browser::CefHostObserver;
using platform_browser::FrameSurface;
using platform_browser::FrameTransport;
using platform_browser::PaintSurface;

std::size_t countBody(const std::vector<pb::BrowserEnvelope> &events, pb::BrowserEnvelope::BodyCase body)
{
    std::size_t count = 0;
    for (const auto &event : events) {
        count += event.body_case() == body ? 1 : 0;
    }
    return count;
}

std::uint32_t readLe32(const std::vector<std::uint8_t> &bytes, std::size_t offset)
{
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

FrameSurface sharedTextureFrame(std::uint32_t tabId = 1)
{
    FrameSurface frame;
    frame.tabId = tabId;
    frame.surface = PaintSurface::View;
    frame.transport = FrameTransport::SharedTexture;
    frame.width = 640;
    frame.height = 480;
    frame.format = 87;
    frame.sharedHandle = 0x1234;
    frame.bufferIndex = 0;
    frame.generation = 1;
    frame.syncKey = 1;
    return frame;
}

pb::BrowserEnvelope createTabRequest(std::uint64_t requestId)
{
    pb::BrowserEnvelope request = castor::browser::makeEnvelope();
    request.set_request_id(requestId);
    request.mutable_create_tab()->set_url("https://example.com/");
    request.mutable_create_tab()->set_width(1024);
    request.mutable_create_tab()->set_height(768);
    request.mutable_create_tab()->set_device_scale_factor(1.5);
    return request;
}

pb::BrowserEnvelope closeTabRequest(std::uint64_t requestId, std::uint32_t tabId)
{
    pb::BrowserEnvelope request = castor::browser::makeEnvelope();
    request.set_request_id(requestId);
    request.mutable_close_tab()->set_tab_id(tabId);
    return request;
}

pb::BrowserEnvelope statusRequest(std::uint64_t requestId)
{
    pb::BrowserEnvelope request = castor::browser::makeEnvelope();
    request.set_request_id(requestId);
    request.mutable_worker_status();
    return request;
}

pb::BrowserEnvelope shutdownRequest(std::uint64_t requestId, std::uint32_t timeoutMs)
{
    pb::BrowserEnvelope request = castor::browser::makeEnvelope();
    request.set_request_id(requestId);
    request.mutable_shutdown()->set_timeout_ms(timeoutMs);
    return request;
}

pb::ExitReason exitReasonOf(const castor::browser::WorkerOutgoing &outgoing)
{
    return outgoing.events.back().worker_exiting().reason();
}

// Wire format of Protocol v2 frames that carry browser contract envelopes.

int testWireRoundTrip()
{
    pb::BrowserEnvelope request = createTabRequest(42);
    const std::vector<std::uint8_t> wire =
        castor::browser::encodeWireFrame(FrameType::RpcRequest, request);
    CASTOR_CHECK(wire.size() == castor::protocol::kFrameHeaderBytes + request.ByteSizeLong());
    // Little-endian "CST2" magic, payload length, frame type, kFlagProtobuf, and stream 0.
    CASTOR_CHECK(wire[0] == 'C' && wire[1] == 'S' && wire[2] == 'T' && wire[3] == '2');
    CASTOR_CHECK(readLe32(wire, 4) == request.ByteSizeLong());
    CASTOR_CHECK(wire[8] == static_cast<std::uint8_t>(FrameType::RpcRequest) && wire[9] == 0);
    CASTOR_CHECK(wire[10] == castor::browser::kFlagProtobuf && wire[11] == 0);
    CASTOR_CHECK(readLe32(wire, 12) == 0);

    // Feeding one byte at a time yields the frame only after the last byte.
    castor::browser::WireFrameDecoder decoder;
    for (std::size_t i = 0; i + 1 < wire.size(); ++i) {
        decoder.feed(wire.data() + i, 1);
        CASTOR_CHECK(!decoder.popFrame().has_value());
        CASTOR_CHECK(!decoder.hasError());
    }
    decoder.feed(wire.data() + wire.size() - 1, 1);
    const auto frame = decoder.popFrame();
    CASTOR_CHECK(frame.has_value());
    CASTOR_CHECK(frame->type == FrameType::RpcRequest);
    CASTOR_CHECK((frame->flags & castor::browser::kFlagProtobuf) != 0);
    pb::BrowserEnvelope decoded;
    CASTOR_CHECK(castor::browser::decodeEnvelope(*frame, decoded));
    CASTOR_CHECK(decoded.request_id() == 42 && decoded.body_case() == pb::BrowserEnvelope::kCreateTab);
    CASTOR_CHECK(decoded.create_tab().url() == "https://example.com/" &&
                 decoded.create_tab().width() == 1024 && decoded.create_tab().height() == 768 &&
                 decoded.create_tab().device_scale_factor() == 1.5);
    CASTOR_CHECK(decoded.SerializeAsString() == request.SerializeAsString());

    // Two frames in one stream survive arbitrary chunk boundaries.
    const pb::BrowserEnvelope second = closeTabRequest(43, 7);
    std::vector<std::uint8_t> stream(wire);
    const std::vector<std::uint8_t> wire2 =
        castor::browser::encodeWireFrame(FrameType::RpcRequest, second);
    stream.insert(stream.end(), wire2.begin(), wire2.end());
    castor::browser::WireFrameDecoder chunked;
    for (std::size_t offset = 0; offset < stream.size();) {
        const std::size_t chunk = offset % 2 == 0 ? 3 : 7;
        chunked.feed(stream.data() + offset, std::min(chunk, stream.size() - offset));
        offset += chunk;
    }
    const auto first = chunked.popFrame();
    const auto last = chunked.popFrame();
    CASTOR_CHECK(first.has_value() && last.has_value());
    CASTOR_CHECK(castor::browser::decodeEnvelope(*first, decoded) && decoded.request_id() == 42);
    CASTOR_CHECK(castor::browser::decodeEnvelope(*last, decoded) && decoded.request_id() == 43 &&
                 decoded.close_tab().tab_id() == 7);
    CASTOR_CHECK(!chunked.popFrame().has_value());

    // A corrupted magic ends the stream with an error that reset() clears.
    std::vector<std::uint8_t> corrupt = wire;
    corrupt[0] = 'X';
    castor::browser::WireFrameDecoder broken;
    broken.feed(corrupt.data(), corrupt.size());
    CASTOR_CHECK(!broken.popFrame().has_value());
    CASTOR_CHECK(broken.hasError() && !broken.errorMessage().empty());
    broken.reset();
    CASTOR_CHECK(!broken.hasError() && broken.errorMessage().empty());

    // A payload length beyond the protocol maximum is rejected before any allocation.
    std::vector<std::uint8_t> oversized(castor::protocol::kFrameHeaderBytes, 0);
    oversized[0] = 'C';
    oversized[1] = 'S';
    oversized[2] = 'T';
    oversized[3] = '2';
    const std::uint32_t tooMuch = castor::protocol::kMaxFramePayloadBytes + 1;
    oversized[4] = static_cast<std::uint8_t>(tooMuch & 0xFF);
    oversized[5] = static_cast<std::uint8_t>((tooMuch >> 8) & 0xFF);
    oversized[6] = static_cast<std::uint8_t>((tooMuch >> 16) & 0xFF);
    oversized[7] = static_cast<std::uint8_t>((tooMuch >> 24) & 0xFF);
    castor::browser::WireFrameDecoder huge;
    huge.feed(oversized.data(), oversized.size());
    CASTOR_CHECK(!huge.popFrame().has_value() && huge.hasError());

    // A header is judged as soon as its bytes arrived, so bytes that are no stream fail long
    // before they could add up to a frame: four bytes of another protocol, or eight bytes that
    // name a length beyond the limit. Fewer bytes still wait for the rest.
    castor::browser::WireFrameDecoder stranger;
    stranger.feed(reinterpret_cast<const std::uint8_t *>("GET "), 4);
    CASTOR_CHECK(stranger.hasError() && !stranger.popFrame().has_value());
    castor::browser::WireFrameDecoder partial;
    partial.feed(oversized.data(), 8);
    CASTOR_CHECK(partial.hasError());
    castor::browser::WireFrameDecoder few;
    few.feed(reinterpret_cast<const std::uint8_t *>("abc"), 3);
    CASTOR_CHECK(!few.hasError());

    // The same holds for garbage that follows a valid frame in the stream.
    castor::browser::WireFrameDecoder trailing;
    trailing.feed(wire.data(), wire.size());
    const auto leading = trailing.popFrame();
    CASTOR_CHECK(leading.has_value() && !trailing.hasError());
    trailing.feed(reinterpret_cast<const std::uint8_t *>("HTTP"), 4);
    CASTOR_CHECK(trailing.hasError() && !trailing.popFrame().has_value());

    // Only frames flagged kFlagProtobuf with a supported contract version decode.
    castor::protocol::Frame plain;
    plain.type = FrameType::RpcRequest;
    plain.flags = castor::protocol::kFlagNone;
    CASTOR_CHECK(!castor::browser::decodeEnvelope(plain, decoded));
    plain.flags = castor::browser::kFlagProtobuf | castor::protocol::kFlagRawBinary;
    CASTOR_CHECK(!castor::browser::decodeEnvelope(plain, decoded));
    plain.flags = castor::browser::kFlagProtobuf;
    plain.payload.assign(16, 0xAB);
    CASTOR_CHECK(!castor::browser::decodeEnvelope(plain, decoded));
    pb::BrowserEnvelope foreign = createTabRequest(1);
    foreign.set_protocol_version(castor::browser::kContractVersion + 1);
    const std::string foreignBytes = foreign.SerializeAsString();
    plain.payload.assign(foreignBytes.begin(), foreignBytes.end());
    CASTOR_CHECK(!castor::browser::decodeEnvelope(plain, decoded));

    // The handshake frames are Protocol v2 frames with a JSON body and no flag.
    const std::string ack = castor::browser::makeHelloAck("main", 99).dump();
    const std::vector<std::uint8_t> ackWire =
        castor::browser::encodeBytesFrame(FrameType::HelloAck, ack);
    CASTOR_CHECK(ackWire.size() == castor::protocol::kFrameHeaderBytes + ack.size());
    CASTOR_CHECK(ackWire[8] == static_cast<std::uint8_t>(FrameType::HelloAck) && ackWire[9] == 0);
    CASTOR_CHECK(ackWire[10] == 0 && ackWire[11] == 0);
    CASTOR_CHECK(std::string(ackWire.begin() + 16, ackWire.end()) == ack);
    CASTOR_CHECK(ack.find("\"contract\":1") != std::string::npos);
    CASTOR_CHECK(ack.find("\"pid\":99") != std::string::npos);
    return 0;
}

// GPU frame descriptor validation and its contract mapping.

int testFrameDescriptor()
{
    std::string error;
    const FrameSurface valid = sharedTextureFrame();
    CASTOR_CHECK(platform_browser::validateFrameSurface(valid, error) && error.empty());

    auto isRejected = [](FrameSurface frame) {
        std::string reason;
        const bool ok = platform_browser::validateFrameSurface(frame, reason);
        return !ok && !reason.empty();
    };
    FrameSurface bad = sharedTextureFrame();
    bad.sharedHandle = 0;
    CASTOR_CHECK(isRejected(bad));
    bad = sharedTextureFrame();
    bad.bufferIndex = platform_browser::kSurfaceRingSize;
    CASTOR_CHECK(isRejected(bad));
    bad = sharedTextureFrame();
    bad.syncKey = 0;
    CASTOR_CHECK(isRejected(bad));
    bad = sharedTextureFrame();
    bad.generation = 0;
    CASTOR_CHECK(isRejected(bad));
    bad = sharedTextureFrame();
    bad.format = 0;
    CASTOR_CHECK(isRejected(bad));
    bad = sharedTextureFrame();
    bad.diagnostics = platform_browser::kDiagnosticCpuReadback;
    CASTOR_CHECK(isRejected(bad));
    bad = sharedTextureFrame();
    bad.x = 1;
    CASTOR_CHECK(isRejected(bad));
    bad = sharedTextureFrame();
    bad.height = 0;
    CASTOR_CHECK(isRejected(bad));
    bad = sharedTextureFrame();
    bad.width = platform_browser::kMaxSurfaceEdgePixels + 1;
    CASTOR_CHECK(isRejected(bad));
    bad = sharedTextureFrame();
    bad.tabId = 0;
    CASTOR_CHECK(isRejected(bad));

    // The contract mapping carries every field.
    const pb::FrameDescriptor descriptor = castor::browser::toProto(valid, nullptr, 0);
    CASTOR_CHECK(descriptor.path() == pb::FRAME_PATH_SHARED_TEXTURE);
    CASTOR_CHECK(descriptor.tab_id() == 1 && descriptor.width() == 640 && descriptor.height() == 480);
    CASTOR_CHECK(descriptor.format() == 87 && descriptor.shared_handle() == 0x1234);
    CASTOR_CHECK(descriptor.buffer_index() == 0 && descriptor.generation() == 1 && descriptor.sync_key() == 1);
    CASTOR_CHECK(descriptor.surface() == pb::PAINT_SURFACE_VIEW && descriptor.cpu_pixels().empty());

    // A CPU readback frame carries its pixels and the flag that names the path.
    const std::vector<std::uint8_t> pixels(4 * 3 * 4, 0x7F);
    FrameSurface cpu = sharedTextureFrame();
    cpu.transport = FrameTransport::CpuReadback;
    cpu.sharedHandle = 0;
    cpu.syncKey = 0;
    cpu.bufferIndex = 0;
    cpu.width = 4;
    cpu.height = 3;
    cpu.diagnostics = platform_browser::kDiagnosticCpuReadback;
    CASTOR_CHECK(platform_browser::validateFrameSurface(cpu, error));
    const pb::FrameDescriptor cpuDescriptor = castor::browser::toProto(cpu, pixels.data(), pixels.size());
    CASTOR_CHECK(cpuDescriptor.path() == pb::FRAME_PATH_CPU_READBACK && cpuDescriptor.shared_handle() == 0);
    CASTOR_CHECK(cpuDescriptor.cpu_pixels().size() == pixels.size());
    cpu.diagnostics = platform_browser::kDiagnosticNone;
    CASTOR_CHECK(isRejected(cpu));
    cpu.diagnostics = platform_browser::kDiagnosticCpuReadback;
    cpu.syncKey = 9;
    CASTOR_CHECK(isRejected(cpu));

    // A popup descriptor without pixels withdraws the popup and passes.
    FrameSurface withdrawn = sharedTextureFrame();
    withdrawn.surface = PaintSurface::Popup;
    withdrawn.transport = FrameTransport::None;
    withdrawn.width = 0;
    withdrawn.height = 0;
    withdrawn.sharedHandle = 0;
    withdrawn.syncKey = 0;
    withdrawn.bufferIndex = 0;
    withdrawn.format = 0;
    withdrawn.generation = 0;
    CASTOR_CHECK(platform_browser::validateFrameSurface(withdrawn, error));
    const pb::FrameDescriptor withdrawnDescriptor = castor::browser::toProto(withdrawn, nullptr, 0);
    CASTOR_CHECK(withdrawnDescriptor.surface() == pb::PAINT_SURFACE_POPUP &&
                 withdrawnDescriptor.path() == pb::FRAME_PATH_UNSPECIFIED);

    // Geometry takes the default size for a zero edge and stays inside the engine range.
    platform_browser::CefTabGeometry geometry;
    geometry.width = 0;
    geometry.height = 0;
    geometry.deviceScaleFactor = 2.0;
    geometry = platform_browser::normalizeTabGeometry(geometry);
    CASTOR_CHECK(geometry.width == 1280 && geometry.height == 720 && geometry.deviceScaleFactor == 2.0);
    geometry.width = 99999;
    geometry.height = 4;
    geometry.deviceScaleFactor = 100.0;
    geometry = platform_browser::normalizeTabGeometry(geometry);
    CASTOR_CHECK(geometry.width == platform_browser::kMaxSurfaceEdgePixels && geometry.height == 4);
    CASTOR_CHECK(geometry.deviceScaleFactor == 0.0);
    geometry.deviceScaleFactor = std::numeric_limits<double>::quiet_NaN();
    CASTOR_CHECK(platform_browser::normalizeTabGeometry(geometry).deviceScaleFactor == 0.0);
    return 0;
}

// Lazy lifecycle: spawn, several tabs, last tab closed, grace window, exit.

int testLifecycle()
{
    using castor::browser::WorkerLifecycle;
    WorkerLifecycle life(1000);
    CASTOR_CHECK(life.phase() == WorkerPhase::Dormant);

    const auto spawned = life.onSpawned();
    CASTOR_CHECK(spawned.changed && spawned.from == WorkerPhase::Dormant && spawned.to == WorkerPhase::Starting);
    CASTOR_CHECK(!life.onSpawned().changed);

    // Tabs requested before the engine is ready count once it is ready.
    CASTOR_CHECK(!life.setOpenTabs(500, 2).changed);
    const auto ready = life.onEngineReady(600);
    CASTOR_CHECK(ready.changed && ready.to == WorkerPhase::Active);
    CASTOR_CHECK(!life.onEngineReady(700).changed);
    CASTOR_CHECK(!life.setOpenTabs(700, 1).changed && life.phase() == WorkerPhase::Active);
    CASTOR_CHECK(life.openTabs() == 1 && life.idleExitDeadlineMs() == 0);

    // Closing the last tab starts the grace window; opening one cancels the exit.
    const auto drained = life.setOpenTabs(800, 0);
    CASTOR_CHECK(drained.changed && drained.to == WorkerPhase::Idle);
    CASTOR_CHECK(life.idleExitDeadlineMs() == 1800);
    CASTOR_CHECK(!life.advance(1799).changed && life.phase() == WorkerPhase::Idle);
    const auto revived = life.setOpenTabs(1799, 1);
    CASTOR_CHECK(revived.changed && revived.to == WorkerPhase::Active);
    CASTOR_CHECK(!life.advance(5000).changed && life.exitReason() == ExitReason::None);

    // Once the window elapsed the worker leaves for the last tab and takes no input anymore.
    CASTOR_CHECK(life.setOpenTabs(2000, 0).to == WorkerPhase::Idle);
    const auto exited = life.advance(3000);
    CASTOR_CHECK(exited.changed && exited.to == WorkerPhase::Exiting);
    CASTOR_CHECK(life.exitReason() == ExitReason::LastTabClosed && life.isExiting());
    CASTOR_CHECK(!life.setOpenTabs(3100, 3).changed && life.phase() == WorkerPhase::Exiting);
    CASTOR_CHECK(!life.requestExit(ExitReason::ShutdownRequested).changed);
    CASTOR_CHECK(life.exitReason() == ExitReason::LastTabClosed);
    CASTOR_CHECK(!life.advance(9000).changed && !life.onEngineReady(9000).changed);
    CASTOR_CHECK(std::string(castor::browser::exitReasonName(life.exitReason())) == "last tab closed");
    CASTOR_CHECK(std::string(castor::browser::phaseName(life.phase())) == "exiting");

    // A worker that never held a tab leaves for a different reason.
    WorkerLifecycle untouched(500);
    untouched.onSpawned();
    CASTOR_CHECK(untouched.onEngineReady(1000).to == WorkerPhase::Idle);
    CASTOR_CHECK(untouched.idleExitDeadlineMs() == 1500);
    CASTOR_CHECK(!untouched.advance(1500 - 1).changed);
    CASTOR_CHECK(untouched.advance(1500).changed);
    CASTOR_CHECK(untouched.exitReason() == ExitReason::IdleTimeout);

    // An explicit request ends any other phase at once, exactly once.
    WorkerLifecycle asked(500);
    asked.onSpawned();
    asked.onEngineReady(0);
    const auto requested = asked.requestExit(ExitReason::ShutdownRequested);
    CASTOR_CHECK(requested.changed && requested.from == WorkerPhase::Idle && requested.to == WorkerPhase::Exiting);
    CASTOR_CHECK(asked.exitReason() == ExitReason::ShutdownRequested);
    CASTOR_CHECK(!asked.requestExit(ExitReason::EngineFailure).changed);
    CASTOR_CHECK(asked.exitReason() == ExitReason::ShutdownRequested);
    return 0;
}

// Latest-frame-wins handoff queue and tab registry.

int testFrameQueueAndRegistry()
{
    using castor::browser::FrameHandoffQueue;
    FrameHandoffQueue queue;
    const std::vector<std::uint8_t> pixels(16, 1);
    FrameSurface frame = sharedTextureFrame(1);
    queue.push(frame, pixels.data(), pixels.size());
    frame.generation = 2;
    queue.push(frame, nullptr, 0);
    CASTOR_CHECK(queue.pendingCount() == 1 && queue.supersededCount() == 1);
    frame.tabId = 2;
    frame.generation = 1;
    queue.push(frame, nullptr, 0);
    frame.surface = PaintSurface::Popup;
    frame.x = 10;
    queue.push(frame, nullptr, 0);
    CASTOR_CHECK(queue.pendingCount() == 3);
    const auto frames = queue.takeAll();
    CASTOR_CHECK(frames.size() == 3 && queue.pendingCount() == 0);
    CASTOR_CHECK(frames[0].surface.tabId == 1 && frames[0].surface.generation == 2 && frames[0].pixels.empty());
    CASTOR_CHECK(frames[1].surface.tabId == 2 && frames[1].surface.surface == PaintSurface::View);

    // CPU pixels are copied: the queue owns them after the call.
    queue.push(sharedTextureFrame(3), pixels.data(), pixels.size());
    const auto copied = queue.takeAll();
    CASTOR_CHECK(copied.size() == 1 && copied[0].pixels == pixels);

    queue.push(sharedTextureFrame(4), nullptr, 0);
    queue.push(sharedTextureFrame(5), nullptr, 0);
    queue.removeTab(4);
    CASTOR_CHECK(queue.pendingCount() == 1);
    queue.clear();
    CASTOR_CHECK(queue.pendingCount() == 0 && queue.takeAll().empty());

    using castor::browser::TabRegistry;
    TabRegistry tabs;
    platform_browser::CefTabGeometry geometry;
    geometry.width = 800;
    const std::uint32_t first = tabs.open("about:blank", geometry);
    const std::uint32_t second = tabs.open("https://example.org/", geometry);
    CASTOR_CHECK(first == 1 && second == 2 && tabs.size() == 2);
    CASTOR_CHECK(tabs.find(first) != nullptr && tabs.find(first)->url == "about:blank");
    CASTOR_CHECK(tabs.find(first)->geometry.width == 800 && tabs.find(first)->tabId == first);
    CASTOR_CHECK(tabs.close(first) && tabs.size() == 1 && tabs.find(first) == nullptr);
    // Identifiers are never reused, so a closed tab cannot be mistaken for a new one.
    CASTOR_CHECK(tabs.open("", geometry) == 3 && !tabs.close(first) && !tabs.close(99));
    return 0;
}

int testCdpEndpoint()
{
    const std::string document =
        R"({"Browser":"Chrome/158.0.0.0","Protocol-Version":"1.3","webSocketDebuggerUrl":"ws://127.0.0.1:9333/devtools/browser/abcd-1234"})";
    const auto info = castor::browser::parseCdpVersionResponse(document, 9333);
    CASTOR_CHECK(info.has_value());
    CASTOR_CHECK(info->browserWsUrl == "ws://127.0.0.1:9333/devtools/browser/abcd-1234");
    CASTOR_CHECK(info->product == "Chrome/158.0.0.0");

    // A foreign port, another host, or a page target is not the browser endpoint.
    CASTOR_CHECK(!castor::browser::parseCdpVersionResponse(document, 9444).has_value());
    CASTOR_CHECK(!castor::browser::parseCdpVersionResponse(
                      R"({"webSocketDebuggerUrl":"ws://localhost:9333/devtools/browser/x"})", 9333)
                      .has_value());
    CASTOR_CHECK(!castor::browser::parseCdpVersionResponse(
                      R"({"webSocketDebuggerUrl":"ws://127.0.0.1:9333/devtools/page/x"})", 9333)
                      .has_value());
    CASTOR_CHECK(!castor::browser::parseCdpVersionResponse(
                      R"({"webSocketDebuggerUrl":"ws://127.0.0.1:0/devtools/browser/x"})", 0)
                      .has_value());
    CASTOR_CHECK(!castor::browser::parseCdpVersionResponse("not json", 9333).has_value());
    CASTOR_CHECK(!castor::browser::parseCdpVersionResponse("[]", 9333).has_value());
    CASTOR_CHECK(!castor::browser::parseCdpVersionResponse("{}", 9333).has_value());

    // The engine keeps the connection open after the body, so a reader goes by Content-Length.
    const std::string headers =
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\ncontent-length: 5\r\n\r\n";
    CASTOR_CHECK(!castor::browser::cdpResponseComplete(headers.substr(0, headers.size() - 1)));
    CASTOR_CHECK(!castor::browser::cdpResponseComplete(headers + "1234"));
    CASTOR_CHECK(castor::browser::cdpResponseComplete(headers + "12345"));
    CASTOR_CHECK(castor::browser::cdpResponseComplete(headers + "123456"));
    CASTOR_CHECK(!castor::browser::cdpResponseComplete(
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n{}"));
    CASTOR_CHECK(!castor::browser::cdpResponseComplete(""));

    // Reserving a port yields a loopback port and leaves the reason empty.
    std::string error = "stale";
    const std::uint16_t port = castor::browser::reserveLoopbackPort(error);
    CASTOR_CHECK(port != 0 && error.empty());
    return 0;
}

// Engine stand-in that records what the controller asks for.

class FakeEngine final : public CefHost {
public:
    std::string_view engineVersion() const noexcept override { return "fake-engine"; }
    std::string_view chromiumVersion() const noexcept override { return "0.0.0.0"; }

    bool initialize(const platform_browser::CefHostConfig &config, std::string &errorOut) override
    {
        applied = config;
        if (!initializeError.empty()) {
            errorOut = initializeError;
            return false;
        }
        return true;
    }
    void run() override { ++runCalls; }
    void shutdown() override { ++shutdownCalls; }
    void createTab(const platform_browser::CefTabSpec &spec) override { created.push_back(spec); }
    void closeTab(std::uint32_t tabId) override { closing.push_back(tabId); }
    void navigate(std::uint32_t tabId, std::string_view url) override
    {
        navigations.push_back({tabId, std::string(url)});
    }
    void resize(std::uint32_t tabId, const platform_browser::CefTabGeometry &geometry) override
    {
        resizes.push_back({tabId, geometry});
    }
    void sendInput(const platform_browser::BrowserInputEvent &event) override
    {
        lastInput = event;
        ++inputs;
    }
    void executeDevToolsMethod(std::uint32_t, int, std::string_view) override { ++devToolsCalls; }
    void requestShutdown(std::uint32_t closeGraceMs) override
    {
        ++shutdownRequests;
        lastCloseGraceMs = closeGraceMs;
    }

    CefHostObserver *observer = nullptr;
    platform_browser::CefHostConfig applied;
    std::string initializeError;
    std::vector<platform_browser::CefTabSpec> created;
    std::vector<std::uint32_t> closing;
    std::vector<std::pair<std::uint32_t, std::string>> navigations;
    std::vector<std::pair<std::uint32_t, platform_browser::CefTabGeometry>> resizes;
    platform_browser::BrowserInputEvent lastInput;
    std::uint32_t lastCloseGraceMs = 0;
    int inputs = 0;
    int shutdownRequests = 0;
    int shutdownCalls = 0;
    int runCalls = 0;
    int devToolsCalls = 0;
};

// Controller wired to a FakeEngine, with counting wake and exit handlers.
struct Harness {
    explicit Harness(std::uint32_t idleGraceMs, std::string initializeFailure = {})
    {
        FakeEngine *const raw = new FakeEngine();
        raw->initializeError = std::move(initializeFailure);
        engine = raw;
        WorkerControllerSettings settings;
        settings.instance = "test";
        settings.processId = 4242;
        settings.parentPid = 7;
        settings.idleGraceMs = idleGraceMs;
        settings.engine.remoteDebuggingPort = 9333;
        controller = std::make_unique<WorkerController>(
            settings,
            [raw](CefHostObserver &observer, platform_browser::SharedTextureBridge *, std::string &) {
                raw->observer = &observer;
                return std::unique_ptr<CefHost>(raw);
            });
        controller->setWakeHandler([this] { ++wakes; });
        controller->setExitHandler([this](ExitReason reason) {
            ++exits;
            exitReason = reason;
        });
    }

    FakeEngine *engine = nullptr;
    std::unique_ptr<WorkerController> controller;
    int wakes = 0;
    int exits = 0;
    ExitReason exitReason = ExitReason::None;
};

// Spawn, several tabs, last tab closed, grace window, automatic exit.

int testControllerLifecycle()
{
    Harness h(40);
    std::string error;

    // Before the engine started the worker answers status requests but takes no tab work.
    const auto early = h.controller->handleRequest(statusRequest(1));
    CASTOR_CHECK(early.has_value() && early->body_case() == pb::BrowserEnvelope::kWorkerStatusResponse);
    CASTOR_CHECK(early->worker_status_response().state() == pb::WORKER_STATE_UNSPECIFIED);
    const auto refused = h.controller->handleRequest(createTabRequest(2));
    CASTOR_CHECK(refused.has_value() && refused->body_case() == pb::BrowserEnvelope::kError);
    CASTOR_CHECK(refused->error().code() == pb::BROWSER_ERROR_CODE_WORKER_NOT_READY);
    CASTOR_CHECK(refused->request_id() == 2 && refused->protocol_version() == castor::browser::kContractVersion);

    CASTOR_CHECK(h.controller->startEngine(error));
    CASTOR_CHECK(error.empty() && h.controller->phase() == WorkerPhase::Idle);

    const auto started = h.controller->takeOutgoing();
    CASTOR_CHECK(started.frames.empty());
    CASTOR_CHECK(countBody(started.events, pb::BrowserEnvelope::kWorkerStateChanged) == 2);
    CASTOR_CHECK(started.events[0].worker_state_changed().state() == pb::WORKER_STATE_STARTING);
    CASTOR_CHECK(started.events[1].worker_state_changed().state() == pb::WORKER_STATE_IDLE);
    CASTOR_CHECK(h.controller->takeOutgoing().events.empty());

    // The snapshot of a shell that connects names the worker and carries no tab yet.
    const pb::BrowserEnvelope hello = h.controller->makeHello();
    CASTOR_CHECK(hello.body_case() == pb::BrowserEnvelope::kWorkerHello);
    CASTOR_CHECK(hello.worker_hello().state() == pb::WORKER_STATE_IDLE);
    CASTOR_CHECK(hello.worker_hello().worker_pid() == 4242 && hello.worker_hello().parent_pid() == 7);
    CASTOR_CHECK(hello.worker_hello().idle_grace_ms() == 40 && hello.worker_hello().tabs_size() == 0);
    CASTOR_CHECK(hello.worker_hello().engine_version() == "fake-engine");
    CASTOR_CHECK(hello.worker_hello().instance() == "test" && !hello.worker_hello().shared_texture_supported());

    // Two tabs make the worker active and remove the idle deadline.
    const auto first = h.controller->handleRequest(createTabRequest(3));
    const auto second = h.controller->handleRequest(createTabRequest(4));
    CASTOR_CHECK(first.has_value() && first->body_case() == pb::BrowserEnvelope::kCreateTabResponse);
    CASTOR_CHECK(first->create_tab_response().tab().tab_id() == 1 && first->request_id() == 3);
    CASTOR_CHECK(second->create_tab_response().tab().tab_id() == 2);
    CASTOR_CHECK(h.engine->created.size() == 2 && h.engine->created[0].tabId == 1);
    CASTOR_CHECK(h.engine->created[0].url == "https://example.com/");
    CASTOR_CHECK(h.engine->created[0].geometry.width == 1024 && h.engine->created[0].geometry.height == 768);
    CASTOR_CHECK(h.engine->created[0].geometry.deviceScaleFactor == 1.5);
    CASTOR_CHECK(h.controller->phase() == WorkerPhase::Active && h.controller->openTabs() == 2);
    CASTOR_CHECK(!h.controller->idleExitDeadline().has_value());

    // An unknown tab and out-of-range arguments are rejected with the request identifier.
    const auto missing = h.controller->handleRequest(closeTabRequest(5, 9));
    CASTOR_CHECK(missing->error().code() == pb::BROWSER_ERROR_CODE_TAB_NOT_FOUND && missing->request_id() == 5);
    pb::BrowserEnvelope huge = createTabRequest(6);
    huge.mutable_create_tab()->set_width(platform_browser::kMaxSurfaceEdgePixels + 1);
    CASTOR_CHECK(h.controller->handleRequest(huge)->error().code() == pb::BROWSER_ERROR_CODE_INVALID_ARGUMENT);
    pb::BrowserEnvelope badScale = createTabRequest(7);
    badScale.mutable_create_tab()->set_device_scale_factor(-1.0);
    CASTOR_CHECK(h.controller->handleRequest(badScale)->error().code() == pb::BROWSER_ERROR_CODE_INVALID_ARGUMENT);
    pb::BrowserEnvelope empty = castor::browser::makeEnvelope();
    empty.set_request_id(8);
    CASTOR_CHECK(h.controller->handleRequest(empty)->error().code() == pb::BROWSER_ERROR_CODE_INVALID_ARGUMENT);
    CASTOR_CHECK(h.engine->created.size() == 2);

    // One event per phase change: the second tab moves no phase, and the snapshot shows the
    // count at the moment of the change.
    const auto active = h.controller->takeOutgoing();
    CASTOR_CHECK(active.frames.empty() && active.events.size() == 1);
    CASTOR_CHECK(active.events[0].worker_state_changed().state() == pb::WORKER_STATE_ACTIVE);
    CASTOR_CHECK(active.events[0].worker_state_changed().open_tabs() == 1);
    CASTOR_CHECK(active.events[0].worker_state_changed().idle_exit_deadline_ms() == 0);

    // Engine callbacks: a status change, the DevTools target, and frames.
    platform_browser::CefTabStatus status;
    status.url = "https://example.com/";
    status.title = "Example";
    status.loadState = platform_browser::CefLoadState::Loaded;
    h.engine->observer->onTabStatusChanged(1, status);
    h.engine->observer->onTabStatusChanged(1, status);
    h.engine->observer->onTabStatusChanged(99, status);
    h.engine->observer->onDevToolsMethodResult(
        1, platform_browser::kTabTargetInfoMessageId, true, R"({"targetInfo":{"targetId":"PAGE-1"}})");
    h.engine->observer->onDevToolsMethodResult(1, platform_browser::kTabTargetInfoMessageId, false, "{}");
    h.engine->observer->onDevToolsMethodResult(99, platform_browser::kTabTargetInfoMessageId, true, "{}");
    const auto changed = h.controller->takeOutgoing();
    CASTOR_CHECK(changed.events.size() == 2);
    CASTOR_CHECK(changed.events[0].body_case() == pb::BrowserEnvelope::kTabChanged);
    CASTOR_CHECK(changed.events[0].tab_changed().tab().title() == "Example");
    CASTOR_CHECK(changed.events[0].tab_changed().tab().load_state() == pb::TAB_LOAD_STATE_LOADED);
    CASTOR_CHECK(changed.events[1].tab_changed().tab().cdp_target_id() == "PAGE-1");

    h.engine->observer->onFrame(sharedTextureFrame(1), nullptr);
    FrameSurface invalid = sharedTextureFrame(1);
    invalid.sharedHandle = 0;
    h.engine->observer->onFrame(invalid, nullptr);
    const auto painted = h.controller->takeOutgoing();
    CASTOR_CHECK(painted.events.empty() && painted.frames.size() == 1);
    CASTOR_CHECK(painted.frames[0].surface.generation == 1 && painted.frames[0].pixels.empty());
    const auto statusNow = h.controller->handleRequest(statusRequest(9));
    CASTOR_CHECK(statusNow->worker_status_response().tabs_size() == 2);
    CASTOR_CHECK(statusNow->worker_status_response().tabs(0).frame_generation() == 1);
    CASTOR_CHECK(statusNow->worker_status_response().tabs(0).cdp_target_id() == "PAGE-1");
    CASTOR_CHECK(statusNow->worker_status_response().tabs(0).tab_id() == 1);
    CASTOR_CHECK(statusNow->worker_status_response().tabs(1).tab_id() == 2);

    // Navigate and resize reach the engine; input is one-way.
    pb::BrowserEnvelope navigate = castor::browser::makeEnvelope();
    navigate.set_request_id(10);
    navigate.mutable_navigate()->set_tab_id(2);
    navigate.mutable_navigate()->set_url("https://example.net/");
    CASTOR_CHECK(h.controller->handleRequest(navigate)->body_case() == pb::BrowserEnvelope::kAck);
    CASTOR_CHECK(h.engine->navigations.size() == 1 && h.engine->navigations[0].first == 2);
    CASTOR_CHECK(h.engine->navigations[0].second == "https://example.net/");
    pb::BrowserEnvelope resize = castor::browser::makeEnvelope();
    resize.set_request_id(11);
    resize.mutable_resize()->set_tab_id(1);
    resize.mutable_resize()->set_width(640);
    resize.mutable_resize()->set_height(480);
    resize.mutable_resize()->set_device_scale_factor(2.0);
    const auto resized = h.controller->handleRequest(resize);
    CASTOR_CHECK(resized->body_case() == pb::BrowserEnvelope::kAck && resized->ack().ok());
    CASTOR_CHECK(h.engine->resizes.size() == 1 && h.engine->resizes[0].second.width == 640);
    CASTOR_CHECK(h.engine->resizes[0].second.deviceScaleFactor == 2.0);
    pb::BrowserEnvelope zeroEdge = resize;
    zeroEdge.mutable_resize()->set_width(0);
    zeroEdge.mutable_resize()->set_height(0);
    h.controller->takeOutgoing();
    CASTOR_CHECK(h.controller->handleRequest(zeroEdge)->body_case() == pb::BrowserEnvelope::kAck);

    pb::BrowserEnvelope input = castor::browser::makeEnvelope();
    input.mutable_input()->set_tab_id(2);
    input.mutable_input()->mutable_mouse_event()->set_type(pb::MOUSE_EVENT_TYPE_PRESSED);
    input.mutable_input()->mutable_mouse_event()->set_button(pb::MOUSE_BUTTON_RIGHT);
    input.mutable_input()->mutable_mouse_event()->set_x(10);
    input.mutable_input()->mutable_mouse_event()->set_y(20);
    input.mutable_input()->mutable_mouse_event()->set_modifiers(platform_browser::input_modifier::kControl);
    CASTOR_CHECK(!h.controller->handleRequest(input).has_value());
    CASTOR_CHECK(h.engine->inputs == 1 && h.engine->lastInput.tabId == 2);
    const auto *mouse = std::get_if<platform_browser::BrowserMouseEvent>(&h.engine->lastInput.event);
    CASTOR_CHECK(mouse != nullptr && mouse->action == platform_browser::CefMouseAction::Pressed);
    CASTOR_CHECK(mouse->button == platform_browser::CefMouseButton::Right && mouse->x == 10 && mouse->y == 20);
    input.mutable_input()->set_tab_id(99);
    CASTOR_CHECK(!h.controller->handleRequest(input).has_value() && h.engine->inputs == 1);
    pb::BrowserEnvelope noBody = castor::browser::makeEnvelope();
    noBody.mutable_input()->set_tab_id(2);
    CASTOR_CHECK(!h.controller->handleRequest(noBody).has_value() && h.engine->inputs == 1);

    // A blocked frame reaches the consumer as a descriptor that carries the flags and no pixels.
    h.controller->takeOutgoing();
    h.engine->observer->onFrameBlocked(1, platform_browser::kDiagnosticSharedHandleUnavailable, "no handle");
    const auto blocked = h.controller->takeOutgoing();
    CASTOR_CHECK(blocked.frames.size() == 1 && blocked.frames[0].pixels.empty());
    CASTOR_CHECK(blocked.frames[0].surface.transport == FrameTransport::None);
    CASTOR_CHECK(blocked.frames[0].surface.diagnostics == platform_browser::kDiagnosticSharedHandleUnavailable);
    h.engine->observer->onFrame(sharedTextureFrame(1), nullptr);

    // Closing one tab keeps the worker active; the last tab moves it to idle.
    const auto closeFirst = h.controller->handleRequest(closeTabRequest(12, 1));
    CASTOR_CHECK(closeFirst->body_case() == pb::BrowserEnvelope::kAck && closeFirst->ack().ok());
    CASTOR_CHECK(h.engine->closing.size() == 1 && h.engine->closing[0] == 1);
    h.engine->observer->onTabClosed(1);
    CASTOR_CHECK(h.controller->phase() == WorkerPhase::Active && h.controller->openTabs() == 1);
    const auto oneClosed = h.controller->takeOutgoing();
    CASTOR_CHECK(countBody(oneClosed.events, pb::BrowserEnvelope::kTabClosed) == 1);
    CASTOR_CHECK(oneClosed.events.back().tab_closed().tab_id() == 1);
    CASTOR_CHECK(countBody(oneClosed.events, pb::BrowserEnvelope::kWorkerStateChanged) == 0);

    h.engine->observer->onTabClosed(2);
    h.engine->observer->onTabClosed(2);
    CASTOR_CHECK(h.controller->phase() == WorkerPhase::Idle && h.controller->openTabs() == 0);
    const auto idle = h.controller->takeOutgoing();
    CASTOR_CHECK(idle.events.size() == 2 && idle.frames.empty());
    CASTOR_CHECK(idle.events[0].body_case() == pb::BrowserEnvelope::kTabClosed);
    CASTOR_CHECK(idle.events[1].worker_state_changed().state() == pb::WORKER_STATE_IDLE);
    CASTOR_CHECK(idle.events[1].worker_state_changed().open_tabs() == 0);
    CASTOR_CHECK(idle.events[1].worker_state_changed().idle_grace_ms() == 40);
    CASTOR_CHECK(idle.events[1].worker_state_changed().idle_exit_deadline_ms() != 0);
    const auto deadline = h.controller->idleExitDeadline();
    CASTOR_CHECK(deadline.has_value());
    CASTOR_CHECK(h.controller->handleRequest(statusRequest(13))->worker_status_response().tabs_size() == 0);

    // A timer that fires early leaves the worker idle; a due one makes it leave for the last tab.
    h.controller->onIdleDeadlineReached();
    CASTOR_CHECK(h.controller->phase() == WorkerPhase::Idle && h.exits == 0);
    std::this_thread::sleep_until(*deadline + std::chrono::milliseconds(20));
    h.controller->onIdleDeadlineReached();
    CASTOR_CHECK(h.controller->phase() == WorkerPhase::Exiting);
    CASTOR_CHECK(h.controller->exitReason() == ExitReason::LastTabClosed);
    CASTOR_CHECK(h.exits == 1 && h.exitReason == ExitReason::LastTabClosed);
    CASTOR_CHECK(h.engine->shutdownRequests == 1 && h.engine->shutdownCalls == 0);
    const auto leaving = h.controller->takeOutgoing();
    CASTOR_CHECK(leaving.events.size() == 2 && leaving.frames.empty());
    CASTOR_CHECK(leaving.events[0].worker_state_changed().state() == pb::WORKER_STATE_EXITING);
    CASTOR_CHECK(leaving.events[1].body_case() == pb::BrowserEnvelope::kWorkerExiting);
    CASTOR_CHECK(leaving.events[1].worker_exiting().reason() == pb::EXIT_REASON_LAST_TAB_CLOSED);
    CASTOR_CHECK(leaving.events[1].request_id() == 0);
    CASTOR_CHECK(!h.controller->idleExitDeadline().has_value());
    CASTOR_CHECK(h.wakes > 0);

    // Exiting is final: no new work, no frames, and no second shutdown.
    const auto shutting = h.controller->handleRequest(createTabRequest(14));
    CASTOR_CHECK(shutting->error().code() == pb::BROWSER_ERROR_CODE_SHUTTING_DOWN);
    h.engine->observer->onFrame(sharedTextureFrame(3), nullptr);
    CASTOR_CHECK(h.controller->takeOutgoing().frames.empty());
    h.controller->requestExit(ExitReason::ShutdownRequested);
    h.controller->onIdleDeadlineReached();
    CASTOR_CHECK(h.exits == 1 && h.engine->shutdownRequests == 1);
    CASTOR_CHECK(h.engine->created.size() == 2);
    return 0;
}

// Every exit other than the last tab closing.

int testControllerExits()
{
    std::string error;
    {
        // A worker that never held a tab leaves after its grace window for that reason.
        Harness h(5);
        CASTOR_CHECK(h.controller->startEngine(error));
        h.controller->takeOutgoing();
        const auto deadline = h.controller->idleExitDeadline();
        CASTOR_CHECK(deadline.has_value());
        std::this_thread::sleep_until(*deadline + std::chrono::milliseconds(20));
        h.controller->onIdleDeadlineReached();
        CASTOR_CHECK(h.controller->exitReason() == ExitReason::IdleTimeout && h.exits == 1);
        CASTOR_CHECK(exitReasonOf(h.controller->takeOutgoing()) == pb::EXIT_REASON_IDLE_TIMEOUT);
    }
    {
        // ShutdownRequest is acknowledged and hands its close window to the engine.
        Harness h(1000);
        CASTOR_CHECK(h.controller->startEngine(error));
        h.controller->takeOutgoing();
        const auto ack = h.controller->handleRequest(shutdownRequest(21, 5000));
        CASTOR_CHECK(ack->body_case() == pb::BrowserEnvelope::kAck && ack->ack().ok());
        CASTOR_CHECK(ack->request_id() == 21);
        CASTOR_CHECK(h.engine->shutdownRequests == 1 && h.engine->lastCloseGraceMs == 5000);
        CASTOR_CHECK(h.exitReason == ExitReason::ShutdownRequested);
        const auto leaving = h.controller->takeOutgoing();
        CASTOR_CHECK(leaving.events.front().worker_state_changed().state() == pb::WORKER_STATE_EXITING);
        CASTOR_CHECK(leaving.events.back().worker_exiting().reason() == pb::EXIT_REASON_SHUTDOWN_REQUESTED);
        // A second request changes nothing, and a window beyond the cap is clamped.
        CASTOR_CHECK(h.controller->handleRequest(shutdownRequest(22, 0))->body_case() == pb::BrowserEnvelope::kAck);
        CASTOR_CHECK(h.exits == 1 && h.engine->shutdownRequests == 1);
    }
    {
        Harness h(1000);
        CASTOR_CHECK(h.controller->startEngine(error));
        h.controller->takeOutgoing();
        h.controller->handleRequest(shutdownRequest(23, 0));
        CASTOR_CHECK(h.engine->lastCloseGraceMs == platform_browser::kDefaultCloseGraceMs);
    }
    {
        Harness h(1000);
        CASTOR_CHECK(h.controller->startEngine(error));
        h.controller->takeOutgoing();
        h.controller->handleRequest(shutdownRequest(24, 99999999));
        CASTOR_CHECK(h.engine->lastCloseGraceMs == 30000);
    }
    {
        // A parent that went away takes the worker down without any request.
        Harness h(1000);
        CASTOR_CHECK(h.controller->startEngine(error));
        h.controller->takeOutgoing();
        h.controller->requestExit(ExitReason::ParentExited);
        CASTOR_CHECK(h.controller->phase() == WorkerPhase::Exiting);
        CASTOR_CHECK(h.engine->shutdownRequests == 1);
        CASTOR_CHECK(h.engine->lastCloseGraceMs == platform_browser::kDefaultCloseGraceMs);
        CASTOR_CHECK(h.exitReason == ExitReason::ParentExited);
        CASTOR_CHECK(exitReasonOf(h.controller->takeOutgoing()) == pb::EXIT_REASON_PARENT_EXITED);
    }
    {
        // An engine that cannot start makes the worker leave at once, with no engine to stop.
        Harness h(1000, "CefInitialize failed with engine exit code 3");
        CASTOR_CHECK(!h.controller->startEngine(error));
        CASTOR_CHECK(error.find("CefInitialize failed") != std::string::npos);
        CASTOR_CHECK(h.controller->phase() == WorkerPhase::Exiting);
        CASTOR_CHECK(h.controller->exitReason() == ExitReason::EngineFailure);
        CASTOR_CHECK(h.exits == 1 && h.engine->shutdownRequests == 0);
        CASTOR_CHECK(exitReasonOf(h.controller->takeOutgoing()) == pb::EXIT_REASON_ENGINE_FAILURE);
    }
    {
        // The DevTools endpoint is published once and shows in every snapshot afterwards.
        Harness h(1000);
        CASTOR_CHECK(h.controller->startEngine(error));
        h.controller->takeOutgoing();
        const castor::browser::CdpVersionInfo info{"ws://127.0.0.1:9333/devtools/browser/abc", "Chrome/158"};
        h.controller->onCdpEndpointReady(info);
        h.controller->onCdpEndpointReady(info);
        const auto published = h.controller->takeOutgoing();
        CASTOR_CHECK(published.events.size() == 1);
        CASTOR_CHECK(published.events[0].body_case() == pb::BrowserEnvelope::kCdpEndpointChanged);
        const pb::CdpEndpoint &cdp = published.events[0].cdp_endpoint_changed().cdp();
        CASTOR_CHECK(cdp.ready() && cdp.port() == 9333 && cdp.host() == "127.0.0.1");
        CASTOR_CHECK(cdp.browser_ws_url() == info.browserWsUrl);
        const auto status = h.controller->handleRequest(statusRequest(31));
        CASTOR_CHECK(status->worker_status_response().cdp().ready());
        CASTOR_CHECK(h.controller->makeHello().worker_hello().cdp().browser_ws_url() == info.browserWsUrl);
    }
    return 0;
}

// Owns the strings of one command line and hands them out as argv.
class CommandLine {
public:
    explicit CommandLine(std::vector<std::string> arguments)
        : m_arguments(std::move(arguments))
    {
        m_pointers.push_back(const_cast<char *>("castor-browser-worker"));
        for (auto &argument : m_arguments) {
            m_pointers.push_back(argument.data());
        }
        m_pointers.push_back(nullptr);
    }

    int argc() const noexcept { return static_cast<int>(m_pointers.size()) - 1; }
    char **argv() noexcept { return m_pointers.data(); }

private:
    std::vector<std::string> m_arguments;
    std::vector<char *> m_pointers;
};

int testWorkerConfig()
{
    std::string error;
    castor::browser::WorkerConfig config;
    const castor::browser::WorkerEnvironment environment{"data/dir", "pipe-endpoint", 99};
    CASTOR_CHECK(castor::browser::resolveWorkerConfig(config, environment, error));
    CASTOR_CHECK(error.empty() && config.endpoint == "pipe-endpoint" && config.dataDir == "data/dir");
    CASTOR_CHECK(config.cdpEnabled && config.cdpPort > 0 && config.cdpPort <= 65535);
    CASTOR_CHECK(config.frameRate == 60);
    CASTOR_CHECK(castor::browser::instanceDirPath(config) == "data/dir/browser-worker-default");
    CASTOR_CHECK(castor::browser::engineCacheDir(config) == "data/dir/browser-worker-default/engine");
    CASTOR_CHECK(castor::browser::manifestPath(config) == "data/dir/browser-worker-default.json");
    // The pages of a worker stay in memory unless the shell asks for a persistent profile.
    CASTOR_CHECK(!castor::browser::toCefHostConfig(config).persistentProfile);

    // An explicit endpoint and directory win over the environment, and the DevTools endpoint
    // can be switched off.
    config.endpoint = "explicit";
    config.dataDir = "elsewhere";
    config.cdpEnabled = false;
    config.cdpPort = 0;
    config.frameRate = 0;
    config.persistProfile = true;
    config.disableGpu = true;
    config.sharedTextures = false;
    config.locale = "de-DE";
    CASTOR_CHECK(castor::browser::resolveWorkerConfig(config, environment, error));
    CASTOR_CHECK(config.endpoint == "explicit" && config.dataDir == "elsewhere" && config.cdpPort == 0);
    const platform_browser::CefHostConfig engine = castor::browser::toCefHostConfig(config);
    CASTOR_CHECK(engine.rootCacheDir == "elsewhere/browser-worker-default/engine");
    CASTOR_CHECK(engine.persistentProfile);
    CASTOR_CHECK(engine.logFile == engine.rootCacheDir + "/engine.log");
    CASTOR_CHECK(engine.remoteDebuggingPort == 0 && engine.frameRate == 1);
    CASTOR_CHECK(!engine.sharedTextures && engine.disableGpu && engine.locale == "de-DE");

    // Names that would escape a pipe name or a file name are rejected.
    for (const std::string &name : {std::string(""), std::string(".."), std::string("a b"), std::string("a/b"),
                                    std::string("a\\b"), std::string(65, 'x')}) {
        config.instance = name;
        CASTOR_CHECK(!castor::browser::resolveWorkerConfig(config, environment, error));
        CASTOR_CHECK(!error.empty());
    }
    // A window of zero would end the worker before its shell opens the first tab.
    config.instance = "main.dev_1-x";
    config.idleGraceMs = 0;
    CASTOR_CHECK(!castor::browser::resolveWorkerConfig(config, environment, error));
    CASTOR_CHECK(!error.empty());
    config.idleGraceMs = 15000;
    config.cdpEnabled = true;
    config.cdpPort = 70000;
    CASTOR_CHECK(!castor::browser::resolveWorkerConfig(config, environment, error));
    config.cdpPort = -1;
    CASTOR_CHECK(!castor::browser::resolveWorkerConfig(config, environment, error));
    config.cdpPort = 9222;
    CASTOR_CHECK(castor::browser::resolveWorkerConfig(config, environment, error));
    CASTOR_CHECK(config.cdpPort == 9222 && castor::browser::manifestPath(config) ==
                                              "elsewhere/browser-worker-main.dev_1-x.json");

    // Without a default the worker has no endpoint or directory to work with.
    config = castor::browser::WorkerConfig{};
    const castor::browser::WorkerEnvironment empty{};
    CASTOR_CHECK(!castor::browser::resolveWorkerConfig(config, empty, error));
    config.endpoint = "pipe";
    CASTOR_CHECK(!castor::browser::resolveWorkerConfig(config, empty, error));
    config.dataDir = "dir";
    config.cdpEnabled = false;
    CASTOR_CHECK(castor::browser::resolveWorkerConfig(config, empty, error));

    CASTOR_CHECK(castor::browser::applyLogLevel("debug"));
    CASTOR_CHECK(!castor::browser::applyLogLevel("loud"));
    CASTOR_CHECK(castor::browser::applyLogLevel("info"));

    // The command line fills the configuration, --version ends the process with 0, and an
    // unknown option is rejected with the exit code of a usage error.
    CommandLine line({"--instance", "cli", "--parent-pid", "4242", "--idle-grace-ms", "2500",
                      "--cdp-port", "9222", "--data-dir", "dir", "--log-level", "debug",
                      "--no-cdp", "--no-shared-textures", "--disable-gpu", "--persist-profile"});
    config = castor::browser::WorkerConfig{};
    const auto run = castor::browser::parseWorkerConfig(line.argc(), line.argv(), config, error);
    CASTOR_CHECK(!run && error.empty());
    CASTOR_CHECK(config.instance == "cli" && config.parentPid == 4242 && config.idleGraceMs == 2500);
    CASTOR_CHECK(config.dataDir == "dir" && config.logLevel == "debug");
    CASTOR_CHECK(!config.cdpEnabled && !config.sharedTextures && config.disableGpu &&
                 config.persistProfile);

    CommandLine version({"--version"});
    const auto printed =
        castor::browser::parseWorkerConfig(version.argc(), version.argv(), config, error);
    CASTOR_CHECK(printed && *printed == 0 && error.empty());

    CommandLine unknown({"--no-such-option"});
    const auto rejected = castor::browser::parseWorkerConfig(unknown.argc(), unknown.argv(), config, error);
    CASTOR_CHECK(rejected && *rejected == 2 && !error.empty());

    CommandLine negative({"--parent-pid", "-1"});
    const auto outOfRange =
        castor::browser::parseWorkerConfig(negative.argc(), negative.argv(), config, error);
    CASTOR_CHECK(outOfRange && *outOfRange == 2);
    return 0;
}

} // namespace

int runBrowserWorkerTests()
{
    if (int code = testWireRoundTrip()) {
        return code;
    }
    if (int code = testFrameDescriptor()) {
        return code;
    }
    if (int code = testLifecycle()) {
        return code;
    }
    if (int code = testFrameQueueAndRegistry()) {
        return code;
    }
    if (int code = testCdpEndpoint()) {
        return code;
    }
    if (int code = testControllerLifecycle()) {
        return code;
    }
    if (int code = testControllerExits()) {
        return code;
    }
    if (int code = testWorkerConfig()) {
        return code;
    }
    std::fprintf(stderr, "browser worker tests passed\n");
    return 0;
}

#ifndef CASTOR_BROWSER_TESTS_EXTERNAL_MAIN
int main()
{
    return runBrowserWorkerTests();
}
#endif
