#include "../Source/UI/Accessibility/AccessibleControlHelpers.h"
#include "../Source/UI/Accessibility/MusicalSpeechFormatter.h"
#include "../Source/UI/Accessibility/PianoRollAccessibilityController.h"
#include "../Source/UI/Components/StyledMessageBox.h"
#include "../Source/UI/Dialogs/FourierFilterDialog.h"
#include "../Source/UI/Dialogs/QuantizePitchDialog.h"
#include "../Source/UI/ParameterPanel.h"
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

static void testAccessibleSpaceActivation()
{
  struct PopupCounter final : juce::ComboBox
  {
    void showPopup() override { ++calls; }
    int calls = 0;
  } combo;
  juce::Component scope, outside;
  juce::TextButton button("Apply");
  juce::ToggleButton toggle("Snap");
  juce::TextEditor editor;
  int clicks = 0, toggles = 0;
  button.onClick = [&] { ++clicks; };
  toggle.onClick = [&] { ++toggles; };
  juce::Component *controls[] = {&button, &toggle, &combo, &editor};
  scope.setSize(180, 120);
  int y = 0;
  for (auto *control : controls)
  {
    scope.addAndMakeVisible(control);
    control->setBounds(0, y, 180, 30);
    y += 30;
  }
  scope.addToDesktop(0);
  scope.setVisible(true);
  scope.toFront(true);
  using AccessibilityUI::handleAccessibleSpaceActivation;
  const juce::KeyPress space(juce::KeyPress::spaceKey);
  const bool active = AccessibilityUI::ScreenReaderAnnouncer::isScreenReaderActive();
  for (auto *control : controls)
  {
    control->grabKeyboardFocus();
    CHECK(control->hasKeyboardFocus(false));
    for (int modifier : {juce::ModifierKeys::ctrlModifier, juce::ModifierKeys::shiftModifier,
                         juce::ModifierKeys::altModifier})
      CHECK(!handleAccessibleSpaceActivation(juce::KeyPress(juce::KeyPress::spaceKey, modifier, 0), &scope));
    CHECK(!handleAccessibleSpaceActivation(juce::KeyPress(juce::KeyPress::returnKey), &scope));
    CHECK(!handleAccessibleSpaceActivation(space, &outside));
    if (!active || control == &editor)
      CHECK(!handleAccessibleSpaceActivation(space, &scope));
  }
  // Button::triggerClick posts a message rather than invoking onClick inline.
  juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
  CHECK(clicks == 0 && toggles == 0 && !toggle.getToggleState());
  CHECK(combo.calls == 0);
  if (active)
  {
    for (auto *control : controls)
    {
      if (control == &editor)
        continue;
      control->grabKeyboardFocus();
      CHECK(handleAccessibleSpaceActivation(space, &scope));
    }
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    CHECK(clicks == 1 && toggles == 1 && toggle.getToggleState());
    CHECK(combo.calls == 1);
  }
}

