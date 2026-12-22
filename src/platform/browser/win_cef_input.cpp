#include "platform/browser/win_cef_host_internal.h"
#include "platform/win_utf8.h"

#include <type_traits>

namespace castor::platform::browser {
namespace {

/// Engine event flags of the modifier bits of the browser contract, whose values differ.
std::uint32_t toCefModifiers(std::uint32_t modifiers) noexcept
{
    static constexpr struct {
        std::uint32_t contract;
        std::uint32_t engine;
    } kMap[] = {
        {input_modifier::kShift, CEF_EVENTFLAG_SHIFT_DOWN},
        {input_modifier::kControl, CEF_EVENTFLAG_CONTROL_DOWN},
        {input_modifier::kAlt, CEF_EVENTFLAG_ALT_DOWN},
        {input_modifier::kCommand, CEF_EVENTFLAG_COMMAND_DOWN},
        {input_modifier::kCapsLock, CEF_EVENTFLAG_CAPS_LOCK_ON},
        {input_modifier::kNumLock, CEF_EVENTFLAG_NUM_LOCK_ON},
        {input_modifier::kLeftButton, CEF_EVENTFLAG_LEFT_MOUSE_BUTTON},
        {input_modifier::kMiddleButton, CEF_EVENTFLAG_MIDDLE_MOUSE_BUTTON},
        {input_modifier::kRightButton, CEF_EVENTFLAG_RIGHT_MOUSE_BUTTON},
    };
    std::uint32_t out = CEF_EVENTFLAG_NONE;
    for (const auto &entry : kMap) {
        if ((modifiers & entry.contract) != 0) {
            out |= entry.engine;
        }
    }
    return out;
}

CefBrowserHost::MouseButtonType toCefButton(CefMouseButton button) noexcept
{
    switch (button) {
    case CefMouseButton::Middle:
        return MBT_MIDDLE;
    case CefMouseButton::Right:
        return MBT_RIGHT;
    case CefMouseButton::Left:
        break;
    }
    return MBT_LEFT;
}

::CefMouseEvent toCefMouse(double x, double y, std::uint32_t modifiers) noexcept
{
    ::CefMouseEvent mouse;
    mouse.x = static_cast<float>(x);
    mouse.y = static_cast<float>(y);
    mouse.modifiers = toCefModifiers(modifiers);
    return mouse;
}

void sendMouse(const CefRefPtr<CefBrowserHost> &host, const BrowserMouseEvent &event)
{
    const ::CefMouseEvent mouse = toCefMouse(event.x, event.y, event.modifiers);
    switch (event.action) {
    case CefMouseAction::Pressed:
        host->SendMouseClickEvent(mouse, toCefButton(event.button), false, event.clickCount);
        break;
    case CefMouseAction::Released:
        host->SendMouseClickEvent(mouse, toCefButton(event.button), true, event.clickCount);
        break;
    case CefMouseAction::Moved:
        host->SendMouseMoveEvent(mouse, false);
        break;
    }
}

void sendWheel(const CefRefPtr<CefBrowserHost> &host, const BrowserWheelEvent &event)
{
    host->SendMouseWheelEvent(toCefMouse(event.x, event.y, event.modifiers), event.deltaX, event.deltaY);
}

void sendKey(const CefRefPtr<CefBrowserHost> &host, const BrowserKeyEvent &event)
{
    ::CefKeyEvent key{};
    key.modifiers = toCefModifiers(event.modifiers);
    key.is_system_key = event.isSystemKey ? 1 : 0;
    switch (event.action) {
    case CefKeyAction::RawKeyDown:
        key.type = KEYEVENT_RAWKEYDOWN;
        break;
    case CefKeyAction::KeyDown:
        key.type = KEYEVENT_KEYDOWN;
        break;
    case CefKeyAction::KeyUp:
        key.type = KEYEVENT_KEYUP;
        break;
    case CefKeyAction::Char:
        key.type = KEYEVENT_CHAR;
        break;
    }
    if (key.type != KEYEVENT_CHAR) {
        key.windows_key_code = event.key;
        key.native_key_code = event.nativeKeyCode;
        host->SendKeyEvent(key);
        return;
    }
    // The engine takes one event per UTF-16 code unit, so surrogate pairs arrive as two. A
    // character event carries the code unit where a key event carries the virtual key code.
    for (const wchar_t unit : utf8ToWide(event.text)) {
        const auto code = static_cast<int>(static_cast<std::uint16_t>(unit));
        key.windows_key_code = code;
        key.native_key_code = event.nativeKeyCode;
        key.character = static_cast<char16_t>(code);
        key.unmodified_character = static_cast<char16_t>(code);
        host->SendKeyEvent(key);
    }
}

} // namespace

void sendInputToHost(const CefRefPtr<CefBrowserHost> &host, const BrowserInputEvent &input)
{
    std::visit(
        [&](const auto &event) {
            using T = std::decay_t<decltype(event)>;
            if constexpr (std::is_same_v<T, BrowserMouseEvent>) {
                sendMouse(host, event);
            } else if constexpr (std::is_same_v<T, BrowserWheelEvent>) {
                sendWheel(host, event);
            } else if constexpr (std::is_same_v<T, BrowserKeyEvent>) {
                sendKey(host, event);
            } else if constexpr (std::is_same_v<T, BrowserImeComposition>) {
                // An invalid replacement range keeps the existing editor text; only the
                // composition itself is replaced.
                const CefRange selection =
                    event.selectionStart >= 0 && event.selectionEnd >= 0
                        ? CefRange(static_cast<std::uint32_t>(event.selectionStart),
                                   static_cast<std::uint32_t>(event.selectionEnd))
                        : CefRange::InvalidRange();
                host->ImeSetComposition(CefString(utf8ToWide(event.text)),
                                        {},
                                        CefRange::InvalidRange(),
                                        selection);
            } else if constexpr (std::is_same_v<T, BrowserTextCommit>) {
                host->ImeCommitText(CefString(utf8ToWide(event.text)), CefRange::InvalidRange(), 0);
            } else if constexpr (std::is_same_v<T, BrowserFocusChange>) {
                host->SetFocus(event.focused);
            }
        },
        input.event);
}

} // namespace castor::platform::browser
