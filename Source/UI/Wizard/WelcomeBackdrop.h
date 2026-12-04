#pragma once

#include "../../JuceHeader.h"

#include <cmath>
#include <functional>
#include <memory>
#include <cstdint>
#include <vector>

/**
 * The welcome card's backdrop (the user, 2026-12-05): the flat card by
 * default, or one of four gradients - Indigo hour, Fuji morning (turned
 * over), Harbor dawn, Low tide (turned over) - after the textured
 * gradients Damir Sokolovsky shared to be used freely, all five stops of
 * each, the dark end at the top under the white title, with film grain or
 * Fuji's contour bands. Chosen on the welcome screen itself (BackdropChoice)
 * and kept in config.json ("welcomeBackdrop"); over a gradient the cards,
 * the panel, the picker, the button and the row are panes of frosted glass (Pane, Cache).
 *
 * Drawn once into an image at the card's size and the display's scale and
 * kept (Cache): the welcome screen is repainted as the mouse moves over its
 * rows, and grain or glass computed at each paint would cost what the
 * piano roll's drawing was made cheap to avoid.
 *
 * PITCHNET_WELCOME_BACKDROP, when set, overrides the choice (screenshots).
 */
namespace welcomebackdrop
{
struct Stop
{
    float at;
    juce::uint32 argb;
};

struct Look
{
    juce::String name;
    std::vector<Stop> stops; // top-left to bottom-right
    float grain = 0.0f;      // the grain's reach, in lightness (0..1)
    float hatch = 0.0f;      // diagonal lines this many points apart (0: none)
    int bands = 0;           // wavy contour bands, top to bottom (0: none)
    bool vertical = false;   // top to bottom (else top-left to bottom-right)
    bool darkText = false;   // light at the top: the title in dark letters
};

inline const std::vector<Look>& looks()
{
    static const std::vector<Look> all = {
        // Indigo hour, all five stops, dark at the top as it was made.
        {"indigo", {{0.00f, 0xFF23284Fu}, {0.25f, 0xFF403D6Eu}, {0.50f, 0xFF826897u}, {0.75f, 0xFFDBA29Eu}, {1.00f, 0xFFF4C99Eu}}, 0.035f, 0.0f, 0, true, false},
        // Fuji morning, all five stops, turned over (blue at the top), with
        // its contour bands, each a shade darker than the one above.
        {"fuji", {{0.00f, 0xFF3E5079u}, {0.25f, 0xFF7989A7u}, {0.50f, 0xFFC0B7BEu}, {0.75f, 0xFFECC8B8u}, {1.00f, 0xFFF4EAE2u}}, 0.015f, 0.0f, 7, true, false},
        // Harbor dawn, all five stops.
        {"harbor", {{0.00f, 0xFF0F1A30u}, {0.25f, 0xFF263953u}, {0.50f, 0xFF62687Cu}, {0.75f, 0xFFB28887u}, {1.00f, 0xFFD9AB9Eu}}, 0.035f, 0.0f, 0, true, false},
        // Low tide, all five stops, turned over: dark at the top.
        {"lowtide", {{0.00f, 0xFF0A1A24u}, {0.25f, 0xFF173C4Au}, {0.50f, 0xFF3E767Eu}, {0.75f, 0xFF86B1ACu}, {1.00f, 0xFFC8D5C7u}}, 0.035f, 0.0f, 0, true, false},
    };
    return all;
}

/** What can be chosen, in the order shown: the flat card first. */
inline const juce::StringArray& choices()
{
    static const juce::StringArray all{"plain", "indigo", "fuji", "harbor", "lowtide"};
    return all;
}

/** A saved or asked name as one of choices(); anything else is the flat card. */
inline juce::String known(const juce::String& name)
{
    return choices().contains(name) ? name : juce::String("plain");
}

/** The look of `name`; nullptr for the flat card. */
inline const Look* lookOf(const juce::String& name)
{
    for (const auto& look : looks())
        if (look.name == name)
            return &look;
    return nullptr;
}

/** The choice in use (message thread); until set, the environment's (for
 *  screenshots), else the flat card. */
inline juce::String& current()
{
    static juce::String name = known(juce::SystemStats::getEnvironmentVariable("PITCHNET_WELCOME_BACKDROP", "plain"));
    return name;
}
inline void setCurrent(const juce::String& name) { current() = known(name); }

/** The look in use: the environment's, if set, else the choice. */
inline const Look* chosen()
{
    const auto asked = juce::SystemStats::getEnvironmentVariable("PITCHNET_WELCOME_BACKDROP", {});
    return lookOf(asked.isNotEmpty() ? asked : current());
}

/** Whether the title goes in dark letters over the look chosen. */
inline bool darkText()
{
    const auto* look = chosen();
    return look != nullptr && look->darkText;
}

/** `look` over `width` by `height` points at `scale` pixels a point. */
inline juce::Image render(const Look& look, int width, int height, float scale)
{
    const int w = juce::jmax(1, juce::roundToInt(static_cast<float>(width) * scale));
    const int h = juce::jmax(1, juce::roundToInt(static_cast<float>(height) * scale));
    juce::Image image(juce::Image::ARGB, w, h, true);
    {
        juce::Graphics g(image);
        juce::ColourGradient gradient(juce::Colour(look.stops.front().argb), 0.0f, 0.0f,
                                      juce::Colour(look.stops.back().argb),
                                      look.vertical ? 0.0f : static_cast<float>(w), static_cast<float>(h), false);
        for (size_t i = 1; i + 1 < look.stops.size(); ++i)
            gradient.addColour(look.stops[i].at, juce::Colour(look.stops[i].argb));
        g.setGradientFill(gradient);
        g.fillAll();
    }
    if (look.hatch > 0.0f)
    {
        // Thin light lines at 45 degrees, faint enough for text over them.
        juce::Graphics g(image);
        g.setColour(juce::Colours::white.withAlpha(0.05f));
        const float step = look.hatch * scale;
        for (float x = -static_cast<float>(h); x < static_cast<float>(w); x += step)
            g.drawLine(x, static_cast<float>(h), x + static_cast<float>(h), 0.0f, juce::jmax(1.0f, scale));
    }
    if (look.bands > 0)
    {
        // Wavy hills, a fixed shape: below each line a band a shade darker,
        // the line itself a faint light edge.
        juce::Graphics g(image);
        const float fw = static_cast<float>(w), fh = static_cast<float>(h);
        for (int band = 1; band <= look.bands; ++band)
        {
            const float base = fh * static_cast<float>(band) / static_cast<float>(look.bands + 1);
            const float lift = fh * 0.035f;
            juce::Path edge;
            for (int i = 0; i <= 64; ++i)
            {
                const float x = fw * static_cast<float>(i) / 64.0f;
                const float u = x / fw * juce::MathConstants<float>::twoPi;
                const float y = base + lift * (std::sin(u * 1.3f + static_cast<float>(band) * 1.7f) +
                                               0.5f * std::sin(u * 2.9f + static_cast<float>(band) * 0.6f));
                if (i == 0)
                    edge.startNewSubPath(x, y);
                else
                    edge.lineTo(x, y);
            }
            juce::Path below(edge);
            below.lineTo(fw, fh);
            below.lineTo(0.0f, fh);
            below.closeSubPath();
            g.setColour(juce::Colours::black.withAlpha(0.035f));
            g.fillPath(below);
            g.setColour(juce::Colours::white.withAlpha(0.10f));
            g.strokePath(edge, juce::PathStrokeType(juce::jmax(1.0f, scale)));
        }
    }
    if (look.grain > 0.0f)
    {
        // A fixed pattern: each pixel lighter or darker by up to `grain`
        // (straight into the pixels: this is most of the backdrop's time).
        juce::Image::BitmapData pixels(image, juce::Image::BitmapData::readWrite);
        std::uint32_t state = 0x9E3779B9u;
        const float reach = look.grain * 255.0f;
        for (int y = 0; y < h; ++y)
        {
            auto* p = reinterpret_cast<juce::PixelARGB*>(pixels.getLinePointer(y));
            for (int x = 0; x < w; ++x, ++p)
            {
                state ^= state << 13;
                state ^= state >> 17;
                state ^= state << 5;
                const int shift = static_cast<int>((static_cast<float>(state & 0xFFFFu) / 65535.0f * 2.0f - 1.0f) * reach);
                const auto move = [shift](juce::uint8 v) { return static_cast<juce::uint8>(juce::jlimit(0, 255, v + shift)); };
                p->setARGB(255, move(p->getRed()), move(p->getGreen()), move(p->getBlue()));
            }
        }
    }
    return image;
}

/** A pane of frosted glass on the backdrop (the user, 2026-12-05: flat,
 *  as a site's frosted buttons - no depth, no light from above): where, in
 *  the screen's points (a control's bounds as it is drawn now, scaled or
 *  moved while it is held), its corner, and how much darker than what is
 *  behind it (so the white text on it reads). */
struct Pane
{
    juce::Rectangle<float> bounds;
    float corner = 10.0f;
    float darken = 0.3f;
};

/** What is behind the panes, blurred, at one pixel a point (a blur hides
 *  what finer pixels would add, and this is a sixteenth of the work at
 *  four pixels a point): three box blurs each way, close to a Gaussian.
 *  Red, green and blue, a row after a row, `width` by `height`. */
struct Blur
{
    int width = 0, height = 0;
    float step = 1.0f; // source pixels a blur pixel
    std::vector<float> rgb;

