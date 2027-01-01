#include "../Source/Plugin/ReaperCursorTracker.h"
#include "../Source/UI/Accessibility/AccessibleControlHelpers.h"
#include "../Source/UI/Accessibility/AraClipStep.h"
#include "../Source/UI/Accessibility/MusicalSpeechFormatter.h"
#include "../Source/UI/Accessibility/PianoRollAccessibilityController.h"
#include "../Source/Audio/BreathNotes.h"
#include "../Source/UI/NavigationShortcutsOverlay.h"
#include "../Source/UI/PianoRollWorkspaceView.h"
#include "../Source/UI/ParameterPanel.h"
#include "../Source/UI/MainComponent.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Undo/ChordBoundariesAction.h"
#include "../Source/UI/Components/NoteAssignmentSlider.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/Localization.h"
#include "TestAssert.h"

#include <cmath>
#include <iostream>
#include <limits>

using AccessibilityUI::MusicalSpeechFormatter;
using AccessibilityUI::PianoRollAccessibilityController;

// Substitute the platform announcer in this test executable only.
static bool readerActive = false;
static juce::String readerSpeech;

bool AccessibilityUI::ScreenReaderAnnouncer::isScreenReaderActive() noexcept
{
  return readerActive;
}

void AccessibilityUI::ScreenReaderAnnouncer::announce(juce::Component &, const juce::String &text, bool)
{
  if (readerActive)
    readerSpeech = text;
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
  CHECK(TR("a11y.ara_clip_prefix") == "Clip");
  CHECK(TR("a11y.ara_clip_switched_analyzing") != "a11y.ara_clip_switched_analyzing");
  CHECK(TR("a11y.loop_cleared_host") != "a11y.loop_cleared_host");
  CHECK(TR("a11y.ref.split_vocal_only") ==
        "Splitting at reference boundary is only available in vocal mode");
  const juce::String outsideKey = "a11y.cursor_outside_clip";
  const auto outsideEn = TR(outsideKey);
  CHECK(outsideEn.isNotEmpty() && outsideEn != outsideKey);

  Localization::getInstance().setLanguage("es");
  CHECK(TR("a11y.toolbar") == "Barra de herramientas");
  CHECK(TR("a11y.ara_clip_prefix") == "Clip");
  CHECK(TR("a11y.horizontal_zoom") == "Zoom horizontal");
  const auto outsideEs = TR(outsideKey);
  CHECK(outsideEs.isNotEmpty() && outsideEs != outsideKey && outsideEs != outsideEn);
  CHECK(TR("a11y.restored_pitch") != "a11y.restored_pitch");
  CHECK(TR("a11y.ara_clip_switched_analyzing") != "a11y.ara_clip_switched_analyzing");
  CHECK(TR("a11y.loop_cleared_host") != "a11y.loop_cleared_host");

  Localization::getInstance().setLanguage("ru");
  CHECK(TR("a11y.ara_clip_prefix") != "a11y.ara_clip_prefix");
  CHECK(TR("a11y.ara_clip_prefix") != "Clip");
  CHECK(TR("a11y.ara_clip_switched_analyzing") != "a11y.ara_clip_switched_analyzing");
  CHECK(TR("a11y.loop_cleared_host") != "a11y.loop_cleared_host");
  CHECK(TR("a11y.cmd.next_ara_clip") != "a11y.cmd.next_ara_clip");
  const auto outsideRu = TR(outsideKey);
  CHECK(outsideRu.isNotEmpty() && outsideRu != outsideKey && outsideRu != outsideEn);

  Localization::getInstance().setLanguage("ru");
  const auto countLabel = juce::String::fromUTF8("\xd0\xbd\xd0\xbe\xd1\x82: {count} ({notes})");
  CHECK(TR("a11y.ref.multi_notes_brief") == countLabel);
  CHECK(TR("a11y.ref.multi_notes").startsWith(countLabel));

  Localization::getInstance().setLanguage("en");
}

static void testStage1UiAccessibilityPolish()
{
  ParameterPanel panel;
  panel.setSize(320, 900);
  juce::Slider *brightness = nullptr;
  juce::Slider *reference = nullptr;
  for (auto *child : panel.getChildren())
  {
    auto *slider = dynamic_cast<juce::Slider *>(child);
    if (slider != nullptr && slider->getMinimum() == 75.0 && slider->getMaximum() == 200.0)
      brightness = slider;
    else if (slider != nullptr && slider->getMinimum() == 420.0 && slider->getMaximum() == 450.0)
      reference = slider;
  }
  CHECK(brightness != nullptr);
  CHECK(reference != nullptr);
  MacroSlider macroSlider;
  macroSlider.setTitle("Macro slider");
  macroSlider.setSize(200, 24);
  StyledSlider styledSlider;
  styledSlider.setTitle("Styled slider");
  styledSlider.setSize(200, 24);

  juce::Slider *sliders[] = {reference, &macroSlider, &styledSlider};
  for (auto *slider : sliders)
  {
    juce::Label *label = nullptr;
    for (auto *child : slider->getChildren())
      if ((label = dynamic_cast<juce::Label *>(child)) != nullptr)
        break;

    CHECK(label != nullptr);
    CHECK(!label->getWantsKeyboardFocus());
    CHECK(static_cast<bool>(label->onEditorShow));
    CHECK(static_cast<bool>(label->onEditorHide));

    slider->showTextBox();
    auto *editor = label->getCurrentTextEditor();
    CHECK(editor != nullptr);
    CHECK(slider->getTitle().isNotEmpty());
    CHECK(editor->getTitle() == slider->getTitle());

    label->hideEditor(true);
    CHECK(label->getCurrentTextEditor() == nullptr);
    CHECK(!label->isCurrentlyModal());
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
  }
  CHECK(brightness->getWantsKeyboardFocus());
  CHECK(!brightness->getMouseClickGrabsKeyboardFocus());

  brightness->setValue(120.0, juce::dontSendNotification);
  if (!AccessibilityUI::ScreenReaderAnnouncer::isScreenReaderActive())
  {
    brightness->keyPressed(juce::KeyPress(juce::KeyPress::homeKey));
    CHECK(brightness->getValue() == 120.0);
  }
  CHECK(AccessibilityUI::handleAccessibleSliderKeyPress(*brightness, juce::KeyPress(juce::KeyPress::upKey)));
  CHECK(brightness->getValue() == 121.0);
  CHECK(AccessibilityUI::handleAccessibleSliderKeyPress(*brightness, juce::KeyPress(juce::KeyPress::rightKey)));
  CHECK(brightness->getValue() == 122.0);
  CHECK(AccessibilityUI::handleAccessibleSliderKeyPress(*brightness, juce::KeyPress(juce::KeyPress::backspaceKey)));
  CHECK(brightness->getValue() == 100.0);
  brightness->setValue(115.0, juce::dontSendNotification);
  CHECK(AccessibilityUI::handleAccessibleSliderKeyPress(*brightness, juce::KeyPress(juce::KeyPress::deleteKey)));
  CHECK(brightness->getValue() == 100.0);

  juce::Slider continuousSlider;
  continuousSlider.setRange(0.0, 100.0);
  continuousSlider.setDoubleClickReturnValue(true, 50.0);
  continuousSlider.setValue(50.0, juce::dontSendNotification);
  CHECK(AccessibilityUI::handleAccessibleSliderKeyPress(
      continuousSlider, juce::KeyPress(juce::KeyPress::upKey, juce::ModifierKeys::shiftModifier, 0)));
  CHECK(std::abs(continuousSlider.getValue() - 50.1) < 1.0e-6);
  CHECK(AccessibilityUI::handleAccessibleSliderKeyPress(
      continuousSlider, juce::KeyPress(juce::KeyPress::deleteKey)));
  CHECK(std::abs(continuousSlider.getValue() - 50.0) < 1.0e-6);
}

static juce::Component *findByTitle(juce::Component &parent, const juce::String &title)
{
  for (auto *child : parent.getChildren())
  {
    if (child->getTitle() == title)
      return child;
    if (auto *match = findByTitle(*child, title))
      return match;
  }
  return nullptr;
}

