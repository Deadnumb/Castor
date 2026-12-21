#pragma once

#include <cstdint>

namespace castor::platform {

// Platform window backdrop material selection.
enum class BackdropStyle {
    None,
    Acrylic,
};

// Configure platform environment flags required before creating the primary native window.
void prepareNativeWindowCreation();

// Restore platform environment flags after the primary native window has been created.
void cleanupAfterNativeWindowCreation();

// Apply native backdrop material, dark-mode chrome, corner rounding, and border color to a window.
void applyWindowBackdrop(std::uintptr_t nativeHandle, bool darkMode, bool maximized,
                         bool windowActive, BackdropStyle style = BackdropStyle::None);

// Update the native window frame border color for dark/light, active, and maximized states.
void updateWindowBorderColor(std::uintptr_t nativeHandle, bool darkMode, bool windowActive,
                             bool maximized = false);

// Update native window corner rounding based on maximized state.
void updateWindowCornerRounding(std::uintptr_t nativeHandle, bool maximized);

// Re-sync DWM backdrop, frame extension, corner rounding, and border color.
// When rebuildBackdrop is true, also reapply DWMWA_SYSTEMBACKDROP_TYPE.
void refreshWindowBackdropAndFrame(std::uintptr_t nativeHandle, bool darkMode, bool maximized,
                                   bool windowActive, BackdropStyle style = BackdropStyle::None,
                                   bool rebuildBackdrop = false);

} // namespace castor::platform