    /** At (x, y) in source pixels, between the four nearest. */
    void at(float x, float y, float& r, float& g, float& b) const
    {
        const float fx = juce::jlimit(0.0f, static_cast<float>(width - 1), x / step - 0.5f);
        const float fy = juce::jlimit(0.0f, static_cast<float>(height - 1), y / step - 0.5f);
        const int x0 = static_cast<int>(fx), y0 = static_cast<int>(fy);
        const int x1 = juce::jmin(x0 + 1, width - 1), y1 = juce::jmin(y0 + 1, height - 1);
        const float ax = fx - static_cast<float>(x0), ay = fy - static_cast<float>(y0);
        const auto c = [this](int px, int py, int k) { return rgb[static_cast<size_t>((py * width + px) * 3 + k)]; };
        float out[3];
        for (int k = 0; k < 3; ++k)
            out[k] = (c(x0, y0, k) * (1 - ax) + c(x1, y0, k) * ax) * (1 - ay) +
                     (c(x0, y1, k) * (1 - ax) + c(x1, y1, k) * ax) * ay;
        r = out[0];
        g = out[1];
        b = out[2];
    }
};

inline Blur blurred(const juce::Image& source, float scale, int radiusPoints)
{
    Blur blur;
    const int step = juce::jmax(1, juce::roundToInt(scale));
    blur.step = static_cast<float>(step);
    blur.width = juce::jmax(1, source.getWidth() / step);
    blur.height = juce::jmax(1, source.getHeight() / step);
    const int w = blur.width, h = blur.height;
    blur.rgb.assign(static_cast<size_t>(w * h * 3), 0.0f);
    {
        // Each blur pixel the mean of its step by step source pixels.
        const juce::Image::BitmapData in(source, juce::Image::BitmapData::readOnly);
        const float each = 1.0f / (255.0f * static_cast<float>(step * step));
        for (int y = 0; y < h; ++y)
            for (int sy = 0; sy < step; ++sy)
            {
                const auto* p = reinterpret_cast<const juce::PixelARGB*>(in.getLinePointer(y * step + sy));
                for (int x = 0; x < w; ++x)
                {
                    float* o = blur.rgb.data() + (y * w + x) * 3;
                    for (int sx = 0; sx < step; ++sx)
                    {
                        const auto& q = p[x * step + sx];
                        o[0] += q.getRed() * each;
                        o[1] += q.getGreen() * each;
                        o[2] += q.getBlue() * each;
                    }
                }
            }
    }
    const int radius = juce::jmax(1, radiusPoints);
    std::vector<float> line(static_cast<size_t>(juce::jmax(w, h)));
    const auto pass = [&](int channel, int count, int stride, int lines, int lineStride) {
        for (int l = 0; l < lines; ++l)
        {
            float* base = blur.rgb.data() + l * lineStride * 3 + channel;
            const auto v = [&](int i) { return base[juce::jlimit(0, count - 1, i) * stride * 3]; };
            float sum = 0.0f;
            for (int k = -radius; k <= radius; ++k)
                sum += v(k);
            for (int i = 0; i < count; ++i)
            {
                line[static_cast<size_t>(i)] = sum / static_cast<float>(2 * radius + 1);
                sum += v(i + radius + 1) - v(i - radius);
            }
            for (int i = 0; i < count; ++i)
                base[i * stride * 3] = line[static_cast<size_t>(i)];
        }
    };
    for (int channel = 0; channel < 3; ++channel)
        for (int repeat = 0; repeat < 3; ++repeat)
        {
            pass(channel, w, 1, h, w); // along rows
            pass(channel, h, w, w, 1); // along columns
        }
    return blur;
}

/** The whole card frosted: blurred (at one pixel a point), a little more
 *  colour; the panes are cut out of it where they are at each paint. */
inline juce::Image frosted(const juce::Image& backdrop, float scale)
{
    const auto blur = blurred(backdrop, scale, 9);
    juce::Image small(juce::Image::ARGB, blur.width, blur.height, false);
    {
        juce::Image::BitmapData to(small, juce::Image::BitmapData::writeOnly);
        for (int y = 0; y < blur.height; ++y)
        {
            auto* p = reinterpret_cast<juce::PixelARGB*>(to.getLinePointer(y));
            for (int x = 0; x < blur.width; ++x, ++p)
            {
                const float* c = blur.rgb.data() + (y * blur.width + x) * 3;
                const float grey = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
                const auto byte = [grey](float v) {
                    return static_cast<juce::uint8>(juce::jlimit(0.0f, 255.0f, (grey + (v - grey) * 1.2f) * 255.0f + 0.5f));
                };
                p->setARGB(255, byte(c[0]), byte(c[1]), byte(c[2]));
            }
        }
    }
    // Back to the backdrop's size: smooth enough, it is a blur.
    juce::Image out(juce::Image::ARGB, backdrop.getWidth(), backdrop.getHeight(), false);
    juce::Graphics g(out);
    g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
    g.drawImage(small, out.getBounds().toFloat());
    return out;
}

/** A small round sample of `look` (the picker's), or the flat card's grey. */
inline void paintSwatch(juce::Graphics& g, juce::Rectangle<float> area, const Look* look)
{
    if (look == nullptr)
    {
        g.setColour(juce::Colour(0xFF232323u));
        g.fillEllipse(area);
        return;
    }
    juce::ColourGradient gradient(juce::Colour(look->stops.front().argb), area.getCentreX(), area.getY(),
                                  juce::Colour(look->stops.back().argb), area.getCentreX(), area.getBottom(), false);
    for (size_t i = 1; i + 1 < look->stops.size(); ++i)
        gradient.addColour(look->stops[i].at, juce::Colour(look->stops[i].argb));
    g.setGradientFill(gradient);
    g.fillEllipse(area);
}

/** The backdrop and its frosted copy, kept for the look, size and scale
 * last drawn at; the panes are cut out of the frosted copy at each paint,
 * where the controls are then.
 *
 * A change of look is worked out on a thread of its own (the user,
 * 2026-12-05: switching lagged), the pictures there were shown until the
 * new ones are ready, then `onReady` asks for a paint. With nothing to show
 * yet (the screen's first paint) they are worked out at once. */
class Cache
{
public:
    std::function<void()> onReady; // message thread: repaint

