#pragma once

#include "../../JuceHeader.h"
#include "AraClipStep.h"
#include "../../Models/Project.h"
#include "../../Utils/TransformParams.h"
#include "../PianoRoll/States/PitchDrawingHandler.h"

#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <vector>

class PianoRollComponent;
namespace polyphonic { struct ChordSpan; struct Analysis; }

namespace AccessibilityUI
{

/**
 * Approach B Accessibility Controller for PianoRollComponent.
 *
 * Provides keyboard-only navigation, note selection, multi-property pitch/timing/expression
 * editing, coalesced undo/resynthesis commits, and live screen-reader announcements
 * (via ScreenReaderAnnouncer without stealing keyboard focus)
 * with zero visual changes to the existing interface.
 */
class PianoRollAccessibilityController final : private juce::Timer
{
public:
    enum class PropertyMode
    {
        Pitch = 0,
        FinePitch,
        NoteStart,
        NoteEnd,
        NoteDuration,
        NotePosition,
        PitchDrift,
        Vibrato,
        Formant,
        Amplitude,
        SibilantBalance,
        TiltLeft,
        TiltRight,
        SmoothLeft,
        SmoothRight
    };

    explicit PianoRollAccessibilityController(PianoRollComponent& owner);
    ~PianoRollAccessibilityController() override;

    /** Creates the single Approach B AccessibilityHandler for PianoRollComponent. */
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler();

    /** Handles piano-roll keyboard navigation and editing. Returns true if consumed. */
    bool handleKeyPress(const juce::KeyPress& key);

    /** Executes an accessibility CommandID registered in ApplicationCommandManager. */
    bool executeCommand(juce::CommandID commandID);

    /** Flushes any in-progress coalesced nudge edit (call before undo/redo/project change). */
    void flushPendingCommit();
    bool hasPendingCommit() const { return pendingKind_ != PendingKind::None && pendingKind_ != PendingKind::PitchDrawingPreview; }
    std::function<void()> onPendingCommitStarted;
    bool cancelPitchDrawingIfActive();

    /** Called when PianoRollComponent binds a new Project*. */
    void onProjectChanged();
    void onPolyphonicAssignmentModeChanged(bool enabled);

    /** Speaks a message associated with the piano roll. */
    void announce(const juce::String& message, bool interrupt = true) const;

    /** Applies a loop command and returns its localized status for announcement. */
    juce::String editLoop(juce::CommandID commandID, bool hostManagedLoop = false);

    juce::String announceAraClipSwitched(const juce::String& name, int index, int total,
                                         double hostStartSeconds,
                                         AraClipStepResult::Outcome outcome = AraClipStepResult::Outcome::Switched);

    /** Concise live status string read when NVDA queries current focus (NVDA+Tab). */
    juce::String getFocusSummaryString() const;

    // Host / MainComponent integration callbacks
    std::function<void(const juce::String&)> onAnnouncement;
    std::function<void(double projectSeconds)> onRequestSeek;
    std::function<std::optional<double>()> onQueryHostCursorSeconds;
    std::function<void()> onRequestPitchMacroPopup;
    std::function<void(bool reverse)> onCycleLandmarkFocus;

private:
    friend class ::PianoRollComponent;
    enum class PendingKind
    {
        None,
        VocalMidiNudge,
        VocalPitchTool,
        PitchDrawingPreview,
        PolyPitchShift,
        PolyGain
    };

    void timerCallback() override;

    using DrawingAnchors = std::vector<PitchDrawingHandler::AnchorInfo>;
    bool isPitchDrawingModeActive() const;
    int ensureFocusedDrawingAnchorId(const DrawingAnchors& anchors) const;
    int focusedDrawingIndex(const DrawingAnchors& anchors) const;
    juce::String formatDrawingAnchorAnnouncement(const DrawingAnchors& anchors, int anchorId) const;
    juce::String formatDrawingAnchorPitch(float midi) const;
    bool addDrawingAnchorForKeyboard(bool initialFromSelectedNote);
    bool navigateDrawingAnchors(int direction, bool jumpToEdge = false);
    bool adjustDrawingAnchorTime(int direction, bool fine);
    bool adjustDrawingAnchorPitch(int direction, bool fine, bool octave);
    void moveDrawingAnchor(int frame, float midi);
    bool removeFocusedDrawingAnchor();
    bool applyDrawingFromKeyboard();
    bool cancelDrawingFromKeyboard();

    // Navigation & selection
    bool navigateNotes(int direction, bool extendSelection);
    bool navigateFirstOrLast(bool toLast);
    bool navigateOutOfTuneNotes(int direction);
    bool navigateReferenceMismatch(int direction);
    bool splitSelectedNoteAtReferenceBoundary();
    Note* getSplitTarget(const std::vector<Note*>& selected, double cursor) const;
    bool splitAndFocus(Note* target, int splitFrame, const char* messageKey, int offsetMs = 0);
    bool navigatePolyphonicChordGroup(int direction);
    bool stepPlayhead(int direction, bool fullBar);
    bool movePlayheadToSelectedNote();
    bool selectNoteAtPlayhead();
    bool navigateChords(int direction, bool jumpToEdge = false);
    bool activateFocusedChordEditor();
    void ensureChordNavigationValid() const;
    void onChordSegmentationChanged();
    bool canEditChords() const;
    bool announceChordEditRefusal() const;
    juce::String describeChordSpan(const polyphonic::ChordSpan& span,
                                   const juce::String& format = {}) const;
    int findChordIndexAtTime(double projectSeconds) const;
    bool splitOrMergeFocusedChord(bool merge);
    bool adjustFocusedChordBoundary(bool editStart, int direction);
    bool navigateBreaths(int direction);
    bool previewOrInspectBreath(bool preview);

