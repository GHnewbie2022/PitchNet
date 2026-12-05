#pragma once

#include "../../JuceHeader.h"
#include "../Components/AppFont.h"
#include "../../Utils/UI/Theme.h"
#include "../../Utils/Localization.h"
#include "../../Models/Project.h"
#include "../Components/Motion.h"

#include <utility>
#include <vector>

/**
 * What the welcome screen and the wizard are drawn with (spec section 15):
 * the card they sit on, the pill buttons of a dialog, the cards a way is
 * chosen with, and the keys of the key check.
 */
namespace wizardui
{
// In the colour scheme in force (Theme.h).
inline juce::Colour kCard() { return theme::grey(0xFF232323u); }    // the dialog's own surface
inline juce::Colour kInset() { return theme::grey(0xFF151515u); }   // a well inside it
inline juce::Colour kRaised() { return theme::grey(0xFF2E2E2Eu); }  // something to press
inline juce::Colour kOutline() { return theme::grey(0xFF4A4A4Au); }
inline juce::Colour kChosen() { return theme::hue(0xFF6FB6FFu); }   // the key chosen, the way marked
/** Text, and quieter text. On a backdrop's frosted glass, which keeps its
 *  colours in every scheme (the user, 2026-12-05), they keep theirs too. */
inline juce::Colour kText(bool onGlass = false) { return onGlass ? juce::Colour(0xFFEFEFEFu) : theme::grey(0xFFEFEFEFu); }
inline juce::Colour kMuted(bool onGlass = false) { return onGlass ? juce::Colour(0xFF8891A6u) : APP_COLOR_TEXT_MUTED; }
inline constexpr float kCorner = 10.0f;
// A control on a frosted pane (the welcome screen over a backdrop): the
// white veiled over it under the mouse, and while it is held.
inline constexpr float kGlassOver = 0.10f;

/**
 * Held down, a control on a frosted pane lifts: 5 % larger, pulled toward
 * the pointer by up to 6 points; let go, it settles back (the user,
 * 2026-12-05: no change of colour, a change of shape that follows the
 * mouse). Each step eases toward where it is going (about 60 ms to most of
 * the way), from wherever it is, so it can be turned at any moment. The
 * control's transform carries it; its pane is cut where the control is
 * drawn (WelcomeBackdrop.h). With Reduce Motion on, it does not move.
 */
class PressLift
{
public:
    static constexpr float kScale = 1.05f, kPull = 0.06f, kMaxPull = 6.0f, kEaseMs = 60.0f;

    /** `lifted`: how much larger while held (a wide row less: 5 % of it is
     *  a jump past its panel). */
    explicit PressLift(juce::Component& owner, float lifted = kScale) : component(owner), liftedScale(lifted) {}

    /** Whether to keep still (the system's Reduce Motion; tests set it). */
    static std::function<bool()>& stillWanted() { return motion::stillWanted(); }

    void press(juce::Point<float> at)
    {
        if (stillWanted()())
            return;
        held = true;
        aim(at);
    }
    /** Moved while held: follows; dragged out of the control it settles
     *  back, as the button's own lit state goes out (the user, 2026-12-05:
     *  the light went, the lift stayed); back in, it lifts again. `at` is
     *  in the control's own points, its transform undone. */
    void drag(juce::Point<float> at)
    {
        if (!held)
            return;
        if (component.getLocalBounds().toFloat().contains(at))
        {
            aim(at);
            return;
        }
        targetScale = 1.0f;
        targetOffset = {};
        run();
    }
    void release()
    {
        held = false;
        targetScale = 1.0f;
        targetOffset = {};
        run();
    }

    /** Where it is going while held: the pull toward `at` (local points). */
    static juce::Point<float> pullToward(juce::Point<float> at, juce::Rectangle<float> local)
    {
        const auto pull = (at - local.getCentre()) * kPull;
        return {juce::jlimit(-kMaxPull, kMaxPull, pull.x), juce::jlimit(-kMaxPull, kMaxPull, pull.y)};
    }