    ~Cache() { state->owner = nullptr; }

    /** Draws the backdrop into `area` with its corners rounded, and the
     *  panes on it; false with none chosen (the caller fills the flat card). */
    bool draw(juce::Graphics& g, juce::Rectangle<int> area, float corner, const std::vector<Pane>& panes = {})
    {
        const auto* look = chosen();
        if (look == nullptr || area.isEmpty())
            return false;
        Key key{look, {area.getWidth(), area.getHeight()}, g.getInternalContext().getPhysicalPixelScaleFactor()};
        Pictures shown;
        {
            const juce::ScopedLock lock(state->lock);
            if (!(state->readyKey == key) && !(state->pendingKey == key))
            {
                if (state->ready.backdrop.isNull())
                {
                    // Nothing to show meanwhile: now.
                    state->ready = make(key);
                    state->readyKey = key;
                }
                else
                {
                    state->pendingKey = key;
                    const int generation = ++state->generation;
                    auto shared = state;
                    juce::Thread::launch([shared, key, generation] {
                        auto made = make(key);
                        {
                            const juce::ScopedLock again(shared->lock);
                            if (generation != shared->generation)
                                return; // asked for another since
                            shared->ready = made;
                            shared->readyKey = key;
                            shared->pendingKey = {};
                        }
                        juce::MessageManager::callAsync([shared] {
                            if (shared->owner != nullptr && shared->owner->onReady)
                                shared->owner->onReady();
                        });
                    });
                }
            }
            shown = state->ready;
        }
        const auto whole = area.toFloat();
        juce::Graphics::ScopedSaveState save(g);
        juce::Path rounded;
        rounded.addRoundedRectangle(whole, corner);
        g.reduceClipRegion(rounded);
        g.drawImage(shown.backdrop, whole);
        for (const auto& pane : panes)
        {
            juce::Path shape;
            shape.addRoundedRectangle(pane.bounds, pane.corner);
            {
                juce::Graphics::ScopedSaveState inPane(g);
                g.reduceClipRegion(shape);
                g.drawImage(shown.frost, whole);
                g.setColour(juce::Colours::black.withAlpha(pane.darken));
                g.fillRect(pane.bounds);
            }
            // A faint hairline all round.
            g.setColour(juce::Colours::white.withAlpha(0.14f));
            g.drawRoundedRectangle(pane.bounds.reduced(0.5f), pane.corner, 1.0f);
        }
        return true;
    }

