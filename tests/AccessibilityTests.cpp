#include "../Source/UI/Accessibility/MusicalSpeechFormatter.h"
#include "../Source/UI/Accessibility/PianoRollAccessibilityController.h"
#include "../Source/UI/PianoRollComponent.h"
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
    roll.setEditMode(EditMode::PitchDrawing);
    CHECK(!controller->handleKeyPress(juce::KeyPress(juce::KeyPress::returnKey, 0, 0)));
    CHECK(!roll.hasUnappliedDrawing() && !history.canUndo());
    roll.setEditMode(EditMode::Select);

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

static void testPitchDrawingAccessibility()
{
  Project project;
  auto& audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.f0.assign(80, 440.0f);
  audio.melSpectrogram.resize(audio.f0.size());
  audio.baseF0 = audio.f0;
  audio.basePitch.assign(80, 69.0f);
  audio.deltaPitch.assign(80, 0.0f);
  project.addNote(Note(5, 65, 69.0f));
  PitchUndoManager history;
  juce::String speech;
  int renders = 0;
  PianoRollComponent roll;
  roll.setSize(800, 400);
  roll.setProject(&project);
  roll.setUndoManager(&history);
  roll.setEditMode(EditMode::PitchDrawing);
  auto* controller = roll.getAccessibilityController();
  auto* handler = roll.getPitchDrawingHandler();
  CHECK(controller && handler);
  controller->onAnnouncement = [&](const juce::String& text) { speech = text; };
  roll.onPitchPreviewRenderRequested = [&] { ++renders; };
  using Key = juce::KeyPress;
  const int ctrl = juce::ModifierKeys::ctrlModifier;
  const int shift = juce::ModifierKeys::shiftModifier;
  const auto press = [&](int code, int mods = 0) {
    speech.clear();
    CHECK(controller->handleKeyPress(Key(code, mods, 0)));
  };
  press(Key::rightKey);
  CHECK(project.getNotes()[0].isSelected());
  const auto originalF0 = audio.f0;
  const auto originalBase = audio.basePitch;
  const auto originalDelta = audio.deltaPitch;
  press(Key::returnKey);
  CHECK(roll.hasUnappliedDrawing());
  CHECK(handler->getAnchors().size() == 1);
  CHECK(handler->getAnchors()[0].frame == 35);
  CHECK(speech.startsWith("Point 1 of 1,") && speech == controller->getFocusSummaryString());
  press(Key::returnKey, shift);
  CHECK(handler->getAnchors().size() == 2);
  CHECK(speech.startsWith("Point 2 of 2,"));
  press(Key::rightKey);
  CHECK(speech.isEmpty());
  press(Key::leftKey);
  CHECK(speech.startsWith("Point 1 of 2,"));
  press(Key::leftKey);
  CHECK(speech.isEmpty());
  press(Key::rightKey);
  CHECK(speech.startsWith("Point 2 of 2,"));
  const int beforeMoves = renders;
  press(Key::rightKey, ctrl);
  CHECK(handler->getAnchors()[1].frame == 43);
  press(Key::rightKey, ctrl | shift);
  CHECK(handler->getAnchors()[1].frame == 44);
  press(Key::homeKey, ctrl);
  CHECK(speech.startsWith("Point 1 of 2,"));
  for (int i = 0; i < 3; ++i)
    press(Key::rightKey, ctrl);
  CHECK(handler->getAnchors()[0].frame == 43);
  CHECK(speech.endsWith(" (limit)"));
  press(Key::upKey, ctrl);
  CHECK(speech == "A#4 0.0 cents");
  CHECK(handler->getAnchors()[0].midi == 70.0f);
  press(Key::upKey, ctrl | shift);
  CHECK(std::abs(handler->getAnchors()[0].midi - 70.05f) < 1.0e-4f);
  press(Key::upKey, juce::ModifierKeys::altModifier | shift);
  CHECK(std::abs(handler->getAnchors()[0].midi - 82.05f) < 1.0e-4f);
  CHECK(handler->isPreviewPending() && renders == beforeMoves);
  controller->flushPendingCommit();
  CHECK(!handler->isPreviewPending() && renders == beforeMoves + 1);
  for (auto command : {CommandIDs::a11ySplitNote, CommandIDs::a11yMergeNotes,
                       CommandIDs::a11yResetAllEdits, CommandIDs::a11ySnapPitch,
                       CommandIDs::a11yCorrectPitchMacro, CommandIDs::a11yNudgePitchUpChromatic,
                       CommandIDs::a11yNudgePitchDownChromatic, CommandIDs::a11yRestoreMenu})
  {
    speech.clear();
    CHECK(controller->executeCommand(command));
    CHECK(speech == "Apply or cancel pitch drawing first");
    CHECK(project.getNotes().size() == 1);
  }
  // P auditions the note containing the focused anchor even when no note is selected.
  project.deselectAllNotes();
  int previewStart = -1, previewEnd = -1;
  roll.onPreviewRegionRequested = [&](int sf, int ef) { previewStart = sf; previewEnd = ef; };
  speech.clear();
  CHECK(controller->executeCommand(CommandIDs::a11yPreviewNote));
  CHECK(previewStart == 5 && previewEnd == 65 && speech.startsWith("Preview "));
  // Cancelling with a pending coalesced preview must not run an extra throwaway render first.
  const int rendersBeforeCancel = renders;
  press(Key::downKey, ctrl);
  CHECK(handler->isPreviewPending() && renders == rendersBeforeCancel);
  press(Key::escapeKey);
  CHECK(!roll.hasUnappliedDrawing() && !handler->isPreviewPending());
  CHECK(renders == rendersBeforeCancel + 1);
  CHECK(audio.f0 == originalF0 && audio.basePitch == originalBase && audio.deltaPitch == originalDelta);
  CHECK(!history.canUndo());

  press(Key::returnKey);
  press(Key::insertKey);
  press(Key::upKey, ctrl);
  press(Key::returnKey);
  CHECK(speech == "Pitch drawing applied");
  CHECK(!roll.hasUnappliedDrawing() && history.canUndo());
  CHECK(!project.getNotes()[0].getBakedDeltaPitch().empty());
  CHECK(std::abs(audio.basePitch[39] + audio.deltaPitch[39] - 70.0f) < 1.0e-4f);
  const auto drawnF0 = audio.f0;
  const auto drawnBase = audio.basePitch;
  const auto drawnDelta = audio.deltaPitch;
  const auto drawnBaked = project.getNotes()[0].getBakedDeltaPitch();
  CHECK(std::abs(drawnF0[39] - 466.164f) < 0.01f);
  history.undo();
  CHECK(project.getNotes()[0].getBakedDeltaPitch().empty());
  CHECK(project.getNotes()[0].getMidiNote() == 69.0f);
  CHECK(audio.f0 == originalF0 && audio.basePitch == originalBase && audio.deltaPitch == originalDelta);
  CHECK(!history.canUndo() && history.canRedo());
  history.redo();
  CHECK(history.canUndo() && !history.canRedo());
  CHECK(audio.f0 == drawnF0 && audio.basePitch == drawnBase && audio.deltaPitch == drawnDelta);
  CHECK(project.getNotes()[0].getBakedDeltaPitch() == drawnBaked);
  history.undo();
  press(Key::returnKey);
  press(Key::deleteKey);
  CHECK(!roll.hasUnappliedDrawing() && !history.canUndo());
  CHECK(speech == "Pitch drawing cancelled");
}

