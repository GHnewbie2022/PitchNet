#include "Theme.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <map>
#include <typeindex>
#include <vector>

namespace theme
{
namespace
{
juce::Colour c(juce::uint32 argb) { return juce::Colour(argb); }

// ── The sample page's fields, per scheme (色盤預覽/已選配色_暗到亮.html) ──
struct Fields
{
    juce::uint32 toolbar, capsule, panel, card, border, text, textMuted, accent;
    juce::uint32 rowLight, rowDark, gridLine, keyWhite, keyBlack, pitchCurve, waveform;
    juce::uint32 centre[4], side[4];
    bool light;
};

// What the default draws for each field.
const Fields kDefaultFields{0xFF0D0B0Bu, 0xFF191818u, 0xFF1C1C1Cu, 0xFF30302Eu, 0xFF3E3E3Eu,
                            0xFFE6E6E6u, 0xFF9B9B9Bu, 0xFFFF5600u,
                            0xFF1C1C1Bu, 0xFF151515u, 0xFF0D0B0Bu, 0xFF232323u, 0xFF151515u,
                            0xFFE6E6E6u, 0xFFBFBFBFu,
                            {0xFF1983E0u, 0xFFD66CFFu, 0xFFFF90EDu, 0xFFF95D5Du},
                            {0xFF0021E2u, 0xFF971CFFu, 0xFFF624B7u, 0xFFFF0000u},
                            false};

const Fields& fieldsOf(Scheme scheme)
{
    static const Fields aizome{0xFF0F1216u, 0xFF181D23u, 0xFF141920u, 0xFF1F252Du, 0xFF323B47u,
                               0xFFE4E0D6u, 0xFF8A8F96u, 0xFFC27A4Au,
                               0xFF1A1F26u, 0xFF161B21u, 0xFF0F1216u, 0xFF232A33u, 0xFF161B21u,
                               0xFFE4E0D6u, 0xFF9AA0A8u,
                               {0xFF5C7FA3u, 0xFF8A80A0u, 0xFFC09070u, 0xFFA85040u},
                               {0xFF3F5F80u, 0xFF675E7Eu, 0xFF9A6C4Eu, 0xFF823428u},
                               false};
    static const Fields moonHaze{0xFF1A1D24u, 0xFF22262Fu, 0xFF20242Cu, 0xFF2A2F39u, 0xFF3A404Cu,
                                 0xFFF0E8DAu, 0xFFA19D98u, 0xFFD8C09Au,
                                 0xFF252A33u, 0xFF22262Eu, 0xFF1A1D24u, 0xFF2C323Du, 0xFF22262Eu,
                                 0xFFF0E8DAu, 0xFFA19D98u,
                                 {0xFF8399B4u, 0xFFA19D98u, 0xFFC9B48Au, 0xFFB87A5Au},
                                 {0xFF647A96u, 0xFF7F7B76u, 0xFFA38F68u, 0xFF92583Cu},
                                 false};
    static const Fields fuji{0xFF1A2032u, 0xFF222A40u, 0xFF20283Cu, 0xFF2B3550u, 0xFF43506Eu,
                             0xFFF4EAE2u, 0xFFA8A6B8u, 0xFFE3A88Eu,
                             0xFF252E44u, 0xFF212A3Fu, 0xFF1A2032u, 0xFF2E3854u, 0xFF212A3Fu,
                             0xFFF4EAE2u, 0xFFA8A6B8u,
                             {0xFF7F95BEu, 0xFFA498B8u, 0xFFD2A6A0u, 0xFFE68A72u},
                             {0xFF5F76A0u, 0xFF827698u, 0xFFAE827Cu, 0xFFC0664Eu},
                             false};
    static const Fields harbor{0xFF50566Au, 0xFF5A6076u, 0xFF5E647Au, 0xFF6A7086u, 0xFF7E8498u,
                               0xFFF8ECE6u, 0xFFD6CACAu, 0xFFECB8AAu,
                               0xFF656B81u, 0xFF61677Du, 0xFF555B70u, 0xFF6E748Au, 0xFF596075u,
                               0xFFFFFFFFu, 0xFFDCD0D0u,
                               {0xFF2E4A78u, 0xFF5C4C78u, 0xFF8C5656u, 0xFFA64032u},
                               {0xFF203660u, 0xFF463A60u, 0xFF704040u, 0xFF862C20u},
                               false};
    static const Fields mouseGrey{0xFF4E525Cu, 0xFF5A5F6Au, 0xFF5F646Eu, 0xFF6B707Bu, 0xFF7E838Eu,
                                  0xFFF2EDE4u, 0xFFCEC9C0u, 0xFFE8CFA4u,
                                  0xFF666B75u, 0xFF626771u, 0xFF575B65u, 0xFF6E737Eu, 0xFF5A5E68u,
                                  0xFFFFFFFFu, 0xFFD8D2C6u,
                                  {0xFF3F5A7Eu, 0xFF5C5470u, 0xFF8A6A4Au, 0xFF8E3E2Cu},
                                  {0xFF2C4462u, 0xFF463F58u, 0xFF6E5236u, 0xFF6E2A1Au},
                                  false};
    static const Fields persimmon{0xFFE2D8D3u, 0xFFD7CBC5u, 0xFFEEE6E2u, 0xFFF8F2EFu, 0xFFD3BEB8u,
                                  0xFF2C2A30u, 0xFF7A6E70u, 0xFFD45530u,
                                  0xFFEDE4E0u, 0xFFE9E0DBu, 0xFFDDD0CAu, 0xFFF8F2EFu, 0xFFDCD0CAu,
                                  0xFF34303Au, 0xFFA0928Eu,
                                  {0xFF5A7A98u, 0xFF9A7E90u, 0xFFC08068u, 0xFFC24A2Au},
                                  {0xFF425E7Au, 0xFF7A6072u, 0xFF9E624Cu, 0xFF9C3214u},
                                  true};
    switch (scheme)
    {
    case Scheme::aizome: return aizome;
    case Scheme::moonHaze: return moonHaze;
    case Scheme::fuji: return fuji;
    case Scheme::harbor: return harbor;
    case Scheme::mouseGrey: return mouseGrey;
    case Scheme::persimmon: return persimmon;
    case Scheme::standard: break;
    }
    return kDefaultFields;
}

// The original theme's values (they were Theme.cpp's constants).
constexpr juce::uint32 kAppDefault[appCount] = {
    0xFF1C1C1Cu, 0xFF161922u, 0xFF0D0B0Bu, 0xFF222737u,   // background, surface, alt, raised
    0xFF282E40u, 0xFF1E2333u, 0xFF3D4562u,                // borders
    0xFF0D0B0Bu, 0xFF0D0B0Bu, 0xFF131620u,                // grid, grid bar, timeline
    0xFF272D40u, 0xFF171B28u, 0xFFD0D6E8u, 0xFF7E8899u,   // piano keys and their text
    0xFFECEFF5u, 0xFF8891A6u,                             // text
    0xFFE6E6E6u, 0xFF7C6AFFu, 0xFFA594FFu, 0xFF8E7EFFu,   // pitch curve, notes
    0xFF7C6AFFu, 0xFFBAAEFFu, 0xFF44D1DBu, 0xFF232940u, 0xFF08090Du,
    0xFFFFB626u, 0xFFFF4D5Au,                             // alerts
    0xC0000008u, 0xA0000008u,                             // overlays
    0x18000000u, 0x406C5AFFu, 0xC06C5AFFu,                // selections
    0xFFFF5F57u, 0xFFFEBC2Eu, 0xFF28C840u, 0xFFE81123u,   // title bar
    0xFF565656u, 0xFF0D0B0Bu};                            // scrollbars

/** How the original constants follow a scheme. */
enum class Follows { grey, accent, hue, dark, kept, gridLine, pitchCurve };
constexpr Follows kAppFollows[appCount] = {
    Follows::grey, Follows::grey, Follows::grey, Follows::grey,
    Follows::grey, Follows::grey, Follows::grey,
    Follows::gridLine, Follows::gridLine, Follows::grey,
    Follows::grey, Follows::grey, Follows::grey, Follows::grey,
    Follows::grey, Follows::grey,
    Follows::pitchCurve, Follows::accent, Follows::accent, Follows::accent,
    Follows::accent, Follows::accent, Follows::hue, Follows::grey, Follows::grey,
    Follows::hue, Follows::hue,
    Follows::dark, Follows::dark,
    Follows::dark, Follows::accent, Follows::accent,
    Follows::kept, Follows::kept, Follows::kept, Follows::kept, // macOS draws its own; Windows' convention
    Follows::grey, Follows::grey};

/** The ladder grey() climbs: the default's value and the scheme's colour in its place. */
struct Rung
{
    float level;
    juce::Colour colour;
};

float levelOf(juce::Colour colour)
{
    return (static_cast<float>(colour.getRed()) + static_cast<float>(colour.getGreen()) +
            static_cast<float>(colour.getBlue())) / 3.0f;
}

/** WCAG relative luminance: which of two inks reads better on a fill. */
float luminance(juce::Colour colour)
{
    const auto channel = [](juce::uint8 v)
    {
        const float x = static_cast<float>(v) / 255.0f;
        return x <= 0.03928f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
    };
    return 0.2126f * channel(colour.getRed()) + 0.7152f * channel(colour.getGreen()) +
           0.0722f * channel(colour.getBlue());
}

float contrast(juce::Colour a, juce::Colour b)
{
    const float la = luminance(a), lb = luminance(b);
    return (std::max(la, lb) + 0.05f) / (std::min(la, lb) + 0.05f);
}

float median(std::vector<float> values)
{
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

/** The middle saturation and lightness of a scheme's meaningful colours: its
 *  notes' middles and its accent. */
std::pair<float, float> toneOf(const Fields& fields)
{
    std::vector<float> saturation, lightness;
    for (auto argb : fields.centre)
    {
        saturation.push_back(c(argb).getSaturationHSL());
        lightness.push_back(c(argb).getLightness());
    }
    saturation.push_back(c(fields.accent).getSaturationHSL());
    lightness.push_back(c(fields.accent).getLightness());
    return {median(saturation), median(lightness)};
}

struct State
{
    Scheme scheme = Scheme::standard;
    Palette palette;
    std::vector<Rung> ladder;
    float saturationCap = 1.0f, lightnessShift = 0.0f;
    juce::uint32 generation = 0;
};

State& state();

juce::Colour greyIn(const State& s, juce::uint32 argb)
{
    const auto colour = c(argb);
    const float level = levelOf(colour);
    const auto& ladder = s.ladder;
    if (level <= ladder.front().level)
        return ladder.front().colour.withAlpha(colour.getAlpha());
    for (size_t i = 1; i < ladder.size(); ++i)
        if (level <= ladder[i].level)
        {
            const auto& below = ladder[i - 1];
            const auto& above = ladder[i];
            const float t = (level - below.level) / (above.level - below.level);
            return below.colour.interpolatedWith(above.colour, t).withAlpha(colour.getAlpha());
        }
    return ladder.back().colour.withAlpha(colour.getAlpha());
}

juce::Colour hueIn(const State& s, juce::uint32 argb)
{
    const auto colour = c(argb);
    return juce::Colour::fromHSL(colour.getHue(),
                                 std::min(colour.getSaturationHSL(), s.saturationCap),
                                 juce::jlimit(0.04f, 0.96f, colour.getLightness() + s.lightnessShift),
                                 colour.getFloatAlpha());
}

juce::Colour accentIn(const State& s, juce::uint32 argb)
{
    const auto colour = c(argb);
    const float h = colour.getHue();
    // The original purple and its kin (hue about 246 degrees); everything else is the orange's.
    const auto base = h > 0.62f && h < 0.78f ? c(0xFF7C6AFFu) : c(0xFFFF5600u);
    const auto into = s.palette.accent;
    float hue = into.getHue() + (h - base.getHue());
    hue -= std::floor(hue);
    const float saturation =
        juce::jlimit(0.0f, 1.0f, into.getSaturationHSL() * colour.getSaturationHSL() /
                                     std::max(0.01f, base.getSaturationHSL()));
    const float lightness =
        juce::jlimit(0.0f, 1.0f, into.getLightness() + (colour.getLightness() - base.getLightness()));
    return juce::Colour::fromHSL(hue, saturation, lightness, colour.getFloatAlpha());
}

void build(State& s, Scheme scheme)
{
    s.scheme = scheme;
    const auto& f = fieldsOf(scheme);
    auto& p = s.palette;
    p = Palette{};
    p.toolbar = c(f.toolbar);
    p.capsule = c(f.capsule);
    p.panel = c(f.panel);
    p.card = c(f.card);
    p.border = c(f.border);
    p.text = c(f.text);
    p.textMuted = c(f.textMuted);
    p.accent = c(f.accent);
    p.rowLight = c(f.rowLight);
    p.rowDark = c(f.rowDark);
    p.gridLine = c(f.gridLine);
    p.keyWhite = c(f.keyWhite);
    p.keyBlack = c(f.keyBlack);
    p.pitchCurve = c(f.pitchCurve);
    p.waveform = c(f.waveform);
    for (int i = 0; i < 4; ++i)
    {
        p.noteCentre[static_cast<size_t>(i)] = c(f.centre[i]);
        p.noteSide[static_cast<size_t>(i)] = c(f.side[i]);
    }
    p.light = f.light;

    if (scheme == Scheme::standard)
    {
        // Exactly what was drawn before there were schemes.
        p.keyInScale = c(0xFF1C1C1Bu);
        p.keyOutOfScale = c(0xFF151515u);
        p.waveInk = juce::Colours::white;
        p.waveAlpha = 0.05f;
        p.accompaniment = c(0xFFE6E6E6u);
        p.inkMax = juce::Colours::white;
        p.inkDark = juce::Colours::black;
        p.lightInk = juce::Colours::white;
        p.darkInk = juce::Colours::black;
        p.onDarkInk = juce::Colours::white;
        p.titleBar = c(0xFF232323u);
        for (int i = 0; i < appCount; ++i)
            p.app[static_cast<size_t>(i)] = c(kAppDefault[i]);
        s.ladder.clear();
        s.saturationCap = 1.0f;
        s.lightnessShift = 0.0f;
        return;
    }

    p.keyInScale = p.keyWhite;
    p.keyOutOfScale = p.keyBlack;
    if (f.light)
    {
        p.inkMax = p.text.interpolatedWith(juce::Colours::black, 0.4f);
        p.inkDark = p.toolbar.interpolatedWith(p.text, 0.35f);
        p.lightInk = p.text;
        p.darkInk = p.text;
        p.onDarkInk = p.card;
    }
    else
    {
        p.inkMax = juce::Colours::white;
        p.inkDark = p.toolbar.interpolatedWith(juce::Colours::black, 0.6f);
        p.lightInk = juce::Colours::white;
        p.darkInk = p.inkDark;
        p.onDarkInk = juce::Colours::white;
    }
    // The accompaniment's white was chosen to stand out most (the user,
    // 2026-12-05): of the scheme's own text and curve, the one that does.
    p.accompaniment = contrast(p.text, p.panel) >= contrast(p.pitchCurve, p.panel) ? p.text : p.pitchCurve;
    // The recording's shape behind the notes lifts the row by as much as the
    // default's white at 5 % does, in the scheme's waveform colour.
    {
        const float lift = 0.05f * (1.0f - levelOf(c(0xFF1C1C1Bu)) / 255.0f);
        const float apart = std::abs(levelOf(p.waveform) - levelOf(p.rowLight)) / 255.0f;
        p.waveInk = p.waveform;
        p.waveAlpha = juce::jlimit(0.04f, 0.3f, lift / std::max(0.01f, apart));
    }

    s.ladder = {{0.0f, p.inkDark},
                {levelOf(c(0xFF0D0B0Bu)), p.toolbar},
                {levelOf(c(0xFF1C1C1Cu)), p.panel},
                {levelOf(c(0xFF30302Eu)), p.card},
                {levelOf(c(0xFF3E3E3Eu)), p.border},
                {levelOf(c(0xFF9B9B9Bu)), p.textMuted},
                {levelOf(c(0xFFE6E6E6u)), p.text},
                {255.0f, p.inkMax}};
    const auto mine = toneOf(f);
    const auto theDefault = toneOf(kDefaultFields);
    s.saturationCap = mine.first;
    s.lightnessShift = mine.second - theDefault.second;

    p.titleBar = greyIn(s, 0xFF232323u);
    for (int i = 0; i < appCount; ++i)
    {
        const auto argb = kAppDefault[i];
        auto& out = p.app[static_cast<size_t>(i)];
        switch (kAppFollows[i])
        {
        case Follows::grey: out = greyIn(s, argb); break;
        case Follows::accent: out = accentIn(s, argb); break;
        case Follows::hue: out = hueIn(s, argb); break;
        case Follows::dark: out = p.darkInk.withAlpha(c(argb).getAlpha()); break;
        case Follows::kept: out = c(argb); break;
        case Follows::gridLine: out = p.gridLine; break;
        case Follows::pitchCurve: out = p.pitchCurve; break;
        }
    }
}

State& state()
{
    static State s = []
    {
        State made;
        build(made, Scheme::standard);
        return made;
    }();
    return s;
}

std::vector<Listener*>& listeners()
{
    static std::vector<Listener*> all;
    return all;
}

/** Colours put on components that follow the scheme (styleCanvasScrollBar). */
struct Kept
{
    juce::Component::SafePointer<juce::Component> component;
    std::type_index site;
    std::function<void(juce::Component&)> apply;
};

std::vector<Kept>& kept()
{
    static std::vector<Kept> all;
    return all;
}

struct Recoloured
{
    juce::Image original; // held, so its pixels' address is never another picture's
    juce::uint32 generation = 0;
    juce::Image picture;
};
} // namespace

Scheme schemeAt(int index)
{
    return index >= 0 && index < kSchemeCount ? static_cast<Scheme>(index) : Scheme::standard;
}

int indexOf(Scheme scheme) { return static_cast<int>(scheme); }

juce::String keyOf(Scheme scheme)
{
    switch (scheme)
    {
    case Scheme::aizome: return "aizome";
    case Scheme::moonHaze: return "moonhaze";
    case Scheme::fuji: return "fuji";
    case Scheme::harbor: return "harbor";
    case Scheme::mouseGrey: return "mouse";
    case Scheme::persimmon: return "persimmon";
    case Scheme::standard: break;
    }
    return "default";
}

Scheme schemeFromKey(const juce::String& key)
{
    for (int i = 0; i < kSchemeCount; ++i)
        if (keyOf(schemeAt(i)) == key.trim().toLowerCase())
            return schemeAt(i);
    return Scheme::standard;
}

juce::String nameKey(Scheme scheme) { return "theme." + keyOf(scheme); }

Scheme current() { return state().scheme; }
const Palette& palette() { return state().palette; }
juce::uint32 generation() { return state().generation; }

void setCurrent(Scheme scheme)
{
    auto& s = state();
    if (scheme == s.scheme)
        return;
    build(s, scheme);
    ++s.generation;

    auto& all = kept();
    all.erase(std::remove_if(all.begin(), all.end(), [](const Kept& k) { return k.component == nullptr; }),
              all.end());
    for (auto& k : all)
        k.apply(*k.component);

    const auto heard = listeners(); // a listener may come or go while hearing
    for (auto* listener : heard)
        if (std::find(listeners().begin(), listeners().end(), listener) != listeners().end())
            listener->colourSchemeChanged();

    if (juce::MessageManager::getInstanceWithoutCreating() != nullptr)
        for (int i = juce::Desktop::getInstance().getNumComponents(); --i >= 0;)
            if (auto* window = juce::Desktop::getInstance().getComponent(i))
                window->repaint();
}

void applyFromEnvironment()
{
    if (const char* key = std::getenv("PITCHNET_THEME"))
        setCurrent(schemeFromKey(juce::String::fromUTF8(key)));
}

juce::Colour grey(juce::uint32 argb)
{
    const auto& s = state();
    return s.scheme == Scheme::standard ? c(argb) : greyIn(s, argb);
}

juce::Colour hue(juce::uint32 argb)
{
    const auto& s = state();
    return s.scheme == Scheme::standard ? c(argb) : hueIn(s, argb);
}

juce::Colour accent(juce::uint32 argb)
{
    const auto& s = state();
    return s.scheme == Scheme::standard ? c(argb) : accentIn(s, argb);
}

juce::Colour track(juce::Colour colour)
{
    const auto& s = state();
    if (s.scheme == Scheme::standard)
        return colour;
    if ((colour.getARGB() & 0x00FFFFFFu) == 0x00E6E6E6u)
        return s.palette.accompaniment.withAlpha(colour.getAlpha());
    return hueIn(s, colour.getARGB());
}

juce::Colour shade(juce::uint32 argb)
{
    const auto& s = state();
    return s.scheme == Scheme::standard ? c(argb) : s.palette.darkInk.withAlpha(c(argb).getAlpha());
}

juce::Colour onShade(juce::uint32 argb)
{
    const auto& s = state();
    return s.scheme == Scheme::standard ? c(argb) : s.palette.onDarkInk.withAlpha(c(argb).getAlpha());
}

juce::Colour inkOn(juce::Colour fill, juce::uint32 defaultInk)
{
    const auto& s = state();
    if (s.scheme == Scheme::standard)
        return c(defaultInk);
    const auto& p = s.palette;
    const auto lightOne = p.light ? p.card : p.text;
    const auto darkOne = p.light ? p.text : p.toolbar;
    const auto opaque = fill.withAlpha(1.0f);
    return (contrast(lightOne, opaque) >= contrast(darkOne, opaque) ? lightOne : darkOne)
        .withAlpha(c(defaultInk).getAlpha());
}

juce::Image recolour(const juce::Image& asDrawn)
{
    const auto& s = state();
    if (s.scheme == Scheme::standard || !asDrawn.isValid())
        return asDrawn;
    auto made = asDrawn.createCopy().convertedToFormat(juce::Image::ARGB);
    juce::Image::BitmapData pixels(made, juce::Image::BitmapData::readWrite);
    for (int y = 0; y < pixels.height; ++y)
        for (int x = 0; x < pixels.width; ++x)
        {
            const auto was = pixels.getPixelColour(x, y);
            if (was.getAlpha() == 0)
                continue;
            const auto opaque = was.withAlpha(static_cast<juce::uint8>(255)).getARGB();
            // Greys climb the ladder; the orange (and its paler kin) is the accent.
            const auto now = was.getSaturation() < 0.2f ? greyIn(s, opaque) : accentIn(s, opaque);
            pixels.setPixelColour(x, y, now.withAlpha(was.getAlpha()));
        }
    return made;
}

juce::Image picture(const juce::Image& asDrawn)
{
    const auto& s = state();
    if (s.scheme == Scheme::standard || !asDrawn.isValid())
        return asDrawn;
    static std::map<const juce::ImagePixelData*, Recoloured> made;
    auto& entry = made[asDrawn.getPixelData().get()];
    if (entry.picture.isValid() && entry.generation == s.generation)
        return entry.picture;
    entry.original = asDrawn;
    entry.generation = s.generation;
    entry.picture = recolour(asDrawn);
    return entry.picture;
}

void keep(juce::Component& component, const std::type_info& site,
          std::function<void(juce::Component&)> apply)
{
    apply(component);
    auto& all = kept();
    const std::type_index place(site);
    const auto same = std::find_if(all.begin(), all.end(), [&](const Kept& k)
                                   { return k.component.getComponent() == &component && k.site == place; });
    if (same != all.end())
    {
        same->apply = std::move(apply); // its place in the order stays
        return;
    }
    all.erase(std::remove_if(all.begin(), all.end(), [](const Kept& k) { return k.component == nullptr; }),
              all.end());
    all.push_back({&component, place, std::move(apply)});
}

Listener::Listener() { listeners().push_back(this); }

Listener::~Listener()
{
    auto& all = listeners();
    all.erase(std::remove(all.begin(), all.end(), this), all.end());
}
} // namespace theme

void styleCanvasScrollBar(juce::ScrollBar& scrollBar)
{
    // Colours only - the default look and feel does the drawing, which is what
    // keeps this identical to the piano-roll bars. That renderer paints the
    // thumb and nothing else, so the gutter behind the bar is the host
    // component's job (see PianoRollComponent::paint, DraggablePanel::paint).
    theme::keep(scrollBar, [](juce::Component& bar)
                {
                    bar.setColour(juce::ScrollBar::thumbColourId, APP_COLOR_SCROLLBAR_THUMB);
                    bar.setColour(juce::ScrollBar::trackColourId, APP_COLOR_SCROLLBAR_TRACK);
                    bar.setColour(juce::ScrollBar::backgroundColourId, APP_COLOR_SCROLLBAR_TRACK);
                });
}