    /** One step of `ms` (the screen's frames; tests). */
    void advance(double ms)
    {
        const float k = 1.0f - std::exp(-static_cast<float>(ms) / kEaseMs);
        scale += (targetScale - scale) * k;
        offset += (targetOffset - offset) * k;
        if (std::abs(targetScale - scale) < 0.0005f && offset.getDistanceFrom(targetOffset) < 0.02f)
        {
            scale = targetScale;
            offset = targetOffset;
            frames.reset(); // still: no more frames
        }
        apply();
    }

    float currentScale() const { return scale; }
    juce::Point<float> currentOffset() const { return offset; }
    bool moving() const { return frames != nullptr; }

private:
    void aim(juce::Point<float> at)
    {
        targetScale = liftedScale;
        targetOffset = pullToward(at, component.getLocalBounds().toFloat());
        run();
    }
    void run()
    {
        if (frames != nullptr)
            return;
        last = juce::Time::getMillisecondCounterHiRes();
        frames = std::make_unique<juce::VBlankAttachment>(&component, [this] {
            const double now = juce::Time::getMillisecondCounterHiRes();
            const double ms = juce::jlimit(0.0, 50.0, now - last);
            last = now;
            advance(ms);
        });
    }
    void apply()
    {
        auto* parent = component.getParentComponent();
        const auto before = component.getBoundsInParent();
        const auto centre = component.getBounds().toFloat().getCentre();
        component.setTransform(scale == 1.0f && offset.isOrigin()
                                   ? juce::AffineTransform()
                                   : juce::AffineTransform::translation(-centre.x, -centre.y)
                                         .scaled(scale)
                                         .translated(centre.x + offset.x, centre.y + offset.y));
        if (parent != nullptr) // its pane is the parent's to draw
            parent->repaint(before.getUnion(component.getBoundsInParent()).expanded(2));
    }

