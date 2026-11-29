#pragma once

#include <array>
#include <string>

// Platform-specific window utilities
namespace PlatformUtils
{
    // Set macOS window to dark appearance
    void setDarkAppearance(void* nativeHandle);

    // Configure the standalone macOS title bar chrome; the title bar
    // double-clicked fills the screen's usable area (macOS).
    void configureStandaloneTitleBar(void* nativeHandle);

    // The window's title, shown in the (otherwise empty) title bar; set only
    // when it differs (it is asked for often). UTF-8.
    void showTitle(void* nativeHandle, const char* utf8Title);
    // The title shown (tests). UTF-8.
    std::string titleOf(void* nativeHandle);

    // The size the window takes when zoomed (title bar double-clicked) if
    // AppKit offers `offered` - x, y, width, height in screen points - as
    // the window itself answers AppKit (tests; macOS only, else `offered`).
    std::array<double, 4> zoomedFrame(void* nativeHandle, std::array<double, 4> offered);
}
