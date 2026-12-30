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
  CHECK(TR("a11y.ref.split_vocal_only") ==
        "Splitting at reference boundary is only available in vocal mode");

  Localization::getInstance().setLanguage("es");
  CHECK(TR("a11y.toolbar") == "Barra de herramientas");
  CHECK(TR("a11y.horizontal_zoom") == "Zoom horizontal");
  CHECK(TR("a11y.restored_pitch") != "a11y.restored_pitch");

  Localization::getInstance().setLanguage("ru");
  const auto countLabel = juce::String::fromUTF8("\xd0\xbd\xd0\xbe\xd1\x82: {count} ({notes})");
  CHECK(TR("a11y.ref.multi_notes_brief") == countLabel);
  CHECK(TR("a11y.ref.multi_notes").startsWith(countLabel));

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

  const auto ctrlAlt = juce::ModifierKeys::ctrlModifier | juce::ModifierKeys::altModifier;
  for (int code : {juce::KeyPress::leftKey, juce::KeyPress::rightKey,
                   juce::KeyPress::homeKey, juce::KeyPress::endKey})
    CHECK(!controller.handleKeyPress(juce::KeyPress(code, ctrlAlt, 0)));
  CHECK(!controller.handleKeyPress(juce::KeyPress(juce::KeyPress::homeKey)));
  CHECK(!controller.handleKeyPress(juce::KeyPress(juce::KeyPress::endKey)));
  CHECK(project.getNotes()[0].isSelected());

  // Navigate to second note with Right
  CHECK(controller.handleKeyPress(juce::KeyPress(juce::KeyPress::rightKey)));
  CHECK(!project.getNotes()[0].isSelected());
  CHECK(project.getNotes()[1].isSelected());

  // Shift+Right exits breath navigation, so plain Left returns to the second note.
  CHECK(controller.executeCommand(CommandIDs::a11yToggleBreathMode));
  CHECK(controller.handleKeyPress(
      juce::KeyPress(juce::KeyPress::rightKey, juce::ModifierKeys::shiftModifier, 0)));
  CHECK(project.getNotes()[1].isSelected());
  CHECK(project.getNotes()[2].isSelected());

  CHECK(controller.handleKeyPress(juce::KeyPress(juce::KeyPress::leftKey)));
  CHECK(project.getNotes()[1].isSelected());
  CHECK(!project.getNotes()[2].isSelected());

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
    CHECK(controller->executeCommand(CommandIDs::a11ySplitAtReference));
    auto& layer = roll.getPolyphonicLayer();

    // A vocal-only property must not survive switching to a polyphonic project.
    Project vocal;
    roll.setProject(&vocal);
    CHECK(controller->executeCommand(CommandIDs::a11yPropFormant));
    roll.setProject(&project);
    CHECK(controller->handleKeyPress(
        juce::KeyPress(juce::KeyPress::homeKey, juce::ModifierKeys::ctrlModifier, 0)));
    CHECK(controller->getFocusSummaryString().contains(TR("param.pitch")));
    const auto ctrlAlt = juce::ModifierKeys::ctrlModifier | juce::ModifierKeys::altModifier;
    CHECK(!controller->handleKeyPress(juce::KeyPress(juce::KeyPress::backspaceKey, ctrlAlt, 0)));
    CHECK(layer.getNoteInfo(0) && !layer.getNoteInfo(0)->muted);

    CHECK(controller->handleKeyPress(
        juce::KeyPress(juce::KeyPress::rightKey, juce::ModifierKeys::shiftModifier, 0)));
    CHECK(layer.getSelection().size() == 2);
    CHECK(controller->getFocusSummaryString().startsWith(
        MusicalSpeechFormatter::formatPitchAndCents(67.0f, project.getPitchReferenceHz())));
    CHECK(controller->executeCommand(CommandIDs::a11yPlayheadToNote));
    const auto focused = layer.getNoteInfo(1);
    CHECK(focused && std::abs(roll.getCursorTime() - focused->startSeconds) < 1.0e-6);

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

    layer.select(1, false);
    CHECK(controller->executeCommand(CommandIDs::a11yPropNoteDuration));
    CHECK(controller->handleKeyPress(ctrlUp));
    const auto longer = layer.getNoteInfo(1);
    CHECK(longer && longer->endSeconds > info1AfterMouse->endSeconds);
    CHECK(std::abs(longer->startSeconds - info1AfterMouse->startSeconds) < 1.0e-6);

    // A higher note starting 50 microseconds earlier still sorts first.
    Project::PolyphonicEdits edits;
    edits[0].timeOffsetSeconds = info1AfterMouse->startSeconds - info0AfterMouse->startSeconds + 0.00005;
    project.setPolyphonicEdits(edits);
    const auto ordered = layer.getOrderedNotesForNavigation();
    CHECK(ordered.size() == 2 && ordered[0].key == 1 && ordered[1].key == 0);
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

