#pragma once

#include <cstdint>

namespace castor::platform {

// Platform window backdrop material selection.
enum class BackdropStyle {
    Acrylic,
};

// Apply native backdrop material, dark-mode chrome, corner rounding, and border color to a window.
void applyWindowBackdrop(std::uintptr_t nativeHandle, bool darkMode, bool maximized,
                         bool windowActive, BackdropStyle style = BackdropStyle::Acrylic);

// Update the native window frame border color for dark/light, active, and maximized states.
void updateWindowBorderColor(std::uintptr_t nativeHandle, bool darkMode, bool windowActive,
                             bool maximized = false);

// Update native window corner rounding based on maximized state.
void updateWindowCornerRounding(std::uintptr_t nativeHandle, bool maximized);

// Re-sync DWM frame extension, corner rounding, border color, and repaint edges after resize/restore.
void refreshWindowBackdropAndFrame(std::uintptr_t nativeHandle, bool darkMode, bool maximized,
                                   bool windowActive);

} // namespace castor::platform