static void testPitchDrawingEdges()
{
  Project empty, project;
  auto& audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.waveform.setSize(1, SAMPLE_RATE);
  audio.f0.assign(80, 440.0f);
  audio.melSpectrogram.resize(80);
  audio.baseF0 = audio.f0;
  audio.basePitch.assign(80, 69.0f);
  audio.deltaPitch.assign(80, 0.0f);
  project.addNote(Note(0, 40, 69.0f));
  project.addNote(Note(40, 80, 69.0f));
  const auto originalF0 = audio.f0;
  PitchUndoManager history;
  juce::String speech;
  int renders = 0;
  PianoRollComponent roll;
  roll.setSize(800, 400);
  roll.setProject(&empty);
  roll.setUndoManager(&history);
  roll.setEditMode(EditMode::PitchDrawing);
  auto* controller = roll.getAccessibilityController();
  auto* handler = roll.getPitchDrawingHandler();
  CHECK(controller && handler);
  controller->onAnnouncement = [&](const juce::String& text) { speech = text; };
  roll.onPitchPreviewRenderRequested = [&] { ++renders; };
  using Key = juce::KeyPress;
  const int ctrl = juce::ModifierKeys::ctrlModifier;
  const int alt = juce::ModifierKeys::altModifier;
  const int octave = alt | juce::ModifierKeys::shiftModifier;
  const auto press = [&](int code, int mods = 0) {
    speech.clear();
    CHECK(controller->handleKeyPress(Key(code, mods, 0)));
  };
  press(Key::returnKey);
  CHECK(speech == "No vocal note frame available for a new point");
  CHECK(!roll.hasUnappliedDrawing() && !handler->isPreviewPending() && !history.canUndo());
  roll.setProject(&project);
  press(Key::rightKey);
  press(Key::returnKey);
  press(Key::insertKey);
  press(Key::insertKey);
  press(Key::upKey, ctrl);
  press(Key::leftKey);
  CHECK(handler->getAnchors().size() == 3 && speech.startsWith("Point 2 of 3,"));
  press(Key::deleteKey);
  const auto pair = handler->getAnchors();
  CHECK(pair.size() == 2);
  CHECK(pair[0].frame == 20 && pair[0].midi == 69.0f);
  CHECK(pair[1].frame == 28 && pair[1].midi == 70.0f);
  CHECK(speech.startsWith("Point 2 of 2,") && speech == controller->getFocusSummaryString());
  press(Key::deleteKey);
  CHECK(handler->getAnchors().size() == 1);
  CHECK(handler->getAnchors()[0].frame == 20 && handler->getAnchors()[0].midi == 69.0f);
  CHECK(speech.startsWith("Point 1 of 1,") && speech == controller->getFocusSummaryString());
  press(Key::deleteKey);
  CHECK(speech == "Pitch drawing cancelled" && handler->getAnchors().empty());
  CHECK(!roll.hasUnappliedDrawing() && audio.f0 == originalF0 && !history.canUndo());

  press(Key::returnKey);
  for (int i = 0; i < 6; ++i)
    press(Key::leftKey, ctrl);
  CHECK(handler->getAnchors()[0].frame == 0 && speech.endsWith(" (limit)"));
  for (int i = 0; i < 4; ++i)
    press(Key::upKey, octave);
  CHECK(handler->getAnchors()[0].midi == 96.0f && speech.endsWith(" (limit)"));
  controller->flushPendingCommit();
  CHECK(std::isfinite(audio.f0.front()) && audio.f0.front() > 2000.0f);
  for (int i = 0; i < 21; ++i)
    press(Key::rightKey, ctrl);
  CHECK(handler->getAnchors()[0].frame == 79 && speech.endsWith(" (limit)"));
  for (int i = 0; i < 7; ++i)
    press(Key::downKey, octave);
  CHECK(handler->getAnchors()[0].midi == 24.0f && speech.endsWith(" (limit)"));
  controller->flushPendingCommit();
  CHECK(std::isfinite(audio.f0.back()) && std::abs(audio.f0.back() - 32.703f) < 0.01f);

  roll.setTimelineDisplayMode(TimelineDisplayMode::Time);
  roll.setCursorTime(0.0);
  const auto focus = controller->getFocusSummaryString();
  CHECK(!controller->handleKeyPress(Key(Key::rightKey, ctrl | alt, 0)));
  CHECK(!controller->handleKeyPress(Key(Key::upKey, ctrl | alt, 0)));
  CHECK(!controller->handleKeyPress(Key('Q', 0, 'q')));
  roll.isCommandKeyMapped = [](const Key& key) { return key.getKeyCode() == Key::upKey; };
  CHECK(!roll.keyPressed(Key(Key::upKey, 0, 0)));
  roll.isCommandKeyMapped = nullptr;
  CHECK(controller->handleKeyPress(Key('9', ctrl | alt, ']')));
  CHECK(std::abs(roll.getCursorTime() - 0.1) < 1.0e-6);
  CHECK(controller->handleKeyPress(Key('8', ctrl | alt, '[')));
  CHECK(roll.getCursorTime() == 0.0 && controller->getFocusSummaryString() == focus);
  CHECK(project.getNotes()[0].isSelected() && !project.getNotes()[1].isSelected());

  const auto checkCancelled = [&] {
    const int beforeFlush = renders;
    roll.flushPendingAccessibilityCommit();
    CHECK(renders == beforeFlush && !handler->isPreviewPending());
    CHECK(!roll.hasUnappliedDrawing() && handler->getAnchors().empty());
    CHECK(audio.f0 == originalF0 && !history.canUndo());
    CHECK(!controller->getFocusSummaryString().startsWith("Point "));
  };
  press(Key::upKey, ctrl);
  CHECK(handler->isPreviewPending());
  roll.setEditMode(EditMode::Select);
  checkCancelled();
  press(Key::rightKey);
  CHECK(!project.getNotes()[0].isSelected() && project.getNotes()[1].isSelected());
  roll.setEditMode(EditMode::PitchDrawing);
  for (Project* next : {&empty, static_cast<Project*>(nullptr)})
  {
    press(Key::returnKey);
    press(Key::downKey, ctrl);
    CHECK(handler->isPreviewPending() && roll.hasUnappliedDrawing());
    roll.setProject(next);
    checkCancelled();
    CHECK(empty.getAudioData().f0.empty());
    roll.setProject(&project);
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
  CHECK(controller->handleKeyPress(
      juce::KeyPress(juce::KeyPress::endKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(project.getNotes()[2].isSelected());
  const int previewsAtEnd = previewCount;
  // Repeating Right arrow on the last note stays silent (does not re-audition)
  CHECK(controller->handleKeyPress(juce::KeyPress(juce::KeyPress::rightKey)));
  CHECK(previewCount == previewsAtEnd);

  CHECK(controller->handleKeyPress(
      juce::KeyPress(juce::KeyPress::homeKey, juce::ModifierKeys::ctrlModifier, 0)));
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
  testPitchDrawingAccessibility();
  testPitchDrawingEdges();
  testEdgesChromaticOutOfTuneAndCursorSplit();
  std::cout << "AccessibilityTests: ALL PASSED\n";
  return 0;
}
