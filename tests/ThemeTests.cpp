// The colour schemes (Utils/UI/Theme.h; editing-ui.md, "配色"): the default
// draws every colour as it is handed over; the others keep what a colour
// means (its hue), let what stood out most stand out most and keep text
// readable on what it is written on; colours put on a component follow a
// change of scheme; the choice comes back from config.json and survives the
// other window saving the file; the panel's picker names the scheme in force.
#include "../Source/Utils/UI/Theme.h"
#include "../Source/UI/Main/SettingsManager.h"
#include "../Source/UI/ParameterPanel.h"
#include "../Source/UI/SynthEngineColours.h"
#include "../Source/Utils/Localization.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace
{
using theme::Scheme;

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

/** How far apart two hues are, as a part of the circle (0 to 0.5). */
float hueApart(juce::Colour a, juce::Colour b)
{
    const float d = std::abs(a.getHue() - b.getHue());
    return std::min(d, 1.0f - d);
}

bool near(juce::Colour a, juce::Colour b, int by = 1)
{
    return std::abs(a.getRed() - b.getRed()) <= by && std::abs(a.getGreen() - b.getGreen()) <= by &&
           std::abs(a.getBlue() - b.getBlue()) <= by;
}

std::vector<Scheme> theOthers()
{
    std::vector<Scheme> all;
    for (int i = 1; i < theme::kSchemeCount; ++i)
        all.push_back(theme::schemeAt(i));
    return all;
}

// Colours that mean something, as the default draws them: an error's red,
// the warning yellow, the key flag's blue, R3's cyan, the stretch's pink,
// mute's orange, solo's yellow, the notes' blue.
const juce::uint32 kMeaningful[] = {0xFFE5484Du, 0xFFFFB626u, 0xFF6FB6FFu, 0xFF44D1DBu,
                                    0xFFF2A7A7u, 0xFFE8A33Du, 0xFFE9DC5Au, 0xFF8FC7FFu};

void theDefaultIsAsBefore()
{
    theme::setCurrent(Scheme::standard);
    CHECK(theme::isDefault());
    for (juce::uint32 argb : {0xFF0D0B0Bu, 0xFF232323u, 0x80E6E6E6u, 0xFFFF5600u, 0xFF6FB6FFu,
                              0x18000000u, 0xFFE5484Du, 0xFF7C6AFFu})
    {
        CHECK(theme::grey(argb).getARGB() == argb);
        CHECK(theme::hue(argb).getARGB() == argb);
        CHECK(theme::marker(argb).getARGB() == argb);
        CHECK(theme::accent(argb).getARGB() == argb);
        CHECK(theme::shade(argb).getARGB() == argb);
        CHECK(theme::onShade(argb).getARGB() == argb);
        CHECK(theme::track(juce::Colour(argb)).getARGB() == argb);
    }
    CHECK(theme::inkOn(juce::Colour(0xFF6FB6FFu), 0xFF101418u).getARGB() == 0xFF101418u);
    CHECK(theme::light() == juce::Colours::white && theme::dark() == juce::Colours::black);
    CHECK(theme::onDark() == juce::Colours::white);
    CHECK(APP_COLOR_BACKGROUND.getARGB() == 0xFF1C1C1Cu);
    CHECK(APP_COLOR_PRIMARY.getARGB() == 0xFF7C6AFFu);
    CHECK(APP_COLOR_OVERLAY_DIM.getARGB() == 0xC0000008u);
    CHECK(theme::palette().titleBar.getARGB() == 0xFF232323u);
    CHECK(theme::palette().waveInk == juce::Colours::white && theme::palette().waveAlpha == 0.05f);
    CHECK(!theme::palette().light);

    // A picture is drawn as it is: the same pixels, not a copy.
    juce::Image icon(juce::Image::ARGB, 2, 1, true);
    icon.setPixelAt(0, 0, juce::Colour(0xFFFF5600u));
    icon.setPixelAt(1, 0, juce::Colour(0xFF9A9A9Au));
    CHECK(theme::picture(icon).getPixelData() == icon.getPixelData());
    CHECK(theme::recolour(icon).getPixelData() == icon.getPixelData());
}

void theKeys()
{
    juce::StringArray keys;
    for (int i = 0; i < theme::kSchemeCount; ++i)
    {
        const auto scheme = theme::schemeAt(i);
        CHECK(theme::indexOf(scheme) == i);
        CHECK(theme::schemeFromKey(theme::keyOf(scheme)) == scheme);
        CHECK(theme::nameKey(scheme) == "theme." + theme::keyOf(scheme));
        keys.addIfNotAlreadyThere(theme::keyOf(scheme));
    }
    CHECK(keys.size() == theme::kSchemeCount);
    CHECK(theme::keyOf(Scheme::standard) == "default");
    // Anything else stored is the default; spaces and capitals are forgiven.
    CHECK(theme::schemeFromKey({}) == Scheme::standard);
    CHECK(theme::schemeFromKey("purple") == Scheme::standard);
    CHECK(theme::schemeFromKey(" Fuji ") == Scheme::fuji);
    CHECK(theme::schemeAt(-1) == Scheme::standard && theme::schemeAt(theme::kSchemeCount) == Scheme::standard);
    // Five (the user, 2026-12-05: 港曉 and 霧鼠 taken out, too little
    // contrast); one of them stored before reads as the default.
    CHECK(theme::kSchemeCount == 5);
    CHECK(theme::schemeFromKey("harbor") == Scheme::standard);
    CHECK(theme::schemeFromKey("mouse") == Scheme::standard);
}

void theNames()
{
    auto& languages = Localization::getInstance();
    const auto was = languages.getLanguage();
    // The user, 2026-12-05: no 暗, 中 or 亮 after the names.
    languages.setLanguage("zh-TW");
    const char* const zhTW[] = {"預設・科技風", "藍染", "月霞", "富士", "柿霞"};
    for (int i = 0; i < theme::kSchemeCount; ++i)
        CHECK(TR(theme::nameKey(theme::schemeAt(i))) == juce::String::fromUTF8(zhTW[i]));
    CHECK(TR("param.colour_scheme") == juce::String::fromUTF8("配色"));
    languages.setLanguage("ja");
    CHECK(TR("theme.default") == juce::String::fromUTF8("デフォルト・テック"));
    for (const char* code : {"en", "es", "pt", "ru", "ko", "zh", "ja", "zh-TW"})
    {
        languages.setLanguage(code);
        CHECK(TR("param.colour_scheme") != "param.colour_scheme");
        for (int i = 0; i < theme::kSchemeCount; ++i)
            CHECK(TR(theme::nameKey(theme::schemeAt(i))) != theme::nameKey(theme::schemeAt(i)));
    }
    languages.setLanguage("en");
    CHECK(TR("theme.persimmon") == "Persimmon haze");
    languages.setLanguage(was);
}

struct Ear : theme::Listener
{
    int heard = 0;
    void colourSchemeChanged() override { ++heard; }
};

void aChangeIsHeard()
{
    theme::setCurrent(Scheme::standard);
    const auto before = theme::generation();
    Ear ear;
    theme::setCurrent(Scheme::standard); // no change: nothing to hear
    CHECK(ear.heard == 0 && theme::generation() == before);
    theme::setCurrent(Scheme::fuji);
    CHECK(ear.heard == 1 && theme::generation() == before + 1 && theme::current() == Scheme::fuji);
    theme::setCurrent(Scheme::fuji);
    CHECK(ear.heard == 1);
    {
        Ear gone;
    }
    theme::setCurrent(Scheme::aizome); // one that went away is not called
    CHECK(ear.heard == 2);
    theme::setCurrent(Scheme::standard);
}

// Two places in the code that keep colours on the same component: a widget's
// own and what its owner puts over them.
void keepOwn(juce::Component& c, std::vector<int>& log)
{
    theme::keep(c, [&log](juce::Component& on)
                {
                    log.push_back(1);
                    on.setColour(juce::Label::textColourId, theme::grey(0xFFE6E6E6u));
                });
}

void keepOwners(juce::Component& c, std::vector<int>& log)
{
    theme::keep(c, [&log](juce::Component& on)
                {
                    log.push_back(2);
                    on.setColour(juce::Label::textColourId, theme::hue(0xFF6FB6FFu));
                });
}

void keptColoursFollow()
{
    theme::setCurrent(Scheme::standard);
    std::vector<int> log;
    juce::Label label;
    keepOwn(label, log);
    CHECK(label.findColour(juce::Label::textColourId).getARGB() == 0xFFE6E6E6u);
    keepOwners(label, log);
    CHECK(label.findColour(juce::Label::textColourId).getARGB() == 0xFF6FB6FFu);
    // The widget's own kept again (its colours set anew): it stays first, so
    // the owner's are still what shows after a change.
    keepOwn(label, log);
    log.clear();
    theme::setCurrent(Scheme::persimmon);
    CHECK((log == std::vector<int>{1, 2}));
    CHECK(label.findColour(juce::Label::textColourId) == theme::hue(0xFF6FB6FFu));

    // The same place keeping again replaces what it kept: applied once a change.
    int calls = 0;
    juce::Label other;
    for (int i = 1; i <= 2; ++i)
        theme::keep(other, [&calls, i](juce::Component&) { calls += i; });
    CHECK(calls == 3); // each applied when kept
    calls = 0;
    theme::setCurrent(Scheme::fuji);
    CHECK(calls == 2); // only the second, once

    // One that went away is forgotten.
    {
        juce::Label gone;
        theme::keep(gone, [](juce::Component& on) { on.setColour(juce::Label::textColourId, theme::light()); });
    }
    theme::setCurrent(Scheme::moonHaze);
    theme::setCurrent(Scheme::standard);
    CHECK(label.findColour(juce::Label::textColourId).getARGB() == 0xFF6FB6FFu);
}

void theGroundsAndGreys()
{
    for (auto scheme : theOthers())
    {
        theme::setCurrent(scheme);
        const auto& p = theme::palette();
        // The default's greys land on the scheme's own colours for those parts.
        CHECK(theme::grey(0xFF0D0B0Bu) == p.toolbar);
        CHECK(theme::grey(0xFF1C1C1Cu) == p.panel);
        CHECK(theme::grey(0xFF30302Eu) == p.card);
        CHECK(theme::grey(0xFF3E3E3Eu) == p.border);
        CHECK(theme::grey(0xFF9B9B9Bu) == p.textMuted);
        CHECK(theme::grey(0xFFE6E6E6u) == p.text);
        CHECK(theme::grey(0x80E6E6E6u).getAlpha() == 0x80);
        // The window and its title bar in the scheme too.
        CHECK(p.titleBar.getARGB() != 0xFF232323u);
        CHECK(APP_COLOR_BACKGROUND.getARGB() != 0xFF1C1C1Cu);
        // The macOS buttons stay the system's (the user, 2026-12-05).
        CHECK(APP_COLOR_TITLEBAR_CLOSE_MAC.getARGB() == 0xFFFF5F57u);
        CHECK(p.light == (scheme == Scheme::persimmon));
        // Notes by how in tune (the user, 2026-12-05: half the default's own
        // colours): the four told apart at a glance.
        const auto apart = [](juce::Colour a, juce::Colour b)
        {
            return std::abs(a.getRed() - b.getRed()) + std::abs(a.getGreen() - b.getGreen()) +
                   std::abs(a.getBlue() - b.getBlue());
        };
        for (size_t i = 0; i < 4; ++i)
        {
            for (size_t j = i + 1; j < 4; ++j)
                // The default's closest two are 95 apart; half and half, 86 to 108;
                // the scheme's own alone were 46 to 76 (too alike).
                CHECK(apart(p.noteCentre[i], p.noteCentre[j]) >= 80);
        }
    }
    theme::setCurrent(Scheme::standard);
}

void colourKeepsItsMeaning()
{
    for (auto scheme : theOthers())
    {
        theme::setCurrent(scheme);
        for (auto argb : kMeaningful)
        {
            const juce::Colour was(argb);
            const auto now = theme::hue(argb);
            CHECK(hueApart(was, now) < 0.01f);
            CHECK(now.getAlpha() == was.getAlpha());
            CHECK(now.getSaturationHSL() <= was.getSaturationHSL() + 0.01f); // quieter, never louder
            // A track's colour as hue() makes it.
            CHECK(theme::track(was) == now);
        }
        // The default's orange and purple are the scheme's accent.
        CHECK(near(theme::accent(0xFFFF5600u), theme::palette().accent));
        CHECK(near(theme::accent(0xFF7C6AFFu), theme::palette().accent));
        CHECK(near(APP_COLOR_PRIMARY, theme::palette().accent));
    }
    theme::setCurrent(Scheme::standard);
}

// 2026-12-05 (the user: the fry green went a dull dark green in 藍染): the
// markers on the roll - fry kept, R3's outline - are the default's colour
// and hue()'s, half each. In 藍染 the green is #6AA42A where hue() alone
// gave #567634; its hue kept, brighter and more saturated than hue()'s.
void markersStandOut()
{
    theme::setCurrent(Scheme::aizome);
    const auto green = synthEngineColour::keptFry();
    CHECK(std::abs(green.getRed() - 0x6A) <= 1 && std::abs(green.getGreen() - 0xA4) <= 1 &&
          std::abs(green.getBlue() - 0x2A) <= 1);
    for (auto scheme : theOthers())
    {
        theme::setCurrent(scheme);
        for (juce::uint32 argb : {0xFF7ED321u, 0xFFFFD60Au})
        {
            const juce::Colour was(argb);
            const auto quiet = theme::hue(argb), marked = theme::marker(argb);
            CHECK(near(marked, was.interpolatedWith(quiet, 0.5f)));
            CHECK(hueApart(was, marked) < 0.01f);
            CHECK(marked.getSaturationHSL() > quiet.getSaturationHSL());
        }
        CHECK(synthEngineColour::keptFry() == theme::marker(0xFF7ED321u));
        CHECK(synthEngineColour::of(Note::SynthEngine::RubberBand) == theme::marker(0xFFFFD60Au));
    }
    // A dark edge around them in the light scheme alone, standing out from
    // its rows (the yellow alone was 1.9 : 1 there).
    for (auto scheme : theOthers())
    {
        theme::setCurrent(scheme);
        const auto edge = theme::markerEdge();
        CHECK(edge.has_value() == theme::palette().light);
        if (edge.has_value())
        {
            const auto onRow = theme::palette().rowLight.overlaidWith(*edge);
            CHECK(contrast(onRow, theme::palette().rowLight) >= 3.0);
            CHECK(contrast(synthEngineColour::of(Note::SynthEngine::RubberBand),
                           theme::palette().rowLight) < 3.0); // why it is there
        }
    }
    theme::setCurrent(Scheme::standard);
    CHECK(!theme::markerEdge().has_value());
    CHECK(synthEngineColour::keptFry().getARGB() == 0xFF7ED321u);
    CHECK(synthEngineColour::of(Note::SynthEngine::RubberBand).getARGB() == 0xFFFFD60Au);
}

void theAccompanimentStandsOut()
{
    theme::setCurrent(Scheme::standard);
    CHECK(theme::track(juce::Colour(0xFFE6E6E6u)).getARGB() == 0xFFE6E6E6u);
    for (auto scheme : theOthers())
    {
        theme::setCurrent(scheme);
        const auto& p = theme::palette();
        const auto drawn = theme::track(juce::Colour(0xFFE6E6E6u));
        CHECK(drawn == p.accompaniment);
        // Of the scheme's own text and curve, whichever stands out more on its ground.
        CHECK(contrast(drawn, p.panel) >= contrast(p.text, p.panel) - 0.001f);
        CHECK(contrast(drawn, p.panel) >= contrast(p.pitchCurve, p.panel) - 0.001f);
        CHECK(theme::track(juce::Colour(0x80E6E6E6u)).getAlpha() == 0x80);
    }
    theme::setCurrent(Scheme::standard);
}

void textReads()
{
    for (auto scheme : theOthers())
    {
        theme::setCurrent(scheme);
        const auto& p = theme::palette();
        CHECK(contrast(p.text, p.panel) >= 4.5f);
        CHECK(contrast(APP_COLOR_TEXT_PRIMARY, APP_COLOR_BACKGROUND) >= 4.5f);
        // A dark label and what is written on it (the lane's name, a tag).
        CHECK(contrast(theme::shade(0xFF000000u), theme::onShade(0xFFFFFFFFu)) >= 4.5f);
        // Text on lit fills: the key flag, M / S / ♪, a track's colour, the accent.
        for (auto fill : {theme::hue(0xFF6FB6FFu), theme::hue(0xFFE8A33Du), theme::hue(0xFFE9DC5Au),
                          theme::hue(0xFF8FC7FFu), theme::track(juce::Colour(0xFFE6E6E6u)), p.accent})
            CHECK(contrast(theme::inkOn(fill, 0xFF101418u), fill) >= 3.0f);
        // Overlays that lighten or darken the ground in the default do it in
        // the scheme too, the light one included: seen against the ground.
        CHECK(contrast(theme::light(), p.panel) >= 3.0f);
        if (p.light)
            CHECK(luminance(theme::dark()) < luminance(p.panel));
    }
    theme::setCurrent(Scheme::standard);
}

void picturesFollow()
{
    juce::Image icon(juce::Image::ARGB, 3, 1, true);
    icon.setPixelAt(0, 0, juce::Colour(0xFFFF5600u)); // the orange
    icon.setPixelAt(1, 0, juce::Colour(0xFF9A9A9Au)); // a grey
    // (2, 0) left clear
    theme::setCurrent(Scheme::fuji);
    const auto drawn = theme::picture(icon);
    CHECK(drawn.getPixelData() != icon.getPixelData());
    CHECK(near(drawn.getPixelAt(0, 0), theme::palette().accent));
    CHECK(near(drawn.getPixelAt(1, 0), theme::grey(0xFF9A9A9Au)));
    CHECK(drawn.getPixelAt(2, 0).getAlpha() == 0);
    // Kept while the scheme lasts; made again after a change.
    CHECK(theme::picture(icon).getPixelData() == drawn.getPixelData());
    CHECK(theme::recolour(icon).getPixelData() != theme::recolour(icon).getPixelData());
    theme::setCurrent(Scheme::aizome);
    CHECK(theme::picture(icon).getPixelData() != drawn.getPixelData());
    theme::setCurrent(Scheme::standard);
    CHECK(theme::picture(icon).getPixelData() == icon.getPixelData());
}

// What config.json gets (SettingsManager::saveConfig): the scheme chosen in
// this window, else the one the file holds (the standalone and the plug-in
// each read the file once and save all of it; the other may have chosen one
// since). The user's own file is never written here.
void theSetting()
{
    const auto file = [](const char* json) { return juce::JSON::parse(juce::String(json)); };
    // Nothing chosen here: the file's choice stays.
    CHECK(SettingsManager::schemeToSave(false, "fuji", file(R"({"colourScheme":"persimmon"})")) == "persimmon");
    // Chosen here: this one.
    CHECK(SettingsManager::schemeToSave(true, "aizome", file(R"({"colourScheme":"persimmon"})")) == "aizome");
    // No file yet, or none in it: this one's (the default when nothing was chosen).
    CHECK(SettingsManager::schemeToSave(false, "default", juce::var()) == "default");
    CHECK(SettingsManager::schemeToSave(false, "fuji", file(R"({"uiScalePercent":150})")) == "fuji");

    SettingsManager settings; // reads the user's file; nothing is saved
    const auto stored = settings.getColourScheme();
    settings.setColourScheme("fuji");
    CHECK(settings.getColourScheme() == "fuji");
    settings.followColourScheme("aizome"); // another window of this process chose
    CHECK(settings.getColourScheme() == "aizome");
    juce::ignoreUnused(stored);
}

void inThePanel()
{
    auto& languages = Localization::getInstance();
    const auto was = languages.getLanguage();
    languages.setLanguage("zh-TW");
    theme::setCurrent(Scheme::fuji);
    {
        ParameterPanel panel;
        panel.setSize(250, panel.getPreferredHeight());
        auto& picker = panel.colourSchemeControl();
        CHECK(picker.isVisible() && picker.getWidth() > 0 && picker.getBottom() <= panel.getHeight());
        CHECK(picker.getButtonText() == TR("theme.fuji")); // the one in force when made
        // Chosen elsewhere (another window): it follows.
        theme::setCurrent(Scheme::aizome);
        CHECK(picker.getButtonText() == TR("theme.aizome"));
        panel.setColourScheme(Scheme::standard);
        CHECK(picker.getButtonText() == TR("theme.default"));
    }
    theme::setCurrent(Scheme::standard);
    languages.setLanguage(was);
}
} // namespace

int main()
{
    {
        juce::ScopedJuceInitialiser_GUI juce;
        theDefaultIsAsBefore();
        theKeys();
        theNames();
        aChangeIsHeard();
        keptColoursFollow();
        theGroundsAndGreys();
        colourKeepsItsMeaning();
        markersStandOut();
        theAccompanimentStandsOut();
        textReads();
        picturesFollow();
        theSetting();
        inThePanel();
    }
    std::printf("ThemeTests: all passed\n");
    return 0;
}
