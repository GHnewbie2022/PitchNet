// The piano roll's view gliding to the selected notes or the whole length
// (Shift+S, Shift+F; motion.md section 3, ViewGlide.h).
#include "../PianoRollComponent.h"

ViewGlide::View PianoRollComponent::currentView() const
{
  const double width = std::max(1, getVisibleContentWidth());
  const double height = std::max(1, getVisibleContentHeight());
  return {{scrollX / pixelsPerSecond, width / pixelsPerSecond},
          {scrollY / pixelsPerSemitone, height / pixelsPerSemitone}};
}

PianoRollComponent::ViewPlace PianoRollComponent::viewPlace() const
{
  return {pixelsPerSecond, pixelsPerSemitone, scrollX, scrollY};
}

void PianoRollComponent::putView(const ViewPlace &place)
{
  pixelsPerSecond = place.pixelsPerSecond;
  coordMapper->setPixelsPerSecond(pixelsPerSecond);
  scrollX = place.scrollX;
  coordMapper->setScrollX(scrollX);
  pixelsPerSemitone = place.pixelsPerSemitone;
  coordMapper->setPixelsPerSemitone(pixelsPerSemitone);
  scrollY = place.scrollY;
  coordMapper->setScrollY(scrollY);
}

void PianoRollComponent::putView(const ViewGlide::View &view)
{
  const double width = std::max(1, getVisibleContentWidth());
  const double height = std::max(1, getVisibleContentHeight());
  ViewPlace place;
  place.pixelsPerSecond = static_cast<float>(width / view.time.size);
  place.pixelsPerSemitone = static_cast<float>(height / view.rows.size);
  place.scrollX = view.time.start * place.pixelsPerSecond;
  place.scrollY = view.rows.start * place.pixelsPerSemitone;
  // (Both ends are inside the limits; on the way it stays between them.)
  putView(place);
  scrollX = clampScrollX(scrollX);
  coordMapper->setScrollX(scrollX);
  const double totalHeight = (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
  scrollY = juce::jlimit(0.0, std::max(0.0, totalHeight - height), scrollY);
  coordMapper->setScrollY(scrollY);
}

void PianoRollComponent::viewMoved()
{
  updateScrollBars();
  updatePreviewButtonBounds();
  repaint();
  if (onZoomChanged)
    onZoomChanged(pixelsPerSecond);
}

template <typename Jump>
bool PianoRollComponent::glideBy(Jump jump)
{
  stopViewGlide();
  const auto from = currentView();
  const auto fromPlace = viewPlace();
  const bool moved = jump(); // where it goes: the jump itself, undone below
  const auto toPlace = viewPlace();
  const bool same = toPlace.pixelsPerSecond == fromPlace.pixelsPerSecond &&
                    toPlace.pixelsPerSemitone == fromPlace.pixelsPerSemitone &&
                    toPlace.scrollX == fromPlace.scrollX && toPlace.scrollY == fromPlace.scrollY;
  if (same)
    return moved;
  if (motion::stillWanted()())
  {
    // Reduce Motion: the old view laid over the new and faded off it.
    if (isShowing() && getWidth() > 0 && getHeight() > 0)
    {
      putView(fromPlace);
      zoomVeil = std::make_unique<FadeVeil>(*this);
      putView(toPlace);
      zoomVeil->setBounds(getLocalBounds());
      addAndMakeVisible(*zoomVeil);
      zoomVeil->onDone = [this] { zoomVeil.reset(); };
      zoomVeil->start();
    }
    return moved;
  }
  if (!isShowing() && !viewGlideWhenHidden)
    return moved;
  const auto to = currentView();
  viewGlideEnd = toPlace;
  putView(fromPlace);
  viewMoved();
  viewGlide.start(from, to);
  if (viewGlideFrames == nullptr)
  {
    viewGlideLastMs = juce::Time::getMillisecondCounterHiRes();
    viewGlideFrames = std::make_unique<juce::VBlankAttachment>(this, [this] {
      const double now = juce::Time::getMillisecondCounterHiRes();
      advanceViewGlide(static_cast<float>(juce::jlimit(0.0, 50.0, now - viewGlideLastMs)));
      viewGlideLastMs = now;
    });
  }
  return moved;
}

bool PianoRollComponent::glideToNotes()
{
  return glideBy([this] { return zoomToNotes(); });
}

void PianoRollComponent::glideToFullLength()
{
  glideBy([this] { zoomToFullLength(); return true; });
}

void PianoRollComponent::advanceViewGlide(float ms)
{
  if (!viewGlide.active)
    return;
  const auto view = viewGlide.advance(ms);
  if (viewGlide.active)
    putView(view);
  else
    putView(viewGlideEnd); // the end exactly (motion.md section 2 item 8)
  viewMoved();
  if (!viewGlide.active)
    // Off the frame's own call (it is the attachment's).
    juce::MessageManager::callAsync([safe = juce::Component::SafePointer<PianoRollComponent>(this)] {
      if (safe != nullptr && !safe->viewGlide.active)
        safe->viewGlideFrames.reset();
    });
}

void PianoRollComponent::stopViewGlide()
{
  viewGlide.active = false;
  viewGlideFrames.reset();
}