    // Property selection & adjustment
    std::vector<PropertyMode> availableProperties() const;
    void cycleProperty(int direction);
    void setPropertyMode(PropertyMode mode, bool speak = true);
    bool adjustActiveProperty(int direction, const juce::ModifierKeys& mods);
    bool toggleOrActivateActiveProperty();
    bool adjustVocalPitchSemitones(float deltaSemitones, bool fineCents, bool bypassScaleSnap = false);
    bool adjustPitchChromaticStep(int direction);
    bool adjustVocalTiming(bool moveStart, bool moveEnd, int direction, bool coarse, bool bypassSnap,
                           bool speakDuration = false);
    bool adjustVocalTransform(PropertyMode mode, int direction, bool coarse, bool fine);
    bool adjustVocalGainOrSibilant(bool sibilant, int direction, bool coarse, bool fine);
    bool adjustBreathGain(int direction, bool coarse, bool fine);
    bool adjustPolyphonicProperty(PropertyMode mode, int direction, bool coarse, bool fine,
                                  bool bypassScaleSnap = false);

    // Direct musical commands
    bool auditionSelectedNote();
    void playPolyphonicPreview(int key, double startSeconds, double endSeconds);
    void playPolyphonicPreview(const std::vector<int>& keys, double startSeconds, double endSeconds);
    void playSingleNoteAutoPreview(int startFrame, int endFrame);
    bool quickSnapSelectedNotes(bool valueOnly = true);
    bool splitOrMergeSelectedNotes(bool merge);
    bool speakReferenceComparison() const;
    enum class CursorResolution { Local, ValidHost, OutsideActiveRegion };
    struct ResolvedCursor
    {
        CursorResolution status = CursorResolution::Local;
        double projectSeconds = 0.0;
    };
    ResolvedCursor resolveEffectiveCursor() const;
    bool isProjectTimeInActiveRegion(const Project& project, double projectSeconds) const;
    double getEffectiveCursorProjectSeconds() const;
    bool resetSelectedNotes(bool restoreAll);
    bool openRestoreContextMenu();

    // Spoken readouts
    void speakSelectedPitchAndCents() const;
    void speakFullNoteInspector() const;
    void speakTimelineStatus() const;
    void speakShortcutHelp() const;

    // Helpers
    std::vector<Note*> getOrderedVocalNotes() const;
    int findFocusedVocalIndex(const std::vector<Note*>& ordered) const;
    void ensureNoteVisibleInViewport(double startSeconds, double endSeconds, float midi);
    juce::String propertyName(PropertyMode mode) const;
    juce::String currentPropertyValueString(PropertyMode mode) const;
    juce::String formatProjectSeconds(double projectSeconds, bool forceBeats = false) const;
    juce::String buildReferenceSummary(double noteStartSec, double noteEndSec,
                                       float noteMidi, int refHz, bool brief) const;
    juce::String buildReferenceEdgeHint(double noteStartSec, double noteEndSec,
                                        float noteMidi, bool isStartEdge) const;

    void beginVocalMidiCoalesce(const std::vector<Note*>& notes);
    void beginVocalToolCoalesce(const std::vector<Note*>& notes);

    PianoRollComponent& owner_;
    PropertyMode activeProperty_ = PropertyMode::Pitch;
    enum class LastTimingEdge { None, Start, End };
    LastTimingEdge lastTimingEdge_ = LastTimingEdge::None;
    int lastTimingFocusId_ = -1;
    void resetLastTimingEdge()
    {
        lastTimingEdge_ = LastTimingEdge::None;
        lastTimingFocusId_ = -1;
    }

    // Anchor & focus tracking (stored by chronological index / key, never raw Note*)
    int vocalAnchorIndex_ = -1;
    int vocalFocusIndex_ = -1;
    int polyAnchorOrderIndex_ = -1;
    int polyFocusOrderIndex_ = -1;
    int focusedAssignmentKey_ = -1;
    std::weak_ptr<const polyphonic::Analysis> focusedAssignmentAnalysis_;
    int currentAssignmentKey() const;
    void rememberAssignmentKey(int key);
    void scheduleCommit();
    bool editAssignment(int direction);
    bool focusAssignmentItem(int key);
    int focusedBreathKey_ = -1;
    mutable int focusedChordIndex_ = -1;
    mutable double focusedChordTime_ = -1.0;
    mutable int focusedDrawingAnchorId_ = -1;

    bool breathNavigationMode_ = false;
    mutable bool chordNavigationMode_ = false;
    bool autoPreviewOnNavigate_ = true;

    // Coalesced keyboard nudge commit state (prevents vocoder/undo thrashing on key repeat)
    struct PendingVocalNote
    {
        size_t noteIndex = 0;
        int srcStartFrame = 0;
        int srcEndFrame = 0;
        float oldMidi = 0.0f;
        TransformParams oldParams;
    };

    static constexpr int kCoalesceDelayMs = 280;
    PendingKind pendingKind_ = PendingKind::None;
    Project* pendingProject_ = nullptr;
    std::vector<PendingVocalNote> pendingVocalNotes_;
    std::set<int> pendingPolySelection_;
    float pendingPolySemitoneDelta_ = 0.0f;
    float pendingPolyTargetGainDb_ = 0.0f;
};

} // namespace AccessibilityUI
