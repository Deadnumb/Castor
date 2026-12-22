#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace castor::platform::browser {

/// Pixel transport that produced a frame. Values match FramePath in
/// contracts/castor/browser/v1/browser.proto.
enum class FrameTransport : std::uint8_t {
    None = 0,
    /// Pixels live in a GPU texture reachable through sharedHandle.
    SharedTexture = 1,
    /// Diagnostic fallback: pixels were read back into CPU RAM.
    CpuReadback = 2,
};

/// Paint surface of a frame: the page, or a popup (select menu, autofill) drawn over it.
enum class PaintSurface : std::uint8_t { View = 0, Popup = 1 };

/// Bit flags explaining why a frame left, or never reached, the shared-texture path. Values
/// match FrameDiagnostic in contracts/castor/browser/v1/browser.proto.
enum FrameDiagnostic : std::uint32_t {
    kDiagnosticNone = 0,
    kDiagnosticCpuReadback = 1,
    kDiagnosticSharedHandleUnavailable = 2,
    kDiagnosticGpuAccelerationDisabled = 4,
    kDiagnosticGpuCompositingInactive = 8,
    kDiagnosticSurfaceRecreated = 16,
    kDiagnosticDeviceLost = 32,
    kDiagnosticSynchronizationTimeout = 64,
};

/// Slot count of the ring every tab owns per paint surface. Three slots let the consumer read one
/// slot while the engine writes the next and one finished frame waits in between.
inline constexpr std::uint32_t kSurfaceRingSize = 3;

/// Largest surface edge the bridge allocates, in physical pixels. Larger frames are rejected
/// instead of exhausting video memory.
inline constexpr std::uint32_t kMaxSurfaceEdgePixels = 16384;

/// GPU frame handoff descriptor, free of generated code and OS types. It is filled by the
/// platform and validated before it is announced to a consumer.
struct FrameSurface {
    std::uint32_t tabId = 0;
    PaintSurface surface = PaintSurface::View;
    FrameTransport transport = FrameTransport::None;
    /// Surface size in physical pixels.
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    /// Popup placement inside the view, in physical pixels.
    std::int32_t x = 0;
    std::int32_t y = 0;
    /// Platform pixel format identifier (DXGI_FORMAT on Windows).
    std::uint32_t format = 0;
    /// Handle value valid in the owner process; 0 without a shared texture.
    std::uint64_t sharedHandle = 0;
    /// Ring slot holding the frame.
    std::uint32_t bufferIndex = 0;
    /// Frame counter of the tab: strictly increasing across surfaces, starting at 1.
    std::uint64_t generation = 0;
    /// Keyed-mutex key the consumer acquires to read the slot.
    std::uint64_t syncKey = 0;
    std::uint32_t diagnostics = kDiagnosticNone;
    std::int64_t timestampUs = 0;
};

/// Validates a frame descriptor. A descriptor without pixels (zero size, FrameTransport::None)
/// is a popup withdrawal or a pure diagnostic notice and passes when its identifiers are set.
/// Returns false and a reason in |errorOut| for any inconsistent descriptor.
bool validateFrameSurface(const FrameSurface &frame, std::string &errorOut);

/// A source texture published by the browser engine from inside its paint callback. The handle
/// is valid only during that callback and must be reopened on every frame.
struct SharedTextureSource {
    std::uint64_t handle = 0;
    /// Region of the source texture that holds the frame, in pixels. A zero size selects the
    /// whole texture.
    std::uint32_t visibleX = 0;
    std::uint32_t visibleY = 0;
    std::uint32_t visibleWidth = 0;
    std::uint32_t visibleHeight = 0;
    /// Popup placement inside the view, in physical pixels.
    std::int32_t placementX = 0;
    std::int32_t placementY = 0;
    std::int64_t timestampUs = 0;
};

/// Copies engine frames into worker-owned shared GPU textures and describes them for a consumer.
///
/// The engine calls publishFrame() from its paint callback. Every tab owns a ring of
/// kSurfaceRingSize keyed-mutex textures per paint surface; a slot whose mutex the consumer
/// still holds is skipped, and the frame is dropped when every slot is busy. Dropping keeps the
/// engine thread responsive, which matters more than completeness because the next frame
/// supersedes the dropped one.
///
/// All methods run on the engine paint thread, one call at a time.
class SharedTextureBridge {
public:
    virtual ~SharedTextureBridge() = default;

    /// Copies one engine frame of (tabId, surface) into the ring and fills |out|.
    /// Returns false when the frame could not be published; |out| then carries the frame size
    /// and a nonzero diagnostics field that states the reason.
    virtual bool publishFrame(std::uint32_t tabId,
                              PaintSurface surface,
                              const SharedTextureSource &source,
                              FrameSurface &out) = 0;

    /// Releases the textures of one paint surface of a tab, for example when a popup goes away.
    virtual void releaseSurface(std::uint32_t tabId, PaintSurface surface) = 0;

    /// Releases every texture of a tab. Must not race with publishFrame() for the same tab.
    virtual void releaseTab(std::uint32_t tabId) = 0;
};

/// Creates the bridge of this platform. Texture handles are duplicated into |ownerProcessId|
/// and stay local to this process when it is 0. Returns nullptr with a diagnostic in |errorOut|
/// when the platform cannot share GPU textures.
std::unique_ptr<SharedTextureBridge> createSharedTextureBridge(std::uint32_t ownerProcessId,
                                                               std::string &errorOut);

} // namespace castor::platform::browser