    juce::Component& component;
    const float liftedScale;
    std::unique_ptr<juce::VBlankAttachment> frames;
    double last = 0.0;
    bool held = false;
    float scale = 1.0f, targetScale = 1.0f;
    juce::Point<float> offset, targetOffset;
};

/** Where a control is drawn in its parent now, its transform included. */
inline juce::Rectangle<float> drawnBounds(const juce::Component& c)
{
    return c.getBounds().toFloat().transformedBy(c.getTransform());
}

inline const char* noteName(int root)
{
    static const char* names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    return names[(root % 12 + 12) % 12];
}

/** The modes on offer, as the toolbar's key menu lists them, and their names. */
inline const std::vector<std::pair<ScaleMode, const char*>>& modes()
{
    static const std::vector<std::pair<ScaleMode, const char*>> all = {
        {ScaleMode::Major, "scale.major"}, {ScaleMode::Minor, "scale.minor"},
        {ScaleMode::Blues, "scale.blues"}, {ScaleMode::Dorian, "scale.dorian"},
        {ScaleMode::HarmonicMinor, "scale.harmonic_minor"}, {ScaleMode::Locrian, "scale.locrian"},
        {ScaleMode::Lydian, "scale.lydian"}, {ScaleMode::MajorPentatonic, "scale.major_pentatonic"},
        {ScaleMode::MelodicMinor, "scale.melodic_minor"}, {ScaleMode::MinorPentatonic, "scale.minor_pentatonic"},
        {ScaleMode::Mixolydian, "scale.mixolydian"}, {ScaleMode::Phrygian, "scale.phrygian"},
        {ScaleMode::PhrygianDominant, "scale.phrygian_dominant"}, {ScaleMode::WholeTone, "scale.whole_tone"}};
    return all;
}
inline juce::String modeName(ScaleMode mode)
{
    for (const auto& item : modes())
        if (item.first == mode)
            return TR(item.second);
    return TR("scale.major");
}

/** "3:07" */
inline juce::String clock(double seconds)
{
    const int whole = juce::jmax(0, static_cast<int>(seconds));
    return juce::String(whole / 60) + ":" + juce::String(whole % 60).paddedLeft('0', 2);
}

/** The dim behind an overlay and the card on it. */
inline void paintCard(juce::Graphics& g, juce::Rectangle<int> whole, juce::Rectangle<int> card)
{
    g.setColour(APP_COLOR_OVERLAY_DIM);
    g.fillRect(whole);
    juce::DropShadow(APP_COLOR_OVERLAY_SHADOW, 24, {0, 8}).drawForRectangle(g, card);
    g.setColour(kCard());
    g.fillRoundedRectangle(card.toFloat(), kCorner);
}

/** A dialog's button: the one that goes on is lit. */
class PillButton : public juce::TextButton
{
public:
    explicit PillButton(bool goesOn = false) : primary(goesOn)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }
    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        auto colour = primary ? theme::hue(0xFF3F7FC4u) : theme::grey(0xFF5B5B5Bu);
        if (glass && !primary)
            colour = juce::Colours::transparentBlack; // the frosted pane under it is the screen's
        if (!isEnabled())
            colour = glass ? juce::Colour(0xFF3A3A3Au) : theme::grey(0xFF3A3A3Au);
        else if (glass && !primary && (down || over))
            colour = juce::Colours::white.withAlpha(kGlassOver);
        else if (down && !liftOnPress)
            colour = colour.darker(0.2f);
        else if (over || down) // one that lifts when held keeps its colour
            colour = colour.brighter(0.12f);
        g.setColour(colour);
        g.fillRoundedRectangle(getLocalBounds().toFloat(), static_cast<float>(getHeight()) * 0.5f);
        // On the lit one, what reads on its colour; on glass, as it was.
        g.setColour((primary && isEnabled() ? theme::inkOn(colour, 0xFFEFEFEFu) : kText(glass))
                        .withAlpha(isEnabled() ? 1.0f : 0.4f));
        g.setFont(AppFont::getFont(14.0f));
        g.drawFittedText(getButtonText(), getLocalBounds().reduced(10, 0), juce::Justification::centred, 1);
    }

    /** Over a backdrop: see-through (WelcomeBackdrop.h). */
    void setGlass(bool on)
    {
        glass = on;
        repaint();
    }
    PressLift& lift() { return lifting; }
    /** Held, it lifts (PressLift) and keeps its colour - the welcome
     *  screen's controls, whatever its backdrop (the user, 2026-12-05). */
    void setLiftOnPress(bool on) { liftOnPress = on; }

    void mouseDown(const juce::MouseEvent& e) override
    {
        juce::TextButton::mouseDown(e);
        if (liftOnPress && isEnabled())
            lifting.press(e.position);
    }
    void mouseDrag(const juce::MouseEvent& e) override
    {
        juce::TextButton::mouseDrag(e);
        lifting.drag(e.position);
    }
    void mouseUp(const juce::MouseEvent& e) override
    {
        lifting.release(); // before the click: it may take the screen away
        juce::TextButton::mouseUp(e);
    }

private:
    bool primary = false;
    bool glass = false;
    PressLift lifting{*this};
    bool liftOnPress = false;
};

/** A line of text to press: "Open a project…", a recent file. */
class LinkButton : public juce::TextButton
{
public:
    LinkButton() { setMouseCursor(juce::MouseCursor::PointingHandCursor); }
    void paintButton(juce::Graphics& g, bool over, bool) override
    {
        g.setColour((over ? kText(glass) : kMuted(glass)).withAlpha(isEnabled() ? 1.0f : 0.4f));
        g.setFont(AppFont::getFont(14.0f));
        g.drawText(getButtonText(), getLocalBounds(), justification, true);
    }
    /** Over a backdrop: on its glass (WelcomeBackdrop.h). */
    void setGlass(bool on)
    {
        glass = on;
        repaint();
    }
    juce::Justification justification = juce::Justification::centredLeft;
    bool glass = false;
};

