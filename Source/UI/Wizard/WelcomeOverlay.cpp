#include "WelcomeOverlay.h"

#include <cmath>
#include <optional>

namespace
{
constexpr int kWidth = 620;
constexpr int kPad = 24;
constexpr int kTitleHeight = 30;
constexpr int kCardsHeight = 64;
constexpr int kGap = 12;
constexpr int kScaleChoiceWidth = 156, kScaleChoiceHeight = 24;
// The panel of recent files.
constexpr int kPanelPad = 12;
constexpr int kPanelHeadHeight = 30;
constexpr int kRowHeight = 46;
constexpr int kEmptyHeight = 44;
constexpr int kOpenWidth = 150, kClearWidth = 56;
constexpr int kKindWidth = 64, kWhenWidth = 92;
constexpr int kFooterHeight = 26; // "Background" and its samples, under the panel

constexpr juce::uint32 kKindColours[] = {0xFFE8A33Du,  // a project of several tracks
                                         0xFF6FB6FFu,  // a project
                                         0xFF8BD17Cu}; // a recording
} // namespace

// ---------------------------------------------------------------------------
// One recent file: the whole row is pressed.

class WelcomeOverlay::RecentRow final : public juce::Button
{
public:
    RecentRow(const juce::File& fileToShow, std::optional<juce::Time> opened)
        : juce::Button(fileToShow.getFileName()), file(fileToShow)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        setTooltip(file.getFullPathName());
        kind = kindOf(file);
        // When it was last opened; not known (opened before this was kept),
        // a project's last save - a recording's own date says nothing of
        // when it was last used, so none.
        if (opened)
            when = whenText(*opened, juce::Time::getCurrentTime());
        else if (kind != Kind::audio)
            when = whenText(file.getLastModificationTime(), juce::Time::getCurrentTime());
    }
    const juce::String& whenShown() const { return when; }

    /** Held, it lifts as the cards do (PressLift), whatever the backdrop,
     *  its colour that of the mouse over it (the user, 2026-12-05). */
    wizardui::PressLift& lift() { return lifting; }

    void mouseDown(const juce::MouseEvent& e) override
    {
        juce::Button::mouseDown(e);
        if (isEnabled())
        {
            toFront(false); // above its neighbours while it moves
            lifting.press(e.position);
        }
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

    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        auto area = getLocalBounds().toFloat().reduced(0.0f, 2.0f);
        // On a backdrop's glass its colours are as they were; on the plain card, the scheme's.
        const bool glass = welcomebackdrop::chosen() != nullptr;
        if (over || down)
        {
            g.setColour((glass ? juce::Colours::white : theme::light()).withAlpha(0.06f)); // held: as under the mouse, it lifts
            g.fillRoundedRectangle(area, 7.0f);
        }
        auto row = getLocalBounds().reduced(10, 0);
        // What it is: a coloured tag at the left.
        const auto argb = kKindColours[static_cast<int>(kind)];
        const auto colour = glass ? juce::Colour(argb) : theme::hue(argb);
        auto tag = row.removeFromLeft(kKindWidth).withSizeKeepingCentre(kKindWidth, 20).toFloat();
        g.setColour(colour.withAlpha(0.16f));
        g.fillRoundedRectangle(tag, 4.0f);
        g.setColour(colour);
        g.setFont(AppFont::getFont(11.5f));
        g.drawText(TR(kind == Kind::session ? "welcome.kind_session"
                      : kind == Kind::track ? "welcome.kind_track"
                                            : "welcome.kind_audio"),
                   tag, juce::Justification::centred, false);
        row.removeFromLeft(12);
        // When it changed, at the right.
        g.setColour(wizardui::kMuted(glass));
        g.setFont(AppFont::getFont(12.0f));
        g.drawText(when, row.removeFromRight(kWhenWidth), juce::Justification::centredRight, false);
        row.removeFromRight(8);
        // Its name, and the folder it is in under it.
        auto name = row.removeFromTop(row.getHeight() / 2 + 2).withTrimmedTop(4);
        g.setColour(over ? (glass ? juce::Colours::white : theme::palette().inkMax) : wizardui::kText(glass));
        g.setFont(AppFont::getBoldFont(14.0f));
        g.drawText(file.getFileNameWithoutExtension(), name, juce::Justification::bottomLeft, true);
        g.setColour(wizardui::kMuted(glass));
        g.setFont(AppFont::getFont(11.5f));
        g.drawText(folderText(row.getWidth()), row.withTrimmedBottom(4), juce::Justification::topLeft, false);
    }

    const juce::File file;

    static constexpr float kLift = 1.02f; // a wide row: 5 % would reach past the panel

