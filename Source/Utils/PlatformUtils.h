#pragma once

#include <array>

// Platform-specific window utilities
namespace PlatformUtils
{
    // Set macOS window to dark appearance
    void setDarkAppearance(void* nativeHandle);

    // Configure the standalone macOS title bar chrome; the title bar
    // double-clicked fills the screen's usable area (macOS).
    void configureStandaloneTitleBar(void* nativeHandle);

    // The size the window takes when zoomed (title bar double-clicked) if
    // AppKit offers `offered` - x, y, width, height in screen points - as
    // the window itself answers AppKit (tests; macOS only, else `offered`).
    std::array<double, 4> zoomedFrame(void* nativeHandle, std::array<double, 4> offered);
}