static void testPreferencesSpaceAndCapture()
{
  const auto saved = NavigationShortcuts::getKeyMappings();
  juce::ApplicationCommandManager manager;
  juce::ApplicationCommandInfo command(12345);
  command.setInfo("Capture test", "Capture test", "Tests", 0);
  manager.registerCommand(command);
  NavigationShortcutsOverlay overlay;
  overlay.setSize(800, 700);
  overlay.getPanel().setCommandManager(&manager);
  overlay.addToDesktop(juce::ComponentPeer::windowIsTemporary);
  overlay.setVisible(true);
  overlay.toFront(true);
  juce::MessageManager::getInstance()->runDispatchLoopUntil(30);
  const juce::KeyPress space(juce::KeyPress::spaceKey);
  auto *close = findByTitle(overlay, TR("dialog.close"));
  CHECK(close != nullptr);
  int closes = 0;
  overlay.onClose = [&] { ++closes; };
  close->grabKeyboardFocus();
  CHECK(close->hasKeyboardFocus(false));
  CHECK(overlay.keyPressed(space));
  juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
  CHECK(closes == 0);
  readerActive = true;
  CHECK(overlay.keyPressed(space));
  juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
  CHECK(closes == 1);

  auto *button = findByTitle(overlay, "Capture test");
  CHECK(dynamic_cast<juce::TextButton *>(button) != nullptr);
  button->grabKeyboardFocus();
  CHECK(button->keyPressed(space));
  CHECK(readerSpeech == "Press a key to bind, or Tab to cancel");
  for (int code : {juce::KeyPress::F4Key, juce::KeyPress::tabKey})
  {
    const juce::KeyPress systemKey(code, juce::ModifierKeys::altModifier, 0);
    CHECK(!button->keyPressed(systemKey));
    CHECK(manager.getKeyMappings()->findCommandForKeyPress(systemKey) == 0);
  }
  CHECK(!button->keyPressed(juce::KeyPress(juce::KeyPress::tabKey)));
  CHECK(readerSpeech == TR("dialog.cancel"));
  CHECK(button->keyPressed(space));
  CHECK(overlay.keyPressed(space));
  CHECK(manager.getKeyMappings()->findCommandForKeyPress(space) == command.commandID);
  readerActive = false;
  NavigationShortcuts::setKeyMappings(saved);
}

static void testWorkspaceZoomTitles()
{
  auto &locale = Localization::getInstance();
  locale.setLanguage("en");
  PianoRollComponent roll;
  PianoRollWorkspaceView workspace(roll);
  std::vector<std::pair<juce::Component *, juce::String>> controls;
  for (auto key : {"a11y.horizontal_zoom", "a11y.vertical_pitch_zoom", "tooltip.blob_height",
                   "tooltip.vertical_auto_zoom", "a11y.overview"})
  {
    auto *control = findByTitle(workspace, TR(key));
    CHECK(control != nullptr);
    controls.emplace_back(control, key);
  }
  locale.setLanguage("ru");
  locale.dispatchPendingMessages();
  for (const auto &[control, key] : controls)
    CHECK(control->getTitle() == TR(key));
  locale.setLanguage("en");
}