/** A tick and its words, both pressed alike (the user, 2026-11-30: a tick
 *  in place of a switch, its words pressable too). Its title is its words. */
class TickBox : public juce::ToggleButton
{
public:
    TickBox()
    {
        setClickingTogglesState(true);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }
    static constexpr float kBox = 18.0f, kTextGap = 10.0f;
    static juce::Font font() { return AppFont::getFont(14.5f); }
    /** As wide as the tick and its words. */
    int idealWidth() const
    {
        return static_cast<int>(std::ceil(kBox + kTextGap + juce::GlyphArrangement::getStringWidth(font(), getTitle()))) + 4;
    }
    void paintButton(juce::Graphics& g, bool over, bool) override
    {
        const float alpha = isEnabled() ? 1.0f : 0.4f;
        const auto box = juce::Rectangle<float>(1.0f, (getHeight() - kBox) * 0.5f, kBox, kBox);
        if (getToggleState())
        {
            g.setColour(kChosen().withAlpha(alpha));
            g.fillRoundedRectangle(box, 4.0f);
            juce::Path tick;
            tick.startNewSubPath(box.getX() + kBox * 0.24f, box.getCentreY() + kBox * 0.02f);
            tick.lineTo(box.getX() + kBox * 0.43f, box.getY() + kBox * 0.72f);
            tick.lineTo(box.getX() + kBox * 0.78f, box.getY() + kBox * 0.30f);
            g.setColour(kCard().withAlpha(alpha));
            g.strokePath(tick, juce::PathStrokeType(2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        else
        {
            g.setColour((over ? kText() : kOutline().brighter(0.5f)).withAlpha(alpha));
            g.drawRoundedRectangle(box.reduced(0.75f), 4.0f, 1.5f);
        }
        g.setColour(kText().withAlpha(alpha));
        g.setFont(font());
        g.drawFittedText(getTitle(), getLocalBounds().withTrimmedLeft(static_cast<int>(kBox + kTextGap)),
                         juce::Justification::centredLeft, 1, 0.85f);
    }
};

/** A way to choose: its name, and a line or two of what it does (or its
 *  name alone, in the middle). One not
 *  on offer yet is drawn with a dashed edge and cannot be pressed. */
class ChoiceCard : public juce::Button
{
public:
    ChoiceCard() : juce::Button({}) { setMouseCursor(juce::MouseCursor::PointingHandCursor); }
    void setTexts(const juce::String& name, const juce::String& what)
    {
        title = name;
        detail = what;
        setTitle(name);
        repaint();
    }
    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced(1.0f);
        if (isEnabled() && glass)
        {
            // Over a backdrop the frosted pane under it is the screen's
            // (WelcomeBackdrop.h). Under the mouse and held: a veil of white
            // and a brighter hairline; held, it also lifts (PressLift).
            if (down || over)
            {
                g.setColour(juce::Colours::white.withAlpha(kGlassOver));
                g.fillRoundedRectangle(bounds, kCorner);
                g.setColour(juce::Colours::white.withAlpha(0.35f));
                g.drawRoundedRectangle(bounds, kCorner, 1.0f);
            }
        }
        else if (isEnabled())
        {
            g.setColour(down && !liftOnPress ? kRaised().darker(0.15f) : over || down ? kRaised().brighter(0.08f) : kRaised());
            g.fillRoundedRectangle(bounds, kCorner);
            g.setColour(over ? kChosen() : kOutline());
            g.drawRoundedRectangle(bounds, kCorner, over ? 1.5f : 1.0f);
        }
        else
        {
            juce::Path edge;
            edge.addRoundedRectangle(bounds, kCorner);
            const float dashes[] = {5.0f, 4.0f};
            juce::Path dashed;
            juce::PathStrokeType(1.0f).createDashedStroke(dashed, edge, dashes, 2);
            g.setColour(kOutline());
            g.fillPath(dashed);
        }
        auto text = getLocalBounds().reduced(16, 14);
        g.setColour(isEnabled() ? kText(glass) : kMuted(glass));
        g.setFont(AppFont::getBoldFont(16.0f));
        if (detail.isEmpty()) // a name alone, in the middle
        {
            g.drawText(title, text, juce::Justification::centred, true);
            return;
        }
        g.drawText(title, text.removeFromTop(24), juce::Justification::centredLeft, true);
        text.removeFromTop(4);
        g.setColour(kMuted(glass));
        g.setFont(AppFont::getFont(14.0f));
        g.drawFittedText(detail, text, juce::Justification::topLeft, 4, 0.9f);
    }

    /** Over a backdrop: see-through (WelcomeBackdrop.h). */
    void setGlass(bool on)
    {
        glass = on;
        repaint();
    }
    PressLift& lift() { return lifting; }
    /** Held, it lifts (PressLift) and keeps its colour - the welcome
     *  screen's controls, whatever its backdrop (the user, 2026-12-05). */
    void setLiftOnPress(bool on) { liftOnPress = on; }

    void mouseDown(const juce::MouseEvent& e) override
    {
        juce::Button::mouseDown(e);
        if (liftOnPress && isEnabled())
            lifting.press(e.position);
    }
    void mouseDrag(const juce::MouseEvent& e) override
    {
        juce::Button::mouseDrag(e);
        lifting.drag(e.position);
    }
    void mouseUp(const juce::MouseEvent& e) override
    {
        lifting.release(); // before the click: it may take the screen away
        juce::Button::mouseUp(e);
    }

private:
    juce::String title, detail;
    bool glass = false;
    PressLift lifting{*this};
    bool liftOnPress = false;
};

/** A key of the key check: pressed, it is heard and chosen. The one chosen
 *  is ringed; the one sounding is filled. */
class KeyButton : public juce::Button
{
public:
    explicit KeyButton(int rootToShow, bool large = false)
        : juce::Button(noteName(rootToShow)), root(rootToShow), big(large)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        setTitle(noteName(rootToShow));
    }
    int getRoot() const { return root; }
    void setRoot(int rootToShow)
    {
        root = rootToShow;
        setTitle(noteName(root));
        repaint();
    }
    void setChosen(bool isChosen)
    {
        if (chosen != isChosen)
        {
            chosen = isChosen;
            repaint();
        }
    }
    void setSounding(bool isSounding)
    {
        if (sounding != isSounding)
        {
            sounding = isSounding;
            repaint();
        }
    }
    bool isChosen() const { return chosen; }
    /** What is written on it, in place of the root's own name ("F Minor"). */
    void setText(const juce::String& text)
    {
        setTitle(text); // setRoot puts the root's own name there
        if (label != text)
        {
            label = text;
            repaint();
        }
    }
    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced(1.0f);
        const float corner = big ? 8.0f : 5.0f;
        auto fill = sounding ? kChosen().withAlpha(0.35f) : kRaised();
        if (down)
            fill = fill.darker(0.15f);
        else if (over)
            fill = fill.brighter(0.1f);
        g.setColour(fill);
        g.fillRoundedRectangle(bounds, corner);
        g.setColour(chosen ? kChosen() : kOutline());
        g.drawRoundedRectangle(bounds, corner, chosen ? 2.0f : 1.0f);
        g.setColour(kText());
        g.setFont(big ? AppFont::getBoldFont(17.0f) : AppFont::getFont(12.5f));
        g.drawFittedText(label.isNotEmpty() ? label : juce::String(noteName(root)),
                         getLocalBounds().reduced(6, 0), juce::Justification::centred, 1, 0.75f);
    }

private:
    int root = 0;
    juce::String label;
    bool big = false, chosen = false, sounding = false;
};
} // namespace wizardui
