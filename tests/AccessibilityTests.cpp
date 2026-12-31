#include "../Source/UI/Accessibility/MusicalSpeechFormatter.h"
#include "../Source/UI/Accessibility/PianoRollAccessibilityController.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Undo/ChordBoundariesAction.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/Localization.h"
#include "TestAssert.h"

#include <cmath>
#include <iostream>

using AccessibilityUI::MusicalSpeechFormatter;
using AccessibilityUI::PianoRollAccessibilityController;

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

static void testChordLaneAccessibility()
{
  auto analysis = std::make_shared<polyphonic::Analysis>();
  analysis->params.sampleRate = 44100.0;
  analysis->params.hop = 441;
  analysis->numFrames = 100;
  analysis->numSamples = 44100;
  for (const float hz : {261.625565f, 329.627557f, 391.995436f})
  {
    polyphonic::Note note;
    note.id = static_cast<int>(analysis->notes.size());
    note.startFrame = 0;
    note.endFrame = analysis->numFrames;
    note.f0.assign(static_cast<size_t>(note.numFrames()), hz);
    note.active = true;
    analysis->notes.push_back(std::move(note));
  }
  analysis->masks.resize(analysis->notes.size());
  auto take = std::make_shared<PolyphonicTake>();
  take->analysis = analysis;
  take->sourceRate = 44100.0;

  Project project;
  project.setPolyphonicTake(take);
  project.setTimelineDisplayMode(TimelineDisplayMode::Time);
  const std::vector<double> original{0.0, 0.30, 0.38, 0.80};
  project.setChordBoundaries(original);

  PitchUndoManager history;
  history.decorateAction = [](std::unique_ptr<UndoableAction> action) {
    CHECK(dynamic_cast<ChordBoundariesAction*>(action.get()) != nullptr);
    return action;
  };
  PianoRollComponent roll;
  roll.setSize(800, 400);
  roll.setProject(&project);
  roll.setUndoManager(&history);
  roll.setChordTrackEnabled(true);
  CHECK(roll.isPolyphonicActive());
  CHECK(roll.isChordLaneVisible());

  std::vector<juce::String> speech;
  int previewRequests = 0;
  int lastPreviewStart = -1;
  int lastPreviewEnd = -1;
  roll.onPreviewRegionRequested = [&](int sf, int ef) {
    ++previewRequests;
    lastPreviewStart = sf;
    lastPreviewEnd = ef;
  };
  auto* controller = roll.getAccessibilityController();
  CHECK(controller != nullptr);
  controller->onAnnouncement = [&](const juce::String& text) { speech.push_back(text); };

  const auto press = [&](int key, int modifiers = 0) {
    speech.clear();
    CHECK(controller->handleKeyPress(juce::KeyPress(key, juce::ModifierKeys(modifiers), 0)));
  };
  const auto command = [&](juce::CommandID id) {
    speech.clear();
    CHECK(controller->executeCommand(id));
  };
  const auto expectSpeech = [&](const juce::String& text) {
    CHECK(speech.size() == 1);
    CHECK(speech.front() == text);
  };
  const auto chordSpeech = [](const juce::String& format, const juce::String& time) {
    return format.replace("{chord}", "C").replace("{time}", time);
  };
  const auto item = TR("a11y.chord_item");
  const auto undo = [&](const juce::String& name, const char* before = "00:00.000",
                        const char* after = "00:00.000") {
    const auto edited = project.getChordBoundaries();
    CHECK(controller->getFocusSummaryString() == chordSpeech(item, after));
    CHECK(history.canUndo() && history.getUndoName() == name);
    CHECK(!history.undo()); // No audio resynthesis for chord edits.
    CHECK(project.getChordBoundaries() == original);
    CHECK(controller->getFocusSummaryString() == chordSpeech(item, before));
    CHECK(!history.canUndo() && history.canRedo());
    CHECK(!history.redo());
    CHECK(project.getChordBoundaries() == edited);
    CHECK(controller->getFocusSummaryString() == chordSpeech(item, after));
    CHECK(history.canUndo() && !history.canRedo());
    history.undo();
    CHECK(project.getChordBoundaries() == original);
    CHECK(controller->getFocusSummaryString() == chordSpeech(item, before));
  };
  const int left = juce::KeyPress::leftKey, right = juce::KeyPress::rightKey;
  const int ctrl = juce::ModifierKeys::ctrlModifier;
  const int ctrlShift = ctrl | juce::ModifierKeys::shiftModifier;

  command(CommandIDs::a11yToggleChordMode);
  expectSpeech(TR("a11y.chord_mode_on"));
  press(right);
  expectSpeech(chordSpeech(item, "00:00.000"));
  CHECK(previewRequests == 1 && lastPreviewStart == 0 && lastPreviewEnd > 0);
  const int ctrlAlt = ctrl | juce::ModifierKeys::altModifier;
  speech.clear();
  for (int key : {left, right, juce::KeyPress::upKey, juce::KeyPress::downKey})
    CHECK(!controller->handleKeyPress(juce::KeyPress(key, ctrlAlt, 0)));
  CHECK(speech.empty() && previewRequests == 1);
  roll.setCursorTime(0.20);
  CHECK(controller->handleKeyPress(juce::KeyPress('9', ctrlAlt, ']')));
  CHECK(std::abs(roll.getCursorTime() - 0.30) < 1.0e-6);
  CHECK(controller->handleKeyPress(juce::KeyPress('8', ctrlAlt, '[')));
  CHECK(std::abs(roll.getCursorTime() - 0.20) < 1.0e-6);
  CHECK(controller->getFocusSummaryString() == chordSpeech(item, "00:00.000"));

  command(CommandIDs::a11yToggleChordMode);
  press(right);
  const auto selected = roll.getPolyphonicLayer().getSelection();
  CHECK(selected.size() == 1);
  command(CommandIDs::a11yToggleChordMode);
  press(right);
  const auto edits = project.getPolyphonicEdits();
  for (auto property : {CommandIDs::a11yPropFormant, CommandIDs::a11yPropVibrato, CommandIDs::a11yPropPitch})
  {
    command(property);
    press(juce::KeyPress::downKey, ctrlShift);
    expectSpeech(TR("a11y.chord_mode_blocked_edit"));
  }
  press(juce::KeyPress::upKey, ctrl);
  expectSpeech(TR("a11y.chord_mode_blocked_edit"));
  press(juce::KeyPress::downKey, juce::ModifierKeys::altModifier | juce::ModifierKeys::shiftModifier);
  expectSpeech(TR("a11y.chord_mode_blocked_edit"));
  press(juce::KeyPress::deleteKey);
  expectSpeech(TR("a11y.chord_mode_blocked_edit"));
  for (auto blocked : {CommandIDs::a11yCorrectPitchMacro, CommandIDs::a11ySnapPitch, CommandIDs::a11yResetProperty,
                       CommandIDs::a11yResetAllEdits, CommandIDs::a11yNudgePitchUpChromatic,
                       CommandIDs::a11yNudgePitchDownChromatic})
  {
    command(blocked);
    expectSpeech(TR("a11y.chord_mode_blocked_edit"));
  }
  controller->flushPendingCommit();
  CHECK(roll.getPolyphonicLayer().getSelection() == selected);
  CHECK(project.getPolyphonicEdits() == edits);
  CHECK(project.getChordBoundaries() == original);
  CHECK(!history.canUndo());
  // P auditions the full focused chord span
  const int previewsBeforeAudition = previewRequests;
  command(CommandIDs::a11yPreviewNote);
  CHECK(previewRequests == previewsBeforeAudition + 1);
  expectSpeech(chordSpeech(item, "00:00.000"));
  press(left);
  CHECK(speech.empty());
  press(right);
  expectSpeech(chordSpeech(item, "00:00.300"));
  press(juce::KeyPress::endKey, ctrl);
  expectSpeech(chordSpeech(item, "00:00.380"));
  CHECK(controller->getFocusSummaryString() == speech.front());
  press(right);
  CHECK(speech.empty());
  press(left);
  expectSpeech(chordSpeech(item, "00:00.300"));
  press(juce::KeyPress::homeKey, ctrl);
  expectSpeech(chordSpeech(item, "00:00.000"));

  roll.setCursorTime(0.10);
  command(CommandIDs::a11ySplitNote);
  CHECK(project.getChordBoundaries() == (std::vector<double>{0.0, 0.10, 0.30, 0.38, 0.80}));
  expectSpeech(chordSpeech(TR("a11y.chord_split"), "00:00.100"));
  undo(TR("chord_track.split"), "00:00.000", "00:00.100");

  // A split past the original midpoint exposes focus drift on redo.
  roll.setCursorTime(0.22);
  command(CommandIDs::a11ySplitNote);
  CHECK(project.getChordBoundaries() == (std::vector<double>{0.0, 0.22, 0.30, 0.38, 0.80}));
  undo(TR("chord_track.split"), "00:00.000", "00:00.220");

  press(juce::KeyPress::homeKey, ctrl);
  roll.setCursorTime(0.80);
  command(CommandIDs::a11ySplitNote);
  CHECK(project.getChordBoundaries() == (std::vector<double>{0.0, 0.15, 0.30, 0.38, 0.80}));
  expectSpeech(chordSpeech(TR("a11y.chord_split"), "00:00.150"));
  undo(TR("chord_track.split"), "00:00.000", "00:00.150");

  press(juce::KeyPress::homeKey, ctrl);
  command(CommandIDs::a11yMergeNotes);
  CHECK(project.getChordBoundaries() == (std::vector<double>{0.0, 0.38, 0.80}));
  expectSpeech(chordSpeech(TR("a11y.chord_merged"), "00:00.000"));
  undo(TR("chord_track.merge"));
  press(right);
  command(CommandIDs::a11yMergeNotes);
  CHECK(project.getChordBoundaries() == (std::vector<double>{0.0, 0.38, 0.80}));
  CHECK(controller->getFocusSummaryString() == chordSpeech(item, "00:00.000"));
  undo(TR("chord_track.merge"), "00:00.300");

  // Moving shared boundary right clamps so the next chord [0.30, 0.38] keeps at least 50 ms.
  press(juce::KeyPress::homeKey, ctrl);
  press(right, ctrl);
  CHECK(std::abs(project.getChordBoundaries()[1] - 0.33) < 1.0e-6);
  expectSpeech("00:00.330 " + TR("a11y.limit"));
  undo(TR("chord_track.resize"));
  press(left, ctrl);
  CHECK(std::abs(project.getChordBoundaries()[1] - 0.25) < 1.0e-6);
  expectSpeech("00:00.250");
  undo(TR("chord_track.resize"));
  press(juce::KeyPress::endKey, ctrl);
  press(left, ctrlShift);
  CHECK(std::abs(project.getChordBoundaries()[2] - 0.35) < 1.0e-6);
  expectSpeech("00:00.350 " + TR("a11y.limit"));
  undo(TR("chord_track.resize"), "00:00.380", "00:00.350");
  press(right, ctrlShift);
  CHECK(std::abs(project.getChordBoundaries()[2] - 0.43) < 1.0e-6);
  expectSpeech("00:00.430");
  undo(TR("chord_track.resize"), "00:00.380", "00:00.430");
  press(left);
  press(left, ctrl);
  CHECK(std::abs(project.getChordBoundaries()[2] - original[1] - 0.05) < 1.0e-6);
  expectSpeech("00:00.350 " + TR("a11y.limit"));
  undo(TR("chord_track.resize"), "00:00.300", "00:00.300");
  press(right, ctrlShift);
  CHECK(std::abs(original[2] - project.getChordBoundaries()[1] - 0.05) < 1.0e-6);
  expectSpeech("00:00.330 " + TR("a11y.limit"));
  undo(TR("chord_track.resize"), "00:00.300", "00:00.330");

  CHECK(juce::Component::getCurrentlyModalComponent() == nullptr);
  command(CommandIDs::a11yRestoreMenu);
  auto* menu = juce::Component::getCurrentlyModalComponent();
  CHECK(menu != nullptr);
  menu->exitModalState(1); // Select Detect Again through the asynchronous menu callback.
  for (int i = 0; i < 50 && !history.canUndo(); ++i)
    juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
  CHECK(project.getChordBoundaries().empty());
  undo(TR("chord_track.detect_again"), "00:00.300");

  // Doubling a minimum-length chord moves its midpoint onto the old end.
  project.setChordBoundaries({0.0, 0.05, 0.30});
  press(juce::KeyPress::homeKey, ctrl);
  press(right, ctrl);
  CHECK(project.getChordBoundaries() == (std::vector<double>{0.0, 0.10, 0.30}));
  history.undo();
  CHECK(project.getChordBoundaries() == (std::vector<double>{0.0, 0.05, 0.30}));
  CHECK(controller->getFocusSummaryString() == chordSpeech(item, "00:00.000"));
  history.redo();
  CHECK(project.getChordBoundaries() == (std::vector<double>{0.0, 0.10, 0.30}));
  CHECK(controller->getFocusSummaryString() == chordSpeech(item, "00:00.000"));
  history.undo();

  project.setChordBoundaries({0.0, 0.03});
  command(CommandIDs::a11ySplitNote);
  expectSpeech(TR("a11y.chord_too_short"));
  command(CommandIDs::a11yMergeNotes);
  expectSpeech(TR("a11y.chord_cannot_merge"));
  CHECK(!history.canUndo());
  project.setChordBoundaries({});
  command(CommandIDs::a11yRestoreMenu);
  expectSpeech(TR("a11y.chord_already_detected"));
  project.setChordBoundaries(original);

  roll.setPolyphonicAssignmentMode(true);
  command(CommandIDs::a11yToggleChordMode);
  expectSpeech(TR("a11y.leave_assignment_mode"));
  command(CommandIDs::a11ySplitNote);
  CHECK(speech.empty());
  CHECK(project.getChordBoundaries() == original);
  roll.setPolyphonicAssignmentMode(false);
  command(CommandIDs::a11yToggleChordMode);
  expectSpeech(TR("a11y.chord_mode_on"));

  roll.setHostChords({{0.0, 0.80, polyphonic::parseChord("C").value(), "C"}});
  roll.setChordTrackHostOnly(true);
  CHECK(roll.isChordLaneVisible());
  for (auto id : {CommandIDs::a11ySplitNote, CommandIDs::a11yMergeNotes, CommandIDs::a11yRestoreMenu})
  {
    command(id);
    expectSpeech(TR("a11y.host_chords_readonly"));
  }
  press(right, ctrl);
  expectSpeech(TR("a11y.host_chords_readonly"));
  CHECK(project.getChordBoundaries() == original);
  CHECK(!history.canUndo());

  roll.setChordTrackEnabled(false);
  CHECK(!roll.isChordLaneVisible());
  press(right);
  CHECK(roll.getPolyphonicLayer().getSelection().size() == 1);
  const auto firstNote = roll.getPolyphonicLayer().getSelection();
  roll.setChordTrackEnabled(true);
  command(CommandIDs::a11yToggleChordMode);
  expectSpeech(TR("a11y.chord_mode_on"));
  command(CommandIDs::a11yToggleChordMode);
  expectSpeech(TR("a11y.chord_mode_off"));
  press(right);
  CHECK(roll.getPolyphonicLayer().getSelection().size() == 1);
  CHECK(roll.getPolyphonicLayer().getSelection() != firstNote);

  roll.setHostChords({});
  roll.setChordTrackHostOnly(false);
  command(CommandIDs::a11yToggleChordMode);
  press(juce::KeyPress::endKey, ctrl);
  roll.setProject(nullptr);
  CHECK(controller->getFocusSummaryString() == TR("a11y.no_audio"));
  press(right);
  expectSpeech(TR("a11y.no_audio"));
  CHECK(!controller->executeCommand(CommandIDs::a11yToggleChordMode));

  Project empty;
  auto silentTake = std::make_shared<PolyphonicTake>();
  silentTake->analysis = std::make_shared<polyphonic::Analysis>();
  empty.setPolyphonicTake(silentTake);
  roll.setProject(&empty);
  CHECK(roll.isChordLaneVisible());
  command(CommandIDs::a11yToggleChordMode);
  expectSpeech(TR("a11y.chord_mode_on"));
  press(right);
  expectSpeech(TR("a11y.no_chords"));
  press(left, ctrl);
  expectSpeech(TR("a11y.no_chords"));
  command(CommandIDs::a11ySplitNote);
  expectSpeech(TR("a11y.no_chords"));
  CHECK(empty.getChordBoundaries().empty() && !history.canUndo());
  roll.setProject(&project);
  press(right);
  CHECK(roll.getPolyphonicLayer().getSelection() == selected);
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
  const auto ctrl = juce::ModifierKeys::ctrlModifier;
  CHECK(controller->handleKeyPress(juce::KeyPress(juce::KeyPress::endKey, ctrl, 0)));
  CHECK(project.getNotes()[2].isSelected());
  const int previewsAtEnd = previewCount;
  // Repeating Right arrow on the last note stays silent (does not re-audition)
  CHECK(controller->handleKeyPress(juce::KeyPress(juce::KeyPress::rightKey)));
  CHECK(previewCount == previewsAtEnd);

  CHECK(controller->handleKeyPress(juce::KeyPress(juce::KeyPress::homeKey, ctrl, 0)));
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

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;
  testMusicalSpeechFormatter();
  testLocalizationKeys();
  testControllerNavigationCoalescingAndUndo();
  testMouseDownFlushAndPolySelectionGuard();
  testChordLaneAccessibility();
  testEdgesChromaticOutOfTuneAndCursorSplit();
  std::cout << "AccessibilityTests: ALL PASSED\n";
  return 0;
}