    /** Whether a change is still being worked out (tests). */
    bool busy() const
    {
        const juce::ScopedLock lock(state->lock);
        return state->pendingKey.look != nullptr;
    }

private:
    struct Key
    {
        const Look* look = nullptr;
        juce::Point<int> size;
        float scale = 0.0f;
        bool operator==(const Key& other) const
        {
            return look == other.look && size == other.size && scale == other.scale;
        }
    };
    struct Pictures
    {
        juce::Image backdrop, frost;
    };
    struct State
    {
        juce::CriticalSection lock;
        Pictures ready;
        Key readyKey, pendingKey;
        int generation = 0;
        Cache* owner = nullptr;
    };

    static Pictures make(const Key& key)
    {
        Pictures made;
        made.backdrop = render(*key.look, key.size.x, key.size.y, key.scale);
        made.frost = frosted(made.backdrop, key.scale);
        return made;
    }

    std::shared_ptr<State> state = [this] {
        auto made = std::make_shared<State>();
        made->owner = this;
        return made;
    }();
};

/** The row of round samples the backdrop is chosen with: the flat card,
 *  then the gradients; the one in use ringed. Its tooltip names the one
 *  under the mouse (`nameOf`). */
class Choice : public juce::Component, public juce::SettableTooltipClient
{
public:
    static constexpr int kSwatch = 18, kGap = 8;

