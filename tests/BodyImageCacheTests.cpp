// 2026-12-03 (the user, scrolling a song of four leads by hand with the
// whole song in view: under 60 frames a second; sampled, the main thread
// waited for macOS's background drawing 28 % of the time, and half of that
// drawing was reading the note bodies' images, each made anew at every
// paint): a note body's image is drawn from the one kept at an earlier paint
// when its pixels are the very same (BodyImageCache.h). The cache's own
// rules, and the real PianoRollComponent on a 4-minute song: every picture
// the one drawn without the cache - scrolling, zoomed in, the notes
// recoloured, hovered, edited, and a playhead's strip.
#include "../Source/Audio/BreathSibilanceAnalysis.h"
#include "../Source/UI/PianoRoll/BodyImageCache.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/UI/Theme.h"
#include "TestAssert.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

namespace
{
// An image as a body is filled: of the system's own kind, by JUCE's renderer.
juce::Image filled(int width, int height, juce::Colour colour)
{
  auto image = bodyimage::newImage(width, height);
  juce::LowLevelGraphicsSoftwareRenderer renderer(image);
  juce::Graphics g(renderer);
  g.fillAll(colour);
  return image;
}

bool sameObject(const juce::Image &a, const juce::Image &b)
{
  return a.getPixelData() == b.getPixelData();
}

void theVerySameIsDrawnFromTheOneKept()
{
  bodyimage::Cache cache;
  const juce::Rectangle<int> area(100, 40, 30, 20);
  const auto red = filled(60, 40, juce::Colours::red);
  CHECK(bodyimage::ofTheSystemsKind(red));
  // A new image is clear, whatever was in its memory before.
  for (int i = 0; i < 40; ++i)
    (void)filled(60, 40, juce::Colours::red);
  for (int i = 0; i < 8; ++i)
  {
    const auto empty = bodyimage::newImage(60, 40);
    for (int y = 0; y < 40; ++y)
      for (int x = 0; x < 60; ++x)
        CHECK(empty.getPixelAt(x, y).getARGB() == 0u);
  }
  CHECK(red.getPixelAt(0, 0) == juce::Colours::red && red.getPixelAt(59, 39) == juce::Colours::red);

  // The first paint a place is seen in: drawn as filled, and that one kept
  // (the image itself, nothing copied).
  cache.beginPaint();
  CHECK(sameObject(cache.imageToDraw(red, area), red));
  auto work = cache.takeWork();
  CHECK(work.fresh == 1 && work.reused == 0 && work.software == 0);
  CHECK(cache.keptBytes() == 60u * 40u * 4u && cache.keptPlaces() == 1);

  // From then on the kept one itself, as long as the body is the very same.
  for (int i = 0; i < 3; ++i)
  {
    cache.beginPaint();
    const auto redAgain = filled(60, 40, juce::Colours::red);
    CHECK(!sameObject(redAgain, red));
    CHECK(sameObject(cache.imageToDraw(redAgain, area), red));
  }
  work = cache.takeWork();
  CHECK(work.reused == 3 && work.fresh == 0);
  CHECK(cache.keptBytes() == 60u * 40u * 4u);

  // One pixel different (the last one): drawn as filled, the kept one let go.
  auto nearlyRed = filled(60, 40, juce::Colours::red);
  nearlyRed.setPixelAt(59, 39, juce::Colour(0xfffe0000u));
  cache.beginPaint();
  CHECK(sameObject(cache.imageToDraw(nearlyRed, area), nearlyRed));
  work = cache.takeWork();
  CHECK(work.fresh == 1 && work.reused == 0);
  CHECK(cache.keptBytes() == 60u * 40u * 4u);
  // And that one from the paint after.
  cache.beginPaint();
  auto nearlyRedAgain = filled(60, 40, juce::Colours::red);
  nearlyRedAgain.setPixelAt(59, 39, juce::Colour(0xfffe0000u));
  CHECK(sameObject(cache.imageToDraw(nearlyRedAgain, area), nearlyRed));
  // The red one is another picture again.
  cache.beginPaint();
  CHECK(sameObject(cache.imageToDraw(red, area), red));
  work = cache.takeWork();
  CHECK(work.reused == 1 && work.fresh == 1);
  // What it did in all (the frame monitor takes the difference over a
  // paint): not reset by takeWork. 3 drawn as filled, 60 x 40 pixels each.
  CHECK(cache.workInAll().fresh == 3 && cache.workInAll().reused == 4);
  CHECK(cache.workInAll().freshPixels == 3.0 * 60.0 * 40.0);

  // A picture that is another at every paint in one place (a zoom): each
  // drawn as filled, one kept.
  bodyimage::Cache changing;
  for (int i = 0; i < 6; ++i)
  {
    const auto shade = filled(60, 40, juce::Colour(0xff000000u + static_cast<juce::uint32>(i)));
    changing.beginPaint();
    CHECK(sameObject(changing.imageToDraw(shade, area), shade));
  }
  work = changing.takeWork();
  CHECK(work.fresh == 6 && work.reused == 0);
  CHECK(changing.keptBytes() == 60u * 40u * 4u && changing.keptPlaces() == 1);

  // Two pictures in one place in one paint (a hovered body over its plain
  // one): each drawn as filled, at every paint.
  bodyimage::Cache twice;
  const auto blue = filled(60, 40, juce::Colours::blue);
  for (int i = 0; i < 2; ++i)
  {
    twice.beginPaint();
    CHECK(sameObject(twice.imageToDraw(red, area), red));
    CHECK(sameObject(twice.imageToDraw(blue, area), blue));
  }
  work = twice.takeWork();
  CHECK(work.fresh == 4 && work.reused == 0);

  // Another place - elsewhere, or another size on screen - is another body.
  bodyimage::Cache places;
  const juce::Rectangle<int> below(100, 70, 30, 20);
  const auto large = filled(120, 80, juce::Colours::red);
  places.beginPaint();
  (void)places.imageToDraw(red, area);
  CHECK(sameObject(places.imageToDraw(filled(60, 40, juce::Colours::red), below), red) == false);
  CHECK(sameObject(places.imageToDraw(large, area), large));
  work = places.takeWork();
  CHECK(work.fresh == 3 && work.reused == 0 && places.keptPlaces() == 3);
  places.beginPaint();
  CHECK(sameObject(places.imageToDraw(filled(60, 40, juce::Colours::red), area), red));
  CHECK(sameObject(places.imageToDraw(filled(120, 80, juce::Colours::red), area), large));
  CHECK(sameObject(places.imageToDraw(blue, below), blue)); // red was there
  work = places.takeWork();
  CHECK(work.reused == 2 && work.fresh == 1);

  // An image of JUCE's own kind is drawn and kept all the same, and counted:
  // the system takes it for a new picture at every paint.
  bodyimage::Cache foreign;
  juce::Image plain(juce::Image::ARGB, 8, 8, true, juce::SoftwareImageType());
  CHECK(!bodyimage::ofTheSystemsKind(plain));
  foreign.beginPaint();
  CHECK(sameObject(foreign.imageToDraw(plain, area), plain));
  work = foreign.takeWork();
  CHECK(work.fresh == 1 && work.software == 1);

  // A paint at another zoom than the one before: every body is another
  // picture. What was kept goes, nothing is kept, each is drawn as filled.
  bodyimage::Cache zooming;
  zooming.beginPaint();
  CHECK(zooming.keeping());
  (void)zooming.imageToDraw(red, area);
  (void)zooming.imageToDraw(blue, below);
  CHECK(zooming.keptPlaces() == 2);
  (void)zooming.takeWork();
  for (int i = 0; i < 3; ++i)
  {
    zooming.beginPaint(false);
    CHECK(!zooming.keeping());
    CHECK(zooming.keptPlaces() == 0 && zooming.keptBytes() == 0);
    const auto redAgain = filled(60, 40, juce::Colours::red);
    CHECK(sameObject(zooming.imageToDraw(redAgain, area), redAgain));
    CHECK(zooming.keptPlaces() == 0);
  }
  work = zooming.takeWork();
  CHECK(work.fresh == 0 && work.reused == 0);
  CHECK(work.wasted == 3); // these three were of the system's own kind, for nothing
  zooming.beginPaint(false);
  CHECK(sameObject(zooming.imageToDraw(plain, area), plain)); // as the roll fills them then
  work = zooming.takeWork();
  CHECK(work.wasted == 0 && work.software == 0);
  // The zoom over: kept again from the first paint at the zoom it stays at.
  zooming.beginPaint();
  CHECK(zooming.keeping());
  CHECK(sameObject(zooming.imageToDraw(red, area), red));
  zooming.beginPaint();
  CHECK(sameObject(zooming.imageToDraw(filled(60, 40, juce::Colours::red), area), red));
  work = zooming.takeWork();
  CHECK(work.fresh == 1 && work.reused == 1);
  // In all, the bodies of the paints that kept none are counted as the new
  // pictures they are: 2 before the zoom, 3 + 1 during it, 1 after.
  CHECK(zooming.workInAll().fresh == 7 && zooming.workInAll().reused == 1 &&
        zooming.workInAll().wasted == 3);

  // Off: every body as filled.
  bodyimage::enabled() = false;
  CHECK(!cache.keeping());
  cache.beginPaint();
  CHECK(sameObject(cache.imageToDraw(nearlyRed, area), nearlyRed));
  work = cache.takeWork();
  CHECK(work.fresh == 0 && work.reused == 0);
  bodyimage::enabled() = true;

  // Too many places (a strip that moves at every paint leaves one each
  // time): those the last two paints did not draw are forgotten.
  bodyimage::Cache many;
  const auto dot = filled(2, 2, juce::Colours::white);
  many.beginPaint();
  for (int i = 0; i <= static_cast<int>(bodyimage::Cache::maxPlaces); ++i)
    (void)many.imageToDraw(dot, {i, 0, 1, 1});
  CHECK(many.keptPlaces() == bodyimage::Cache::maxPlaces + 1);
  many.beginPaint();
  (void)many.imageToDraw(dot, {5, 0, 1, 1});
  CHECK(many.keptPlaces() == bodyimage::Cache::maxPlaces + 1);
  many.beginPaint();
  CHECK(many.keptPlaces() == 1 && many.keptBytes() == 2u * 2u * 4u);
  CHECK(bodyimage::Cache::maxPlaces >= 4096); // a long song's notes, all in view
  CHECK(sameObject(many.imageToDraw(filled(2, 2, juce::Colours::white), {5, 0, 1, 1}), dot));
  work = many.takeWork();
  CHECK(work.reused == 2);
}

constexpr int kFrames = 20685; // 240 s

// A note a second, each a tone swelling and fading; every sixth has a
// sibilant in it (hatched in the body's image).
void fillSong(Project &project)
{
  auto &audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.melSpectrogram.resize(kFrames);
  audio.f0.assign(kFrames, 0.0f);
  audio.voicedMask.assign(kFrames, false);
  audio.breathSibilance.assign(kFrames, breathsibilance::None);
  audio.warpMap.setLength(static_cast<double>(kFrames));
  audio.waveform.setSize(1, kFrames * HOP_SIZE);
  audio.waveform.clear();
  auto *samples = audio.waveform.getWritePointer(0);
  std::mt19937 random(11);
  int index = 0;
  for (int start = 100; start + 45 < kFrames; start += 60, ++index)
  {
    const float midi = 55.0f + static_cast<float>(random() % 14) +
                       0.01f * static_cast<float>(random() % 50);
    project.addNote(Note(start, start + 45, midi));
    for (int frame = start; frame < start + 45; ++frame)
    {
      audio.f0[static_cast<size_t>(frame)] =
          midiToFreq(midi + 0.4f * std::sin(static_cast<float>(frame) * 0.4f));
      audio.voicedMask[static_cast<size_t>(frame)] = true;
    }
    if (index % 6 == 0)
      for (int frame = start + 30; frame < start + 40; ++frame)
        audio.breathSibilance[static_cast<size_t>(frame)] = breathsibilance::Sibilance;
    const int from = start * HOP_SIZE;
    const int to = (start + 45) * HOP_SIZE;
    const float hz = midiToFreq(midi);
    const float level = 0.2f + 0.7f * static_cast<float>(random() % 100) / 100.0f;
    for (int s = from; s < to; ++s)
    {
      const float shape = std::sin(3.14159265f * static_cast<float>(s - from) /
                                   static_cast<float>(to - from));
      samples[s] = level * shape *
                   std::sin(6.2831853f * hz * static_cast<float>(s) / static_cast<float>(SAMPLE_RATE));
    }
  }
  audio.rawF0 = audio.f0;
  audio.denseF0 = audio.f0;
  audio.originalWaveform = audio.waveform;
}

struct Fixture
{
  Project project;
  PitchUndoManager history;
  PianoRollComponent roll;

