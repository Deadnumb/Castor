#include "platform/browser/cef_host.h"
#include "platform/browser/shared_texture_bridge.h"

#include <algorithm>

namespace castor::platform::browser {
namespace {

constexpr std::uint32_t kMinViewportEdge = 1;
constexpr std::uint32_t kDefaultViewportWidth = 1280;
constexpr std::uint32_t kDefaultViewportHeight = 720;
constexpr double kMinDeviceScaleFactor = 0.25;
constexpr double kMaxDeviceScaleFactor = 8.0;

} // namespace

CefTabGeometry normalizeTabGeometry(CefTabGeometry geometry) noexcept
{
    auto clampEdge = [](std::uint32_t value, std::uint32_t fallback) noexcept {
        return value == 0 ? fallback : std::clamp(value, kMinViewportEdge, kMaxSurfaceEdgePixels);
    };
    geometry.width = clampEdge(geometry.width, kDefaultViewportWidth);
    geometry.height = clampEdge(geometry.height, kDefaultViewportHeight);
    // The comparison rejects NaN as well, which a caller could pass through.
    const double factor = geometry.deviceScaleFactor;
    if (!(factor == 0.0 || (factor >= kMinDeviceScaleFactor && factor <= kMaxDeviceScaleFactor))) {
        geometry.deviceScaleFactor = 0;
    }
    return geometry;
}

bool validateFrameSurface(const FrameSurface &frame, std::string &errorOut)
{
    errorOut.clear();
    if (frame.tabId == 0) {
        errorOut = "tab id is zero";
        return false;
    }
    if (frame.surface != PaintSurface::View && frame.surface != PaintSurface::Popup) {
        errorOut = "paint surface is unknown";
        return false;
    }
    if (frame.surface == PaintSurface::View && (frame.x != 0 || frame.y != 0)) {
        errorOut = "view frames carry no placement";
        return false;
    }
    if (frame.x < 0 || frame.y < 0) {
        errorOut = "popup placement is negative";
        return false;
    }
    const bool empty = frame.width == 0 && frame.height == 0;
    if (empty && frame.transport == FrameTransport::None) {
        // Popup withdrawal or a diagnostic notice without pixels.
        return true;
    }
    if (frame.width == 0 || frame.height == 0) {
        errorOut = "surface size is zero on one axis";
        return false;
    }
    if (frame.width > kMaxSurfaceEdgePixels || frame.height > kMaxSurfaceEdgePixels) {
        errorOut = "surface size exceeds the supported maximum";
        return false;
    }
    if (frame.generation == 0) {
        errorOut = "frame generation is zero";
        return false;
    }

    switch (frame.transport) {
    case FrameTransport::SharedTexture:
        if (frame.sharedHandle == 0) {
            errorOut = "shared texture frame has no handle";
            return false;
        }
        if (frame.bufferIndex >= kSurfaceRingSize) {
            errorOut = "buffer index is outside the surface ring";
            return false;
        }
        if (frame.syncKey == 0) {
            errorOut = "shared texture frame has no sync key";
            return false;
        }
        if (frame.format == 0) {
            errorOut = "shared texture frame has no pixel format";
            return false;
        }
        if ((frame.diagnostics &
             (kDiagnosticCpuReadback | kDiagnosticSharedHandleUnavailable |
              kDiagnosticSynchronizationTimeout)) != 0) {
            // A published texture contradicts the flags that say it could not be published.
            errorOut = "shared texture frame carries fallback diagnostics";
            return false;
        }
        return true;
    case FrameTransport::CpuReadback:
        if (frame.sharedHandle != 0 || frame.syncKey != 0) {
            errorOut = "CPU readback frame carries GPU fields";
            return false;
        }
        if ((frame.diagnostics & kDiagnosticCpuReadback) == 0) {
            errorOut = "CPU readback frame is not flagged as such";
            return false;
        }
        return true;
    case FrameTransport::None:
        errorOut = "frame has pixels but no transport";
        return false;
    }
    errorOut = "transport is unknown";
    return false;
}

} // namespace castor::platform::browser
