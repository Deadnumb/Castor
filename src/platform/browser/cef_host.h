#pragma once

#include "platform/browser/shared_texture_bridge.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <variant>

namespace castor::platform::browser {

/// Startup parameters of the browser engine process.
struct CefHostConfig {
    /// Directory for installation-specific engine state. It must be private to one engine
    /// process: the engine keeps a single-instance lock on it. With |persistentProfile| the engine
    /// keeps the profile of the pages in it too.
    std::string rootCacheDir;
    /// Keep cookies and web storage of the pages on disk across engine starts. Without it the
    /// pages live in memory only: cookies, web storage, and history never reach the disk.
    bool persistentProfile = false;
    /// Engine log path; empty lets the engine choose.
    std::string logFile;
    /// ICU locale such as "en-US"; empty keeps the platform default.
    std::string locale;
    /// DevTools TCP port on the IPv4 loopback interface; 0 disables the endpoint.
    std::uint16_t remoteDebuggingPort = 0;
    /// Upper bound of off-screen frames per second, clamped to the range 1..240.
    std::uint32_t frameRate = 120;
    /// Request GPU shared-texture painting. Without it the engine paints into CPU memory.
    bool sharedTextures = true;
    /// Force software compositing; exists to exercise the diagnostic paths on purpose. Frames
    /// then always travel through CPU memory, which the diagnostics of every frame state.
    bool disableGpu = false;
};

/// Viewport geometry of a tab in device-independent pixels.
struct CefTabGeometry {
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    /// 0 keeps the platform default.
    double deviceScaleFactor = 0;
};

/// Applies the default size to a zero edge and clamps every value into the range the engine
/// accepts. A device scale factor outside 0.25..8 becomes 0, the platform default.
CefTabGeometry normalizeTabGeometry(CefTabGeometry geometry) noexcept;

/// Time tabs get to close on a shutdown request that names none, in milliseconds.
inline constexpr std::uint32_t kDefaultCloseGraceMs = 2000;

/// Tab to open. The caller assigns tabId and receives it back on every callback of the tab.
struct CefTabSpec {
    std::uint32_t tabId = 0;
    /// Empty opens about:blank.
    std::string url;
    CefTabGeometry geometry;
};

enum class CefLoadState : std::uint8_t { Empty, Loading, Loaded, Failed };

/// Page state of a tab as reported by the engine.
struct CefTabStatus {
    std::string url;
    std::string title;
    CefLoadState loadState = CefLoadState::Empty;
    bool canGoBack = false;
    bool canGoForward = false;
};

/// Input modifier bits, equal to InputModifier of the browser contract.
namespace input_modifier {
inline constexpr std::uint32_t kShift = 1;
inline constexpr std::uint32_t kControl = 2;
inline constexpr std::uint32_t kAlt = 4;
inline constexpr std::uint32_t kCommand = 8;
inline constexpr std::uint32_t kCapsLock = 16;
inline constexpr std::uint32_t kNumLock = 32;
inline constexpr std::uint32_t kLeftButton = 64;
inline constexpr std::uint32_t kMiddleButton = 128;
inline constexpr std::uint32_t kRightButton = 256;
} // namespace input_modifier

/// Message identifier of the DevTools call the host issues by itself to learn the target of a
/// tab. Its reply arrives through CefHostObserver::onDevToolsMethodResult().
inline constexpr int kTabTargetInfoMessageId = 1;

enum class CefMouseAction : std::uint8_t { Moved, Pressed, Released };
enum class CefMouseButton : std::uint8_t { Left, Middle, Right };
enum class CefKeyAction : std::uint8_t { RawKeyDown, KeyDown, KeyUp, Char };

struct BrowserMouseEvent {
    CefMouseAction action = CefMouseAction::Moved;
    CefMouseButton button = CefMouseButton::Left;
    double x = 0;
    double y = 0;
    std::int32_t clickCount = 0;
    std::uint32_t modifiers = 0;
};

struct BrowserWheelEvent {
    /// Rotation in platform wheel delta units (120 per notch); positive scrolls right and up.
    std::int32_t deltaX = 0;
    std::int32_t deltaY = 0;
    double x = 0;
    double y = 0;
    std::uint32_t modifiers = 0;
};

struct BrowserKeyEvent {
    CefKeyAction action = CefKeyAction::Char;
    std::uint32_t modifiers = 0;
    /// Platform virtual key code (Windows VK_* code). Char actions ignore it: the engine
    /// expects the UTF-16 code unit of the character in its place, as a WM_CHAR message does.
    std::int32_t key = 0;
    /// Platform scan code.
    std::int32_t nativeKeyCode = 0;
    /// UTF-8 text of CefKeyAction::Char.
    std::string text;
    bool isSystemKey = false;
};

/// In-progress IME composition that replaces the current composition range. Offsets are UTF-16
/// code units inside text.
struct BrowserImeComposition {
    std::string text;
    std::int32_t selectionStart = 0;
    std::int32_t selectionEnd = 0;
};

struct BrowserTextCommit {
    std::string text;
};

struct BrowserFocusChange {
    bool focused = false;
};

/// Input event addressed to one tab. Pointer coordinates are device-independent pixels relative
/// to the top-left of the viewport; modifier bits come from input_modifier.
struct BrowserInputEvent {
    std::uint32_t tabId = 0;
    std::variant<BrowserMouseEvent, BrowserWheelEvent, BrowserKeyEvent, BrowserImeComposition, BrowserTextCommit,
                 BrowserFocusChange>
        event;
};

/// Receiver of engine events. The engine calls every method on its UI thread, one call at a
/// time, and never after requestShutdown() completed.
class CefHostObserver {
public:
    virtual ~CefHostObserver() = default;

