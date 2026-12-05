#pragma once

#include "../../JuceHeader.h"

#include <array>
#include <functional>
#include <optional>
#include <typeinfo>

// ── Colour schemes (editing-ui.md, "配色") ─────────────────────────────
// Five schemes the user picks from on the parameter panel (the user,
// 2026-12-05): the default, the one the app always had, and four quieter
// ones (港曉 and 霧鼠 were tried and taken out the same day: too little
// contrast). Everything drawn reads the scheme in force through this header; no
// colour is written into a component any more. The default scheme draws
// every pixel as before: each function here gives back exactly what it was
// handed while the default is in force.
namespace theme
{
enum class Scheme
{
    standard = 0, // 預設・科技風
    aizome,       // 藍染
    moonHaze,     // 月霞
    fuji,         // 富士
    persimmon     // 柿霞
};
constexpr int kSchemeCount = 5;

/** The scheme at this place in the menu (out of range: the default). */
Scheme schemeAt(int index);
int indexOf(Scheme scheme);
/** Its value in config.json ("colourScheme"); an unknown value is the default. */
juce::String keyOf(Scheme scheme);
Scheme schemeFromKey(const juce::String& key);
/** Its name's key in the language files. */
juce::String nameKey(Scheme scheme);

/** The original theme's constants (APP_COLOR_* below), in the scheme. */
enum App
{
    appBackground, appSurface, appSurfaceAlt, appSurfaceRaised,
    appBorder, appBorderSubtle, appBorderHighlight,
    appGrid, appGridBar, appTimeline,
    appPianoWhite, appPianoBlack, appPianoText, appPianoTextDim,
    appTextPrimary, appTextMuted,
    appPitchCurve, appNoteNormal, appNoteSelected, appNoteHover,
    appPrimary, appPrimaryGlow, appSecondary, appWaveform, appKnobShadow,
    appAlertWarning, appAlertError,
    appOverlayDim, appOverlayShadow,
    appSelectionOverlay, appSelectionHighlight, appSelectionHighlightStrong,
    appTitlebarCloseMac, appTitlebarMinimizeMac, appTitlebarMaximizeMac, appTitlebarCloseHover,
    appScrollbarThumb, appScrollbarTrack,
    appCount
};

/** The scheme's colours. The first group are the sample page's fields
 *  (色盤預覽/已選配色_暗到亮.html); in the default each holds the value the
 *  code drew for that part. */
struct Palette
{
    juce::Colour toolbar, capsule, panel, card, border, text, textMuted, accent;
    juce::Colour rowLight, rowDark, gridLine, keyWhite, keyBlack, pitchCurve, waveform;
    /** In tune, slightly off, off, far off: the middle of a note and its edges. */
    std::array<juce::Colour, 4> noteCentre, noteSide;

    /** The piano keys while the rows show the scale (default: the rows' own). */
    juce::Colour keyInScale, keyOutOfScale;
    /** The recording's shape behind the notes: this, at that opacity (default white, 5 %). */
    juce::Colour waveInk;
    float waveAlpha = 0.05f;
    /** The accompaniment's own white (the track palette's first): what stands out most on the ground. */
    juce::Colour accompaniment;
    /** The default's white and black, as text and as a tint laid over something. */
    juce::Colour inkMax, inkDark;
    /** Light over the ground (the default's white overlays) and dark over it (its black ones). */
    juce::Colour lightInk, darkInk;
    /** Text on a dark label (the default's white on black at some opacity). */
    juce::Colour onDarkInk;
    /** The window's title bar (macOS draws it; the default's #232323). */
    juce::Colour titleBar;
    /** Dark text on a light ground: the title bar and system controls drawn light. */
    bool light = false;