  Fixture()
  {
    fillSong(project);
    roll.setSize(1400, 700);
    roll.setProject(&project);
    roll.setUndoManager(&history);
    roll.setTrackViewMode(false);
    roll.setEditMode(EditMode::Select);
    roll.centerOnPitchRange(53.0f, 71.0f);
  }
};

int differentPixels(const juce::Image &a, const juce::Image &b)
{
  CHECK(a.getWidth() == b.getWidth() && a.getHeight() == b.getHeight());
  int different = 0;
  for (int y = 0; y < a.getHeight(); ++y)
    for (int x = 0; x < a.getWidth(); ++x)
      if (a.getPixelAt(x, y) != b.getPixelAt(x, y))
        ++different;
  return different;
}

// The picture of `area` with the bodies kept, then without (every body drawn
// from the image filled at that paint, as before): the same. What the cache
// did for the first of the two is returned.
bodyimage::Cache::Work sameEitherWay(PianoRollComponent &roll, juce::Rectangle<int> area,
                                     const char *what)
{
  (void)roll.takeBodyImageWork();
  const auto with = roll.createComponentSnapshot(area, true, 2.0f); // a Retina screen's
  const auto work = roll.takeBodyImageWork();
  bodyimage::enabled() = false;
  const auto without = roll.createComponentSnapshot(area, true, 2.0f);
  bodyimage::enabled() = true;
  const auto idle = roll.takeBodyImageWork();
  CHECK(idle.fresh == 0 && idle.reused == 0);
  const int different = differentPixels(with, without);
  if (different != 0)
    std::printf("%s: %d pixels differ\n", what, different);
  CHECK(different == 0);
  return work;
}

juce::MouseEvent pointerAt(PianoRollComponent &roll, juce::Point<float> position)
{
  const auto now = juce::Time::getCurrentTime();
  return {juce::Desktop::getInstance().getMainMouseSource(), position, juce::ModifierKeys(),
          juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
          &roll, &roll, now, position, now, 0, false};
}

void thePictureIsTheOneDrawnWithoutIt()
{
  Fixture f;
  auto &roll = f.roll;
  const auto whole = roll.getLocalBounds();
  roll.zoomToFullLength();
  // Every row with notes in view, top to bottom, and room to scroll.
  roll.setPixelsPerSemitone(24.0f);
  roll.centerOnPitchRange(53.0f, 71.0f);
  const double y0 = roll.getScrollY();
  const int notes = static_cast<int>(f.project.getNotes().size());
  CHECK(notes > 300);

  // The whole song in view. The first paint is at another zoom than the
  // one before: nothing kept. The next draws every body as filled, each
  // into an image of the system's own kind; from the one after they are the
  // ones kept.
  auto work = sameEitherWay(roll, whole, "the whole song, just zoomed");
  CHECK(work.fresh == 0 && work.reused == 0 && roll.bodyImageBytes() == 0);
  CHECK(work.wasted == 0); // filled as without the cache
  work = sameEitherWay(roll, whole, "the whole song, first");
  CHECK(work.fresh > 300 && work.reused == 0 && work.software == 0);
  const int kept = work.fresh;
  work = sameEitherWay(roll, whole, "the whole song, second");
  CHECK(work.reused == kept && work.fresh == 0);
  work = sameEitherWay(roll, whole, "the whole song, third");
  CHECK(work.reused == kept && work.fresh == 0);

  // Scrolling up and down, as the user's wheel: steps of a few points and
  // of less than one. A body is in the same place of the canvas wherever
  // the view is, so nearly all are the ones kept. (A body the view's edge
  // cuts is drawn as filled: its visible part changes with every step.)
  int reused = 0, drawn = 0;
  for (const double dy : {4.0, 4.39, 13.0, 23.83, -6.64, -20.0, 0.39, 9.77, 40.0, -55.0})
  {
    roll.setScrollY(y0 + dy);
    work = sameEitherWay(roll, whole, "scrolled up or down");
    reused += work.reused;
    drawn += work.reused + work.fresh;
  }
  std::printf("scrolling the whole song: %d of %d bodies drawn from the ones kept\n", reused, drawn);
  CHECK(reused > 0.9 * drawn);
  roll.setScrollY(y0);

  // Other colours in the same places: nothing of the old ones is drawn.
  roll.setNoteColouring(NoteRenderer::Colouring::track, juce::Colour(0xff35c2a1u));
  work = sameEitherWay(roll, whole, "the track's colour");
  CHECK(work.reused == 0 && work.fresh > 300);
  work = sameEitherWay(roll, whole, "the track's colour, again");
  CHECK(work.reused > 300 && work.fresh == 0);
  roll.setNoteColouring(NoteRenderer::Colouring::accuracy, {});
  work = sameEitherWay(roll, whole, "the accuracy colours back");
  CHECK(work.reused == 0);
  (void)sameEitherWay(roll, whole, "the accuracy colours back, again");
  roll.setPitchReferenceHz(446);
  (void)sameEitherWay(roll, whole, "another reference pitch");
  (void)sameEitherWay(roll, whole, "another reference pitch, again");
  roll.setPitchReferenceHz(440);
  roll.setNoiseVisibility(false);
  (void)sameEitherWay(roll, whole, "sibilants not shown");
  (void)sameEitherWay(roll, whole, "sibilants not shown, again");
  roll.setNoiseVisibility(true);
  (void)sameEitherWay(roll, whole, "sibilants shown");

  // Close in, sideways: bodies come and go at the view's sides.
  roll.setPixelsPerSecond(100.0f);
  for (const double x : {1000.0, 1000.0, 1003.0, 1010.39, 1100.0, 1040.0, 1040.0})
  {
    roll.setScrollX(x);
    (void)sameEitherWay(roll, whole, "close in");
  }

  // A note hovered, another selected, one edited (retuned, then moved in
  // time), the edit undone by hand.
  const auto centres = roll.noteCentresInView();
  CHECK(centres.size() >= 4);
  roll.mouseMove(pointerAt(roll, centres[1]));
  CHECK(roll.getHoveredNote() != nullptr);
  (void)sameEitherWay(roll, whole, "a note hovered");
  (void)sameEitherWay(roll, whole, "a note hovered, again");
  roll.mouseMove(pointerAt(roll, centres[2]));
  (void)sameEitherWay(roll, whole, "another hovered");
  roll.mouseExit(pointerAt(roll, {0.0f, 0.0f}));
  (void)sameEitherWay(roll, whole, "none hovered");
  CHECK(roll.getHoveredNote() == nullptr);
  auto &songNotes = f.project.getNotes();
  Note *inView = nullptr;
  for (auto &note : songNotes)
    if (framesToSeconds(note.getStartFrame()) * 100.0 > 1045.0 + 200.0)
    {
      inView = &note;
      break;
    }
  CHECK(inView != nullptr);
  inView->setSelected(true);
  (void)sameEitherWay(roll, whole, "a note selected");
  const float midi = inView->getMidiNote();
  inView->setMidiNote(midi + 0.3f);
  (void)sameEitherWay(roll, whole, "a note retuned");
  (void)sameEitherWay(roll, whole, "a note retuned, again");
  inView->setMidiNote(midi);
  inView->setSelected(false);
  (void)sameEitherWay(roll, whole, "the note as it was");

  // A playhead's strip, moving on at every paint: the same picture. Its
  // places are never seen twice; each is as wide as the strip.
  (void)roll.takeBodyImageWork();
  const auto bytesBefore = roll.bodyImageBytes();
  int again = 0, strips = 0;
  for (int x = 300; x < 1200; x += 37, ++strips)
  {
    work = sameEitherWay(roll, {x, 0, 5, roll.getHeight()}, "a strip");
    again += work.reused;
  }
  CHECK(again == 0);
  CHECK(roll.bodyImageBytes() - bytesBefore <
        static_cast<size_t>(strips) * 10u * static_cast<size_t>(2 * roll.getHeight()) * 4u);
  // The whole view after the strips, and a strip a second time.
  work = sameEitherWay(roll, whole, "after the strips");
  CHECK(work.fresh == 0 && work.reused > 5);
  (void)sameEitherWay(roll, {600, 0, 5, roll.getHeight()}, "a strip, first");
  work = sameEitherWay(roll, {600, 0, 5, roll.getHeight()}, "a strip, second");
  CHECK(work.fresh == 0);
  (void)sameEitherWay(roll, {600, 0, 5, roll.getHeight()}, "a strip, third");

  // Zooming, sideways and then up and down, a step a paint: the same
  // picture, nothing kept; kept again when the zoom stays.
  CHECK(roll.bodyImageBytes() > 0);
  for (const float pps : {104.0f, 109.0f, 117.0f, 131.0f})
  {
    roll.setPixelsPerSecond(pps);
    work = sameEitherWay(roll, whole, "zooming sideways");
    // (the picture without the cache is painted at the same zoom, and
    // would keep: what is counted is the first of the two)
    CHECK(work.fresh == 0 && work.reused == 0 && work.wasted == 0);
  }
  work = sameEitherWay(roll, whole, "the zoom over");
  CHECK(work.fresh > 5 && work.software == 0);
  work = sameEitherWay(roll, whole, "the zoom over, again");
  CHECK(work.reused > 5 && work.fresh == 0);
  for (const float ppst : {25.0f, 27.0f, 30.0f})
  {
    roll.setPixelsPerSemitone(ppst);
    work = sameEitherWay(roll, whole, "zooming up and down");
    CHECK(work.fresh == 0 && work.reused == 0 && work.wasted == 0);
  }
  work = sameEitherWay(roll, whole, "the zoom over");
  CHECK(work.fresh > 5);

  // Zoomed far in: a body taller and wider than the view.
  roll.setPixelsPerSecond(1500.0f);
  roll.setPixelsPerSemitone(200.0f);
  roll.setScrollX(framesToSeconds(songNotes[20].getStartFrame()) * 1500.0 - 200.0);
  roll.centerOnPitchRange(songNotes[20].getMidiNote() - 1.0f, songNotes[20].getMidiNote() + 1.0f);
  for (int i = 0; i < 3; ++i)
    (void)sameEitherWay(roll, whole, "far in");
  roll.setScrollX(roll.getScrollX() + 7.0);
  (void)sameEitherWay(roll, whole, "far in, scrolled");
}

// Not to be slower on the main thread for it: a paint with the bodies kept
// against one without (JUCE's own renderer draws the picture here, so the
// time is the main thread's alone).
void thePaintIsNoSlower()
{
  Fixture f;
  auto &roll = f.roll;
  roll.zoomToFullLength();
  const auto whole = roll.getLocalBounds();
  const auto time = [&](bool kept)
  {
    bodyimage::enabled() = kept;
    for (int i = 0; i < 3; ++i)
      (void)roll.createComponentSnapshot(whole, true, 2.0f);
    const auto began = std::chrono::steady_clock::now();
    for (int i = 0; i < 12; ++i)
      (void)roll.createComponentSnapshot(whole, true, 2.0f);
    bodyimage::enabled() = true;
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count() / 12.0;
  };
  const double without = time(false);
  const double with = time(true);
  const double withoutAgain = time(false);
  std::printf("a paint of the whole song: %.2f ms with the bodies kept, %.2f / %.2f ms without\n",
              with, without, withoutAgain);
  CHECK(with < 1.15 * std::max(without, withoutAgain) + 0.5);
}
} // namespace


int main()
{
  juce::ScopedJuceInitialiser_GUI gui;
  CoordinateMapper::setMinPixelsPerSecond(1.0f); // the standalone's
  // The bodies drawn one by one, each an image of its own: what the roll
  // does on a screen of a fraction of a pixel a point, and for the hovered
  // note. (On other screens the edited lead's bodies are one picture since
  // 2026-12-03 - BodyLayer.h, BodyLayerTests.)
  bodylayer::enabled() = false;
  theVerySameIsDrawnFromTheOneKept();
  thePictureIsTheOneDrawnWithoutIt();
  thePaintIsNoSlower();
  CoordinateMapper::setMinPixelsPerSecond(MIN_PIXELS_PER_SECOND);
  std::printf("BodyImageCacheTests: all passed\n");
  return 0;
}