    std::function<void(const juce::String&)> onChosen;
    std::function<juce::String(const juce::String&)> nameOf;

    Choice() { setMouseCursor(juce::MouseCursor::PointingHandCursor); }
    int widthNeeded() const { return choices().size() * (kSwatch + kGap) - kGap + 4; }
    void setChosen(const juce::String& name)
    {
        chosenName = known(name);
        repaint();
    }
    juce::String getChosen() const { return chosenName; }

    juce::Rectangle<float> swatchBounds(int index) const
    {
        return {2.0f + static_cast<float>(index * (kSwatch + kGap)),
                (static_cast<float>(getHeight()) - kSwatch) * 0.5f, static_cast<float>(kSwatch),
                static_cast<float>(kSwatch)};
    }
    int indexAt(juce::Point<float> at) const
    {
        for (int i = 0; i < choices().size(); ++i)
            if (swatchBounds(i).expanded(kGap * 0.5f, 4.0f).contains(at))
                return i;
        return -1;
    }

    void paint(juce::Graphics& g) override
    {
        for (int i = 0; i < choices().size(); ++i)
        {
            const auto area = swatchBounds(i);
            paintSwatch(g, area, lookOf(choices()[i]));
            const bool on = choices()[i] == chosenName;
            g.setColour(juce::Colours::white.withAlpha(on ? 0.95f : i == hovered ? 0.6f : 0.28f));
            g.drawEllipse(on ? area.expanded(2.5f) : area.reduced(0.5f), on ? 1.5f : 1.0f);
        }
    }
    void mouseMove(const juce::MouseEvent& e) override { hover(indexAt(e.position)); }
    void mouseExit(const juce::MouseEvent&) override { hover(-1); }
    void mouseUp(const juce::MouseEvent& e) override { choose(indexAt(e.position)); }

    /** The sample at `index` pressed: chosen and told, unless it already was. */
    void choose(int index)
    {
        if (index < 0 || index >= choices().size() || choices()[index] == chosenName)
            return;
        setChosen(choices()[index]);
        if (onChosen)
            onChosen(chosenName);
    }

private:
    void hover(int index)
    {
        if (index == hovered)
            return;
        hovered = index;
        setTooltip(index >= 0 && nameOf ? nameOf(choices()[index]) : juce::String());
        repaint();
    }
    juce::String chosenName{"plain"};
    int hovered = -1;
};
} // namespace welcomebackdrop