private:
    wizardui::PressLift lifting{*this, kLift};
    // The folder, its end kept when it does not fit: "…/Sing/(Rei".
    juce::String folderText(int width) const
    {
        const auto font = AppFont::getFont(11.5f);
        auto path = file.getParentDirectory().getFullPathName();
        const auto home = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getFullPathName();
        if (path.startsWith(home))
            path = "~" + path.substring(home.length());
        if (juce::GlyphArrangement::getStringWidth(font, path) <= static_cast<float>(width))
            return path;
        auto parts = juce::StringArray::fromTokens(path, "/", "");
        juce::String shown;
        for (int i = parts.size() - 1; i >= 0; --i)
        {
            const auto next = parts[i] + (shown.isEmpty() ? juce::String() : "/" + shown);
            if (juce::GlyphArrangement::getStringWidth(font, juce::String::fromUTF8("\xe2\x80\xa6/") + next) >
                static_cast<float>(width))
                break;
            shown = next;
        }
        return juce::String::fromUTF8("\xe2\x80\xa6/") + shown;
    }

    Kind kind = Kind::audio;
    juce::String when;
};

WelcomeOverlay::~WelcomeOverlay() = default;

WelcomeOverlay::Kind WelcomeOverlay::kindOf(const juce::File& file)
{
    if (file.hasFileExtension("pitchnetproj"))
        return Kind::session;
    if (file.hasFileExtension("pitchnet"))
        return Kind::track;
    return Kind::audio;
}

juce::String WelcomeOverlay::whenText(juce::Time changed, juce::Time now)
{
    const auto dayOf = [](juce::Time t) { return t.getYear() * 400 + t.getDayOfYear(); };
    const auto time = changed.formatted("%H:%M");
    const int days = dayOf(now) - dayOf(changed);
    if (now.getYear() == changed.getYear() && days == 0)
        return TR("welcome.today").replace("{time}", time);
    if (now.getYear() == changed.getYear() && days == 1)
        return TR("welcome.yesterday").replace("{time}", time);
    if (now.getYear() == changed.getYear())
        return juce::String(changed.getMonth() + 1) + "/" + juce::String(changed.getDayOfMonth());
    return juce::String(changed.getYear()) + "/" + juce::String(changed.getMonth() + 1) + "/" +
           juce::String(changed.getDayOfMonth());
}

// ---------------------------------------------------------------------------

