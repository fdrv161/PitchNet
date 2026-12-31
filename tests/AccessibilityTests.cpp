#include "../Source/UI/Accessibility/MusicalSpeechFormatter.h"
#include "../Source/UI/Accessibility/PianoRollAccessibilityController.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/Localization.h"
#include "../Source/UI/Components/NoteAssignmentSlider.h"
#include "../Source/UI/Accessibility/ScreenReaderAnnouncer.h"
#include "../Source/Models/PolyphonicAssignment.h"
#include "TestAssert.h"

#include <cmath>
#include <iostream>

using AccessibilityUI::MusicalSpeechFormatter;
using AccessibilityUI::PianoRollAccessibilityController;

// Supply the announcer at link time instead of loading the platform backend from pitchnet_ui.
static bool readerActive = false;
static juce::String lastSpeech;

bool AccessibilityUI::ScreenReaderAnnouncer::isScreenReaderActive() noexcept
{
  return readerActive;
}

void AccessibilityUI::ScreenReaderAnnouncer::announce(juce::Component&, const juce::String& text, bool)
{
  if (readerActive)
    lastSpeech = text;
}

static void testMusicalSpeechFormatter()
{
  Localization::getInstance().setLanguage("en");

  CHECK(MusicalSpeechFormatter::midiNoteName(60) == "C4");
  CHECK(MusicalSpeechFormatter::midiNoteName(69) == "A4");
  CHECK(MusicalSpeechFormatter::midiNoteName(49) == "C#3");

  const auto exact = MusicalSpeechFormatter::splitMidiToNoteAndCents(62.0f, 440);
  CHECK(exact.nearestMidi == 62);
  CHECK(std::abs(exact.cents) < 1.0e-5);
  CHECK(exact.fullText == "D4 0.0 cents");

  const auto sharp = MusicalSpeechFormatter::splitMidiToNoteAndCents(62.02f, 440);
  CHECK(sharp.nearestMidi == 62);
  CHECK(sharp.fullText == "D4 +2.0 cents");

  const auto flat = MusicalSpeechFormatter::splitMidiToNoteAndCents(61.985f, 440);
  CHECK(flat.nearestMidi == 62);
  CHECK(flat.fullText == "D4 -1.5 cents");

  CHECK(MusicalSpeechFormatter::formatTimelinePosition(
            TimelineDisplayMode::Time, 65.125, 65.125, 120.0, 4, 4) == "01:05.125");
  CHECK(MusicalSpeechFormatter::formatTimelinePosition(
            TimelineDisplayMode::Beats, 2.0, 2.0, 120.0, 4, 4) == "Bar 2 Beat 1");

  CHECK(MusicalSpeechFormatter::formatDuration(0.25) == "250 ms");
  CHECK(MusicalSpeechFormatter::formatDuration(1.5) == "1.50 s");
  CHECK(MusicalSpeechFormatter::formatDecibels(3.0f) == "+3.0 dB");
  CHECK(MusicalSpeechFormatter::formatDecibels(-1.5f) == "-1.5 dB");
  CHECK(MusicalSpeechFormatter::formatSemitones(1.5f, 1) == "+1.5 st");
  CHECK(MusicalSpeechFormatter::formatPercent(0.5f, false) == "50%");
  CHECK(MusicalSpeechFormatter::formatPercent(0.25f, true) == "+25%");
  CHECK(MusicalSpeechFormatter::formatScale(ScaleMode::None, 0) == "None");
}

static void testLocalizationKeys()
{
  Localization::getInstance().setLanguage("en");
  CHECK(TR("a11y.cents") == "cents");
  CHECK(TR("a11y.restored_pitch") != "a11y.restored_pitch");
  CHECK(TR("a11y.note_of") != "a11y.note_of");
  CHECK(TR("a11y.toolbar") == "Toolbar");

  Localization::getInstance().setLanguage("es");
  CHECK(TR("a11y.toolbar") == "Barra de herramientas");
  CHECK(TR("a11y.horizontal_zoom") == "Zoom horizontal");
  CHECK(TR("a11y.restored_pitch") != "a11y.restored_pitch");

  Localization::getInstance().setLanguage("en");
}

