#include "../Source/UI/Accessibility/MusicalSpeechFormatter.h"
#include "../Source/UI/Accessibility/PianoRollAccessibilityController.h"
#include "../Source/UI/Accessibility/ScreenReaderAnnouncer.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/Localization.h"
#include "TestAssert.h"

#include <cmath>
#include <iostream>

using AccessibilityUI::MusicalSpeechFormatter;
using AccessibilityUI::PianoRollAccessibilityController;

// Capture speech at the static library boundary without requiring a running screen reader.
static juce::String lastAnnouncement;

bool AccessibilityUI::ScreenReaderAnnouncer::isScreenReaderActive() noexcept
{
  return false;
}

void AccessibilityUI::ScreenReaderAnnouncer::announce(juce::Component&, const juce::String& message, bool)
{
  lastAnnouncement = message;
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

static void testPositionGuardsAndLimits()
{
  Project empty, project;
  auto& audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.f0.assign(56, 440.0f);
  audio.basePitch.assign(56, 69.0f);
  audio.deltaPitch.assign(56, 0.0f);
  audio.melSpectrogram.resize(56);
  audio.segmentChunkRanges = {{5, 51}};
  project.setTimelineDisplayMode(TimelineDisplayMode::Time);
  project.addNote(Note(5, 25, 69.0f));
  project.addNote(Note(31, 51, 72.0f));
  PitchUndoManager history;
  PianoRollComponent roll;
  roll.setSize(800, 400);
  roll.setUndoManager(&history);
  CHECK(roll.getAccessibilityController() != nullptr);
  auto& controller = *roll.getAccessibilityController();
  const juce::KeyPress enter(juce::KeyPress::returnKey);
  const int coarse = juce::ModifierKeys::altModifier | juce::ModifierKeys::shiftModifier;
  const juce::KeyPress later(juce::KeyPress::upKey, coarse, 0);
  const juce::KeyPress earlier(juce::KeyPress::downKey, coarse, 0);
  for (auto* current : {&empty, &project})
  {
    roll.setProject(current);
    CHECK(controller.executeCommand(CommandIDs::a11yPropVibrato));
    CHECK(controller.handleKeyPress(enter));
    CHECK(lastAnnouncement == TR("param.no_selection"));
    CHECK(controller.executeCommand(CommandIDs::a11yPropNoteDuration));
    CHECK(controller.executeCommand(CommandIDs::a11yNextProperty));
    CHECK(!controller.handleKeyPress(enter));
    lastAnnouncement.clear();
    CHECK(controller.handleKeyPress(later));
    CHECK(lastAnnouncement == TR("param.no_selection"));
    CHECK(!history.canUndo());
  }

  const auto checkLimit = [&](int index, const juce::KeyPress& key, int start)
  {
    auto& notes = project.getNotes();
    notes[0].setSelected(index == 0);
    notes[1].setSelected(index == 1);
    const int otherStart = index == 0 ? 31 : 5;
    CHECK(controller.handleKeyPress(key));
    CHECK(notes[index].getStartFrame() == start && notes[index].getEndFrame() == start + 20);
    lastAnnouncement.clear();
    CHECK(controller.handleKeyPress(key));
    CHECK(lastAnnouncement.endsWith(" (limit)"));
    CHECK(notes[index].getStartFrame() == start && notes[index].getEndFrame() == start + 20);
    CHECK(notes[1 - index].getStartFrame() == otherStart);
    CHECK(notes[1 - index].getEndFrame() == otherStart + 20);
    CHECK(history.undo());
    CHECK(!history.canUndo());
    CHECK(notes[index].getStartFrame() == (index == 0 ? 5 : 31));
  };
  checkLimit(0, earlier, 0);
  checkLimit(0, later, 10); // Preserve one frame of rest before the next note.
  checkLimit(1, later, 36);
  roll.setProject(nullptr);
  CHECK(!controller.handleKeyPress(later));
  CHECK(controller.executeCommand(CommandIDs::a11yPropPitch));
  CHECK(!controller.handleKeyPress(enter));
  CHECK(!history.canUndo());
}

static void testStage2EditingParity()
{
  auto& localization = Localization::getInstance();
  localization.setLanguage("en");
  CHECK(TR("a11y.prop.note_position") == "Note Position");
  localization.setLanguage("ru");
  const auto russianPosition = TR("a11y.prop.note_position");
  CHECK(russianPosition.isNotEmpty() && russianPosition != "Note Position");
  CHECK(russianPosition != "a11y.prop.note_position");
  localization.setLanguage("en");

  Project project;
  project.setTimelineDisplayMode(TimelineDisplayMode::Time);
  project.setPitchReferenceHz(440);
  project.setDoubleClickSnapMode(DoubleClickSnapMode::PitchCenter);
  project.getAudioData().sampleRate = SAMPLE_RATE;
  project.getAudioData().f0.assign(100, 440.0f);
  project.getAudioData().basePitch.assign(100, 60.25f);
  project.getAudioData().deltaPitch.assign(100, 0.0f);
  project.getAudioData().melSpectrogram.resize(100);
  project.getAudioData().segmentChunkRanges = {{25, 55}};
  project.addNote(Note(30, 50, 60.25f));

  PitchUndoManager history;
  PianoRollComponent roll;
  roll.setSize(800, 400);
  roll.setProject(&project);
  roll.setUndoManager(&history);
  auto* controller = roll.getAccessibilityController();
  CHECK(controller != nullptr);
  CHECK(controller->handleKeyPress(juce::KeyPress(juce::KeyPress::rightKey)));

  const auto getNote = [&]() -> Note& { return project.getNotes().front(); };
  CHECK(getNote().isSelected());
  const int start = getNote().getStartFrame();
  const int end = getNote().getEndFrame();
  const juce::KeyPress enter(juce::KeyPress::returnKey);
  const juce::KeyPress ctrlUp(juce::KeyPress::upKey, juce::ModifierKeys::ctrlModifier, 0);
  const juce::KeyPress ctrlDown(juce::KeyPress::downKey, juce::ModifierKeys::ctrlModifier, 0);
  const auto undo = [&]
  {
    CHECK(history.canUndo());
    history.undo();
  };

  CHECK(controller->executeCommand(CommandIDs::a11yPropNoteDuration));
  // Use the command bound to period to advance from Duration to Position.
  CHECK(controller->executeCommand(CommandIDs::a11yNextProperty));
  CHECK(!controller->handleKeyPress(enter));
  CHECK(controller->handleKeyPress(ctrlUp));
  const int delta = getNote().getStartFrame() - start;
  CHECK(delta == 1);
  CHECK(getNote().getEndFrame() == end + delta);
  CHECK(controller->handleKeyPress(ctrlDown));
  CHECK(getNote().getStartFrame() == start);
  CHECK(getNote().getEndFrame() == end);
  undo();
  CHECK(getNote().getStartFrame() == start + delta);
  CHECK(getNote().getEndFrame() == end + delta);
  undo();
  CHECK(getNote().getStartFrame() == start);
  CHECK(getNote().getEndFrame() == end);

  CHECK(!history.canUndo() && history.canRedo());
  CHECK(history.redo());
  CHECK(getNote().getStartFrame() == 31 && getNote().getEndFrame() == 51);
  CHECK(history.redo());
  CHECK(getNote().getStartFrame() == 30 && getNote().getEndFrame() == 50);
  CHECK(!history.canRedo() && getNote().isSelected());

  const auto checkToggle = [&](auto getter, auto off, auto on)
  {
    CHECK((getNote().*getter)() == off);
    CHECK(controller->handleKeyPress(enter));
    CHECK((getNote().*getter)() == on);
    CHECK(controller->handleKeyPress(enter));
    CHECK((getNote().*getter)() == off);
    undo();
    CHECK((getNote().*getter)() == on);
    undo();
    CHECK((getNote().*getter)() == off);
  };

  getNote().setVibrato(0.0f);
  CHECK(controller->executeCommand(CommandIDs::a11yPropVibrato));
  CHECK(!roll.keyPressed(enter)); // No screen reader.
  for (int mod : {juce::ModifierKeys::shiftModifier, juce::ModifierKeys::ctrlModifier,
                  juce::ModifierKeys::altModifier})
    CHECK(!controller->handleKeyPress(juce::KeyPress(juce::KeyPress::returnKey, mod, 0)));
  CHECK(controller->executeCommand(CommandIDs::a11yToggleBreathMode));
  CHECK(!controller->handleKeyPress(enter));
  CHECK(controller->executeCommand(CommandIDs::a11yToggleBreathMode));
  checkToggle(&Note::getVibrato, 0.0f, 1.0f);

  getNote().setPitchDrift(0.0f);
  CHECK(controller->executeCommand(CommandIDs::a11yPropPitchDrift));
  checkToggle(&Note::getPitchDrift, 0.0f, 1.0f);

  CHECK(controller->executeCommand(CommandIDs::a11yPropSibilantBalance));
  checkToggle(&Note::getSibilantBalance, 0.0f, -1.0f);

  // Cycle backward from Pitch through Smooth Right to Smooth Left.
  CHECK(controller->executeCommand(CommandIDs::a11yPropPitch));
  CHECK(controller->executeCommand(CommandIDs::a11yPrevProperty));
  CHECK(controller->executeCommand(CommandIDs::a11yPrevProperty));
  checkToggle(&Note::getSmoothLeftFrames, 0, 1);

  CHECK(controller->executeCommand(CommandIDs::a11yPropSibilantBalance));
  CHECK(controller->executeCommand(CommandIDs::a11yNextProperty));
  getNote().setTiltLeft(1.0f);
  CHECK(controller->handleKeyPress(enter));
  CHECK(getNote().getTiltLeft() == 0.0f);
  CHECK(std::abs(getNote().getMidiNote() - 59.75f) < 1.0e-4f);
  undo();
  CHECK(getNote().getTiltLeft() == 1.0f);
  CHECK(std::abs(getNote().getMidiNote() - 60.25f) < 1.0e-4f);

  CHECK(controller->executeCommand(CommandIDs::a11yPropPitch));
  CHECK(controller->handleKeyPress(enter));
  CHECK(std::abs(getNote().getAdjustedMidiNote() - 60.0f) < 1.0e-4f);
  undo();
  CHECK(std::abs(getNote().getAdjustedMidiNote() - 60.25f) < 1.0e-4f);

  // Polyphonic NoteDuration stretches end only, while NotePosition shifts both edges.
  auto analysis = std::make_shared<polyphonic::Analysis>();
  analysis->params.sampleRate = 44100.0;
  analysis->params.hop = 441;
  analysis->numFrames = 100;
  analysis->numSamples = 44100;
  polyphonic::Note polyNote;
  polyNote.id = 0;
  polyNote.startFrame = 20;
  polyNote.endFrame = 60;
  polyNote.active = true;
  // A major with a slightly sharp root for the snap and chord editor tests.
  for (float hz : {445.0f, 554.365f, 659.255f})
  {
    polyNote.id = static_cast<int>(analysis->notes.size());
    polyNote.f0.assign(static_cast<size_t>(polyNote.numFrames()), hz);
    analysis->notes.push_back(polyNote);
  }
  analysis->masks.resize(analysis->notes.size());
  auto take = std::make_shared<PolyphonicTake>();
  take->analysis = analysis;
  take->sourceRate = 44100.0;
  take->source.setSize(1, 44100);
  take->source.clear();

  Project polyProject;
  polyProject.getAudioData().sampleRate = 44100;
  polyProject.getAudioData().waveform.setSize(1, 44100);
  polyProject.getAudioData().waveform.clear();
  polyProject.setPolyphonicTake(take);
  polyProject.setTimelineDisplayMode(TimelineDisplayMode::Time);
  polyProject.setDoubleClickSnapMode(DoubleClickSnapMode::PitchCenter);
  PitchUndoManager polyHistory;
  PianoRollComponent polyRoll;
  polyRoll.setUndoManager(&polyHistory);
  polyRoll.setSize(800, 400);
  polyRoll.setProject(&polyProject);
  auto* polyController = polyRoll.getAccessibilityController();
  CHECK(polyController != nullptr && polyRoll.isPolyphonicActive());
  auto& layer = polyRoll.getPolyphonicLayer();
  CHECK(polyController->executeCommand(CommandIDs::a11yPropPitch));
  CHECK(polyController->handleKeyPress(enter));
  CHECK(lastAnnouncement == TR("param.no_selection"));
  CHECK(polyController->executeCommand(CommandIDs::a11yPropNoteDuration));
  CHECK(polyController->executeCommand(CommandIDs::a11yNextProperty));
  CHECK(polyController->handleKeyPress(ctrlDown));
  CHECK(lastAnnouncement == TR("param.no_selection") && !polyHistory.canUndo());
  CHECK(polyController->handleKeyPress(juce::KeyPress(juce::KeyPress::rightKey)));
  layer.select(0, false);
  const auto beforePoly = polyRoll.getPolyphonicLayer().getNoteInfo(0);
  CHECK(beforePoly.has_value());

  CHECK(polyController->executeCommand(CommandIDs::a11yPropNoteDuration));
  CHECK(polyController->handleKeyPress(ctrlUp));
  const auto afterDur = polyRoll.getPolyphonicLayer().getNoteInfo(0);
  CHECK(afterDur.has_value());
  CHECK(std::abs(afterDur->startSeconds - beforePoly->startSeconds) < 1.0e-4);
  CHECK(afterDur->endSeconds > beforePoly->endSeconds + 0.005);

  CHECK(polyController->executeCommand(CommandIDs::a11yNextProperty));
  CHECK(polyController->handleKeyPress(ctrlUp));
  const auto checkPosition = [&](double offset)
  {
    const auto info = layer.getNoteInfo(0);
    CHECK(info.has_value());
    CHECK(std::abs(info->startSeconds - (0.20 + offset)) < 1.0e-8);
    CHECK(std::abs(info->endSeconds - (afterDur->endSeconds + offset)) < 1.0e-8);
    CHECK(std::abs(polyProject.getPolyphonicEdits().at(0).timeOffsetSeconds - offset) < 1.0e-8);
  };
  checkPosition(0.02);
  CHECK(!polyController->handleKeyPress(enter));
  CHECK(polyController->handleKeyPress(ctrlDown));
  checkPosition(0.0);
  CHECK(polyHistory.undo());
  checkPosition(0.02);
  CHECK(polyHistory.undo());
  checkPosition(0.0);
  CHECK(polyHistory.redo());
  checkPosition(0.02);
  CHECK(polyHistory.redo());
  checkPosition(0.0);
  CHECK(!polyHistory.canRedo());

  const juce::KeyPress coarseDown(juce::KeyPress::downKey,
      juce::ModifierKeys::altModifier | juce::ModifierKeys::shiftModifier, 0);
  CHECK(polyController->handleKeyPress(coarseDown));
  CHECK(polyController->handleKeyPress(coarseDown));
  checkPosition(-0.20);
  lastAnnouncement.clear();
  CHECK(polyController->handleKeyPress(ctrlDown));
  CHECK(lastAnnouncement.endsWith(" (limit)"));
  checkPosition(-0.20);
  CHECK(polyHistory.undo());
  checkPosition(-0.10);
  CHECK(polyHistory.undo());
  checkPosition(0.0);

  CHECK(polyController->executeCommand(CommandIDs::a11yPropAmplitude));
  CHECK(!polyController->handleKeyPress(enter));
  CHECK(polyController->executeCommand(CommandIDs::a11yPropPitch));
  CHECK(beforePoly->midi > 69.1f);
  CHECK(polyController->handleKeyPress(enter));
  CHECK(std::abs(layer.getNoteInfo(0)->midi - 69.0f) < 1.0e-4f);
  CHECK(polyHistory.undo());
  CHECK(layer.getNoteInfo(0)->midi == beforePoly->midi);

  polyRoll.setChordTrackEnabled(true);
  polyRoll.addToDesktop(juce::ComponentPeer::windowIsTemporary);
  polyRoll.setVisible(true);
  CHECK(polyController->executeCommand(CommandIDs::a11yToggleChordMode));
  CHECK(polyController->handleKeyPress(enter));
  auto* editor = dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent());
  CHECK(editor != nullptr && polyRoll.isParentOf(editor));
  CHECK(editor->isVisible() && editor->getTitle() == TR("a11y.edit_chord_prompt"));
  CHECK(!polyController->handleKeyPress(enter));
  CHECK(!controller->handleKeyPress(enter));
  CHECK(layer.getNoteInfo(0)->midi == beforePoly->midi);
  editor->onEscapeKey();
  CHECK(!editor->isVisible());
  polyRoll.setPolyphonicAssignmentMode(true);
  CHECK(!polyController->handleKeyPress(enter));
  CHECK(polyController->executeCommand(CommandIDs::a11yToggleChordMode));
  CHECK(!polyController->handleKeyPress(enter));
}