WelcomeOverlay::WelcomeOverlay()
{
    setWantsKeyboardFocus(true);
    freeModeCard.onClick = [this]
    {
        if (onFreeMode)
            onFreeMode();
    };
    guidedCard.onClick = [this]
    {
        if (onWizard)
            onWizard();
    };
    openFileButton.onClick = [this]
    {
        if (onOpenFile)
            onOpenFile();
    };
    addAndMakeVisible(freeModeCard);
    addAndMakeVisible(guidedCard);
    addAndMakeVisible(openFileButton);
    clearRecentButton.justification = juce::Justification::centredLeft;
    clearRecentButton.onClick = [this]
    {
        if (onClearRecent)
            onClearRecent();
    };
    addChildComponent(clearRecentButton);
    scaleChoice.onChosen = [this](int percent)
    {
        if (onUiScaleChanged)
            onUiScaleChanged(percent);
    };
    addAndMakeVisible(scaleChoice);
    backdropChoice.setChosen(welcomebackdrop::current());
    backdropChoice.nameOf = [](const juce::String& name)
    {
        if (name == "indigo") return juce::String("Indigo hour");
        if (name == "fuji") return juce::String("Fuji morning");
        if (name == "harbor") return juce::String("Harbor dawn");
        if (name == "lowtide") return juce::String("Low tide");
        return TR("welcome.backdrop_plain");
    };
    backdropChoice.onChosen = [this](const juce::String& name)
    {
        setBackdrop(name);
        if (onBackdropChanged)
            onBackdropChanged(name);
    };
    addAndMakeVisible(backdropChoice);
    // Held, the screen's controls lift, whatever the backdrop (the user,
    // 2026-12-05: the flat card had none of it).
    freeModeCard.setLiftOnPress(true);
    guidedCard.setLiftOnPress(true);
    openFileButton.setLiftOnPress(true);
    backdrop.onReady = [this] { repaint(); }; // a new backdrop worked out
    // A backdrop fading in or out: frames until it is done.
    backdrop.onFrameWanted = [this]
    {
        if (fadeFrames != nullptr)
            return;
        fadeLast = juce::Time::getMillisecondCounterHiRes();
        fadeFrames = std::make_unique<juce::VBlankAttachment>(this, [this] {
            const double now = juce::Time::getMillisecondCounterHiRes();
            backdrop.advanceFade(juce::jlimit(0.0, 50.0, now - fadeLast));
            fadeLast = now;
            repaint(card);
            if (!backdrop.fading())
                juce::MessageManager::callAsync([safe = juce::Component::SafePointer<WelcomeOverlay>(this)] {
                    if (safe != nullptr && !safe->backdrop.fading())
                        safe->fadeFrames.reset();
                });
        });
    };
    refreshLocalisedText();
}

void WelcomeOverlay::setBackdrop(const juce::String& name)
{
    welcomebackdrop::setCurrent(name);
    // Picked on the row itself, its ring is already sliding there: set again,
    // it would jump (the user, 2026-12-05: the slide never showed).
    if (backdropChoice.getChosen() != welcomebackdrop::current())
        backdropChoice.setChosen(welcomebackdrop::current());
    refreshLocalisedText(); // the glass on or off
    resized();               // the row's inset with it
}

void WelcomeOverlay::refreshLocalisedText()
{
    // Names alone: the lines of what each does said nothing the name does
    // not (the user, 2026-11-27).
    // Over a backdrop the cards, the picker and the button are see-through.
    {
        const bool glass = welcomebackdrop::chosen() != nullptr;
        freeModeCard.setGlass(glass);
        guidedCard.setGlass(glass);
        openFileButton.setGlass(glass);
        clearRecentButton.setGlass(glass);
        scaleChoice.setGlass(glass, glass); // the size in use in white
    }
    freeModeCard.setTexts(TR("welcome.free"), {});
    guidedCard.setTexts(TR("welcome.wizard"), {});
    openFileButton.setButtonText(TR("welcome.open_other"));
    clearRecentButton.setButtonText(TR("welcome.clear_recent"));
    repaint();
}

void WelcomeOverlay::setRecentFiles(const juce::StringArray& paths, const std::map<juce::String, juce::Time>& opened)
{
    for (auto& button : recentButtons)
        removeChildComponent(button.get());
    recentButtons.clear();
    recentFiles.clear();
    for (const auto& path : paths)
    {
        const juce::File file(path);
        if (!file.existsAsFile())
            continue;
        recentFiles.push_back(file);
        const auto known = opened.find(path);
        auto button = std::make_unique<RecentRow>(
            file, known != opened.end() ? std::optional<juce::Time>(known->second) : std::nullopt);
        button->onClick = [this, file]
        {
            if (onOpenRecent)
                onOpenRecent(file);
        };
        addAndMakeVisible(*button);
        recentButtons.push_back(std::move(button));
        if (static_cast<int>(recentButtons.size()) >= kMaxRecent)
            break;
    }
    clearRecentButton.setVisible(!recentButtons.empty());
    resized();
    repaint();
}

juce::Button& WelcomeOverlay::recentRow(int index)
{
    return *recentButtons[static_cast<size_t>(juce::jlimit(0, static_cast<int>(recentButtons.size()) - 1, index))];
}

wizardui::PressLift& WelcomeOverlay::recentLift(int index)
{
    return recentButtons[static_cast<size_t>(juce::jlimit(0, static_cast<int>(recentButtons.size()) - 1, index))]
        ->lift();
}

