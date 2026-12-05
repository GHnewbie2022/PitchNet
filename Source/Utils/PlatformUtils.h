#pragma once

#include <array>
#include <string>

// Platform-specific window utilities
namespace PlatformUtils
{
    // The macOS window's title bar in the colour scheme (Theme.h): the
    // system's controls drawn dark or light, the bar's colour and its
    // title's, red, green and blue from 0 to 1. Again after each change of
    // scheme.
    void setTitleBarLook(void* nativeHandle, bool light, std::array<double, 3> bar,
                         std::array<double, 3> title);

    // Configure the standalone macOS title bar chrome; the title bar
    // double-clicked fills the screen's usable area (macOS).
    void configureStandaloneTitleBar(void* nativeHandle);

    // The window's title, centred in the title bar in a size that is seen
    // (a label of its own; the system's title stays hidden); set only when
    // it differs (it is asked for often). UTF-8.
    void showTitle(void* nativeHandle, const char* utf8Title);
    // The title shown (tests). UTF-8.
    std::string titleOf(void* nativeHandle);
    // Where it is (tests): its centre's x, the title bar's width, its font
    // size, in points.
    std::array<double, 3> titlePlace(void* nativeHandle);

    // The size the window takes when zoomed (title bar double-clicked) if
    // AppKit offers `offered` - x, y, width, height in screen points - as
    // the window itself answers AppKit (tests; macOS only, else `offered`).
    std::array<double, 4> zoomedFrame(void* nativeHandle, std::array<double, 4> offered);

    // Tells AppKit not to restore the windows of the last run at launch
    // (standalone; call before the run loop starts). AppKit saves the App's
    // window state each time it goes to the background; PitchNet's own quit
    // (Cmd+Q) ends without -[NSApp terminate:], which would discard it, and
    // with that state left over macOS 26 kept the main window hidden 5 s at
    // the next launch while the project loaded unseen (K9, 2026-12-02).
    // PitchNet's windows are not restorable, so nothing is lost.
    void ignoreSavedWindowState();

    // Whether the user asked the system for less motion (macOS: Settings >
    // Accessibility > Display > Reduce motion); false elsewhere.
    bool prefersReducedMotion();
}