static void testReferenceMismatchNavigationAndSplit()
{
  Project project;
  project.getAudioData().sampleRate = SAMPLE_RATE;
  project.getAudioData().f0.assign(140, 440.0f);
  project.getAudioData().basePitch.assign(140, 69.0f);
  project.getAudioData().deltaPitch.assign(140, 0.0f);
  project.addNote(Note(5, 25, 60.0f));
  project.addNote(Note(30, 50, 62.0f));
  project.addNote(Note(55, 85, 64.0f));
  project.addNote(Note(95, 115, 65.0f));

  PitchUndoManager history;
  PianoRollComponent roll;
  roll.setSize(800, 400);
  auto* controller = roll.getAccessibilityController();
  CHECK(controller != nullptr);
  CHECK(roll.getProject() == nullptr);
  CHECK(controller->executeCommand(CommandIDs::a11yNextReferenceMismatch));
  CHECK(controller->executeCommand(CommandIDs::a11yPrevReferenceMismatch));
  CHECK(controller->executeCommand(CommandIDs::a11ySplitAtReference));

  roll.setProject(&project);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(false);
  CHECK(controller->executeCommand(CommandIDs::a11yNextReferenceMismatch));

  juce::String speech;
  controller->onAnnouncement = [&](const juce::String& text) { speech = text; };
  const double secondSyllableStartSec = framesToSeconds(70.75f);
  auto previews = std::make_shared<std::vector<MainViewRegionPreview>>();
  MainViewRegionPreview pinned;
  pinned.key = "lead";
  pinned.name = "Lead";
  pinned.pinned = true;
  pinned.notes.push_back({framesToSeconds(5), framesToSeconds(25), 60.0f});
  pinned.notes.push_back({framesToSeconds(30) + 0.04, framesToSeconds(50), 62.0f});
  pinned.notes.push_back({framesToSeconds(55), secondSyllableStartSec, 64.0f});
  pinned.notes.push_back({secondSyllableStartSec, framesToSeconds(85), 65.0f});
  previews->push_back(pinned);
  roll.setTrackViewMode(true);
  roll.setRegionPreviews(previews);
  CHECK(controller->handleKeyPress(
      juce::KeyPress(juce::KeyPress::homeKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(project.getNotes()[0].isSelected());
  for (int index : {1, 2, 3, 1})
  {
    CHECK(controller->executeCommand(CommandIDs::a11yNextReferenceMismatch));
    CHECK(project.getSelectedNotes().size() == 1);
    CHECK(project.getNotes()[static_cast<size_t>(index)].isSelected());
  }
  for (int index : {3, 2, 1})
  {
    CHECK(controller->executeCommand(CommandIDs::a11yPrevReferenceMismatch));
    CHECK(project.getSelectedNotes().size() == 1);
    CHECK(project.getNotes()[static_cast<size_t>(index)].isSelected());
  }

  CHECK(controller->executeCommand(CommandIDs::a11yNextReferenceMismatch));
  CHECK(project.getNotes()[2].isSelected());
  CHECK(project.getNotes().size() == 4);
  CHECK(speech.contains("split at 186 ms"));
  CHECK(controller->executeCommand(CommandIDs::a11yCompareReference));
  CHECK(speech.contains("split at 186 ms"));
  CHECK(controller->executeCommand(CommandIDs::a11ySplitAtReference));
  CHECK(speech.contains("(186 ms)"));
  CHECK(project.getNotes().size() == 5);
  const int splitFrame = 71;
  CHECK(project.getSelectedNotes().size() == 1);
  CHECK(project.getSelectedNotes().front()->getStartFrame() == splitFrame);

  CHECK(controller->handleKeyPress(
      juce::KeyPress(juce::KeyPress::homeKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(project.getNotes()[0].isSelected());
  CHECK(controller->executeCommand(CommandIDs::a11ySplitAtReference));
  CHECK(project.getNotes().size() == 5);

  // Single remaining mismatch (note 1) must wrap back onto itself rather than
  // falsely claiming all notes match.
  pinned.notes.clear();
  for (size_t i = 0; i < project.getNotes().size(); ++i)
  {
    const auto& note = project.getNotes()[i];
    const double shift = (i == 1) ? 0.04 : 0.0;
    pinned.notes.push_back({framesToSeconds(note.getStartFrame()) + shift,
                            framesToSeconds(note.getEndFrame()),
                            note.getAdjustedMidiNote()});
  }
  auto singleMismatch = std::make_shared<std::vector<MainViewRegionPreview>>();
  singleMismatch->push_back(pinned);
  roll.setRegionPreviews(singleMismatch);
  CHECK(controller->executeCommand(CommandIDs::a11yNextReferenceMismatch));
  CHECK(project.getNotes()[1].isSelected());
  CHECK(controller->executeCommand(CommandIDs::a11yNextReferenceMismatch));
  CHECK(project.getNotes()[1].isSelected());

  pinned.notes.clear();
  for (const auto& note : project.getNotes())
    pinned.notes.push_back({framesToSeconds(note.getStartFrame()), framesToSeconds(note.getEndFrame()),
                            note.getAdjustedMidiNote()});
  auto matching = std::make_shared<std::vector<MainViewRegionPreview>>();
  matching->push_back(std::move(pinned));
  roll.setRegionPreviews(matching);
  CHECK(controller->handleKeyPress(
      juce::KeyPress(juce::KeyPress::homeKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(project.getNotes()[0].isSelected());
  CHECK(controller->executeCommand(CommandIDs::a11yNextReferenceMismatch));
  CHECK(project.getSelectedNotes().size() == 1);
  CHECK(project.getNotes()[0].isSelected());
}

static void testReferenceTimingAndSpeech()
{
  Project project;
  auto& audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.f0.assign(180, 440.0f);
  audio.basePitch.assign(180, 69.0f);
  audio.deltaPitch.assign(180, 0.0f);
  audio.melSpectrogram.resize(180);
  audio.segmentChunkRanges = {{43, 86}};
  project.addNote(Note(43, 86, 69.0f));
  const double s = framesToSeconds(43);
  const double e = framesToSeconds(86);
  juce::String speech;
  PitchUndoManager history;
  PianoRollComponent roll;
  roll.setSize(800, 400);
  roll.setProject(&project);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(true);
  auto* controller = roll.getAccessibilityController();
  CHECK(controller != nullptr);
  controller->onAnnouncement = [&](const juce::String& text) { speech = text; };
  CHECK(controller->handleKeyPress(
      juce::KeyPress(juce::KeyPress::homeKey, juce::ModifierKeys::ctrlModifier, 0)));
  MainViewRegionPreview pinned;
  pinned.key = "lead";
  pinned.name = "Lead";
  pinned.pinned = true;
  auto pin = [&](decltype(pinned.notes) notes)
  {
    pinned.notes = std::move(notes);
    roll.setRegionPreviews(std::make_shared<std::vector<MainViewRegionPreview>>(1, pinned));
  };
  auto run = [&](juce::CommandID command)
  {
    speech.clear();
    CHECK(controller->executeCommand(command));
    return speech;
  };
  pin({});
  CHECK(run(CommandIDs::a11yNextReferenceMismatch) == TR("a11y.ref.none"));
  pin({{s, s, 69.0f}, {e, s, 69.0f}});
  CHECK(run(CommandIDs::a11yPrevReferenceMismatch) == TR("a11y.ref.none"));

  pin({{0.0, 4.0, 40.0f}, {0.5, 1.0, 69.0f}});
  CHECK(run(CommandIDs::a11yCompareReference).contains("chord"));
  CHECK(!speech.contains("split"));
  CHECK(run(CommandIDs::a11yNextReferenceMismatch) == TR("a11y.ref.no_mismatches"));
  pin({{s - 0.2, e, 69.0f}, {s, e, 72.0f}});
  CHECK(run(CommandIDs::a11yCompareReference).contains("matches"));
  CHECK(speech.contains("start 200 ms later, end in sync"));
  CHECK(run(CommandIDs::a11yNextReferenceMismatch).contains("start 200 ms later"));
  pin({{s, e, 68.65f}, {s, e, 72.0f}});
  CHECK(run(CommandIDs::a11yCompareReference).contains("matches"));
  CHECK(run(CommandIDs::a11yPrevReferenceMismatch) == TR("a11y.ref.no_mismatches"));

  pin({{s, s + 1.0, 65.0f}, {s + 0.04, s + 1.0, 69.0f}, {s + 0.08, s + 1.0, 72.0f}});
  CHECK(run(CommandIDs::a11yCompareReference).contains("chord"));
  CHECK(run(CommandIDs::a11ySplitAtReference) == TR("a11y.ref.no_split_boundary"));
  CHECK(project.getNotes().size() == 1);
  pin({{s, e, 69.0f}, {s + 0.20, e + 1.0, 72.0f}});
  CHECK(run(CommandIDs::a11yNextReferenceMismatch) == TR("a11y.ref.no_mismatches"));
  pin({{s, e - 0.08, 69.0f}, {e - 0.08, e + 0.4, 72.0f}});
  CHECK(run(CommandIDs::a11yCompareReference).contains("end 80 ms later"));
  CHECK(run(CommandIDs::a11ySplitAtReference) == TR("a11y.ref.no_split_boundary"));

  pin({{s, framesToSeconds(65), 69.0f}, {framesToSeconds(84), e, 72.0f}});
  CHECK(run(CommandIDs::a11yCompareReference).contains("2 notes"));
  CHECK(!speech.contains("split at"));
  CHECK(run(CommandIDs::a11ySplitAtReference) == TR("a11y.ref.no_split_boundary"));
  pin({{s, framesToSeconds(65), 69.0f}, {framesToSeconds(83), e, 72.0f}});
  CHECK(run(CommandIDs::a11yCompareReference).contains("split at 464 ms"));

  pin({{s - 0.18, e + 0.22, 56.65f}});
  CHECK(run(CommandIDs::a11yCompareReference).contains("+octave +35 cents"));
  CHECK(speech.contains("start 180 ms later, end 220 ms earlier"));
  CHECK(run(CommandIDs::a11yNextReferenceMismatch).contains("reference A3, +octave +35 cents"));
  CHECK(run(CommandIDs::a11ySpeakInspector).contains("+octave"));
  CHECK(!speech.contains("+35 cents"));
  pin({{framesToSeconds(44), framesToSeconds(87), 69.0f}});
  CHECK(run(CommandIDs::a11yCompareReference).contains("start in sync, end in sync"));
  CHECK(run(CommandIDs::a11ySpeakInspector).contains("in sync"));

  pin({{s, e - 0.025, 69.0f}, {e - 0.025, e + 0.5, 72.0f}});
  CHECK(run(CommandIDs::a11yNextReferenceMismatch) == TR("a11y.ref.no_mismatches"));
  CHECK(run(CommandIDs::a11yCompareReference).contains("end 25 ms later"));
  project.getNotes().front().setMidiNote(64.0f);
  pin({{s, e, 60.0f}, {s, e, 64.0f}, {e - 0.06, e + 0.5, 67.0f}});
  const auto pitchName = [&](float midi)
  {
    return MusicalSpeechFormatter::splitMidiToNoteAndCents(midi, project.getPitchReferenceHz()).noteName;
  };
  CHECK(run(CommandIDs::a11yCompareReference).contains(
      TR("a11y.ref.chord_match").replace("{notes}", pitchName(60.0f) + ", " + pitchName(64.0f))
                               .replace("{note}", pitchName(64.0f))));
  CHECK(run(CommandIDs::a11yNextReferenceMismatch) == TR("a11y.ref.no_mismatches"));
  project.getNotes().front().setMidiNote(69.0f);

  pin({{s, e, 65.0f}, {s + 0.04, e, 69.0f}, {s + 0.08, e, 72.0f}});
  CHECK(run(CommandIDs::a11yCompareReference).contains("matches"));
  CHECK(run(CommandIDs::a11yNextReferenceMismatch).contains("start 40 ms earlier"));
  CHECK(!speech.contains("reference "));
  CHECK(run(CommandIDs::a11ySplitAtReference) == TR("a11y.ref.no_split_boundary"));

  pin({{s - 0.04, e, 69.0f}, {s + 0.20, e + 1.0, 72.0f}});
  CHECK(run(CommandIDs::a11yCompareReference).contains("chord"));
  CHECK(!speech.contains("split"));
  CHECK(run(CommandIDs::a11ySplitAtReference) == TR("a11y.ref.no_split_boundary"));

  pin({{s, e, 60.0f}, {s + 0.04, s + 0.15, 64.0f}, {s + 0.20, e, 67.0f}});
  CHECK(run(CommandIDs::a11yCompareReference).contains(
      pitchName(60.0f) + ", " + pitchName(64.0f) + ", " + pitchName(67.0f)));
  CHECK(run(CommandIDs::a11ySplitAtReference) == TR("a11y.ref.no_split_boundary"));
  CHECK(project.getNotes().size() == 1);

  const double boundary = framesToSeconds(85) - 0.025;
  pin({{s, boundary, 69.0f}, {boundary, e + 0.5, 72.0f}});
  CHECK(controller->handleKeyPress(
      juce::KeyPress(juce::KeyPress::leftKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(speech.endsWith("+25 ms"));
  pin({{s, e - 0.06, 69.0f}, {e - 0.06, e + 0.5, 72.0f}});
  CHECK(controller->handleKeyPress(
      juce::KeyPress(juce::KeyPress::rightKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(speech.endsWith("+60 ms"));

  // Vocal timing is frame-quantized; offset the melody onset from the adjusted frame.
  project.getNotes().front().setStartFrame(40);
  const double melodyStart = framesToSeconds(39) + 0.05;
  pin({{0.0, 4.0, 48.0f}, {melodyStart, e, 69.0f}});
  CHECK(controller->handleKeyPress(juce::KeyPress(juce::KeyPress::leftKey,
      juce::ModifierKeys::ctrlModifier | juce::ModifierKeys::shiftModifier, 0)));
  CHECK(project.getNotes().front().getStartFrame() == 39);
  CHECK(speech.endsWith("-50 ms"));
}

static void testReferenceVocalFragments()
{
  Project project;
  auto& audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.f0.assign(100, 440.0f);
  audio.voicedMask.assign(100, true);
  audio.breathSibilance.assign(100, 0);
  for (int i = 15; i < 30; ++i)
    audio.voicedMask[i] = false;
  for (int i = 35; i < 50; ++i)
    audio.breathSibilance[i] = 1;
  project.addNote(Note(5, 10, 69.0f));
  project.addNote(Note(15, 30, 69.0f));
  project.addNote(Note(35, 50, 69.0f));
  project.addNote(Note(55, 75, 69.0f));
  PianoRollComponent roll;
  roll.setSize(800, 400);
  roll.setProject(&project);
  roll.setTrackViewMode(true);
  auto previews = std::make_shared<std::vector<MainViewRegionPreview>>(1);
  previews->front().pinned = true;
  previews->front().name = "Lead";
  previews->front().notes.push_back({0.0, 1.0, 60.0f});
  roll.setRegionPreviews(previews);
  auto* controller = roll.getAccessibilityController();
  CHECK(controller != nullptr);
  CHECK(controller->executeCommand(CommandIDs::a11yNextReferenceMismatch));
  CHECK(project.getNotes()[3].isSelected());
  CHECK(controller->executeCommand(CommandIDs::a11yPrevReferenceMismatch));
  CHECK(project.getNotes()[3].isSelected());
}

static void testSplitSelectionTarget()
{
  for (bool inside : {false, true})
  {
    Project project;
    project.getAudioData().sampleRate = SAMPLE_RATE;
    project.getAudioData().f0.assign(100, 440.0f);
    project.getAudioData().basePitch.assign(100, 69.0f);
    project.getAudioData().deltaPitch.assign(100, 0.0f);
    project.addNote(Note(5, 25, 69.0f));
    project.addNote(Note(30, 50, 69.0f));
    project.addNote(Note(55, 75, 69.0f));
    PitchUndoManager history;
    PianoRollComponent roll;
    roll.setSize(800, 400);
    roll.setProject(&project);
    roll.setUndoManager(&history);
    auto* controller = roll.getAccessibilityController();
    CHECK(controller != nullptr);
    CHECK(controller->handleKeyPress(
        juce::KeyPress(juce::KeyPress::homeKey, juce::ModifierKeys::ctrlModifier, 0)));
    const juce::KeyPress extend(juce::KeyPress::rightKey, juce::ModifierKeys::shiftModifier, 0);
    CHECK(controller->handleKeyPress(extend));
    CHECK(controller->handleKeyPress(extend));
    CHECK(project.getSelectedNotes().size() == 3);
    roll.setCursorTime(inside ? framesToSeconds(38.25f) : 0.0);
    CHECK(controller->executeCommand(CommandIDs::a11ySplitNote));
    CHECK(project.getNotes().size() == 4);
    const int expected = inside ? 38 : 65;
    bool found = false;
    for (const auto& note : project.getNotes())
      found = found || note.getStartFrame() == expected;
    CHECK(found);
  }
}

static void testRightBracketStepsPlayhead()
{
  Project project;
  project.getAudioData().sampleRate = SAMPLE_RATE;
  project.getAudioData().f0.assign(200, 440.0f);
  project.getAudioData().basePitch.assign(200, 69.0f);
  project.getAudioData().deltaPitch.assign(200, 0.0f);
  project.addNote(Note(10, 60, 69.0f));
  PianoRollComponent roll;
  roll.setSize(800, 400);
  roll.setProject(&project);
  roll.setCursorTime(0.0);
  auto* controller = roll.getAccessibilityController();
  CHECK(controller != nullptr);
  double requestedSeek = -1.0;
  controller->onRequestSeek = [&](double t) { requestedSeek = t; };
  // ']' has ASCII code 0x5D (same as VK_APPS on Windows); with a text character
  // it must step the playhead forward rather than opening the Restore menu.
  const juce::KeyPress rightBracket(']', juce::ModifierKeys::noModifiers, ']');
  CHECK(controller->handleKeyPress(rightBracket));
  CHECK(requestedSeek > 0.0);
}

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;
  testMusicalSpeechFormatter();
  testLocalizationKeys();
  testControllerNavigationCoalescingAndUndo();
  testMouseDownFlushAndPolySelectionGuard();
  testEdgesChromaticOutOfTuneAndCursorSplit();
  testReferenceMismatchNavigationAndSplit();
  testReferenceTimingAndSpeech();
  testReferenceVocalFragments();
  testSplitSelectionTarget();
  testRightBracketStepsPlayhead();
  std::cout << "AccessibilityTests: ALL PASSED\n";
  return 0;
}
