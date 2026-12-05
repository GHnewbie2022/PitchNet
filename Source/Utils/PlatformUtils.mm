#include "PlatformUtils.h"

// NOTE: use __APPLE__, not JUCE_MAC. This translation unit only includes
// PlatformUtils.h, which pulls in no JUCE headers, so JUCE_MAC is undefined
// here and the whole macOS implementation used to compile out to the no-op
// stubs below - leaving the standalone window with stock light title bar
// chrome. This file is Objective-C++ and is only ever compiled on Apple
// platforms, so __APPLE__ is the correct guard.
#if defined(__APPLE__)
#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>
#include <algorithm>
#include <cmath>

namespace PlatformUtils
{
    namespace
    {
        NSWindow* getWindowFromNativeHandle(void* nativeHandle)
        {
            if (nativeHandle == nullptr)
                return nil;

            id nativeObject = (__bridge id)nativeHandle;

            if ([nativeObject isKindOfClass:[NSWindow class]])
                return static_cast<NSWindow*>(nativeObject);

            if ([nativeObject isKindOfClass:[NSView class]])
                return [static_cast<NSView*>(nativeObject) window];

            return nil;
        }

        // The title bar double-clicked (or Option+green button): the window
        // fills the screen's usable area, as other Apps' do, and a second time
        // goes back (AppKit keeps the size before). JUCE works out this size
        // from its constrainer and the window's bounds in scaled points while
        // the screen is in points, so at 200 % the window grew to 1920 x 1200
        // of a 2560 x 1410 screen (the user, 2026-11-30). The window is its
        // own delegate (JUCE): its answer is replaced with the one AppKit
        // offers, the screen's visible frame. Standalone only (only it calls
        // this).
        void zoomToTheScreen(NSWindow* window)
        {
            const SEL standardFrame = @selector(windowWillUseStandardFrame:defaultFrame:);
            Class windowClass = object_getClass(window);
            Method existing = class_getInstanceMethod(windowClass, standardFrame);
            if (existing == nullptr)
                return;
            IMP fills = imp_implementationWithBlock(^NSRect(id, NSWindow*, NSRect offered) { return offered; });
            class_replaceMethod(windowClass, standardFrame, fills, method_getTypeEncoding(existing));
        }

        // The scheme's title bar and title (setTitleBarLook); the default's
        // until it is said.
        std::array<double, 3> barRgb{35.0 / 255.0, 35.0 / 255.0, 35.0 / 255.0};
        std::array<double, 3> titleRgb{0.86, 0.86, 0.86};

        NSColor* calibrated(const std::array<double, 3>& rgb)
        {
            return [NSColor colorWithCalibratedRed:rgb[0] green:rgb[1] blue:rgb[2] alpha:1.0];
        }

        NSColor* titleBarColour() { return calibrated(barRgb); }

        NSTextField* titleLabel(NSWindow* window, bool create);
    }

    void setTitleBarLook(void* nativeHandle, bool light, std::array<double, 3> bar,
                         std::array<double, 3> title)
    {
        barRgb = bar;
        titleRgb = title;
        if (NSWindow* window = getWindowFromNativeHandle(nativeHandle))
        {
            window.appearance = [NSAppearance appearanceNamed:light ? NSAppearanceNameAqua
                                                                    : NSAppearanceNameDarkAqua];
            window.backgroundColor = titleBarColour();
            if (NSTextField* label = titleLabel(window, false))
                label.textColor = calibrated(titleRgb);
        }
    }

    void configureStandaloneTitleBar(void* nativeHandle)
    {
        if (NSWindow* window = getWindowFromNativeHandle(nativeHandle))
        {
            window.titleVisibility = NSWindowTitleHidden; // its own label instead (showTitle)
            window.titlebarAppearsTransparent = YES;
            window.backgroundColor = titleBarColour();
            zoomToTheScreen(window);
        }
    }

    namespace
    {
        // The title bar's own view (where the close button is).
        NSView* titleBarView(NSWindow* window)
        {
            NSButton* close = [window standardWindowButton:NSWindowCloseButton];
            return close != nil ? close.superview : nil;
        }

        NSString* const kTitleLabel = @"pitchnet.title";