    /// A new frame is available. |cpuPixels| is null for GPU frames; otherwise it points to
    /// width * height * 4 BGRA bytes that stay valid only during the call.
    virtual void onFrame(const FrameSurface &frame, const std::uint8_t *cpuPixels) = 0;

    /// The tab cannot present frames through the shared-texture path for the stated reasons.
    /// Sent when the reason set of the tab changes, not once per frame.
    virtual void onFrameBlocked(std::uint32_t tabId,
                                std::uint32_t diagnostics,
                                std::string_view detail) = 0;

    /// URL, title, load state, or navigation history of the tab changed.
    virtual void onTabStatusChanged(std::uint32_t tabId, const CefTabStatus &status) = 0;

    /// The engine finished closing the tab. No callback mentions the tab afterwards.
    virtual void onTabClosed(std::uint32_t tabId) = 0;

    /// Reply to CefHost::executeDevToolsMethod(); |messageId| echoes the request.
    virtual void onDevToolsMethodResult(std::uint32_t tabId,
                                        int messageId,
                                        bool success,
                                        std::string_view resultJson) = 0;
};

/// Off-screen browser engine hosted by the worker process.
///
/// Threading contract: initialize(), run(), and shutdown() run on the process main thread in
/// that order. Every other method may be called from any thread and takes effect on the engine
/// UI thread. Once requestShutdown() was issued, the caller must stay off every method except
/// run(), which then returns, and shutdown().
class CefHost {
public:
    virtual ~CefHost() = default;

    virtual std::string_view engineVersion() const noexcept = 0;
    virtual std::string_view chromiumVersion() const noexcept = 0;

    /// Loads the engine. Returns false with a diagnostic in |errorOut| when the engine cannot
    /// start on this machine.
    virtual bool initialize(const CefHostConfig &config, std::string &errorOut) = 0;

    /// Runs the engine UI loop until requestShutdown() completed. Must run on the thread that
    /// called initialize().
    virtual void run() = 0;

    /// Releases the engine. Must run on the thread that called run(), after it returned.
    virtual void shutdown() = 0;

    virtual void createTab(const CefTabSpec &spec) = 0;
    virtual void closeTab(std::uint32_t tabId) = 0;
    virtual void navigate(std::uint32_t tabId, std::string_view url) = 0;
    virtual void resize(std::uint32_t tabId, const CefTabGeometry &geometry) = 0;
    virtual void sendInput(const BrowserInputEvent &event) = 0;

    /// Runs a DevTools protocol method without arguments on the page target of the tab. The reply
    /// arrives through CefHostObserver::onDevToolsMethodResult() with the same |messageId|, which
    /// must differ from kTabTargetInfoMessageId.
    virtual void executeDevToolsMethod(std::uint32_t tabId,
                                       int messageId,
                                       std::string_view method) = 0;

    /// Closes every tab and makes run() return. Tabs still open after |closeGraceMs| are
    /// abandoned. Safe from any thread; a call after the first one changes nothing.
    virtual void requestShutdown(std::uint32_t closeGraceMs) = 0;
};

/// Runs the engine role of a secondary engine process (renderer, GPU) when this process was
/// started as one. Returns -1 when the process is the primary (browser) process and must
/// continue with its own main(). Call it first in the process entry point: secondary processes
/// exit inside it and never return.
int runCefSubprocessIfRequested(int argc, char *argv[]);

/// Creates the engine host of this platform. |textures| publishes GPU frames and may be null,
/// in which case the engine paints into CPU memory. Returns nullptr with a diagnostic in
/// |errorOut| when the engine cannot be hosted here.
std::unique_ptr<CefHost> createCefHost(CefHostObserver &observer,
                                       SharedTextureBridge *textures,
                                       std::string &errorOut);

/// Formats the platform-native control-channel endpoint of a browser worker instance. The name
/// embeds the OS user name so that a worker of another account on the same machine resolves to
/// a different endpoint.
std::string browserWorkerEndpoint(std::string_view instance);

/// Process identifier of the calling process.
std::uint32_t currentProcessId() noexcept;

} // namespace castor::platform::browser