static void testBreathPreviewAndInspector()
{
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.melSpectrogram.assign(260, std::vector<float>(1, 0.0f));
  audio.breathSibilance.assign(260, 0);
  for (int start : {100, 200})
    std::fill_n(audio.breathSibilance.begin() + start, 10, breathsibilance::Breath);
  audio.breathGainDb.assign(260, 0.0f);
  audio.breathGainDb[200] = -3.0f;
  project.addNote(Note(5, 25, 60.0f));
  PianoRollComponent roll;
  roll.setSize(800, 400);
  roll.setProject(&project);
  PianoRollAccessibilityController controller(roll);
  const juce::KeyPress right(juce::KeyPress::rightKey);
  CHECK(controller.handleKeyPress(right));
  CHECK(project.getNotes().front().isSelected());
  int start = -1, end = -1;
  roll.onPreviewRegionRequested = [&](int a, int b) { start = a; end = b; };
  juce::String speech;
  controller.onAnnouncement = [&](const juce::String &text) { speech = text; };
  CHECK(controller.executeCommand(CommandIDs::a11yToggleBreathMode));
  for (auto id : {CommandIDs::a11yPreviewNote, CommandIDs::a11ySpeakInspector})
  {
    speech.clear();
    CHECK(controller.executeCommand(id));
    CHECK(speech == TR("a11y.no_breath_selected"));
    CHECK(start == -1);
  }
  CHECK(controller.handleKeyPress(right));
  CHECK(controller.handleKeyPress(right));
  CHECK(controller.executeCommand(CommandIDs::a11yPreviewNote));
  CHECK(start == 200 && end == 210);
  speech.clear();
  CHECK(controller.executeCommand(CommandIDs::a11ySpeakInspector));
  CHECK(speech.contains("Breath 2 of 2"));
  CHECK(speech.contains("-3.0 dB"));
  CHECK(speech.contains(MusicalSpeechFormatter::formatTimelinePosition(
      TimelineDisplayMode::Beats, 0, framesToSeconds(199.5f), 120, 4, 4)));
  CHECK(speech.contains("duration " + MusicalSpeechFormatter::formatDuration(framesToSeconds(10))));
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

static PianoRollComponent* findPianoRoll(juce::Component& parent)
{
  if (auto* roll = dynamic_cast<PianoRollComponent*>(&parent))
    return roll;
  for (auto* child : parent.getChildren())
    if (auto* roll = findPianoRoll(*child))
      return roll;
  return nullptr;
}

static void testCommandAvailability()
{
  struct TestEditor : MainComponent
  {
    TestEditor() : MainComponent(false) {}
    Project* getProject() const override { return current; }
    Project* current = nullptr;
  };
  Project project;
  PitchUndoManager history;
  readerActive = true;
  TestEditor editor;
  CHECK(editor.getProject() == nullptr);
  juce::ApplicationCommandManager manager;
  manager.registerAllCommandsForTarget(&editor);
  manager.setFirstCommandTarget(&editor);
  auto* mappings = manager.getKeyMappings();
  mappings->resetToDefaultMappings();
  using Key = juce::KeyPress;
  const int shift = juce::ModifierKeys::shiftModifier;
  CHECK(mappings->findCommandForKeyPress(Key('P', 0, 'p')) == CommandIDs::a11yPreviewNote);
  CHECK(mappings->findCommandForKeyPress(Key(Key::returnKey, shift, 0)) == CommandIDs::a11yAddPitchAnchor);
  for (auto id : {CommandIDs::a11yRestoreMenu, CommandIDs::a11yPreviewNote,
                  CommandIDs::a11yStepPlayheadBack, CommandIDs::a11yStepPlayheadForward,
                  CommandIDs::a11yStepPlayheadFineBack, CommandIDs::a11yStepPlayheadFineForward,
                  CommandIDs::a11yAddPitchAnchor, CommandIDs::a11yToggleTrackReference,
                  CommandIDs::a11yPlayheadToNote, CommandIDs::a11yNoteAtPlayhead,
                  CommandIDs::a11ySnapPitch, CommandIDs::a11yCorrectPitchMacro,
                  CommandIDs::a11ySplitNote, CommandIDs::a11yMergeNotes,
                  CommandIDs::a11yResetProperty, CommandIDs::a11yResetAllEdits,
                  CommandIDs::a11yNudgePitchUpChromatic, CommandIDs::a11yNudgePitchDownChromatic,
                  CommandIDs::a11yNextOutOfTuneNote, CommandIDs::a11yPrevOutOfTuneNote,
                  CommandIDs::a11yCompareReference, CommandIDs::a11yNextChordGroup,
                  CommandIDs::a11yPrevChordGroup})
  {
    readerActive = true;
    CHECK(manager.getCommandForID(id) != nullptr);
    juce::ApplicationCommandInfo active(id);
    editor.getCommandInfo(id, active);
    CHECK((active.flags & juce::ApplicationCommandInfo::isDisabled) == 0);
    CHECK(editor.perform(juce::ApplicationCommandTarget::InvocationInfo(id)));
    readerActive = false;
    juce::ApplicationCommandInfo inactive(id);
    editor.getCommandInfo(id, inactive);
    CHECK((inactive.flags & juce::ApplicationCommandInfo::isDisabled) != 0);
    CHECK(!editor.perform(juce::ApplicationCommandTarget::InvocationInfo(id)));
  }

  readerActive = true;
  auto* roll = findPianoRoll(editor);
  CHECK(roll && roll->getAccessibilityController());
  editor.current = &project;
  editor.bindUndoManager(&history);
  Project snapshot;
  auto& audio = snapshot.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.f0.assign(80, 440.0f);
  audio.baseF0 = audio.f0;
  audio.melSpectrogram.resize(audio.f0.size());
  audio.basePitch.assign(80, 69.0f);
  audio.deltaPitch.assign(80, 0.0f);
  snapshot.addNote(Note(5, 65, 69.0f));
  CHECK(editor.restoreProjectSnapshot(snapshot));
  const auto json = editor.serializeProjectJson();
  auto* controller = roll->getAccessibilityController();
  roll->onPitchPreviewRenderRequested = [] {};
  roll->onPitchEditFinished = [] {};
  roll->onNoteDragAudition = {};
  int seeks = 0;
  controller->onRequestSeek = [&](double) { ++seeks; };
  const auto step = [&](Key key, juce::CommandID id) {
    const int before = seeks;
    CHECK(mappings->findCommandForKeyPress(key) == id);
    CHECK(!roll->keyPressed(key));
    CHECK(manager.invokeDirectly(id, false));
    CHECK(seeks == before + 1);
  };
  step(Key('[', 0, '['), CommandIDs::a11yStepPlayheadBack);
  step(Key(']', 0, ']'), CommandIDs::a11yStepPlayheadForward);
  step(Key('[', shift, '{'), CommandIDs::a11yStepPlayheadFineBack);
  step(Key(']', shift, '}'), CommandIDs::a11yStepPlayheadFineForward);
  controller->onRequestSeek = {};
  CHECK(manager.invokeDirectly(CommandIDs::a11yAddPitchAnchor, false));
  CHECK(!roll->hasUnappliedDrawing());
  const juce::KeyPress up(juce::KeyPress::upKey, juce::ModifierKeys::ctrlModifier, 0);
  const juce::ApplicationCommandTarget::InvocationInfo undo(CommandIDs::undo);
  project.getNotes()[0].setSelected(true);
  CHECK(controller->handleKeyPress(up));
  CHECK(!history.canUndo() && roll->canUndoIncludingPending());
  juce::ApplicationCommandInfo info(CommandIDs::undo);
  editor.getCommandInfo(CommandIDs::undo, info);
  CHECK((info.flags & juce::ApplicationCommandInfo::isDisabled) == 0);
  CHECK(editor.perform(undo));
  CHECK(project.getNotes()[0].getMidiNote() == 69.0f && !history.canUndo());

  CHECK(controller->handleKeyPress(up));
  roll->setEditMode(EditMode::Timing);
  roll->setSize(800, 400);
  roll->setPixelsPerSecond(300.0f);
  roll->setScrollX(0.0);
  const float x = PianoRollComponent::pianoKeysWidth + framesToSeconds(65) * roll->getPixelsPerSecond();
  roll->mouseDown(makeMouseEvent(*roll, {x, 150.0f}));
  CHECK(roll->isTimingDragActive() && history.canUndo());
  CHECK(editor.perform(undo) && history.canUndo());
  CHECK(editor.restoreProjectSnapshot(snapshot));
  CHECK(!roll->isTimingDragActive());

  for (bool fromJson : {false, true})
  {
    roll->setEditMode(EditMode::PitchDrawing);
    project.getNotes()[0].setSelected(true);
    CHECK(controller->handleKeyPress(juce::KeyPress(juce::KeyPress::returnKey)));
    CHECK(!roll->keyPressed(Key(Key::returnKey, shift, 0)));
    CHECK(manager.invokeDirectly(CommandIDs::a11yAddPitchAnchor, false));
    CHECK(roll->getPitchDrawingHandler()->getAnchors().size() == 2);
    CHECK(controller->handleKeyPress(up));
    CHECK(roll->hasUnappliedDrawing());
    CHECK(fromJson ? editor.restoreProjectJson(json) : editor.restoreProjectSnapshot(snapshot));
    CHECK(!roll->hasUnappliedDrawing() && !roll->getPitchDrawingHandler()->isPreviewPending());
    CHECK(project.getNotes().size() == 1 && project.getNotes()[0].getMidiNote() == 69.0f);
  }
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
    int starts = 0;
    controller->onPendingCommitStarted = [&] { ++starts; };
    CHECK(!roll.canUndoIncludingPending());
    const juce::KeyPress nudge(juce::KeyPress::upKey, juce::ModifierKeys::ctrlModifier, 0);
    CHECK(controller->handleKeyPress(nudge));
    CHECK(starts == 1 && controller->hasPendingCommit());
    CHECK(roll.canUndoIncludingPending() && !history.canUndo());
    roll.flushPendingAccessibilityCommit();
    CHECK(!controller->hasPendingCommit() && history.canUndo());
    history.undo();
    CHECK(!roll.canUndoIncludingPending() && project.getNotes()[0].getMidiNote() == 60.0f);
    pitchEditFinishedCount = 0;
    CHECK(controller->handleKeyPress(nudge));
    CHECK(std::abs(project.getNotes()[0].getMidiNote() - 61.0f) < 1.0e-4f);
    CHECK(!history.canUndo());
    CHECK(pitchEditFinishedCount == 0);

    // Clicking on the canvas must flush the pending keyboard edit first.
    roll.mouseDown(makeMouseEvent(roll, {50.0f, 100.0f}));
    CHECK(history.canUndo());
    CHECK(pitchEditFinishedCount == 1);

    history.undo();
    CHECK(std::abs(project.getNotes()[0].getMidiNote() - 60.0f) < 1.0e-4f);

    roll.setEditMode(EditMode::Timing);
    project.getNotes()[0].setSelected(true);
    roll.setCursorTime(framesToSeconds(15));
    const float x = PianoRollComponent::pianoKeysWidth + framesToSeconds(25) * roll.getPixelsPerSecond();
    roll.mouseDown(makeMouseEvent(roll, {x, 150.0f}));
    CHECK(roll.isTimingDragActive());
    CHECK(controller->executeCommand(CommandIDs::a11ySplitNote));
    CHECK(controller->executeCommand(CommandIDs::a11ySplitAtReference));
    CHECK(project.getNotes().size() == 1 && !history.canUndo());
    roll.setProject(nullptr);
    CHECK(!roll.isTimingDragActive());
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

    CHECK(controller->handleKeyPress(juce::KeyPress(juce::KeyPress::homeKey, juce::ModifierKeys::ctrlModifier, 0)));
    layer.select(1, false);
    CHECK(controller->handleKeyPress(juce::KeyPress(juce::KeyPress::leftKey, juce::ModifierKeys::shiftModifier, 0)));
    CHECK(layer.getSelection().size() == 2);
    const auto first = layer.getNoteInfo(0);
    const auto second = layer.getNoteInfo(1);
    CHECK(first && second);
    const double gap = first->endSeconds + 0.001;
    CHECK(gap < second->startSeconds);
    project.getAudioData().playbackRegionRanges = {{gap, second->endSeconds}};
    controller->onQueryHostCursorSeconds = [gap] { return gap; };
    CHECK(controller->executeCommand(CommandIDs::a11yNoteAtPlayhead));
    CHECK(layer.getSelection().size() == 1 && *layer.getSelection().begin() == 1);
    project.getAudioData().playbackRegionRanges = {{gap, gap + 0.0001}};
    juce::String speech;
    controller->onAnnouncement = [&](const juce::String& text) { speech = text; };
    CHECK(controller->executeCommand(CommandIDs::a11yNoteAtPlayhead));
    CHECK(speech == TR("a11y.no_notes"));
    CHECK(layer.getSelection().size() == 1 && *layer.getSelection().begin() == 1);
    controller->onAnnouncement = {};
    controller->onQueryHostCursorSeconds = {};
    project.getAudioData().playbackRegionRanges.clear();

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
    const auto clickEvent = makeMouseEvent(roll, {50.0f, 100.0f});
    roll.mouseDown(clickEvent);
    roll.mouseUp(clickEvent);

    const auto info0AfterMouse = layer.getNoteInfo(0);
    const auto info1AfterMouse = layer.getNoteInfo(1);
    CHECK(info0AfterMouse.has_value() && std::abs(info0AfterMouse->midi - 61.0f) < 0.05f);
    CHECK(info1AfterMouse.has_value() && std::abs(info1AfterMouse->midi - 67.0f) < 0.05f);

    project.getAudioData().waveform.setSize(1, 44100);
    roll.setCycleEditEnabled(true);
    layer.select(0, false);
    layer.select(1, true);
    CHECK(controller->executeCommand(CommandIDs::a11yToggleLoop));
    CHECK(project.getLoopRange().enabled);
    CHECK(std::abs(project.getLoopRange().startSeconds - info0AfterMouse->startSeconds) < 1.0e-6);
    CHECK(std::abs(project.getLoopRange().endSeconds - info1AfterMouse->endSeconds) < 1.0e-6);
    Project vocalProject;
    roll.setProject(&vocalProject);
    // Keep an independent controller so binding the polyphonic project cannot reset its property.
    PianoRollAccessibilityController clipController(roll);
    CHECK(clipController.executeCommand(CommandIDs::a11yPropVibrato));
    roll.setProject(&project);
    layer.select(0, false);
    CHECK(clipController.getFocusSummaryString().contains(TR("handle.vibrato")));
    CHECK(clipController.announceAraClipSwitched("Keys", 1, 3, 0.0).contains("notes: 2"));
    CHECK(layer.getSelection().empty());
    layer.select(0, false);
    CHECK(clipController.getFocusSummaryString().contains(TR("param.pitch")));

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
  CHECK(delta > 0);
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
  CHECK(!controller->handleKeyPress(
      juce::KeyPress(juce::KeyPress::returnKey, juce::ModifierKeys::shiftModifier, 0)));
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
  polyNote.f0.assign(40, 440.0f);
  analysis->notes.push_back(std::move(polyNote));
  analysis->masks.resize(1);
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
  PianoRollComponent polyRoll;
  polyRoll.setSize(800, 400);
  polyRoll.setProject(&polyProject);
  auto* polyController = polyRoll.getAccessibilityController();
  CHECK(polyController != nullptr && polyRoll.isPolyphonicActive());
  int isolated = 0, live = 0, context = 0;
  bool available = true;
  polyRoll.onPolyphonicKeyAuditionRequested = [&](const std::vector<int>& keys, bool editing) {
    CHECK(keys == std::vector<int>{0});
    if (!available)
      return false;
    editing ? ++live : ++isolated;
    return true;
  };
  polyRoll.onPreviewRegionRequested = [&](int, int) { ++context; };
  CHECK(polyController->handleKeyPress(juce::KeyPress(juce::KeyPress::rightKey)));
  CHECK(isolated == 1 && context == 0);
  CHECK(polyController->executeCommand(CommandIDs::a11yPreviewNote));
  CHECK(isolated == 2 && context == 0);
  available = false;
  CHECK(polyController->executeCommand(CommandIDs::a11yPreviewNote));
  CHECK(context == 1);
  available = true;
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
  const auto afterPos = polyRoll.getPolyphonicLayer().getNoteInfo(0);
  CHECK(afterPos.has_value());
  CHECK(afterPos->startSeconds > afterDur->startSeconds + 0.005);
  CHECK(std::abs((afterPos->endSeconds - afterPos->startSeconds) -
                 (afterDur->endSeconds - afterDur->startSeconds)) < 1.0e-4);

  CHECK(live == 2);
  polyRoll.setTimelineDisplayMode(TimelineDisplayMode::Beats);
  polyRoll.setTimelineTempoBpm(120.0);
  polyRoll.setTimelineGridDivision(TimelineGridDivision::Eighth);
  polyRoll.setTimelineDragSnap(true);
  auto& polyLayer = polyRoll.getPolyphonicLayer();
  CHECK(polyController->handleKeyPress(ctrlUp));
  CHECK(std::abs(polyLayer.getNoteInfo(0)->startSeconds - 0.25) < 1.0e-5);
  CHECK(polyController->executeCommand(CommandIDs::a11yPropNoteDuration));
  CHECK(polyController->handleKeyPress(ctrlDown));
  // Half a 1% stretch step on the original 400 ms note.
  constexpr double stretchTolerance = 0.002001;
  CHECK(std::abs(polyLayer.getNoteInfo(0)->endSeconds - 0.50) < stretchTolerance);
  CHECK(polyController->handleKeyPress(ctrlUp));
  CHECK(std::abs(polyLayer.getNoteInfo(0)->endSeconds - 0.75) < stretchTolerance);

  polyRoll.setScaleMode(ScaleMode::Major);
  polyRoll.setScaleRootNote(0);
  polyRoll.setSnapToSemitoneDrag(true);
  polyRoll.setDragSnapMode(DragSnapMode::Scale);
  float heardShift = 0.0f;
  polyRoll.onPolyphonicDragAudition = [&](const std::vector<int>& keys) {
    CHECK(keys == std::vector<int>{0} && keys == polyLayer.getDraggedNotes());
    heardShift = polyLayer.currentEdits().at(0).semitones;
  };
  CHECK(polyController->executeCommand(CommandIDs::a11yPropPitch));
  CHECK(polyController->handleKeyPress(ctrlUp));
  CHECK(std::abs(heardShift - 2.0f) < 1.0e-4f);
  CHECK(polyController->executeCommand(CommandIDs::a11yNudgePitchDownChromatic));
  CHECK(std::abs(heardShift - 1.0f) < 1.0e-4f);
  CHECK(polyController->handleKeyPress(juce::KeyPress(juce::KeyPress::upKey,
      juce::ModifierKeys::ctrlModifier | juce::ModifierKeys::shiftModifier, 0)));
  CHECK(std::abs(heardShift - 1.01f) < 1.0e-4f);
  polyController->flushPendingCommit();
  CHECK(polyLayer.getDraggedNotes().empty());

  // Enter in Polyphonic Note Assignment Mode belongs to assignment toggle, not quick-snap.
  polyRoll.setPolyphonicAssignmentMode(true);
  CHECK(polyController->executeCommand(CommandIDs::a11yPropPitch));
  const auto midiBeforeAssignmentEnter = polyRoll.getPolyphonicLayer().getNoteInfo(0)->midi;
  polyController->handleKeyPress(enter);
  CHECK(std::abs(polyRoll.getPolyphonicLayer().getNoteInfo(0)->midi - midiBeforeAssignmentEnter) < 1.0e-4f);

  // Chord-group navigation auditions all unmuted notes in the target chord,
  // while single-note navigation keeps auditioning only the focused note.
  auto chordAnalysis = std::make_shared<polyphonic::Analysis>();
  chordAnalysis->params.sampleRate = 44100.0;
  chordAnalysis->params.hop = 441;
  chordAnalysis->numFrames = 200;
  chordAnalysis->numSamples = 88200;
  auto addChordNote = [&](int id, int startFrame, int endFrame, float hz) {
    polyphonic::Note n;
    n.id = id;
    n.startFrame = startFrame;
    n.endFrame = endFrame;
    n.active = true;
    n.f0.assign(static_cast<size_t>(endFrame - startFrame), hz);
    chordAnalysis->notes.push_back(std::move(n));
  };
  addChordNote(0, 10, 40, 261.63f); // Chord 1: C4 + E4
  addChordNote(1, 10, 40, 329.63f);
  addChordNote(2, 60, 90, 293.66f); // Chord 2: D4 + F4 + A4 (F4 will be muted)
  addChordNote(3, 60, 90, 349.23f);
  addChordNote(4, 60, 90, 440.00f);
  chordAnalysis->masks.resize(5);
  auto chordTake = std::make_shared<PolyphonicTake>();
  chordTake->analysis = chordAnalysis;
  chordTake->sourceRate = 44100.0;
  chordTake->source.setSize(1, 88200);
  chordTake->source.clear();
  Project chordProject;
  chordProject.getAudioData().sampleRate = 44100;
  chordProject.getAudioData().waveform.setSize(1, 88200);
  chordProject.getAudioData().waveform.clear();
  chordProject.setPolyphonicTake(chordTake);
  Project::PolyphonicEdits chordEdits;
  chordEdits[3].mute = true;
  chordProject.setPolyphonicEdits(chordEdits);
  PianoRollComponent chordRoll;
  chordRoll.setSize(800, 400);
  chordRoll.setProject(&chordProject);
  auto* chordController = chordRoll.getAccessibilityController();
  CHECK(chordController != nullptr && chordRoll.isPolyphonicActive());
  std::vector<int> lastAuditionedKeys;
  chordRoll.onPolyphonicKeyAuditionRequested = [&](const std::vector<int>& keys, bool) {
    lastAuditionedKeys = keys;
    return true;
  };
  CHECK(chordController->executeCommand(CommandIDs::a11yNextChordGroup));
  CHECK((lastAuditionedKeys == std::vector<int>{0, 1}));
  CHECK(chordController->executeCommand(CommandIDs::a11yNextChordGroup));
  CHECK((lastAuditionedKeys == std::vector<int>{2, 4}));
  CHECK(chordController->executeCommand(CommandIDs::a11yPrevChordGroup));
  CHECK((lastAuditionedKeys == std::vector<int>{0, 1}));
  CHECK(chordController->handleKeyPress(juce::KeyPress(juce::KeyPress::rightKey)));
  CHECK((lastAuditionedKeys == std::vector<int>{1}));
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
                       CommandIDs::a11ySplitAtReference, CommandIDs::a11yResetAllEdits, CommandIDs::a11ySnapPitch,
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
  history.undo();
  CHECK(project.getNotes()[0].getBakedDeltaPitch().empty());
  CHECK(project.getNotes()[0].getMidiNote() == 69.0f);
  CHECK(!history.canUndo());
  press(Key::returnKey);
  press(Key::deleteKey);
  CHECK(!roll.hasUnappliedDrawing() && !history.canUndo());
  CHECK(speech == "Pitch drawing cancelled");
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
  struct FocusTrackingRoll : PianoRollComponent
  {
    bool focusedBeforeHide = false;
    void focusGained(FocusChangeType cause) override
    {
      auto* editor = findByTitle(*this, TR("a11y.edit_chord_prompt"));
      focusedBeforeHide = editor != nullptr && editor->isVisible();
      PianoRollComponent::focusGained(cause);
    }
  } roll;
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
  const auto undo = [&](const juce::String& name) {
    CHECK(history.canUndo());
    CHECK(history.getUndoName() == name);
    history.undo();
    CHECK(project.getChordBoundaries() == original);
    CHECK(!history.canUndo());
  };
  const auto item = TR("a11y.chord_item");
  const int left = juce::KeyPress::leftKey, right = juce::KeyPress::rightKey;
  const int ctrl = juce::ModifierKeys::ctrlModifier;
  const int ctrlShift = ctrl | juce::ModifierKeys::shiftModifier;

  command(CommandIDs::a11yToggleChordMode);
  expectSpeech(TR("a11y.chord_mode_on"));
  press(right);
  expectSpeech(chordSpeech(item, "00:00.000"));
  CHECK(previewRequests == 1 && lastPreviewStart == 0 && lastPreviewEnd > 0);
  roll.addToDesktop(juce::ComponentPeer::windowIsTemporary);
  roll.setVisible(true);
  roll.toFront(true);
  juce::MessageManager::getInstance()->runDispatchLoopUntil(30);
  for (int code : {juce::KeyPress::escapeKey, juce::KeyPress::returnKey})
  {
    press(juce::KeyPress::returnKey);
    auto* editor = dynamic_cast<juce::TextEditor*>(findByTitle(roll, TR("a11y.edit_chord_prompt")));
    CHECK(editor && editor->hasKeyboardFocus(false));
    roll.focusedBeforeHide = false;
    CHECK(editor->keyPressed(juce::KeyPress(code)));
    juce::MessageManager::getInstance()->runDispatchLoopUntil(30);
    CHECK(roll.focusedBeforeHide && roll.hasKeyboardFocus(false));
    CHECK(!editor->isVisible());
  }
  roll.removeFromDesktop();
  // Note-editing keys and commands do not leak through to underlying polyphonic notes while in chord mode
  press(juce::KeyPress::upKey, ctrl);
  expectSpeech(TR("a11y.chord_mode_blocked_edit"));
  press(juce::KeyPress::downKey, juce::ModifierKeys::altModifier | juce::ModifierKeys::shiftModifier);
  expectSpeech(TR("a11y.chord_mode_blocked_edit"));
  press(juce::KeyPress::deleteKey);
  expectSpeech(TR("a11y.chord_mode_blocked_edit"));
  for (auto blocked : {CommandIDs::a11ySnapPitch, CommandIDs::a11yResetProperty,
                       CommandIDs::a11yResetAllEdits, CommandIDs::a11yNudgePitchUpChromatic,
                       CommandIDs::a11yNudgePitchDownChromatic})
  {
    command(blocked);
    expectSpeech(TR("a11y.chord_mode_blocked_edit"));
  }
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

  controller->onQueryHostCursorSeconds = [] { return 100.0; };
  command(CommandIDs::a11ySplitNote);
  expectSpeech(TR("a11y.cursor_outside_clip"));
  CHECK(project.getChordBoundaries() == original);
  controller->onQueryHostCursorSeconds = {};
  roll.setCursorTime(0.10);
  command(CommandIDs::a11ySplitNote);
  CHECK(project.getChordBoundaries() == (std::vector<double>{0.0, 0.10, 0.30, 0.38, 0.80}));
  expectSpeech(chordSpeech(TR("a11y.chord_split"), "00:00.100"));
  CHECK(controller->getFocusSummaryString() == chordSpeech(item, "00:00.100"));
  undo(TR("chord_track.split"));
  // Undo restores focusedChordIndex_ back onto the first chord rather than stranding it on chord 1.
  CHECK(controller->getFocusSummaryString() == chordSpeech(item, "00:00.000"));

  press(juce::KeyPress::homeKey, ctrl);
  roll.setCursorTime(0.80);
  command(CommandIDs::a11ySplitNote);
  CHECK(project.getChordBoundaries() == (std::vector<double>{0.0, 0.15, 0.30, 0.38, 0.80}));
  expectSpeech(chordSpeech(TR("a11y.chord_split"), "00:00.150"));
  undo(TR("chord_track.split"));

  press(juce::KeyPress::homeKey, ctrl);
  command(CommandIDs::a11yMergeNotes);
  CHECK(project.getChordBoundaries() == (std::vector<double>{0.0, 0.38, 0.80}));
  expectSpeech(chordSpeech(TR("a11y.chord_merged"), "00:00.000"));
  undo(TR("chord_track.merge"));
  press(right);
  command(CommandIDs::a11yMergeNotes);
  CHECK(project.getChordBoundaries() == (std::vector<double>{0.0, 0.38, 0.80}));
  CHECK(controller->getFocusSummaryString() == chordSpeech(item, "00:00.000"));
  undo(TR("chord_track.merge"));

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
  undo(TR("chord_track.resize"));
  press(right, ctrlShift);
  CHECK(std::abs(project.getChordBoundaries()[2] - 0.43) < 1.0e-6);
  expectSpeech("00:00.430");
  undo(TR("chord_track.resize"));
  press(left);
  press(left, ctrl);
  CHECK(std::abs(project.getChordBoundaries()[2] - original[1] - 0.05) < 1.0e-6);
  expectSpeech("00:00.350 " + TR("a11y.limit"));
  undo(TR("chord_track.resize"));
  press(right, ctrlShift);
  CHECK(std::abs(original[2] - project.getChordBoundaries()[1] - 0.05) < 1.0e-6);
  expectSpeech("00:00.330 " + TR("a11y.limit"));
  undo(TR("chord_track.resize"));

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
  expectSpeech(TR("param.no_selection"));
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
  CHECK(controller->getFocusSummaryString() != chordSpeech(item, "00:00.000"));
  roll.setChordTrackEnabled(true);
  command(CommandIDs::a11yToggleChordMode);
  expectSpeech(TR("a11y.chord_mode_on"));
}

static void testPolyphonicAssignmentAccessibility()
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
  analysis->notes = {note, candidate};
  analysis->masks.resize(2);
  auto take = std::make_shared<PolyphonicTake>();
  take->analysis = analysis;
  take->sourceRate = 44100.0;
  take->source.setSize(1, 80 * 512);
  take->source.clear();
  Project project;
  project.getAudioData().sampleRate = 44100;
  project.setPolyphonicTake(take);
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
  PolyphonicNoteLayer::AssignmentAudition lastSound;
  roll.onAssignmentKeyAuditionRequested = [&](const auto& sound) {
    CHECK(sound.separated || !sound.f0.empty());
    lastSound = sound;
    heard = sound.note;
  };
  roll.onPolyphonicAssignmentChanged = [&] { ++changes; };
  CHECK(controller->handleKeyPress(K(K::rightKey)) && layer.getSelection().count(0));
  heard = -1;
  CHECK(controller->executeCommand(CommandIDs::a11yPreviewNote) && heard == 0);
  CHECK(!lastSound.separated && lastSound.f0.front() == 220.0f);
  analysis->masks[0].partials.emplace_back();
  CHECK(controller->executeCommand(CommandIDs::a11yPreviewNote) && lastSound.separated);
  analysis->masks[0].partials.clear();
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
  lastSound = {};
  CHECK(controller->handleKeyPress(up) && changes == 3 && layer.getSelection().count(1));
  CHECK(lastSound.candidate == 1 && !lastSound.f0.empty() && lastSound.f0.front() == 440.0f);
  CHECK(controller->handleKeyPress(down) && changes == 4 && layer.getSelection().count(0));
  layer.setCandidateThreshold(1.0f);
  lastSound = {};
  CHECK(controller->handleKeyPress(up) && changes == 5);
  CHECK(lastSound.ratio == 2.0f && !lastSound.f0.empty() && lastSound.f0.front() == 440.0f);
  CHECK(layer.getNoteInfo(0) && std::abs(layer.getNoteInfo(0)->midi - 69.0f) < 0.01f);
  CHECK(controller->handleKeyPress(down) && changes == 6);
  CHECK(layer.getNoteInfo(0) && std::abs(layer.getNoteInfo(0)->midi - 57.0f) < 0.01f);
  juce::String refusal;
  controller->onAnnouncement = [&](const juce::String& text) { refusal = text; };
  controller->onQueryHostCursorSeconds = [] { return 100.0; };
  CHECK(controller->executeCommand(CommandIDs::a11ySplitNote) && changes == 6);
  CHECK(refusal == TR("a11y.cursor_outside_clip"));
  controller->onQueryHostCursorSeconds = {};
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
  layer.select(0, false);
  CHECK(controller->executeCommand(CommandIDs::a11yPreviewNote) && heard == 0);
  CHECK(controller->handleKeyPress(K(K::returnKey)) && changes == 10);
  CHECK(layer.getNoteInfo(0)->isCandidate && !layer.getNoteInfo(1)->isCandidate);
  CHECK(controller->handleKeyPress(K(K::returnKey)) && layer.getSelection().count(0));
  layer.select(1, false);
  CHECK(controller->handleKeyPress(K(K::returnKey)) && layer.getSelection().empty());
  // Chord navigation stays blocked while in Note Assignment Mode, and K/Shift+K stay silent outside it.
  roll.setChordTrackEnabled(true);
  CHECK(controller->executeCommand(CommandIDs::a11yToggleChordMode));
  CHECK(controller->handleKeyPress(K(K::homeKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(layer.getSelection().count(0));
  roll.setPolyphonicAssignmentMode(false);
  CHECK(controller->executeCommand(CommandIDs::a11ySplitNote));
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

  project.deselectAllNotes();
  project.getNotes()[1].setSelected(true);
  CHECK(controller->handleKeyPress(juce::KeyPress(juce::KeyPress::rightKey, juce::ModifierKeys::shiftModifier, 0)));
  CHECK(!project.getNotes()[0].isSelected());
  CHECK(project.getNotes()[1].isSelected() && project.getNotes()[2].isSelected());
  int heardStart = -1;
  roll.onNoteDragAudition = [&](const Note& note) { heardStart = note.getStartFrame(); };
  CHECK(controller->executeCommand(CommandIDs::a11yNudgePitchUpChromatic));
  CHECK(heardStart == project.getNotes()[2].getStartFrame());
  controller->flushPendingCommit();
  roll.onNoteDragAudition = {};
  history.undo();
  CHECK(controller->handleKeyPress(juce::KeyPress(juce::KeyPress::homeKey, juce::ModifierKeys::ctrlModifier, 0)));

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
  project.getNotes().front().setEndFrame(86);
  pin({{s, boundary, 69.0f}, {boundary, e + 0.5, 72.0f}});
  CHECK(controller->handleKeyPress(
      juce::KeyPress(juce::KeyPress::leftKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(speech.startsWith(TR("a11y.prop.note_end") + ", +25 ms, "));
  pin({{s, e - 0.06, 69.0f}, {e - 0.06, e + 0.5, 72.0f}});
  CHECK(controller->handleKeyPress(
      juce::KeyPress(juce::KeyPress::rightKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(speech.startsWith("+60 ms, "));

  // Vocal timing is frame-quantized; offset the melody onset from the adjusted frame.
  project.getNotes().front().setStartFrame(40);
  const double melodyStart = framesToSeconds(39) + 0.05;
  pin({{0.0, 4.0, 48.0f}, {melodyStart, e, 69.0f}});
  CHECK(controller->handleKeyPress(juce::KeyPress(juce::KeyPress::leftKey,
      juce::ModifierKeys::ctrlModifier | juce::ModifierKeys::shiftModifier, 0)));
  CHECK(project.getNotes().front().getStartFrame() == 39);
  CHECK(speech.startsWith(TR("a11y.prop.note_start") + ", -50 ms, "));

  // Selecting NoteDuration must not strip reference delta from direct Ctrl+Left/Right edge nudges.
  CHECK(controller->executeCommand(CommandIDs::a11yPropNoteDuration));
  CHECK(controller->handleKeyPress(
      juce::KeyPress(juce::KeyPress::upKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(speech.endsWith(" ms") && !speech.startsWith(TR("a11y.prop.note_end")));

  project.getNotes().front().setEndFrame(86);
  pin({{s, boundary, 69.0f}, {boundary, e + 0.5, 72.0f}});
  CHECK(controller->handleKeyPress(
      juce::KeyPress(juce::KeyPress::leftKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(speech.startsWith(TR("a11y.prop.note_end") + ", +25 ms, "));

  // Navigating to another note and returning resets the remembered edge so Note end speaks again.
  project.addNote(Note(100, 140, 72.0f));
  CHECK(controller->handleKeyPress(juce::KeyPress(juce::KeyPress::rightKey)));
  CHECK(controller->handleKeyPress(juce::KeyPress(juce::KeyPress::leftKey)));
  pin({{s, e - 0.06, 69.0f}, {e - 0.06, e + 0.5, 72.0f}});
  CHECK(controller->handleKeyPress(
      juce::KeyPress(juce::KeyPress::rightKey, juce::ModifierKeys::ctrlModifier, 0)));
  CHECK(speech.startsWith(TR("a11y.prop.note_end") + ", +60 ms, "));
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

static void testReaperCursorTracker()
{
  ReaperCursorTracker tracker;
  const auto read = [&](int state, double edit, double play) {
    const ReaperCursorTracker::TransportSnapshot snapshot{state, edit, play};
    tracker.observe(snapshot);
    return tracker.resolveHostSeconds(snapshot);
  };
  CHECK(read(0, 0, 12) == 0.0);
  CHECK(read(1, 2, 0) == 0.0);
  CHECK(read(4, 2, 10) == 10.0);
  CHECK(read(3, 2, 11) == 11.0);
  CHECK(read(2, 2, 12) == 12.0);
  CHECK(read(2, 2.0000005, 12) == 12.0);
  CHECK(read(2, 3, 12) == 3.0);
  CHECK(read(2, 3, 12) == 3.0);
  CHECK(read(2, 2, 12) == 2.0);
  CHECK(read(2, 0, 12) == 0.0);
  CHECK(read(0, 4, 12) == 4.0);
  CHECK(read(2, 5, 14) == 14.0);
  CHECK(read(2, 6, 14) == 6.0);
  tracker.reset();
  CHECK(read(2, 6, 14) == 14.0);
  CHECK(read(2, 7, 14) == 7.0);
  CHECK(read(6, 7, 15) == 15.0);
  CHECK(read(2, 7, 16) == 16.0);
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  CHECK(!read(0, nan, 1));
  CHECK(read(0, 1, inf) == 1.0);
  CHECK(!read(1, 1, inf));
  CHECK(!read(4, 1, nan));
  CHECK(read(1, nan, 2) == 2.0);
  CHECK(read(2, inf, 3) == 3.0);
  CHECK(read(2, 4, 3) == 3.0);
  CHECK(read(2, 4, nan) == 4.0);
  CHECK(!read(2, nan, inf));
}

static void testHostCursorCommands()
{
  Project project;
  auto& audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.waveform.setSize(1, 4 * SAMPLE_RATE);
  audio.waveform.clear();
  audio.f0.assign(350, 440.0f);
  audio.basePitch.assign(350, 69.0f);
  audio.deltaPitch.assign(350, 0.0f);
  audio.playbackRegionRanges = {{0.25, 0.75}, {1.0, 1.0}, {1.5, 2.5}};
  project.addNote(Note(5, 20, 60.0f));
  project.addNote(Note(40, 60, 64.0f));
  project.addNote(Note(140, 180, 69.0f));
  PitchUndoManager history;
  juce::String speech;
  int queries = 0;
  std::optional<double> host = 3.0;
  PianoRollComponent roll;
  roll.setSize(800, 400);
  roll.setProject(&project);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(true);
  roll.setCycleEditEnabled(true);
  roll.setTimelineDisplayOffset(1.0);
  roll.setTimelineDisplayMode(TimelineDisplayMode::Time);
  roll.setCursorTime(0.0);
  auto* controller = roll.getAccessibilityController();
  CHECK(controller != nullptr);
  controller->onAnnouncement = [&](const juce::String& text) { speech = text; };
  controller->onQueryHostCursorSeconds = [&] { ++queries; return host; };
  const auto run = [&](juce::CommandID command) {
    speech.clear();
    CHECK(controller->executeCommand(command));
  };
  const auto arrow = [&](int key, bool shift) {
    CHECK(controller->handleKeyPress(juce::KeyPress(key, shift ? juce::ModifierKeys::shiftModifier
                                                            : juce::ModifierKeys::noModifiers, 0)));
  };
  arrow(juce::KeyPress::rightKey, false);
  CHECK(project.getNotes()[0].isSelected());
  host = 8.0;
  arrow(juce::KeyPress::rightKey, true);
  CHECK(project.getSelectedNotes().size() == 2);
  host = 1.5;
  arrow(juce::KeyPress::leftKey, true);
  CHECK(project.getSelectedNotes().size() == 1 && project.getNotes()[0].isSelected());
  arrow(juce::KeyPress::rightKey, false);
  host = 3.0;
  arrow(juce::KeyPress::leftKey, false);
  CHECK(project.getNotes()[0].isSelected() && queries == 0);

  run(CommandIDs::a11yNoteAtPlayhead);
  CHECK(project.getNotes()[2].isSelected());
  double requestedSeek = -1.0;
  controller->onRequestSeek = [&](double time) { requestedSeek = time; };
  const int queriesBeforeSeek = queries;
  run(CommandIDs::a11yPlayheadToNote);
  CHECK(requestedSeek == framesToSeconds(140) && queries == queriesBeforeSeek);
  project.setLoopRange(0.5, 2.0);
  int changes = 0;
  roll.onLoopRangeChanged = [&](const LoopRange&) { ++changes; };
  const auto outside = TR("a11y.cursor_outside_clip");
  CHECK(outside == "Cursor outside active clip");
  for (double time : {0.5, 2.0, 4.0})
  {
    host = time;
    run(CommandIDs::a11yNoteAtPlayhead);
    CHECK(speech == outside && project.getNotes()[2].isSelected());
    run(CommandIDs::a11ySplitNote);
    CHECK(speech == outside && project.getNotes().size() == 3);
    CHECK(project.getNotes()[2].getStartFrame() == 140 && project.getNotes()[2].getEndFrame() == 180);
    CHECK(controller->editLoop(CommandIDs::a11ySetLoopStart) == outside);
    CHECK(controller->editLoop(CommandIDs::a11ySetLoopEnd) == outside);
    CHECK(changes == 0 && project.getLoopRange().startSeconds == 0.5 && project.getLoopRange().endSeconds == 2.0);
    run(CommandIDs::a11ySpeakTimeline);
    CHECK(speech.contains(outside));
    CHECK(speech.contains(MusicalSpeechFormatter::formatTimelinePosition(
        TimelineDisplayMode::Time, time, time, 120.0, 4, 4)));
  }
  for (double time : {1.25, 1.75, 2.5, 3.5})
  {
    host = time;
    run(CommandIDs::a11yNoteAtPlayhead);
    CHECK(project.getNotes()[time < 2.0 ? 1 : 2].isSelected());
    CHECK(speech != outside);
  }
  host = 1.25;
  run(CommandIDs::a11ySetLoopStart);
  CHECK(project.getLoopRange().startSeconds == 0.25);
  host = 3.5;
  run(CommandIDs::a11ySetLoopEnd);
  CHECK(project.getLoopRange().endSeconds == 2.5 && changes == 2);
  audio.playbackRegionRanges = {{0.25, 0.3}};
  host = 1.25;
  run(CommandIDs::a11yNoteAtPlayhead);
  CHECK(speech == TR("a11y.no_notes") && project.getNotes()[2].isSelected());
  const double clipStart = framesToSeconds(20);
  audio.playbackRegionRanges = {{clipStart, 0.3}};
  host = clipStart + 1.0;
  run(CommandIDs::a11yNoteAtPlayhead);
  CHECK(speech == TR("a11y.no_notes") && !project.getNotes()[0].isSelected());
  host.reset();
  run(CommandIDs::a11yNoteAtPlayhead);
  CHECK(project.getNotes()[0].isSelected());
  host = std::numeric_limits<double>::infinity();
  run(CommandIDs::a11ySpeakTimeline);
  CHECK(speech.contains("00:01.000") && !speech.contains(outside));
  controller->onQueryHostCursorSeconds = {};
  run(CommandIDs::a11yNoteAtPlayhead);
  CHECK(project.getNotes()[0].isSelected());

  audio.playbackRegionRanges.clear();
  roll.setTimelineDisplayOffset(-1.0);
  controller->onQueryHostCursorSeconds = [&] { return host; };
  host = 3.0;
  run(CommandIDs::a11ySpeakTimeline);
  CHECK(speech.contains("00:03.000") && !speech.contains(outside));
  host = 3.001;
  run(CommandIDs::a11ySpeakTimeline);
  CHECK(speech.contains(outside));
  host = 2.0;
  roll.setTimelineBeatSignature(4, 4);
  roll.setTimelineTempoBpm(120.0);
  roll.setTimelineDisplayMode(TimelineDisplayMode::Beats);
  run(CommandIDs::a11ySpeakTimeline);
  CHECK(speech.contains("Bar 2 Beat 1") && !speech.contains(outside));
  audio.playbackRegionRanges = {{1.5, 2.5}};
  host = framesToSeconds(153.25f) - 1.0;
  run(CommandIDs::a11yNoteAtPlayhead);
  CHECK(project.getNotes()[2].isSelected());
  run(CommandIDs::a11ySplitNote);
  CHECK(project.getNotes().size() == 4);
  bool found = false;
  for (const auto& note : project.getNotes())
    found = found || note.getStartFrame() == 153;
  CHECK(found && roll.getCursorTime() == 0.0);
  host = 1.4;
  run(CommandIDs::a11ySplitNote);
  CHECK(project.getNotes().size() == 5);
  const auto selected = project.getSelectedNotes();
  CHECK(selected.size() == 1 && selected.front()->getStartFrame() == 166);
}

static void testTrackReferenceShortcut()
{
  readerActive = true;
  TrackListPanel panel;
  const std::vector<MainViewTrackEntry> tracks{{"a", "Active", {}}, {"b", "Reference", {}}};
  panel.setTracks(tracks, "b");
  readerSpeech.clear();
  CHECK(panel.keyPressed(juce::KeyPress(juce::KeyPress::downKey)));
  CHECK(readerSpeech.isEmpty());
  panel.setTracks(tracks, "a");
  CHECK(panel.keyPressed(juce::KeyPress(juce::KeyPress::upKey)));
  CHECK(readerSpeech.isEmpty());
  int changes = 0;
  panel.onTrackPinChanged = [&](const juce::String& key, bool pinned) {
    CHECK(key == "b" && pinned == (changes == 0));
    ++changes;
  };
  CHECK(panel.keyPressed(juce::KeyPress(juce::KeyPress::downKey)));
  const juce::KeyPress russianP('P', 0, 0x0437);
  CHECK(panel.keyPressed(russianP) && changes == 1);
  CHECK(panel.keyPressed(juce::KeyPress('p', 0, 'p')) && changes == 2);
  readerActive = false;
  CHECK(!panel.keyPressed(russianP) && changes == 2);
  readerActive = true;
}

static void testRightBracketStepsPlayhead()
{
  Project project;
  project.getAudioData().sampleRate = SAMPLE_RATE;
  project.getAudioData().waveform.setSize(1, static_cast<int>(SAMPLE_RATE * 2));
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
  int seeks = 0;
  controller->onRequestSeek = [&](double t) { requestedSeek = t; ++seeks; };
  // ']' has ASCII code 0x5D (same as VK_APPS on Windows); with a text character
  // it must step the playhead forward rather than opening the Restore menu.
  const juce::KeyPress rightBracket(']', juce::ModifierKeys::noModifiers, ']');
  CHECK(roll.keyPressed(rightBracket) && seeks == 1);
  CHECK(requestedSeek > 0.0);

  // European Windows layouts (e.g. German/Spanish) type '[' / ']' via AltGr,
  // which Windows reports as Ctrl+Alt modifiers alongside the text character.
  const double afterPlainStep = requestedSeek;
  roll.setCursorTime(afterPlainStep);
  const auto altGrMods = juce::ModifierKeys(juce::ModifierKeys::ctrlModifier | juce::ModifierKeys::altModifier);
  const juce::KeyPress altGrRightBracket('9', altGrMods, ']');
  CHECK(roll.keyPressed(altGrRightBracket) && seeks == 2);
  CHECK(requestedSeek > afterPlainStep);

  const double afterAltGrRight = requestedSeek;
  roll.setCursorTime(afterAltGrRight);
  const juce::KeyPress altGrLeftBracket('8', altGrMods, '[');
  CHECK(roll.keyPressed(altGrLeftBracket) && seeks == 3);
  CHECK(std::abs(requestedSeek - afterPlainStep) < 1.0e-6);
  CHECK(roll.keyPressed(juce::KeyPress('9', juce::ModifierKeys::altModifier, '}')) && seeks == 4);
}

static void testAraClipStepping()
{
  using AccessibilityUI::computeAraClipStep;
  using Outcome = AccessibilityUI::AraClipStepResult::Outcome;
  const auto checkStep = [](int count, int current, int direction, int target, Outcome outcome) {
    const auto step = computeAraClipStep(count, current, direction);
    CHECK(step.targetIndex == target);
    CHECK(step.outcome == outcome);
  };
  checkStep(0, -1, 1, -1, Outcome::Empty);
  checkStep(1, 0, -1, 0, Outcome::Single);
  checkStep(1, 0, 1, 0, Outcome::Single);
  checkStep(1, -1, 1, 0, Outcome::Switched);
  checkStep(4, 1, 1, 2, Outcome::Switched);
  checkStep(4, 2, -1, 1, Outcome::Switched);
  checkStep(4, 0, -1, 0, Outcome::AtFirst);
  checkStep(4, 3, 1, 3, Outcome::AtLast);
  checkStep(4, -1, 1, 0, Outcome::Switched);
  checkStep(4, 4, -1, 3, Outcome::Switched);

  Project project;
  project.addNote(Note(2, 10, 60.0f));
  project.addNote(Note(15, 30, 65.0f));
  project.addNote(Note(35, 40, 67.0f));
  project.getNotes()[2].setRest(true);
  project.getNotes()[0].setSelected(true);
  project.getAudioData().playbackRegionRanges = {{framesToSeconds(12), framesToSeconds(45)}};
  PianoRollComponent roll;
  roll.setProject(&project);
  roll.setTimelineDisplayOffset(1.5);
  roll.setTimelineDisplayMode(TimelineDisplayMode::Beats);
  roll.setTimelineBeatSignature(4, 4);
  roll.setTimelineTempoBpm(120.0);
  roll.setTimelineBeatOrigin(0.5);
  PianoRollAccessibilityController controller(roll);
  int selectionClears = 0;
  roll.onNoteSelected = [&](Note* note) {
    CHECK(note == nullptr);
    CHECK(!project.getNotes()[0].isSelected());
    ++selectionClears;
  };
  for (bool trackView : {false, true})
  {
    project.getNotes()[0].setSelected(true);
    roll.setTrackViewMode(trackView);
    CHECK(controller.announceAraClipSwitched("Lead", 2, 4, 2.0) ==
          "Lead, clip 2 of 4, starts at Bar 2 Beat 1, notes: 1");
    CHECK(!project.getNotes()[0].isSelected());
  }
  CHECK(selectionClears == 2);
  CHECK(controller.announceAraClipSwitched("Lead", 1, 1, 2.0, Outcome::Single) == "Only clip: Lead");
  CHECK(controller.announceAraClipSwitched("Lead", 1, 4, 2.0, Outcome::AtFirst) ==
        "First clip, Lead, 1 of 4");
  CHECK(controller.announceAraClipSwitched("Lead", 4, 4, 2.0, Outcome::AtLast) ==
        "Last clip, Lead, 4 of 4");
  CHECK(controller.announceAraClipSwitched({}, 0, 0, 0.0, Outcome::Empty) == TR("a11y.ara_no_clips"));

  roll.setProject(nullptr);
  CHECK(controller.announceAraClipSwitched("Lead", 2, 4, 2.0) ==
        "Lead, clip 2 of 4, starts at Bar 2 Beat 1, analyzing");
}

static void testLoopBoundaryCommands()
{
  Project project;
  PianoRollComponent roll;
  PianoRollAccessibilityController controller(roll);
  CHECK(controller.editLoop(CommandIDs::a11yToggleLoop) == "No audio loaded");
  project.getAudioData().sampleRate = SAMPLE_RATE;
  project.getAudioData().waveform.setSize(1, 4 * SAMPLE_RATE);
  project.addNote(Note(5, 20, 60.0f));
  project.addNote(Note(25, 45, 64.0f));
  project.addNote(Note(55, 75, 67.0f));
  roll.setProject(&project);
  roll.setCycleEditEnabled(true);
  roll.setTimelineDisplayMode(TimelineDisplayMode::Time);
  int changes = 0;
  roll.onLoopRangeChanged = [&](const LoopRange& range) {
    ++changes;
    CHECK(range.startSeconds == project.getLoopRange().startSeconds);
    CHECK(range.endSeconds == project.getLoopRange().endSeconds);
    CHECK(range.enabled == project.getLoopRange().enabled);
  };
  const auto check = [&](juce::CommandID command, double pos, double start, double end,
                         bool enabled, int expectedChanges) {
    roll.setCursorTime(pos);
    CHECK(controller.executeCommand(command));
    CHECK(changes == expectedChanges);
    CHECK(project.getLoopRange().enabled == enabled);
    CHECK(std::abs(project.getLoopRange().startSeconds - start) < 1.0e-6);
    CHECK(std::abs(project.getLoopRange().endSeconds - end) < 1.0e-6);
  };
  juce::String speech;
  controller.onAnnouncement = [&](const juce::String& text) { speech = text; };
  check(CommandIDs::a11ySetLoopStart, 1, 1, 4, true, 1);
  CHECK(speech == "Loop start, 00:01.000");
  check(CommandIDs::a11ySetLoopEnd, 2, 1, 2, true, 2);
  CHECK(speech == "Loop end, 00:02.000");
  check(CommandIDs::a11ySetLoopStart, 0.5, 0.5, 2, true, 3);
  check(CommandIDs::a11ySetLoopStart, 3, 3, 4, true, 4);
  check(CommandIDs::a11ySetLoopEnd, 1, 0, 1, true, 5);
  check(CommandIDs::a11ySetLoopStart, 4, 0, 1, true, 5);
  check(CommandIDs::a11ySetLoopEnd, 0, 0, 1, true, 5);
  check(CommandIDs::a11ySetLoopStart, 3.995, 0, 1, true, 5);
  check(CommandIDs::a11ySetLoopEnd, 0.005, 0, 1, true, 5);
  check(CommandIDs::a11yToggleLoop, 0, 0, 1, false, 6);
  check(CommandIDs::a11yToggleLoop, 0, 0, 1, true, 7);
  check(CommandIDs::a11yClearLoop, 0, 0, 0, false, 8);
  check(CommandIDs::a11yClearLoop, 0, 0, 0, false, 8);
  CHECK(controller.editLoop(CommandIDs::a11yClearLoop) == "Loop already clear");
  check(CommandIDs::a11yToggleLoop, 0, 0, 0, false, 8);
  CHECK(controller.editLoop(CommandIDs::a11yToggleLoop) == TR("a11y.loop_no_range"));
  project.getNotes()[0].setSelected(true);
  project.getNotes()[1].setSelected(true);
  project.getNotes()[2].setRest(true);
  project.getNotes()[2].setSelected(true);
  check(CommandIDs::a11yToggleLoop, 0, framesToSeconds(5), framesToSeconds(45), true, 9);

  // Host-managed ARA clear disables looping without wiping DAW markers.
  CHECK(controller.editLoop(CommandIDs::a11yClearLoop, true) == TR("a11y.loop_cleared_host"));
  CHECK(!project.getLoopRange().enabled);
  CHECK(std::abs(project.getLoopRange().endSeconds - framesToSeconds(45)) < 1.0e-6);
  CHECK(controller.editLoop(CommandIDs::a11yClearLoop, true) == TR("a11y.loop_clear_host_only"));

  // Split ARA clip with negative timelineDisplayOffset must stay inside clip
  // bounds and never send negative host cycle start times.
  project.clearLoopRange();
  project.getAudioData().playbackRegionRanges = {{2.0, 3.5}};
  roll.setTrackViewMode(true);
  roll.setTimelineDisplayOffset(-2.5);
  roll.setCursorTime(3.0);
  CHECK(controller.executeCommand(CommandIDs::a11ySetLoopEnd));
  CHECK(std::abs(project.getLoopRange().startSeconds - 2.5) < 1.0e-6);
  CHECK(std::abs(project.getLoopRange().endSeconds - 3.0) < 1.0e-6);
  CHECK(roll.projectToTimeline(project.getLoopRange().startSeconds) >= -1.0e-6);

  const auto checkUnavailable = [&] {
    const auto previous = project.getLoopRange();
    const int previousChanges = changes;
    for (const auto command : {CommandIDs::a11ySetLoopStart, CommandIDs::a11ySetLoopEnd,
                               CommandIDs::a11yToggleLoop})
    {
      CHECK(controller.editLoop(command) == TR("a11y.loop_unavailable"));
      CHECK(project.getLoopRange().startSeconds == previous.startSeconds);
      CHECK(project.getLoopRange().endSeconds == previous.endSeconds);
      CHECK(project.getLoopRange().enabled == previous.enabled);
      CHECK(changes == previousChanges);
    }
  };
  project.getAudioData().playbackRegionRanges = {{1.0, 1.005}};
  roll.setTimelineDisplayOffset(0.0);
  roll.setCursorTime(1.002);
  checkUnavailable();
  CHECK(controller.editLoop(CommandIDs::a11yClearLoop, true) == TR("a11y.loop_cleared_host"));
  CHECK(!project.getLoopRange().enabled);

  project.getAudioData().playbackRegionRanges = {{0.5, 1.5}};
  roll.setTimelineDisplayOffset(-2.0);
  roll.setCursorTime(1.0);
  checkUnavailable();
  CHECK(controller.editLoop(CommandIDs::a11yClearLoop) == TR("a11y.loop_cleared"));
  CHECK(project.getLoopRange().startSeconds == 0.0);
  CHECK(project.getLoopRange().endSeconds == 0.0);
  CHECK(!project.getLoopRange().enabled);

  roll.setCycleEditEnabled(false);
  CHECK(controller.editLoop(CommandIDs::a11ySetLoopStart) == TR("a11y.loop_unavailable"));
  CHECK(controller.editLoop(CommandIDs::a11yClearLoop) == TR("a11y.loop_unavailable"));
  CHECK(!controller.handleKeyPress(juce::KeyPress('[', juce::ModifierKeys::commandModifier, '[')));
  CHECK(!controller.handleKeyPress(juce::KeyPress(']', juce::ModifierKeys::commandModifier, ']')));
  CHECK(!controller.handleKeyPress(juce::KeyPress('l')));
  CHECK(!controller.handleKeyPress(juce::KeyPress('l', juce::ModifierKeys::shiftModifier, 'L')));
  CHECK(!controller.handleKeyPress(juce::KeyPress(juce::KeyPress::pageUpKey)));
  CHECK(!controller.handleKeyPress(juce::KeyPress(juce::KeyPress::pageDownKey)));
}

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;
  testMusicalSpeechFormatter();
  testLocalizationKeys();
  testAraClipStepping();
  testLoopBoundaryCommands();
  testReaperCursorTracker();
  testHostCursorCommands();
  testStage1UiAccessibilityPolish();
  testPreferencesSpaceAndCapture();
  testWorkspaceZoomTitles();
  testBreathPreviewAndInspector();
  testControllerNavigationCoalescingAndUndo();
  testMouseDownFlushAndPolySelectionGuard();
  testStage2EditingParity();
  testPitchDrawingAccessibility();
  testChordLaneAccessibility();
  testPolyphonicAssignmentAccessibility();
  testEdgesChromaticOutOfTuneAndCursorSplit();
  testReferenceMismatchNavigationAndSplit();
  testReferenceTimingAndSpeech();
  testReferenceVocalFragments();
  testSplitSelectionTarget();
  testTrackReferenceShortcut();
  testRightBracketStepsPlayhead();
  testCommandAvailability();
  std::cout << "AccessibilityTests: ALL PASSED\n";
  return 0;
}