        // The project's name, centred across the title bar in a size that is
        // seen (the user, 2026-11-30: the system's title sat small at the
        // left, unnoticed).
        NSTextField* titleLabel(NSWindow* window, bool create)
        {
            NSView* bar = titleBarView(window);
            if (bar == nil)
                return nil;
            for (NSView* child in bar.subviews)
                if ([child.identifier isEqualToString:kTitleLabel])
                    return static_cast<NSTextField*>(child);
            if (!create)
                return nil;
            NSTextField* label = [NSTextField labelWithString:@""];
            label.identifier = kTitleLabel;
            label.font = [NSFont systemFontOfSize:14.0 weight:NSFontWeightSemibold];
            label.textColor = titleRgb[0] == 0.86 && titleRgb[1] == 0.86 && titleRgb[2] == 0.86
                                  ? [NSColor colorWithCalibratedWhite:0.86 alpha:1.0]
                                  : calibrated(titleRgb);
            label.alignment = NSTextAlignmentCenter;
            label.lineBreakMode = NSLineBreakByTruncatingMiddle;
            label.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin | NSViewMaxYMargin;
            [bar addSubview:label];
            return label;
        }

        // Across the bar, clear of the window buttons on both sides alike so
        // the text stays on the window's centre line.
        void placeTitle(NSWindow* window, NSTextField* label)
        {
            NSView* bar = titleBarView(window);
            NSButton* zoom = [window standardWindowButton:NSWindowZoomButton];
            if (bar == nil || label == nil)
                return;
            const CGFloat clear = zoom != nil ? NSMaxX(zoom.frame) + 12.0 : 80.0;
            const CGFloat height = std::ceil(label.intrinsicContentSize.height);
            label.frame = NSMakeRect(clear, std::floor((bar.bounds.size.height - height) * 0.5),
                                     std::max<CGFloat>(0.0, bar.bounds.size.width - 2.0 * clear), height);
        }
    }

    void showTitle(void* nativeHandle, const char* utf8Title)
    {
        NSWindow* window = getWindowFromNativeHandle(nativeHandle);
        if (window == nil)
            return;
        NSString* title = [NSString stringWithUTF8String:utf8Title != nullptr ? utf8Title : ""];
        if (title == nil)
            return;
        NSTextField* label = titleLabel(window, true);
        if (label == nil)
            return;
        if (![label.stringValue isEqualToString:title])
        {
            label.stringValue = title;
            window.title = title; // the Window menu, Mission Control
        }
        const NSRect was = label.frame;
        placeTitle(window, label);
        if (!NSEqualRects(was, label.frame))
            [label setNeedsDisplay:YES];
    }

    std::string titleOf(void* nativeHandle)
    {
        NSWindow* window = getWindowFromNativeHandle(nativeHandle);
        NSTextField* label = window != nil ? titleLabel(window, false) : nil;
        return label != nil ? std::string(label.stringValue.UTF8String) : std::string();
    }

    std::array<double, 3> titlePlace(void* nativeHandle)
    {
        NSWindow* window = getWindowFromNativeHandle(nativeHandle);
        NSTextField* label = window != nil ? titleLabel(window, false) : nil;
        NSView* bar = window != nil ? titleBarView(window) : nil;
        if (label == nil || bar == nil)
            return {0.0, 0.0, 0.0};
        return {NSMidX(label.frame), bar.bounds.size.width, label.font.pointSize};
    }

    std::array<double, 4> zoomedFrame(void* nativeHandle, std::array<double, 4> offered)
    {
        NSWindow* window = getWindowFromNativeHandle(nativeHandle);
        const SEL standardFrame = @selector(windowWillUseStandardFrame:defaultFrame:);
        if (window == nil || ![window respondsToSelector:standardFrame])
            return offered;
        // As AppKit asks it (the window is its own delegate).
        using Answer = NSRect (*)(id, SEL, NSWindow*, NSRect);
        const auto answer = reinterpret_cast<Answer>([window methodForSelector:standardFrame]);
        const NSRect r = answer(window, standardFrame, window,
                                NSMakeRect(offered[0], offered[1], offered[2], offered[3]));
        return {r.origin.x, r.origin.y, r.size.width, r.size.height};
    }

    void ignoreSavedWindowState()
    {
        // Registered, not written: a value the user sets with `defaults`
        // still wins, and nothing is left in the App's preferences.
        [[NSUserDefaults standardUserDefaults] registerDefaults:@{ @"ApplePersistenceIgnoreState" : @YES }];
    }

    bool prefersReducedMotion()
    {
        return [[NSWorkspace sharedWorkspace] accessibilityDisplayShouldReduceMotion];
    }
}

#else

namespace PlatformUtils
{
    void setTitleBarLook(void*, bool, std::array<double, 3>, std::array<double, 3>) {}
    void configureStandaloneTitleBar(void*) {}
    void showTitle(void*, const char*) {}
    std::string titleOf(void*) { return {}; }
    std::array<double, 3> titlePlace(void*) { return {0.0, 0.0, 0.0}; }
    std::array<double, 4> zoomedFrame(void*, std::array<double, 4> offered) { return offered; }
    void ignoreSavedWindowState() {}
    bool prefersReducedMotion() { return false; }
}

#endif