static void testEdgesChromaticOutOfTuneAndCursorSplit()
{
  Project project;
  project.getAudioData().sampleRate = SAMPLE_RATE;
  project.getAudioData().f0.assign(100, 440.0f);
  project.getAudioData().basePitch.assign(100, 69.0f);
  project.getAudioData().deltaPitch.assign(100, 0.0f);
  project.getAudioData().waveform.setSize(1, SAMPLE_RATE);
  project.getAudioData().waveform.clear();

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

  const int altGr = juce::ModifierKeys::ctrlModifier | juce::ModifierKeys::altModifier;
  const int beforeArrows = previewCount;
  for (int arrow : {juce::KeyPress::leftKey, juce::KeyPress::rightKey,
                    juce::KeyPress::upKey, juce::KeyPress::downKey})
  {
    lastAnnouncement.clear();
    CHECK(!controller->handleKeyPress(juce::KeyPress(arrow, altGr, 0)));
    CHECK(project.getNotes()[1].isSelected() && previewCount == beforeArrows);
    CHECK(lastAnnouncement.isEmpty());
  }
  roll.setTimelineDisplayMode(TimelineDisplayMode::Time);
  roll.setCursorTime(0.1);
  CHECK(controller->handleKeyPress(juce::KeyPress('9', altGr, ']')));
  CHECK(std::abs(roll.getCursorTime() - 0.2) < 1.0e-6);
  CHECK(controller->handleKeyPress(juce::KeyPress('8', altGr, '[')));
  CHECK(std::abs(roll.getCursorTime() - 0.1) < 1.0e-6);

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
  testPositionGuardsAndLimits();
  testStage2EditingParity();
  testEdgesChromaticOutOfTuneAndCursorSplit();
  std::cout << "AccessibilityTests: ALL PASSED\n";
  return 0;
}