    std::array<juce::Colour, appCount> app;
};

/** The scheme in force and its colours (message thread). */
Scheme current();
const Palette& palette();
inline bool isDefault() { return current() == Scheme::standard; }

/** Puts a scheme in force: every Listener hears of it, synchronously. */
void setCurrent(Scheme scheme);
/** PITCHNET_THEME=<key> (tools and tests): that scheme, said here so a
 *  picture made by a tool never depends on the user's settings. */
void applyFromEnvironment();
/** Goes up each time the scheme changes: pictures kept across paints compare it. */
juce::uint32 generation();

/** A neutral grey as the default draws it (alpha kept), in the scheme: where it
 *  sits between the default's toolbar, ground, card, border, secondary text and
 *  text, it sits between the scheme's own. */
juce::Colour grey(juce::uint32 argb);
inline juce::Colour grey(juce::Colour colour) { return grey(colour.getARGB()); }
/** A colour that means something (an error's red, R3's yellow, a mode's colour):
 *  its hue kept, its saturation no more than the scheme's and its lightness moved
 *  as far as the scheme's colours are from the default's (the user, 2026-12-05). */
juce::Colour hue(juce::uint32 argb);
inline juce::Colour hue(juce::Colour colour) { return hue(colour.getARGB()); }
/** A marker that must stand out on the roll (vocal fry kept, R3's outline):
 *  the default's colour and hue()'s, half each, as the notes in pitch
 *  accuracy are (the user, 2026-12-05: hue() alone made the fry green dull). */
juce::Colour marker(juce::uint32 argb);
/** In a light scheme, the dark edge around a marker so it is seen on the
 *  light ground (the user, 2026-12-05: 柿霞's R3 yellow, 1.9 : 1 against its
 *  rows, was eaten by them); none in a dark one. */
std::optional<juce::Colour> markerEdge();
/** The default's accents - its orange #FF5600 and the original purple #7C6AFF,
 *  and their lighter and darker kin - as the scheme's accent. */
juce::Colour accent(juce::uint32 argb);
inline juce::Colour accent(juce::Colour colour) { return accent(colour.getARGB()); }
/** A track's colour as drawn: the accompaniment's white the colour that stands out
 *  most on the ground, the others as hue() makes them. What is saved is not changed. */
juce::Colour track(juce::Colour colour);
/** Default white and black, as overlays (Colours::white / black in the default). */
inline juce::Colour light() { return palette().lightInk; }
inline juce::Colour dark() { return palette().darkInk; }
/** Text on a label filled with dark() (white in the default). */
inline juce::Colour onDark() { return palette().onDarkInk; }
/** A dark fill under a label or a mark (the default's near-black, as given,
 *  alpha kept) and what is written on it (the default's near-white): a pair
 *  that reads in every scheme, the light one too. */
juce::Colour shade(juce::uint32 argb);
juce::Colour onShade(juce::uint32 argb);
/** Text on a lit fill: the default's ink as it was, else the scheme's text or
 *  toolbar, whichever reads better on that fill. */
juce::Colour inkOn(juce::Colour fill, juce::uint32 defaultInk);
/** A picture drawn in the default's colours (the toolbar's icons, the logo):
 *  its greys as grey() gives them, its orange as accent(). Kept per picture
 *  and scheme; the default gives the picture itself. */
juce::Image picture(const juce::Image& asDrawn);
/** The same, made anew each call (nothing kept): for a picture its owner keeps
 *  and makes again after a change of scheme, such as a cursor. */
juce::Image recolour(const juce::Image& asDrawn);

/** Colours put on a component (setColour) that follow the scheme: `apply`
 *  runs now and again after each change of scheme, as long as the component
 *  lives, in the order they were first kept (a widget's own, then what its
 *  owner put over them). The same place in the code keeping the same
 *  component again replaces what it kept before. */
void keep(juce::Component& component, const std::type_info& site,
          std::function<void(juce::Component&)> apply);
template <typename Apply>
void keep(juce::Component& component, Apply apply)
{
    keep(component, typeid(Apply), std::function<void(juce::Component&)>(std::move(apply)));
}

/** Hears of a change of scheme (message thread). */
class Listener
{
public:
    Listener();
    virtual ~Listener();
    virtual void colourSchemeChanged() = 0;

    Listener(const Listener&) = delete;
    Listener& operator=(const Listener&) = delete;
};
} // namespace theme