static void testDialogFocusAndTitles()
{
  StyledMessageBox prompt("Export", "File exists");
  auto handler = prompt.createAccessibilityHandler();
  CHECK(handler != nullptr && handler->getRole() == juce::AccessibilityRole::dialogWindow);
  CHECK(handler->getTitle() == "Export, File exists");
  int closes = 0;
  prompt.onClose = [&] { ++closes; };
  CHECK(!prompt.keyPressed(juce::KeyPress(juce::KeyPress::spaceKey)));
  CHECK(closes == 0);
  CHECK(prompt.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
  CHECK(closes == 1);

  juce::Component host;
  PianoRollComponent roll;
  host.setSize(600, 500);
  host.addAndMakeVisible(roll);
  roll.setBounds(host.getLocalBounds());
  host.addToDesktop(0);
  host.setVisible(true);
  host.toFront(true);
  roll.grabKeyboardFocus();
  CHECK(roll.hasKeyboardFocus(false));
  {
    FourierFilterDialog dialog({}, 86.0f, {});
    host.addAndMakeVisible(dialog);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    CHECK(dialog.getTitle() == TR("fourier.title"));
    CHECK(dialog.hasKeyboardFocus(true));
    int sliders = 0;
    for (auto *child : dialog.getChildren())
      if (auto *slider = dynamic_cast<juce::Slider *>(child))
      {
        ++sliders;
        CHECK(!slider->getMouseClickGrabsKeyboardFocus());
        CHECK(slider->getWantsKeyboardFocus());
        CHECK(slider->getTitle() == TR("fourier.lowpass") || slider->getTitle() == TR("fourier.highpass"));
      }
    CHECK(sliders == 2);
    CHECK(!dialog.keyPressed(juce::KeyPress(juce::KeyPress::F4Key, juce::ModifierKeys::altModifier, 0)));
    CHECK(dialog.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
  }
  CHECK(roll.hasKeyboardFocus(false));

  int cancellations = 0;
  QuantizePitchDialog::showPopup(&host, {}, {0.f, 100.f}, 50.f, {0.f, 100.f}, 50.f, false,
                                 {}, [&](bool accepted) { CHECK(!accepted); ++cancellations; }, {});
  juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
  auto *popup = host.getChildComponent(1);
  CHECK(popup != nullptr && popup->getTitle() == TR("tooltip.quantize_macro"));
  CHECK(popup->hasKeyboardFocus(true));
  CHECK(!popup->keyPressed(juce::KeyPress(juce::KeyPress::tabKey)));
  CHECK(popup->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
  juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
  CHECK(cancellations == 1 && !QuantizePitchDialog::isPopupOpen());
  CHECK(roll.hasKeyboardFocus(false));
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
    CHECK(!slider->getMouseClickGrabsKeyboardFocus());
    if (!AccessibilityUI::ScreenReaderAnnouncer::isScreenReaderActive())
    {
      const auto before = slider->getValue();
      CHECK(!slider->keyPressed(juce::KeyPress(juce::KeyPress::homeKey)));
      CHECK(!slider->keyPressed(juce::KeyPress(juce::KeyPress::endKey)));
      CHECK(slider->getValue() == before);
    }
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
    CHECK(!brightness->keyPressed(juce::KeyPress(juce::KeyPress::homeKey)));
    CHECK(!brightness->keyPressed(juce::KeyPress(juce::KeyPress::endKey)));
    CHECK(!brightness->keyPressed(juce::KeyPress(juce::KeyPress::spaceKey)));
    CHECK(brightness->getValue() == 120.0);
  }
  panel.addToDesktop(0);
  auto *handler = brightness->getAccessibilityHandler();
  CHECK(handler != nullptr && handler->getTitle() == TR("panel.ui") + ": " + TR("param.brightness"));
  auto *value = handler->getValueInterface();
  CHECK(value != nullptr && value->getCurrentValueAsString() == "120 %");
  CHECK(AccessibilityUI::handleAccessibleSliderKeyPress(*brightness, juce::KeyPress(juce::KeyPress::upKey)));
  CHECK(value->getCurrentValueAsString() == "121 %");
  CHECK(brightness->getValue() == 121.0);
  CHECK(AccessibilityUI::handleAccessibleSliderKeyPress(*brightness, juce::KeyPress(juce::KeyPress::rightKey)));
  CHECK(brightness->getValue() == 122.0);
  CHECK(AccessibilityUI::handleAccessibleSliderKeyPress(*brightness, juce::KeyPress(juce::KeyPress::backspaceKey)));
  CHECK(brightness->getValue() == 100.0);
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

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;
  testMusicalSpeechFormatter();
  testLocalizationKeys();
  testAccessibleSpaceActivation();
  testDialogFocusAndTitles();
  testStage1UiAccessibilityPolish();
  testControllerNavigationCoalescingAndUndo();
  testMouseDownFlushAndPolySelectionGuard();
  testEdgesChromaticOutOfTuneAndCursorSplit();
  std::cout << "AccessibilityTests: ALL PASSED\n";
  return 0;
}