juce::String WelcomeOverlay::recentWhen(int index) const
{
    return index >= 0 && index < static_cast<int>(recentButtons.size())
               ? recentButtons[static_cast<size_t>(index)]->whenShown()
               : juce::String();
}

int WelcomeOverlay::cardHeight() const
{
    const int rows = recentButtons.empty() ? kEmptyHeight : kRowHeight * static_cast<int>(recentButtons.size());
    return kPad + kTitleHeight + kGap + kCardsHeight + kGap + 6 + kPanelPad + kPanelHeadHeight + 4 + rows +
           kPanelPad + kGap + kFooterHeight + kPad - 6;
}

juce::Rectangle<int> WelcomeOverlay::footerPill() const
{
    return footer.withWidth(backdropChoice.getRight() - footer.getX() + 10).expanded(0, 2);
}

int WelcomeOverlay::backdropLabelWidth() const
{
    return static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(AppFont::getFont(13.0f),
                                                                             TR("welcome.backdrop"))));
}

int WelcomeOverlay::headingWidth() const
{
    return static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(AppFont::getBoldFont(14.0f),
                                                                             TR("welcome.recent"))));
}

juce::Point<int> WelcomeOverlay::naturalCardSize() const { return {kWidth, cardHeight()}; }

void WelcomeOverlay::resized()
{
    card = getLocalBounds().withSizeKeepingCentre(juce::jmin(kWidth, getWidth() - 40), cardHeight());
    auto area = card.reduced(kPad);
    scaleChoice.setBounds(area.removeFromTop(kTitleHeight)
                              .removeFromRight(kScaleChoiceWidth)
                              .withSizeKeepingCentre(kScaleChoiceWidth, kScaleChoiceHeight));
    area.removeFromTop(kGap);
    auto cards = area.removeFromTop(kCardsHeight);
    const int each = (cards.getWidth() - kGap) / 2;
    freeModeCard.setBounds(cards.removeFromLeft(each));
    cards.removeFromLeft(kGap);
    guidedCard.setBounds(cards);
    area.removeFromTop(kGap + 6);

    // Under the panel: "Background" and its samples.
    footer = area.removeFromBottom(kFooterHeight);
    area.removeFromBottom(kGap - 6);
    // The row sits in a pill (of glass over a backdrop, flat on the plain
    // card), the label a little in: the samples stay put as the backdrop
    // changes (the user, 2026-12-05).
    const int inset = 12;
    backdropChoice.setBounds(footer.withTrimmedLeft(inset + backdropLabelWidth() + 10)
                                 .withWidth(backdropChoice.widthNeeded()));

    // The panel: its head ("Recent", then "Open another file…" and "Clear"
    // at the right), then a row a file.
    panel = area;
    auto inside = panel.reduced(kPanelPad);
    auto head = inside.removeFromTop(kPanelHeadHeight);
    openFileButton.setBounds(head.removeFromRight(kOpenWidth).withSizeKeepingCentre(kOpenWidth, 28));
    // "Clear" beside the heading it clears (the user, 2026-11-27).
    head.removeFromLeft(10 + headingWidth() + 10);
    clearRecentButton.setBounds(head.removeFromLeft(kClearWidth));
    inside.removeFromTop(4);
    for (auto& button : recentButtons)
        button->setBounds(inside.removeFromTop(kRowHeight));
}