// The original theme's names, now the scheme's.
#define APP_COLOR_BACKGROUND (::theme::palette().app[::theme::appBackground])
#define APP_COLOR_SURFACE (::theme::palette().app[::theme::appSurface])
#define APP_COLOR_SURFACE_ALT (::theme::palette().app[::theme::appSurfaceAlt])
#define APP_COLOR_SURFACE_RAISED (::theme::palette().app[::theme::appSurfaceRaised])
#define APP_COLOR_BORDER (::theme::palette().app[::theme::appBorder])
#define APP_COLOR_BORDER_SUBTLE (::theme::palette().app[::theme::appBorderSubtle])
#define APP_COLOR_BORDER_HIGHLIGHT (::theme::palette().app[::theme::appBorderHighlight])
#define APP_COLOR_GRID (::theme::palette().app[::theme::appGrid])
#define APP_COLOR_GRID_BAR (::theme::palette().app[::theme::appGridBar])
#define APP_COLOR_TIMELINE (::theme::palette().app[::theme::appTimeline])
#define APP_COLOR_PIANO_WHITE (::theme::palette().app[::theme::appPianoWhite])
#define APP_COLOR_PIANO_BLACK (::theme::palette().app[::theme::appPianoBlack])
#define APP_COLOR_PIANO_TEXT (::theme::palette().app[::theme::appPianoText])
#define APP_COLOR_PIANO_TEXT_DIM (::theme::palette().app[::theme::appPianoTextDim])
#define APP_COLOR_TEXT_PRIMARY (::theme::palette().app[::theme::appTextPrimary])
#define APP_COLOR_TEXT_MUTED (::theme::palette().app[::theme::appTextMuted])
#define APP_COLOR_PITCH_CURVE (::theme::palette().app[::theme::appPitchCurve])
#define APP_COLOR_NOTE_NORMAL (::theme::palette().app[::theme::appNoteNormal])
#define APP_COLOR_NOTE_SELECTED (::theme::palette().app[::theme::appNoteSelected])
#define APP_COLOR_NOTE_HOVER (::theme::palette().app[::theme::appNoteHover])
#define APP_COLOR_PRIMARY (::theme::palette().app[::theme::appPrimary])
#define APP_COLOR_PRIMARY_GLOW (::theme::palette().app[::theme::appPrimaryGlow])
#define APP_COLOR_SECONDARY (::theme::palette().app[::theme::appSecondary])
#define APP_COLOR_WAVEFORM (::theme::palette().app[::theme::appWaveform])
#define APP_COLOR_KNOB_SHADOW (::theme::palette().app[::theme::appKnobShadow])
#define APP_COLOR_ALERT_WARNING (::theme::palette().app[::theme::appAlertWarning])
#define APP_COLOR_ALERT_ERROR (::theme::palette().app[::theme::appAlertError])
#define APP_COLOR_OVERLAY_DIM (::theme::palette().app[::theme::appOverlayDim])
#define APP_COLOR_OVERLAY_SHADOW (::theme::palette().app[::theme::appOverlayShadow])
#define APP_COLOR_SELECTION_OVERLAY (::theme::palette().app[::theme::appSelectionOverlay])
#define APP_COLOR_SELECTION_HIGHLIGHT (::theme::palette().app[::theme::appSelectionHighlight])
#define APP_COLOR_SELECTION_HIGHLIGHT_STRONG (::theme::palette().app[::theme::appSelectionHighlightStrong])
#define APP_COLOR_TITLEBAR_CLOSE_MAC (::theme::palette().app[::theme::appTitlebarCloseMac])
#define APP_COLOR_TITLEBAR_MINIMIZE_MAC (::theme::palette().app[::theme::appTitlebarMinimizeMac])
#define APP_COLOR_TITLEBAR_MAXIMIZE_MAC (::theme::palette().app[::theme::appTitlebarMaximizeMac])
#define APP_COLOR_TITLEBAR_CLOSE_HOVER (::theme::palette().app[::theme::appTitlebarCloseHover])

// ── Scrollbars ────────────────────────────────────────────────────
// One look for every scrollbar in the app: a dim grey rounded thumb over a
// recessed gutter. The piano-roll canvas set the look; styleCanvasScrollBar()
// is how everything else adopts it, so the side panel and the canvas cannot
// drift apart. The default JUCE renderer draws the thumb only - whoever hosts
// the bar fills APP_COLOR_SCROLLBAR_TRACK behind it.
#define APP_COLOR_SCROLLBAR_THUMB (::theme::palette().app[::theme::appScrollbarThumb])
#define APP_COLOR_SCROLLBAR_TRACK (::theme::palette().app[::theme::appScrollbarTrack])
constexpr int APP_SCROLLBAR_THICKNESS = 8;

/** Colours a scrollbar as the canvas's; again after a change of scheme. */
void styleCanvasScrollBar(juce::ScrollBar& scrollBar);