static void testControllerNavigationCoalescingAndUndo()
{
  Project project;
  project.getAudioData().sampleRate = SAMPLE_RATE;
  project.getAudioData().f0.assign(80, 440.0f);
  project.getAudioData().basePitch.assign(80, 69.0f);
  project.getAudioData().deltaPitch.assign(80, 0.0f);

  project.addNote(Note(5, 20, 60.0f));   // C4
  project.addNote(Note(25, 40, 64.0f));  // E4
  project.addNote(Note(45, 65, 67.25f)); // G4 +25 cents

  PianoRollComponent roll;
  PitchUndoManager history;
  roll.setSize(800, 400);
  roll.setProject(&project);
  roll.setUndoManager(&history);

  int pitchEditFinishedCount = 0;
  roll.onPitchEditFinished = [&] { ++pitchEditFinishedCount; };

  PianoRollAccessibilityController controller(roll);

  // Navigate to first note with Right
  CHECK(controller.handleKeyPress(juce::KeyPress(juce::KeyPress::rightKey)));
  CHECK(project.getNotes()[0].isSelected());
  CHECK(!project.getNotes()[1].isSelected());

  // Navigate to second note with Right
  CHECK(controller.handleKeyPress(juce::KeyPress(juce::KeyPress::rightKey)));
  CHECK(!project.getNotes()[0].isSelected());
  CHECK(project.getNotes()[1].isSelected());

  // Extend selection to third note with Shift+Right
  CHECK(controller.handleKeyPress(
      juce::KeyPress(juce::KeyPress::rightKey, juce::ModifierKeys::shiftModifier, 0)));
  CHECK(project.getNotes()[1].isSelected());
  CHECK(project.getNotes()[2].isSelected());

  // Jump to first note with Ctrl+Home
  CHECK(controller.handleKeyPress(
      juce::KeyPress(juce::KeyPress::homeKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(project.getNotes()[0].isSelected());
  CHECK(!project.getNotes()[1].isSelected());
  CHECK(!project.getNotes()[2].isSelected());

  // Coalesced pitch nudges: press Ctrl+Up twice -> single undo step on flush
  const auto ctrlUp = juce::KeyPress(juce::KeyPress::upKey, juce::ModifierKeys::ctrlModifier, 0);
  CHECK(controller.handleKeyPress(ctrlUp));
  CHECK(controller.handleKeyPress(ctrlUp));
  CHECK(std::abs(project.getNotes()[0].getMidiNote() - 62.0f) < 1.0e-4f);
  CHECK(!history.canUndo()); // still coalescing before flush
  CHECK(pitchEditFinishedCount == 0);

  controller.flushPendingCommit();
  CHECK(history.canUndo());
  CHECK(pitchEditFinishedCount == 1);

  // Undo restores original C4 (60.0) in one step
  history.undo();
  CHECK(std::abs(project.getNotes()[0].getMidiNote() - 60.0f) < 1.0e-4f);
  CHECK(!history.canUndo());

  // Fine pitch toggle (CommandIDs::a11yToggleFinePitch) + Ctrl+Up moves by +0.01 semitones (1 cent)
  CHECK(controller.executeCommand(CommandIDs::a11yToggleFinePitch));
  CHECK(controller.handleKeyPress(ctrlUp));
  CHECK(std::abs(project.getNotes()[0].getMidiNote() - 60.01f) < 1.0e-4f);
  controller.flushPendingCommit();
  CHECK(history.canUndo());
  CHECK(pitchEditFinishedCount == 2);

  // Jump to last note (67.25) with Ctrl+End and quick-snap with CommandIDs::a11ySnapPitch -> 67.0
  CHECK(controller.handleKeyPress(
      juce::KeyPress(juce::KeyPress::endKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(project.getNotes()[2].isSelected());
  CHECK(controller.executeCommand(CommandIDs::a11ySnapPitch));
  CHECK(std::abs(project.getNotes()[2].getAdjustedMidiNote() - 67.0f) < 1.0e-4f);

  // Source-identity matching: even if startFrame changes before flush, flush still
  // resolves the note, pushes an undo step, and undo restores the original pitch.
  CHECK(controller.executeCommand(CommandIDs::a11yPropPitch));
  CHECK(controller.handleKeyPress(ctrlUp));
  CHECK(std::abs(project.getNotes()[2].getMidiNote() - 68.0f) < 1.0e-4f);
  project.getNotes()[2].setStartFrame(47);
  controller.flushPendingCommit();
  CHECK(history.canUndo());
  history.undo();
  CHECK(std::abs(project.getNotes()[2].getMidiNote() - 67.0f) < 1.0e-4f);

  // PianoRollComponent yields mapped keys to ApplicationCommandManager
  roll.isCommandKeyMapped = [](const juce::KeyPress& k) {
    return k.getKeyCode() == juce::KeyPress::upKey;
  };
  const float beforeMidi = project.getNotes()[2].getMidiNote();
  CHECK(!roll.keyPressed(juce::KeyPress(juce::KeyPress::upKey)));
  CHECK(std::abs(project.getNotes()[2].getMidiNote() - beforeMidi) < 1.0e-5f);
}

static juce::MouseEvent makeMouseEvent(PianoRollComponent& roll, juce::Point<float> point)
{
  return {juce::Desktop::getInstance().getMainMouseSource(), point,
          juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
          1.0f, 0, 0, 0, 0,
          &roll, &roll, juce::Time::getCurrentTime(), point,
          juce::Time::getCurrentTime(), 1, true};
}

static void testMouseDownFlushAndPolySelectionGuard()
{
  // 1. Vocal mode: mouseDown within coalesce window flushes pending keyboard edit
  {
    Project project;
    project.getAudioData().sampleRate = SAMPLE_RATE;
    project.getAudioData().f0.assign(60, 440.0f);
    project.getAudioData().basePitch.assign(60, 60.0f);
    project.getAudioData().deltaPitch.assign(60, 0.0f);
    project.addNote(Note(5, 25, 60.0f));

    PianoRollComponent roll;
    PitchUndoManager history;
    roll.setSize(800, 400);
    roll.setProject(&project);
    roll.setUndoManager(&history);

    int pitchEditFinishedCount = 0;
    roll.onPitchEditFinished = [&] { ++pitchEditFinishedCount; };

    auto* controller = roll.getAccessibilityController();
    CHECK(controller != nullptr);

    project.getNotes()[0].setSelected(true);
    CHECK(controller->handleKeyPress(
        juce::KeyPress(juce::KeyPress::upKey, juce::ModifierKeys::ctrlModifier, 0)));
    CHECK(std::abs(project.getNotes()[0].getMidiNote() - 61.0f) < 1.0e-4f);
    CHECK(!history.canUndo());
    CHECK(pitchEditFinishedCount == 0);

    // Clicking on the canvas must flush the pending keyboard edit first.
    roll.mouseDown(makeMouseEvent(roll, {50.0f, 100.0f}));
    CHECK(history.canUndo());
    CHECK(pitchEditFinishedCount == 1);

    history.undo();
    CHECK(std::abs(project.getNotes()[0].getMidiNote() - 60.0f) < 1.0e-4f);
  }

  // 2. Polyphonic mode: selection guard & mouseDown flush
  {
    auto analysis = std::make_shared<polyphonic::Analysis>();
    analysis->params.sampleRate = 44100.0;
    analysis->params.hop = 512;
    analysis->numFrames = 80;
    analysis->numSamples = 80 * 512;

    polyphonic::Note n0;
    n0.id = 0;
    n0.startFrame = 5;
    n0.endFrame = 25;
    n0.f0.assign(static_cast<size_t>(n0.numFrames()), 261.625565f); // C4 (MIDI 60)
    n0.active = true;

    polyphonic::Note n1;
    n1.id = 1;
    n1.startFrame = 35;
    n1.endFrame = 55;
    n1.f0.assign(static_cast<size_t>(n1.numFrames()), 391.995436f); // G4 (MIDI 67)
    n1.active = true;

    analysis->notes = {n0, n1};
    analysis->masks.resize(2);

    auto take = std::make_shared<PolyphonicTake>();
    take->analysis = analysis;
    take->sourceRate = 44100.0;

    Project project;
    project.getAudioData().sampleRate = 44100;
    project.setPolyphonicTake(take);

    PianoRollComponent roll;
    PitchUndoManager history;
    roll.setSize(800, 400);
    roll.setProject(&project);
    roll.setUndoManager(&history);
    CHECK(roll.isPolyphonicActive());

    auto* controller = roll.getAccessibilityController();
    CHECK(controller != nullptr);
    auto& layer = roll.getPolyphonicLayer();

    // Guard check: if selection changes externally before flush, pending shift
    // must NOT be committed to the newly selected note.
    const auto ctrlUp = juce::KeyPress(juce::KeyPress::upKey, juce::ModifierKeys::ctrlModifier, 0);
    layer.select(0, false);
    CHECK(controller->handleKeyPress(ctrlUp));
    layer.select(1, false);
    roll.flushPendingAccessibilityCommit();

    const auto info0AfterGuard = layer.getNoteInfo(0);
    const auto info1AfterGuard = layer.getNoteInfo(1);
    CHECK(info0AfterGuard.has_value() && std::abs(info0AfterGuard->midi - 60.0f) < 0.05f);
    CHECK(info1AfterGuard.has_value() && std::abs(info1AfterGuard->midi - 67.0f) < 0.05f);

    // Mouse-down flush check: pressing Ctrl+Up on note 0 then clicking elsewhere
    // flushes the +1 semitone shift onto note 0 before the mouse click runs.
    layer.select(0, false);
    CHECK(controller->handleKeyPress(ctrlUp));
    roll.mouseDown(makeMouseEvent(roll, {50.0f, 100.0f}));

    const auto info0AfterMouse = layer.getNoteInfo(0);
    const auto info1AfterMouse = layer.getNoteInfo(1);
    CHECK(info0AfterMouse.has_value() && std::abs(info0AfterMouse->midi - 61.0f) < 0.05f);
    CHECK(info1AfterMouse.has_value() && std::abs(info1AfterMouse->midi - 67.0f) < 0.05f);
  }
}

static void testEdgesChromaticOutOfTuneAndCursorSplit()
{
  Project project;
  project.getAudioData().sampleRate = SAMPLE_RATE;
  project.getAudioData().f0.assign(100, 440.0f);
  project.getAudioData().basePitch.assign(100, 69.0f);
  project.getAudioData().deltaPitch.assign(100, 0.0f);

  project.addNote(Note(5, 25, 60.0f));   // C4 (in tune)
  project.addNote(Note(30, 50, 62.30f)); // D4 +30 cents (out of tune)
  project.addNote(Note(55, 75, 64.0f));  // E4 (in tune)

  PianoRollComponent roll;
  PitchUndoManager history;
  roll.setSize(800, 400);
  roll.setProject(&project);
  roll.setUndoManager(&history);

  int previewCount = 0;
  roll.onPreviewRegionRequested = [&](int, int) { ++previewCount; };

  auto* controller = roll.getAccessibilityController();
  CHECK(controller != nullptr);

  // Live accessible title without a ValueInterface (no "read only" speech)
  auto handler = controller->createAccessibilityHandler();
  CHECK(handler != nullptr);
  CHECK(handler->getValueInterface() == nullptr);
  CHECK(handler->getTitle().isNotEmpty());

  // Ctrl+Home / Ctrl+End jump to first/last note
  CHECK(controller->handleKeyPress(juce::KeyPress(juce::KeyPress::endKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(project.getNotes()[2].isSelected());
  const int previewsAtEnd = previewCount;
  // Repeating Right arrow on the last note stays silent (does not re-audition)
  CHECK(controller->handleKeyPress(juce::KeyPress(juce::KeyPress::rightKey)));
  CHECK(previewCount == previewsAtEnd);

  CHECK(controller->handleKeyPress(juce::KeyPress(juce::KeyPress::homeKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(project.getNotes()[0].isSelected());

  // Jump to next out-of-tune note -> should select note #1 (D4 +30 cents)
  CHECK(controller->executeCommand(CommandIDs::a11yNextOutOfTuneNote));
  CHECK(project.getNotes()[1].isSelected());

  // Chromatic shift up by +1 semitone bypassing scale snap
  CHECK(controller->executeCommand(CommandIDs::a11yNudgePitchUpChromatic));
  CHECK(std::abs(project.getNotes()[1].getMidiNote() - 63.30f) < 1.0e-4f);
  controller->flushPendingCommit();
  CHECK(history.canUndo());
  history.undo();
  CHECK(std::abs(project.getNotes()[1].getMidiNote() - 62.30f) < 1.0e-4f);

  // Reference track comparison (including 2 reference syllables under 1 selected note)
  auto previews = std::make_shared<std::vector<MainViewRegionPreview>>();
  MainViewRegionPreview pinned;
  pinned.key = "lead";
  pinned.name = "Lead";
  pinned.pinned = true;
  pinned.notes.push_back({0.50, 0.70, 62.0f});
  pinned.notes.push_back({0.70, 0.90, 64.0f});
  previews->push_back(std::move(pinned));
  roll.setTrackViewMode(true);
  roll.setRegionPreviews(previews);
  CHECK(controller->executeCommand(CommandIDs::a11yCompareReference));
}

static void testAssignmentSlider()
{
  using K = juce::KeyPress;
  NoteAssignmentSlider slider;
  slider.setSize(150, 32);
  slider.addToDesktop(0); // JUCE creates accessibility handlers only with a native peer.
  auto* ball = slider.getBallFocusProxy();
  auto* bracket = slider.getBracketFocusProxy();
  CHECK(!slider.getMouseClickGrabsKeyboardFocus() && !slider.getWantsKeyboardFocus());
  for (auto* proxy : {ball, bracket})
  {
    CHECK(proxy && proxy->getWantsKeyboardFocus() && !proxy->getMouseClickGrabsKeyboardFocus());
    CHECK(!proxy->getBounds().isEmpty());
    auto* handler = proxy->getAccessibilityHandler();
    CHECK(handler && handler->getRole() == juce::AccessibilityRole::slider);
    CHECK(handler->getTitle().isNotEmpty() && handler->getValueInterface());
  }
  int previews = 0, commits = 0, brackets = 0;
  slider.onBallDragging = [&](float) { ++previews; };
  slider.onBallChanged = [&](float) { ++commits; };
  slider.onBracketChanged = [&](float) { ++brackets; };
  const float initialBracket = slider.getBracket();
  for (auto* proxy : {ball, bracket})
    for (int code : {K::spaceKey, K::homeKey, K::endKey, K::rightKey, K::pageDownKey, K::backspaceKey})
      CHECK(!proxy->keyPressed(K(code)));
  slider.flushPendingBallCommit();
  CHECK(slider.getBall() == 0.5f && slider.getBracket() == initialBracket);
  CHECK(previews == 0 && commits == 0 && brackets == 0);

  const juce::ScopedValueSetter<bool> reader(readerActive, true);
  CHECK(ball->keyPressed(K(K::rightKey)) && slider.getBall() < 0.5f);
  CHECK(previews == 1 && commits == 0);
  CHECK(ball->keyPressed(K(K::homeKey)) && slider.getBall() > 0.99f);
  CHECK(ball->keyPressed(K(K::endKey)) && slider.getBall() == 0.0f);
  CHECK(slider.getBracket() == 0.0f && brackets == 1);
  CHECK(ball->getAccessibilityHandler()->getValueInterface()->getCurrentValueAsString() == TR("a11y.assignment_all"));
  slider.flushPendingBallCommit();
  CHECK(commits == 1);
  // Repeating End at the limit must not schedule a spurious threshold commit.
  const int previewsAtLimit = previews;
  CHECK(ball->keyPressed(K(K::endKey)));
  CHECK(previews == previewsAtLimit);
  slider.flushPendingBallCommit();
  CHECK(commits == 1);
  CHECK(ball->keyPressed(K(K::backspaceKey)) && slider.getBall() == 0.5f);
  CHECK(previews == previewsAtLimit + 1 && commits == 1);
  // External setBall cancels any pending keyboard threshold commit.
  slider.setBall(0.4f);
  slider.flushPendingBallCommit();
  CHECK(commits == 1);
  slider.setBall(0.5f);
  CHECK(bracket->keyPressed(K(K::homeKey)) && std::abs(slider.getBracket() - 0.5f) < 0.001f);
  CHECK(bracket->keyPressed(K(K::upKey)) && slider.getBracket() < 0.5f);
  CHECK(bracket->keyPressed(K(K::endKey)) && slider.getBracket() == 0.0f);
  CHECK(bracket->keyPressed(K(K::backspaceKey)) && std::abs(slider.getBracket() - 0.05f) < 0.001f);
  slider.removeFromDesktop();
}

static void prepareAssignmentProject(Project& project, bool empty = false)
{
  auto analysis = std::make_shared<polyphonic::Analysis>();
  analysis->params.sampleRate = 44100.0;
  analysis->params.hop = 512;
  analysis->numFrames = 80;
  analysis->numSamples = 80 * 512;
  polyphonic::Note note;
  note.id = 0;
  note.startFrame = 5;
  note.endFrame = 55;
  note.active = true;
  note.probability = 0.9f;
  note.f0.assign(static_cast<size_t>(note.numFrames()), 220.0f);
  auto candidate = note;
  candidate.id = 1;
  candidate.active = false;
  candidate.probability = 0.2f;
  candidate.f0.assign(note.f0.size(), 440.0f);
  polyphonicassignment::setThreshold(analysis->params, 0.5f);
  if (!empty)
    analysis->notes = {note, candidate};
  analysis->masks.resize(analysis->notes.size());
  auto take = std::make_shared<PolyphonicTake>();
  take->analysis = analysis;
  take->sourceRate = 44100.0;
  take->source.setSize(1, 80 * 512);
  take->source.clear();
  project.getAudioData().sampleRate = 44100;
  project.setPolyphonicTake(take);
}

static void testPolyphonicAssignmentAccessibility()
{
  using K = juce::KeyPress;
  Project project;
  prepareAssignmentProject(project);
  PianoRollComponent roll;
  roll.setSize(800, 400);
  roll.setProject(&project);
  roll.setPolyphonicAssignmentMode(true);
  auto& layer = roll.getPolyphonicLayer();
  auto* controller = roll.getAccessibilityController();
  CHECK(controller && roll.isPolyphonicActive());
  layer.setCandidateThreshold(0.3f);
  CHECK(layer.getOrderedNotesForNavigation().size() == 1 && !layer.getNoteInfo(1));
  layer.setCandidateThreshold(0.05f);
  const auto items = layer.getOrderedNotesForNavigation();
  CHECK(items.size() == 2 && !items[0].isCandidate && items[1].isCandidate);
  int heard = -1, changes = 0;
  roll.onAssignmentKeyAuditionRequested = [&](int key) {
    const auto tone = layer.getToneAuditionForKey(key);
    CHECK(tone && !tone->f0.empty() && tone->note == key);
    heard = key;
  };
  roll.onPolyphonicAssignmentChanged = [&] { ++changes; };
  CHECK(controller->handleKeyPress(K(K::rightKey)) && layer.getSelection().count(0));
  heard = -1;
  CHECK(controller->executeCommand(CommandIDs::a11yPreviewNote) && heard == 0);
  CHECK(controller->handleKeyPress(K(K::rightKey, juce::ModifierKeys::shiftModifier, 0)));
  CHECK(layer.getSelection().empty());
  heard = -1;
  CHECK(controller->executeCommand(CommandIDs::a11yPreviewNote) && heard == 1);
  CHECK(controller->handleKeyPress(K(K::returnKey)) && changes == 1);
  CHECK(layer.getNoteInfo(1) && !layer.getNoteInfo(1)->isCandidate && layer.getSelection().count(1));
  CHECK(controller->handleKeyPress(K(K::returnKey)) && changes == 2);
  CHECK(layer.getNoteInfo(1) && layer.getNoteInfo(1)->isCandidate && layer.getSelection().empty());
  CHECK(controller->handleKeyPress(K(K::leftKey)));
  const K up(K::upKey, juce::ModifierKeys::ctrlModifier, 0);
  const K down(K::downKey, juce::ModifierKeys::ctrlModifier, 0);
  CHECK(controller->handleKeyPress(up) && changes == 3 && layer.getSelection().count(1));
  CHECK(controller->handleKeyPress(down) && changes == 4 && layer.getSelection().count(0));
  layer.setCandidateThreshold(1.0f);
  CHECK(controller->handleKeyPress(up) && changes == 5);
  CHECK(layer.getNoteInfo(0) && std::abs(layer.getNoteInfo(0)->midi - 69.0f) < 0.01f);
  CHECK(controller->handleKeyPress(down) && changes == 6);
  CHECK(layer.getNoteInfo(0) && std::abs(layer.getNoteInfo(0)->midi - 57.0f) < 0.01f);
  CHECK(controller->executeCommand(CommandIDs::a11ySplitNote) && changes == 7);
  CHECK(layer.getOrderedNotesForNavigation().size() == 2);
  CHECK(controller->executeCommand(CommandIDs::a11yMergeNotes) && changes == 8);
  CHECK(layer.getOrderedNotesForNavigation().size() == 1);
  // Ctrl+End focuses the candidate properly and P auditions it as a candidate.
  layer.setCandidateThreshold(0.05f);
  heard = -1;
  CHECK(controller->handleKeyPress(K(K::endKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(layer.getSelection().empty() && heard == 1);
  heard = -1;
  CHECK(controller->executeCommand(CommandIDs::a11yPreviewNote) && heard == 1);
  CHECK(controller->handleKeyPress(K(K::returnKey)) && changes == 9 && layer.getSelection().count(1));
  CHECK(controller->handleKeyPress(K(K::returnKey)) && changes == 10 && layer.getSelection().empty());
  // Chord navigation stays blocked while in Note Assignment Mode, and K/Shift+K stay silent outside it.
  roll.setChordTrackEnabled(true);
  CHECK(controller->executeCommand(CommandIDs::a11yToggleChordMode));
  CHECK(controller->handleKeyPress(K(K::homeKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(layer.getSelection().count(0));
  roll.setPolyphonicAssignmentMode(false);
  CHECK(controller->executeCommand(CommandIDs::a11ySplitNote));
}

static void testAssignmentHistory()
{
  using K = juce::KeyPress;
  Project project;
  prepareAssignmentProject(project);
  PitchUndoManager history;
  PianoRollComponent roll;
  roll.setSize(800, 400);
  roll.setProject(&project);
  roll.setUndoManager(&history);
  roll.setPolyphonicAssignmentMode(true);
  auto& layer = roll.getPolyphonicLayer();
  auto* controller = roll.getAccessibilityController();
  CHECK(controller && controller->handleKeyPress(K(K::endKey, juce::ModifierKeys::ctrlModifier, 0)));
  int heard = -1;
  roll.onAssignmentKeyAuditionRequested = [&](int key) { heard = key; };
  const auto checkState = [&](bool first, bool second, float threshold) {
    const auto& notes = project.getPolyphonicTake()->analysis->notes;
    CHECK(notes.size() == 2 && notes[0].active == first && notes[1].active == second);
    CHECK(polyphonicassignment::thresholdOf(project) == threshold);
    if (roll.isPolyphonicAssignmentMode())
    {
      const auto summary = controller->getFocusSummaryString();
      CHECK(summary.contains("A4") && summary.contains("Candidate") == !second);
      heard = -1;
      CHECK(controller->executeCommand(CommandIDs::a11yPreviewNote) && heard == 1);
      if (!second)
        CHECK(layer.getSelection().empty());
    }
    else
    {
      CHECK(!layer.getToneAuditionForKey(1));
      CHECK(layer.getNoteInfo(1).has_value() == second);
      CHECK(!controller->getFocusSummaryString().contains("Candidate"));
    }
  };
  checkState(true, false, 0.5f);
  for (bool activate : {true, false})
  {
    CHECK(controller->handleKeyPress(K(K::returnKey)));
    checkState(true, activate, 0.5f);
    CHECK(history.canUndo());
    history.undo();
    checkState(true, !activate, 0.5f);
    CHECK(history.canRedo());
    history.redo();
    checkState(true, activate, 0.5f);
  }

  // Reassignment swaps both notes; the audition target stays on the upper pitch.
  CHECK(controller->handleKeyPress(K(K::homeKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(controller->handleKeyPress(K(K::upKey, juce::ModifierKeys::ctrlModifier, 0)));
  checkState(false, true, 0.5f);
  history.undo();
  checkState(true, false, 0.5f);
  history.redo();
  checkState(false, true, 0.5f);
  history.undo();
  checkState(true, false, 0.5f);

  layer.setThresholdPreview(0.1f);
  checkState(true, false, 0.5f);
  layer.commitThreshold(0.1f);
  checkState(true, true, 0.1f);
  history.undo();
  checkState(true, false, 0.5f);
  history.redo();
  checkState(true, true, 0.1f);
  roll.setPolyphonicAssignmentMode(false);
  history.undo();
  CHECK(!roll.isPolyphonicAssignmentMode());
  checkState(true, false, 0.5f);
  history.redo();
  CHECK(!roll.isPolyphonicAssignmentMode());
  checkState(true, true, 0.1f);
}

static void testAssignmentRoutingAndProjectSwitches()
{
  using K = juce::KeyPress;
  using M = juce::ModifierKeys;
  const juce::ScopedValueSetter<bool> reader(readerActive, true);
  Project project, empty, vocal;
  prepareAssignmentProject(project);
  prepareAssignmentProject(empty, true);
  vocal.addNote(Note(5, 25, 60.0f));
  PitchUndoManager history;
  PianoRollComponent roll;
  roll.setSize(800, 400);
  roll.setProject(&project);
  roll.setUndoManager(&history);
  roll.setPolyphonicAssignmentMode(true);
  auto& layer = roll.getPolyphonicLayer();
  auto* controller = roll.getAccessibilityController();
  CHECK(controller && controller->handleKeyPress(K(K::rightKey)));
  const auto before = layer.getNoteInfo(0);
  CHECK(before && layer.getSelection().count(0));
  const int ctrlAlt = M::ctrlModifier | M::altModifier;
  lastSpeech.clear();
  for (int arrow : {K::rightKey, K::leftKey, K::upKey, K::downKey})
  {
    CHECK(!controller->handleKeyPress(K(arrow, ctrlAlt, 0)));
    CHECK(layer.getSelection().count(0) && lastSpeech.isEmpty());
  }
  roll.setTimelineDisplayMode(TimelineDisplayMode::Time);
  roll.setCursorTime(0.0);
  CHECK(controller->handleKeyPress(K('9', ctrlAlt, ']')));
  CHECK(std::abs(roll.getCursorTime() - 0.1) < 1.0e-6);
  CHECK(controller->handleKeyPress(K('8', ctrlAlt, '[')));
  CHECK(std::abs(roll.getCursorTime()) < 1.0e-6);

  const auto checkBlocked = [&] {
    CHECK(lastSpeech == TR("a11y.leave_assignment_mode"));
    lastSpeech.clear();
    controller->flushPendingCommit();
    const auto after = layer.getNoteInfo(0);
    CHECK(after && after->midi == before->midi && after->gainDb == before->gainDb);
    CHECK(after->startSeconds == before->startSeconds && after->endSeconds == before->endSeconds);
    CHECK(project.getPolyphonicEdits().empty() && !history.canUndo());
  };
  for (auto command : {CommandIDs::a11yNudgePitchUpChromatic, CommandIDs::a11ySnapPitch,
                       CommandIDs::a11yCorrectPitchMacro, CommandIDs::a11yResetProperty,
                       CommandIDs::a11yResetAllEdits})
  {
    CHECK(controller->executeCommand(command));
    checkBlocked();
  }
  CHECK(controller->executeCommand(CommandIDs::a11yPropAmplitude));
  CHECK(controller->handleKeyPress(K(K::upKey, M::altModifier | M::shiftModifier, 0)));
  checkBlocked();
  CHECK(controller->handleKeyPress(K(K::rightKey, M::ctrlModifier, 0)));
  checkBlocked();
  CHECK(controller->handleKeyPress(K(K::leftKey, M::ctrlModifier | M::shiftModifier, 0)));
  checkBlocked();
  CHECK(controller->handleKeyPress(K(K::rightKey)));
  CHECK(controller->getFocusSummaryString().contains("Candidate"));
  CHECK(controller->executeCommand(CommandIDs::a11yNudgePitchDownChromatic));
  checkBlocked();

  roll.setProject(nullptr);
  CHECK(!roll.isPolyphonicAssignmentMode() && !layer.getNoteInfo(1));
  CHECK(controller->getFocusSummaryString() == TR("a11y.no_audio"));
  CHECK(!controller->handleKeyPress(K(K::returnKey)));
  roll.setProject(&empty);
  roll.setPolyphonicAssignmentMode(true);
  CHECK(roll.isPolyphonicActive() && layer.getOrderedNotesForNavigation().empty());
  CHECK(controller->handleKeyPress(K(K::rightKey)) && lastSpeech == TR("a11y.no_notes"));
  CHECK(controller->handleKeyPress(K(K::returnKey)) && lastSpeech == TR("param.no_selection"));
  CHECK(controller->executeCommand(CommandIDs::a11yPreviewNote) && lastSpeech == TR("a11y.no_notes"));
  CHECK(!history.canUndo() && layer.getSelection().empty());
  roll.setProject(&project);
  roll.setPolyphonicAssignmentMode(true);
  CHECK(controller->handleKeyPress(K(K::rightKey)) && layer.getSelection().count(0));
  roll.setProject(&vocal);
  CHECK(!roll.isPolyphonicAssignmentMode() && layer.getSelection().empty());
  CHECK(controller->handleKeyPress(K(K::rightKey)) && vocal.getNotes()[0].isSelected());
  CHECK(controller->getFocusSummaryString().contains("C4"));
}

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;
  testMusicalSpeechFormatter();
  testLocalizationKeys();
  testControllerNavigationCoalescingAndUndo();
  testMouseDownFlushAndPolySelectionGuard();
  testAssignmentSlider();
  testPolyphonicAssignmentAccessibility();
  testAssignmentHistory();
  testAssignmentRoutingAndProjectSwitches();
  testEdgesChromaticOutOfTuneAndCursorSplit();
  std::cout << "AccessibilityTests: ALL PASSED\n";
  return 0;
}