void WelcomeOverlay::paint(juce::Graphics& g)
{
    wizardui::paintCard(g, getLocalBounds(), card);
    // The panes of frosted glass, where the cards, the picker, the button,
    // the panel and the row are drawn now (a held one lifts: PressLift).
    std::vector<welcomebackdrop::Pane> panes;
    panes.push_back({wizardui::drawnBounds(freeModeCard).reduced(1.0f), wizardui::kCorner, 0.32f});
    panes.push_back({wizardui::drawnBounds(guidedCard).reduced(1.0f), wizardui::kCorner, 0.32f});
    panes.push_back({panel.toFloat(), 8.0f, 0.5f});
    panes.push_back({scaleChoice.getBounds().toFloat(), 5.0f, 0.32f});
    const auto open = wizardui::drawnBounds(openFileButton);
    panes.push_back({open, open.getHeight() * 0.5f, 0.2f});
    // "Background" and its samples: a pill of glass, so they read on a light bottom.
    panes.push_back({footerPill().toFloat(), static_cast<float>(footer.getHeight()) * 0.5f + 2.0f, 0.35f});
    const bool backdropDrawn = backdrop.draw(g, card, wizardui::kCorner, panes);
    auto area = card.reduced(kPad);
    const bool dark = backdropDrawn && welcomebackdrop::darkText();
    g.setColour(dark ? juce::Colour(0xFF2B2F3Fu) : wizardui::kText(backdropDrawn));
    g.setFont(AppFont::getBoldFont(19.0f));
    auto titleRow = area.removeFromTop(kTitleHeight);
    {
        // "Interface size", right-aligned against the picker.
        auto label = titleRow.withTrimmedRight(kScaleChoiceWidth + 10);
        g.drawText(TR("welcome.title"), titleRow, juce::Justification::centredLeft, true);
        g.setColour(dark ? juce::Colour(0xFF5A5F70u) : wizardui::kMuted(backdropDrawn));
        g.setFont(AppFont::getFont(13.0f));
        g.drawText(TR("param.ui_scale"), label, juce::Justification::centredRight, true);
    }
    // "Background", before its samples (on its glass, in the text's colour).
    g.setColour(backdropDrawn ? wizardui::kText(true).withAlpha(0.85f) : APP_COLOR_TEXT_MUTED);
    g.setFont(AppFont::getFont(13.0f));
    if (!backdropDrawn)
    {
        // The same pill as over a backdrop, flat: a well of the card.
        const auto pill = footerPill().toFloat();
        g.setColour(wizardui::kInset());
        g.fillRoundedRectangle(pill, pill.getHeight() * 0.5f);
        g.setColour(wizardui::kOutline().withAlpha(0.5f));
        g.drawRoundedRectangle(pill.reduced(0.5f), pill.getHeight() * 0.5f, 0.75f);
    }
    g.setColour(backdropDrawn ? wizardui::kText(true).withAlpha(0.85f) : APP_COLOR_TEXT_MUTED);
    g.drawText(TR("welcome.backdrop"), footer.withTrimmedLeft(12), juce::Justification::centredLeft, true);

    // The panel of recent files: a well of its own, its head in the text's colour.
    // Over the backdrop the well is a pane of glass, drawn with it.
    if (!backdropDrawn)
    {
        g.setColour(wizardui::kInset());
        g.fillRoundedRectangle(panel.toFloat(), 8.0f);
        g.setColour(wizardui::kOutline().withAlpha(0.5f));
        g.drawRoundedRectangle(panel.toFloat().reduced(0.5f), 8.0f, 0.75f);
    }
    auto inside = panel.reduced(kPanelPad);
    auto head = inside.removeFromTop(kPanelHeadHeight);
    g.setColour(wizardui::kText(backdropDrawn));
    g.setFont(AppFont::getBoldFont(14.0f));
    g.drawText(TR("welcome.recent"), head.withTrimmedLeft(10), juce::Justification::centredLeft, true);
    inside.removeFromTop(4);
    if (recentButtons.empty())
    {
        g.setColour(wizardui::kMuted(backdropDrawn));
        g.setFont(AppFont::getFont(13.0f));
        g.drawText(TR("welcome.no_recent"), inside.removeFromTop(kEmptyHeight).withTrimmedLeft(10),
                   juce::Justification::centredLeft, true);
        return;
    }
    // A hairline between rows.
    g.setColour((backdropDrawn ? juce::Colours::white : theme::light()).withAlpha(0.05f));
    for (size_t i = 1; i < recentButtons.size(); ++i)
        g.fillRect(inside.getX() + 10, inside.getY() + static_cast<int>(i) * kRowHeight, inside.getWidth() - 20, 1);
}

bool WelcomeOverlay::keyPressed(const juce::KeyPress& key)
{
    // Escape is the free way: the screen goes, the empty project stays.
    if (key == juce::KeyPress::escapeKey)
    {
        if (onFreeMode)
            onFreeMode();
        return true;
    }
    return false;
}
