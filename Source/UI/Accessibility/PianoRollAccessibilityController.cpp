#include "PianoRollAccessibilityController.h"

#include "MusicalSpeechFormatter.h"
#include "ScreenReaderAnnouncer.h"
#include "../Commands.h"
#include "../PianoRollComponent.h"
#include "../PianoRoll/States/TimingHandler.h"
#include "../../Audio/BreathNotes.h"
#include "../../Audio/Polyphonic/PolyEngine.h"
#include "../../Undo/AmplitudeAction.h"
#include "../../Undo/GainEditAction.h"
#include "../../Undo/NoteActions.h"
#include "../../Undo/PitchToolAction.h"
#include "../../Undo/DragActions.h"
#include "../../Utils/Localization.h"
#include "../../Utils/PitchCurveProcessor.h"
#include "../../Utils/ScaleUtils.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace AccessibilityUI
{

namespace
{
using PropertyMode = PianoRollAccessibilityController::PropertyMode;
constexpr double kRangeEps = 1.0e-4;

void validateProperty(PropertyMode& active, const std::vector<PropertyMode>& available)
{
    if (std::find(available.begin(), available.end(), active) == available.end())
        active = PropertyMode::Pitch;
}

int getFocusedPolyNoteKey(const PolyphonicNoteLayer& layer, int index,
                          const std::vector<PolyphonicNoteLayer::AccessiblePolyNoteInfo>& ordered)
{
    const auto& sel = layer.getSelection();
    if (index >= 0 && index < static_cast<int>(ordered.size()))
    {
        const int key = ordered[static_cast<size_t>(index)].key;
        if (sel.count(key) != 0)
            return key;
    }
    return sel.empty() ? -1 : *sel.begin();
}

int getFocusedPolyNoteKey(const PolyphonicNoteLayer& layer, int index)
{
    return getFocusedPolyNoteKey(layer, index, layer.getOrderedNotesForNavigation());
}

juce::String localizeModifierNames(juce::String text)
{
#if JUCE_MAC
    text = text.replace("Ctrl+Alt", "Cmd+Option")
               .replace("Ctrl", "Cmd")
               .replace("Alt", "Option");
#endif
    return text;
}

class PianoRollAccessibilityHandler final : public juce::AccessibilityHandler
{
public:
    PianoRollAccessibilityHandler(PianoRollComponent& component,
                                  PianoRollAccessibilityController& controller)
        : juce::AccessibilityHandler(
              component,
              juce::AccessibilityRole::list,
              makeActions(component)),
          controller_(controller)
    {
    }

    juce::String getTitle() const override
    {
        // Expose the live piano-roll state in the title so screen readers speak the
        // current note and property on focus and NVDA+Tab without a read-only value.
        const auto summary = controller_.getFocusSummaryString();
        if (summary.isNotEmpty())
            return TR("titlebar.pitch_editor") + ", " + summary;
        return TR("titlebar.pitch_editor");
    }

    juce::String getHelp() const override
    {
        return localizeModifierNames(TR("a11y.help_short"));
    }

private:
    static juce::AccessibilityActions makeActions(PianoRollComponent& component)
    {
        juce::AccessibilityActions actions;
        actions.addAction(juce::AccessibilityActionType::focus, [&component]
        {
            component.grabKeyboardFocus();
        });
        return actions;
    }

    const PianoRollAccessibilityController& controller_;
};

std::vector<breathnotes::Placement> collectDrawnBreathNotes(const Project& project)
{
    std::vector<breathnotes::Placement> out;
    for (const auto& placement : breathnotes::place(project, breathnotes::Layout::committed))
    {
        if (placement.drawn && placement.breath)
            out.push_back(placement);
    }
    return out;
}

float breathGainDbByKey(const Project& project, int key)
{
    const auto placements = breathnotes::place(project, breathnotes::Layout::committed);
    if (const auto* placement = breathnotes::find(placements, key))
        return breathnotes::gainDb(project.getAudioData(), *placement);
    return 0.0f;
}
} // namespace

PianoRollAccessibilityController::PianoRollAccessibilityController(PianoRollComponent& owner)
    : owner_(owner)
{
}

PianoRollAccessibilityController::~PianoRollAccessibilityController()
{
    stopTimer();
}

std::unique_ptr<juce::AccessibilityHandler>
PianoRollAccessibilityController::createAccessibilityHandler()
{
    return std::make_unique<PianoRollAccessibilityHandler>(owner_, *this);
}

void PianoRollAccessibilityController::announce(const juce::String& message, bool interrupt) const
{
    if (onAnnouncement)
        onAnnouncement(message);
    ScreenReaderAnnouncer::announce(owner_, message, interrupt);
}

juce::String PianoRollAccessibilityController::announceAraClipSwitched(
    const juce::String& name, int index, int total, double hostStartSeconds,
    AraClipStepResult::Outcome outcome)
{
    using Outcome = AraClipStepResult::Outcome;
    juce::String message;
    switch (outcome)
    {
        case Outcome::Empty:   message = TR("a11y.ara_no_clips"); break;
        case Outcome::Single:  message = TR("a11y.ara_single_clip"); break;
        case Outcome::AtFirst: message = TR("a11y.ara_first_clip"); break;
        case Outcome::AtLast:  message = TR("a11y.ara_last_clip"); break;
        case Outcome::Switched:
        {
            // Split clips can share a project, so binding alone may not reset
            // focus or clear stale note selection from the previous clip.
            onProjectChanged();
            if (auto* project = owner_.getProject())
            {
                project->deselectAllNotes();
                owner_.getPolyphonicLayer().clearSelection();
                if (owner_.onNoteSelected)
                    owner_.onNoteSelected(nullptr);
                owner_.updatePreviewButtonBounds();
                owner_.updatePitchToolHandlesFromSelection();
                owner_.repaint();

                int count = 0;
                const auto& ranges = project->getAudioData().playbackRegionRanges;
                const auto overlaps = [&ranges](double start, double end) {
                    if (ranges.empty())
                        return true;
                    for (const auto& span : ranges)
                        if (start < span.second && end > span.first)
                            return true;
                    return false;
                };
                if (owner_.isPolyphonicActive())
                {
                    for (const auto& note : owner_.getPolyphonicLayer().getOrderedNotesForNavigation())
                        if (overlaps(note.startSeconds, note.endSeconds))
                            ++count;
                }
                else
                {
                    for (const auto& note : project->getNotes())
                        if (!note.isRest() && overlaps(framesToSeconds(note.getStartFrame()),
                                                       framesToSeconds(note.getEndFrame())))
                            ++count;
                }
                message = TR("a11y.ara_clip_switched").replace("{count}", juce::String(count));
            }
            else
            {
                message = TR("a11y.ara_clip_switched_analyzing");
            }
            break;
        }
    }
    // A clip's local downbeat must not shift the host bar in Clip view.
    const auto position = MusicalSpeechFormatter::formatTimelinePosition(
        owner_.timelineDisplayMode, hostStartSeconds, hostStartSeconds,
        owner_.timelineTempoBpm, owner_.timelineBeatNumerator, owner_.timelineBeatDenominator);
    message = message.replace("{index}", juce::String(index))
                     .replace("{total}", juce::String(total))
                     .replace("{start}", position)
                     .replace("{name}", name);
    announce(message);
    return message;
}

void PianoRollAccessibilityController::onProjectChanged()
{
    resetLastTimingEdge();
    focusedDrawingAnchorId_ = -1;
    stopTimer();
    pendingKind_ = PendingKind::None;
    pendingProject_ = nullptr;
    pendingVocalNotes_.clear();
    pendingPolySelection_.clear();
    pendingPolySemitoneDelta_ = 0.0f;
    pendingPolyTargetGainDb_ = 0.0f;

    vocalAnchorIndex_ = -1;
    vocalFocusIndex_ = -1;
    polyAnchorOrderIndex_ = -1;
    polyFocusOrderIndex_ = -1;
    focusedAssignmentKey_ = -1;
    focusedBreathKey_ = -1;
    breathNavigationMode_ = false;
    focusedChordIndex_ = -1;
    focusedChordTime_ = -1.0;
    chordNavigationMode_ = false;
    validateProperty(activeProperty_, availableProperties());
}

void PianoRollAccessibilityController::onPolyphonicAssignmentModeChanged(bool enabled)
{
    if (enabled)
    {
        chordNavigationMode_ = false;
        focusedChordIndex_ = -1;
    }
    else
    {
        focusedAssignmentKey_ = -1;
    }
}

void PianoRollAccessibilityController::scheduleCommit()
{
    const bool starting = !isTimerRunning();
    startTimer(kCoalesceDelayMs);
    if (starting && onPendingCommitStarted)
        onPendingCommitStarted();
}

void PianoRollAccessibilityController::timerCallback()
{
    flushPendingCommit();
}

void PianoRollAccessibilityController::flushPendingCommit()
{
    stopTimer();

    if (pendingKind_ == PendingKind::None)
        return;

    const auto kind = pendingKind_;
    Project* proj = pendingProject_;
    pendingKind_ = PendingKind::None;
    pendingProject_ = nullptr;

    if (proj == nullptr || proj != owner_.getProject())
    {
        pendingVocalNotes_.clear();
        pendingPolySelection_.clear();
        pendingPolySemitoneDelta_ = 0.0f;
        pendingPolyTargetGainDb_ = 0.0f;
        return;
    }

    if (kind == PendingKind::PitchDrawingPreview)
    {
        if (auto* handler = owner_.getPitchDrawingHandler())
            handler->flushPreviewToProject();
        return;
    }

    if (kind == PendingKind::VocalMidiNudge || kind == PendingKind::VocalPitchTool)
    {
        auto& projNotes = proj->getNotes();
        std::vector<Note*> notes;
        std::vector<float> matchedOldMidis;
        std::vector<TransformParams> matchedOldParams;
        notes.reserve(pendingVocalNotes_.size());

        for (const auto& entry : pendingVocalNotes_)
        {
            Note* matched = nullptr;
            if (entry.noteIndex < projNotes.size())
            {
                auto& candidate = projNotes[entry.noteIndex];
                if (!candidate.isRest() &&
                    candidate.getSrcStartFrame() == entry.srcStartFrame &&
                    candidate.getSrcEndFrame() == entry.srcEndFrame)
                {
                    matched = &candidate;
                }
            }
            if (matched == nullptr)
            {
                for (auto& n : projNotes)
                {
                    if (!n.isRest() &&
                        n.getSrcStartFrame() == entry.srcStartFrame &&
                        n.getSrcEndFrame() == entry.srcEndFrame)
                    {
                        matched = &n;
                        break;
                    }
                }
            }

            if (matched != nullptr)
            {
                notes.push_back(matched);
                if (kind == PendingKind::VocalMidiNudge)
                    matchedOldMidis.push_back(entry.oldMidi);
                else if (kind == PendingKind::VocalPitchTool)
                    matchedOldParams.push_back(entry.oldParams);
            }
        }

        if (!notes.empty())
        {
            int dirtyStart = std::numeric_limits<int>::max();
            int dirtyEnd = std::numeric_limits<int>::min();
            for (auto* note : notes)
            {
                note->markDirty();
                note->markSynthDirty();
                dirtyStart = std::min(dirtyStart, note->getStartFrame());
                dirtyEnd = std::max(dirtyEnd, note->getEndFrame());
            }

            PitchCurveProcessor::rebuildBaseFromNotes(*proj);
            owner_.invalidateBasePitchCache();
            proj->markNoteEditDirtyRange(dirtyStart, dirtyEnd);

            if (owner_.undoManager != nullptr)
            {
                if (kind == PendingKind::VocalMidiNudge &&
                    matchedOldMidis.size() == notes.size())
                {
                    std::vector<float> newMidis;
                    newMidis.reserve(notes.size());
                    bool anyChanged = false;
                    for (size_t i = 0; i < notes.size(); ++i)
                    {
                        newMidis.push_back(notes[i]->getMidiNote());
                        if (std::abs(newMidis[i] - matchedOldMidis[i]) > 1.0e-5f)
                            anyChanged = true;
                    }

                    if (anyChanged)
                    {
                        auto action = std::make_unique<MultiNoteMidiNudgeAction>(
                            *proj, notes, matchedOldMidis, newMidis,
                            [proj, dirtyStart, dirtyEnd](const std::vector<Note*>& changedNotes)
                            {
                                PitchCurveProcessor::rebuildBaseFromNotes(*proj);
                                for (auto* n : changedNotes)
                                    if (n)
                                        n->markSynthDirty();
                                proj->markNoteEditDirtyRange(dirtyStart, dirtyEnd);
                            });
                        owner_.undoManager->addAction(std::move(action));
                    }
                }
                else if (kind == PendingKind::VocalPitchTool &&
                         matchedOldParams.size() == notes.size())
                {
                    std::vector<TransformParams> newParams;
                    newParams.reserve(notes.size());
                    bool anyChanged = false;
                    for (size_t i = 0; i < notes.size(); ++i)
                    {
                        newParams.push_back(TransformParams::fromNote(*notes[i]));
                        if (newParams[i] != matchedOldParams[i])
                            anyChanged = true;
                    }

                    if (anyChanged)
                    {
                        auto action = std::make_unique<PitchToolAction>(
                            proj, notes, matchedOldParams, newParams, nullptr);
                        owner_.undoManager->addAction(std::move(action));
                    }
                }
            }

            if (owner_.onNoteDragAuditionFinished)
                owner_.onNoteDragAuditionFinished();
            if (owner_.onPitchEdited)
                owner_.onPitchEdited();
            if (owner_.onPitchEditFinished)
                owner_.onPitchEditFinished();
            owner_.repaint();
        }

        pendingVocalNotes_.clear();
        return;
    }

    if (kind == PendingKind::PolyPitchShift && owner_.isPolyphonicActive())
    {
        auto& layer = owner_.getPolyphonicLayer();
        const float delta = pendingPolySemitoneDelta_;
        const auto targetSelection = std::move(pendingPolySelection_);
        pendingPolySelection_.clear();
        pendingPolySemitoneDelta_ = 0.0f;
        layer.endPreview();
        if (std::abs(delta) > 1.0e-5f &&
            !targetSelection.empty() &&
            layer.getSelection() == targetSelection)
        {
            const bool isFine = std::abs(delta - std::round(delta)) > 1.0e-4f;
            layer.shiftSelectionSemitones(delta, isFine ? "Detune Notes" : "Transpose Notes");
        }
        if (owner_.onPolyphonicDragFinished)
            owner_.onPolyphonicDragFinished();
        owner_.repaint();
        return;
    }

    if (kind == PendingKind::PolyGain && owner_.isPolyphonicActive())
    {
        auto& layer = owner_.getPolyphonicLayer();
        const float targetDb = pendingPolyTargetGainDb_;
        const auto targetSelection = std::move(pendingPolySelection_);
        pendingPolySelection_.clear();
        pendingPolyTargetGainDb_ = 0.0f;
        layer.endPreview();
        if (!targetSelection.empty() && layer.getSelection() == targetSelection)
            layer.setSelectionGainDb(targetDb);
        if (owner_.onPolyphonicDragFinished)
            owner_.onPolyphonicDragFinished();
        owner_.repaint();
    }
}

void PianoRollAccessibilityController::beginVocalMidiCoalesce(const std::vector<Note*>& notes)
{
    auto* proj = owner_.getProject();
    if (proj == nullptr)
        return;

    const auto& projNotes = proj->getNotes();
    auto indexOf = [&projNotes](const Note* n) -> size_t
    {
        if (!projNotes.empty() && n >= projNotes.data() && n < projNotes.data() + projNotes.size())
            return static_cast<size_t>(n - projNotes.data());
        for (size_t idx = 0; idx < projNotes.size(); ++idx)
            if (&projNotes[idx] == n)
                return idx;
        return projNotes.size();
    };

    if (pendingKind_ == PendingKind::VocalMidiNudge &&
        pendingProject_ == proj &&
        pendingVocalNotes_.size() == notes.size())
    {
        bool sameNotes = true;
        for (size_t i = 0; i < notes.size(); ++i)
        {
            if (indexOf(notes[i]) != pendingVocalNotes_[i].noteIndex ||
                notes[i]->getSrcStartFrame() != pendingVocalNotes_[i].srcStartFrame ||
                notes[i]->getSrcEndFrame() != pendingVocalNotes_[i].srcEndFrame)
            {
                sameNotes = false;
                break;
            }
        }
        if (sameNotes)
            return;
    }

    flushPendingCommit();
    pendingKind_ = PendingKind::VocalMidiNudge;
    pendingProject_ = proj;
    pendingVocalNotes_.clear();
    pendingVocalNotes_.reserve(notes.size());
    for (const auto* n : notes)
    {
        PendingVocalNote entry;
        entry.noteIndex = indexOf(n);
        entry.srcStartFrame = n->getSrcStartFrame();
        entry.srcEndFrame = n->getSrcEndFrame();
        entry.oldMidi = n->getMidiNote();
        pendingVocalNotes_.push_back(entry);
    }
}

void PianoRollAccessibilityController::beginVocalToolCoalesce(const std::vector<Note*>& notes)
{
    auto* proj = owner_.getProject();
    if (proj == nullptr)
        return;

    const auto& projNotes = proj->getNotes();
    auto indexOf = [&projNotes](const Note* n) -> size_t
    {
        if (!projNotes.empty() && n >= projNotes.data() && n < projNotes.data() + projNotes.size())
            return static_cast<size_t>(n - projNotes.data());
        for (size_t idx = 0; idx < projNotes.size(); ++idx)
            if (&projNotes[idx] == n)
                return idx;
        return projNotes.size();
    };

    if (pendingKind_ == PendingKind::VocalPitchTool &&
        pendingProject_ == proj &&
        pendingVocalNotes_.size() == notes.size())
    {
        bool sameNotes = true;
        for (size_t i = 0; i < notes.size(); ++i)
        {
            if (indexOf(notes[i]) != pendingVocalNotes_[i].noteIndex ||
                notes[i]->getSrcStartFrame() != pendingVocalNotes_[i].srcStartFrame ||
                notes[i]->getSrcEndFrame() != pendingVocalNotes_[i].srcEndFrame)
            {
                sameNotes = false;
                break;
            }
        }
        if (sameNotes)
            return;
    }

    flushPendingCommit();
    pendingKind_ = PendingKind::VocalPitchTool;
    pendingProject_ = proj;
    pendingVocalNotes_.clear();
    pendingVocalNotes_.reserve(notes.size());
    for (const auto* n : notes)
    {
        PendingVocalNote entry;
        entry.noteIndex = indexOf(n);
        entry.srcStartFrame = n->getSrcStartFrame();
        entry.srcEndFrame = n->getSrcEndFrame();
        entry.oldParams = TransformParams::fromNote(*n);
        pendingVocalNotes_.push_back(entry);
    }
}

std::vector<Note*> PianoRollAccessibilityController::getOrderedVocalNotes() const
{
    std::vector<Note*> notes;
    auto* proj = owner_.getProject();
    if (proj == nullptr)
        return notes;

    for (auto& note : proj->getNotes())
    {
        if (!note.isRest())
            notes.push_back(&note);
    }

    std::stable_sort(notes.begin(), notes.end(),
                     [](const Note* a, const Note* b)
                     {
                         if (a->getStartFrame() != b->getStartFrame())
                             return a->getStartFrame() < b->getStartFrame();
                         return a->getAdjustedMidiNote() < b->getAdjustedMidiNote();
                     });
    return notes;
}

int PianoRollAccessibilityController::findFocusedVocalIndex(const std::vector<Note*>& ordered) const
{
    if (ordered.empty())
        return -1;

    if (vocalFocusIndex_ >= 0 && vocalFocusIndex_ < static_cast<int>(ordered.size()) &&
        ordered[static_cast<size_t>(vocalFocusIndex_)]->isSelected())
    {
        return vocalFocusIndex_;
    }

    for (size_t i = 0; i < ordered.size(); ++i)
    {
        if (ordered[i]->isSelected())
            return static_cast<int>(i);
    }
    return -1;
}

void PianoRollAccessibilityController::ensureNoteVisibleInViewport(double startSeconds,
                                                                   double endSeconds,
                                                                   float midi)
{
    const float pps = owner_.getPixelsPerSecond();
    const int visibleWidth = owner_.getVisibleContentWidth();
    if (pps > 0.0f && visibleWidth > 0)
    {
        const double noteLeftX = startSeconds * pps;
        const double noteRightX = endSeconds * pps;
        const double viewLeft = owner_.getScrollX();
        const double viewRight = viewLeft + static_cast<double>(visibleWidth);
        const double margin = std::min(60.0, static_cast<double>(visibleWidth) * 0.15);

        if (noteLeftX < viewLeft + margin || noteRightX > viewRight - margin)
        {
            const double noteCenter = 0.5 * (noteLeftX + noteRightX);
            owner_.setScrollX(noteCenter - static_cast<double>(visibleWidth) * 0.5);
            if (owner_.onScrollChanged)
                owner_.onScrollChanged(owner_.getScrollX());
        }
    }

    const int visibleHeight = owner_.getVisibleContentHeight();
    const float noteY = owner_.midiToY(midi);
    if (visibleHeight > 0)
    {
        const double viewTop = owner_.getScrollY();
        const double viewBottom = viewTop + static_cast<double>(visibleHeight);
        const double marginY = std::min(40.0, static_cast<double>(visibleHeight) * 0.15);
        if (noteY < viewTop + marginY || noteY + owner_.getPixelsPerSemitone() > viewBottom - marginY)
            owner_.centerOnPitchRange(midi - 2.0f, midi + 2.0f);
    }
}

juce::String PianoRollAccessibilityController::formatProjectSeconds(double projectSeconds, bool forceBeats) const
{
    const double timelineSec = owner_.projectToTimeline(projectSeconds);
    const double beatGridSec = owner_.coordMapper != nullptr
                                   ? owner_.coordMapper->projectToBeatGrid(projectSeconds)
                                   : timelineSec;
    return MusicalSpeechFormatter::formatTimelinePosition(
        forceBeats ? TimelineDisplayMode::Beats : owner_.timelineDisplayMode,
        timelineSec,
        beatGridSec,
        owner_.timelineTempoBpm,
        owner_.timelineBeatNumerator,
        owner_.timelineBeatDenominator);
}

juce::String PianoRollAccessibilityController::propertyName(PropertyMode mode) const
{
    switch (mode)
    {
        case PropertyMode::Pitch:           return TR("param.pitch");
        case PropertyMode::FinePitch:       return TR("handle.fine_pitch");
        case PropertyMode::NoteStart:       return TR("a11y.prop.note_start");
        case PropertyMode::NoteEnd:         return TR("a11y.prop.note_end");
        case PropertyMode::NoteDuration:    return TR("a11y.prop.note_duration");
        case PropertyMode::NotePosition:    return TR("a11y.prop.note_position");
        case PropertyMode::PitchDrift:      return TR("handle.pitch_drift");
        case PropertyMode::Vibrato:         return TR("handle.vibrato");
        case PropertyMode::Formant:         return TR("handle.formant");
        case PropertyMode::Amplitude:       return TR("handle.amplitude");
        case PropertyMode::SibilantBalance: return TR("handle.sibilant_balance");
        case PropertyMode::TiltLeft:        return TR("handle.tilt_left");
        case PropertyMode::TiltRight:       return TR("handle.tilt_right");
        case PropertyMode::SmoothLeft:      return TR("a11y.prop.smooth_left");
        case PropertyMode::SmoothRight:     return TR("a11y.prop.smooth_right");
    }
    return TR("param.pitch");
}

std::vector<PianoRollAccessibilityController::PropertyMode>
PianoRollAccessibilityController::availableProperties() const
{
    // The roll receives the new project before the polyphonic layer does.
    const auto* project = owner_.getProject();
    const bool polyphonic = project != nullptr && project->isPolyphonic();
    if (breathNavigationMode_ && focusedBreathKey_ >= 0 && !polyphonic)
        return { PropertyMode::Amplitude };

    if (polyphonic)
    {
        return {
            PropertyMode::Pitch,
            PropertyMode::FinePitch,
            PropertyMode::NoteStart,
            PropertyMode::NoteEnd,
            PropertyMode::NoteDuration,
            PropertyMode::NotePosition,
            PropertyMode::Amplitude
        };
    }

    return {
        PropertyMode::Pitch,
        PropertyMode::FinePitch,
        PropertyMode::NoteStart,
        PropertyMode::NoteEnd,
        PropertyMode::NoteDuration,
        PropertyMode::NotePosition,
        PropertyMode::PitchDrift,
        PropertyMode::Vibrato,
        PropertyMode::Formant,
        PropertyMode::Amplitude,
        PropertyMode::SibilantBalance,
        PropertyMode::TiltLeft,
        PropertyMode::TiltRight,
        PropertyMode::SmoothLeft,
        PropertyMode::SmoothRight
    };
}

juce::String PianoRollAccessibilityController::currentPropertyValueString(PropertyMode mode) const
{
    auto* proj = owner_.getProject();
    if (proj == nullptr)
        return TR("a11y.no_project");

    const int refHz = proj->getPitchReferenceHz();

    if (breathNavigationMode_ && focusedBreathKey_ >= 0 && !owner_.isPolyphonicActive())
    {
        return MusicalSpeechFormatter::formatDecibels(
            breathGainDbByKey(*proj, focusedBreathKey_));
    }

    if (owner_.isPolyphonicActive())
    {
        const auto& layer = owner_.getPolyphonicLayer();
        const auto& sel = layer.getSelection();
        if (sel.empty())
            return TR("param.no_selection");

        const auto info = layer.getNoteInfo(getFocusedPolyNoteKey(layer, polyFocusOrderIndex_));
        if (!info)
            return TR("param.no_selection");

        switch (mode)
        {
            case PropertyMode::Pitch:
            case PropertyMode::FinePitch:
                return MusicalSpeechFormatter::formatPitchAndCents(info->midi, refHz);
            case PropertyMode::NoteStart:
            case PropertyMode::NotePosition:
                return formatProjectSeconds(info->startSeconds);
            case PropertyMode::NoteEnd:
                return formatProjectSeconds(info->endSeconds);
            case PropertyMode::NoteDuration:
                return MusicalSpeechFormatter::formatDuration(info->endSeconds - info->startSeconds);
            case PropertyMode::Amplitude:
                return MusicalSpeechFormatter::formatDecibels(
                    pendingKind_ == PendingKind::PolyGain ? pendingPolyTargetGainDb_ : info->gainDb);
            default:
                return MusicalSpeechFormatter::formatPitchAndCents(info->midi, refHz);
        }
    }

    const auto ordered = getOrderedVocalNotes();
    const int idx = findFocusedVocalIndex(ordered);
    if (idx < 0 || idx >= static_cast<int>(ordered.size()))
        return TR("param.no_selection");

    const Note* note = ordered[static_cast<size_t>(idx)];
    const double startSec = framesToSeconds(note->getStartFrame());
    const double endSec = framesToSeconds(note->getEndFrame());

    switch (mode)
    {
        case PropertyMode::Pitch:
        case PropertyMode::FinePitch:
            return MusicalSpeechFormatter::formatPitchAndCents(note->getAdjustedMidiNote(), refHz);
        case PropertyMode::NoteStart:
        case PropertyMode::NotePosition:
            return formatProjectSeconds(startSec);
        case PropertyMode::NoteEnd:
            return formatProjectSeconds(endSec);
        case PropertyMode::NoteDuration:
            return MusicalSpeechFormatter::formatDuration(endSec - startSec);
        case PropertyMode::PitchDrift:
            return MusicalSpeechFormatter::formatPercent(note->getPitchDrift());
        case PropertyMode::Vibrato:
            return MusicalSpeechFormatter::formatPercent(note->getVibrato());
        case PropertyMode::Formant:
            return MusicalSpeechFormatter::formatSemitones(note->getFormantShift(), 1);
        case PropertyMode::Amplitude:
            return MusicalSpeechFormatter::formatDecibels(note->getVolumeDb());
        case PropertyMode::SibilantBalance:
            return MusicalSpeechFormatter::formatPercent(note->getSibilantBalance(), true);
        case PropertyMode::TiltLeft:
            return MusicalSpeechFormatter::formatSemitones(note->getTiltLeft(), 2);
        case PropertyMode::TiltRight:
            return MusicalSpeechFormatter::formatSemitones(note->getTiltRight(), 2);
        case PropertyMode::SmoothLeft:
            return TR("a11y.frames").replace("{count}", juce::String(note->getSmoothLeftFrames()));
        case PropertyMode::SmoothRight:
            return TR("a11y.frames").replace("{count}", juce::String(note->getSmoothRightFrames()));
    }
    return {};
}

juce::String PianoRollAccessibilityController::getFocusSummaryString() const
{
    ensureChordNavigationValid();
    if (isPitchDrawingModeActive() && owner_.hasUnappliedDrawing())
    {
        const auto anchors = owner_.getPitchDrawingHandler()->getAnchors();
        if (!anchors.empty())
            return formatDrawingAnchorAnnouncement(anchors, ensureFocusedDrawingAnchorId(anchors));
    }
    else
        focusedDrawingAnchorId_ = -1;
    auto* proj = owner_.getProject();
    if (proj == nullptr)
        return TR("a11y.no_audio");

    if (chordNavigationMode_ && owner_.chordLane != nullptr)
    {
        const auto& spans = owner_.chordLane->getChords(owner_.getChordGrid());
        if (!spans.empty())
        {
            const int idx = juce::jlimit(0, static_cast<int>(spans.size()) - 1, focusedChordIndex_);
            return describeChordSpan(spans[static_cast<size_t>(idx)]);
        }
    }

    const int refHz = proj->getPitchReferenceHz();
    if (owner_.isPolyphonicActive())
    {
        const auto& layer = owner_.getPolyphonicLayer();
        if (owner_.isPolyphonicAssignmentMode())
        {
            if (const auto info = layer.getNoteInfo(currentAssignmentKey()))
            {
                const auto pitch = MusicalSpeechFormatter::formatPitchAndCents(info->midi, refHz);
                const auto time = formatProjectSeconds(info->startSeconds);
                return info->isCandidate ? TR("a11y.assignment_candidate_item").replace("{pitch}", pitch).replace("{time}", time)
                                         : pitch + ", " + time;
            }
        }
        const auto ordered = layer.getOrderedNotesForNavigation();
        const auto& sel = layer.getSelection();
        if (ordered.empty())
            return TR("a11y.poly_mode_empty");
        if (sel.empty())
            return TR("a11y.poly_mode_none_selected").replace("{count}", juce::String(ordered.size()));

        const auto info = layer.getNoteInfo(getFocusedPolyNoteKey(layer, polyFocusOrderIndex_, ordered));
        if (!info)
            return TR("a11y.poly_mode");
        return MusicalSpeechFormatter::formatPitchAndCents(info->midi, refHz) +
               ", " + propertyName(activeProperty_);
    }

    const auto ordered = getOrderedVocalNotes();
    if (ordered.empty())
        return TR("a11y.vocal_mode_empty");

    const int idx = findFocusedVocalIndex(ordered);
    if (idx < 0)
        return TR("a11y.vocal_mode_none_selected").replace("{count}", juce::String(ordered.size()));

    const Note* note = ordered[static_cast<size_t>(idx)];
    return TR("a11y.note_of")
               .replace("{index}", juce::String(idx + 1))
               .replace("{total}", juce::String(ordered.size())) + ", " +
           MusicalSpeechFormatter::formatPitchAndCents(note->getAdjustedMidiNote(), refHz) +
           ", " + propertyName(activeProperty_);
}

juce::String PianoRollAccessibilityController::editLoop(juce::CommandID commandID, bool hostManagedLoop)
{
    constexpr double kMinLoopSpanSeconds = 0.01;
    auto* project = owner_.getProject();
    const double duration = project ? project->getAudioData().getDuration() : 0.0;
    if (duration <= 0.0)
        return TR("a11y.loop_no_audio");
    if (!owner_.isCycleEditEnabled())
        return TR("a11y.loop_unavailable");

    // Scope loop bounds to the active playback region when present and never
    // below host timeline zero, preventing negative DAW cycle start times on
    // split ARA clips with negative display offsets.
    double minBound = 0.0;
    double maxBound = duration;
    const auto& ranges = project->getAudioData().playbackRegionRanges;
    if (!ranges.empty())
    {
        double rangeMin = duration;
        double rangeMax = 0.0;
        for (const auto& span : ranges)
        {
            rangeMin = std::min(rangeMin, span.first);
            rangeMax = std::max(rangeMax, span.second);
        }
        minBound = std::clamp(rangeMin, 0.0, duration);
        maxBound = std::clamp(rangeMax, 0.0, duration);
    }
    const double hostZeroProject = owner_.timelineToProject(0.0);
    if (hostZeroProject > minBound)
        minBound = hostZeroProject;
    if (commandID != CommandIDs::a11yClearLoop && maxBound <= minBound + kMinLoopSpanSeconds)
        return TR("a11y.loop_unavailable");

    const auto current = project->getLoopRange();
    juce::String message;
    double pos = 0.0;
    if (commandID == CommandIDs::a11ySetLoopStart || commandID == CommandIDs::a11ySetLoopEnd)
    {
        const auto resolved = resolveEffectiveCursor();
        if (resolved.status == CursorResolution::OutsideActiveRegion)
            return TR("a11y.cursor_outside_clip");
        pos = std::clamp(resolved.projectSeconds, minBound, maxBound);
    }
    if (commandID == CommandIDs::a11ySetLoopStart)
    {
        if (pos >= maxBound - kMinLoopSpanSeconds)
            return TR("a11y.loop_start_at_end");
        const double end = current.endSeconds > pos + kMinLoopSpanSeconds && current.endSeconds <= maxBound
                               ? current.endSeconds : maxBound;
        project->setLoopRange(pos, end);
        message = TR("a11y.loop_start_set");
    }
    else if (commandID == CommandIDs::a11ySetLoopEnd)
    {
        if (pos <= minBound + kMinLoopSpanSeconds)
            return TR("a11y.loop_end_at_start");
        const double start = current.endSeconds > current.startSeconds &&
                             current.startSeconds >= minBound &&
                             current.startSeconds < pos - kMinLoopSpanSeconds
                                 ? current.startSeconds : minBound;
        project->setLoopRange(start, pos);
        message = TR("a11y.loop_end_set");
    }
    else if (commandID == CommandIDs::a11yClearLoop)
    {
        if (hostManagedLoop)
        {
            if (!current.enabled)
                return TR("a11y.loop_clear_host_only");
            project->setLoopEnabled(false);
            message = TR("a11y.loop_cleared_host");
        }
        else
        {
            if (!current.enabled && current.endSeconds <= current.startSeconds)
                return TR("a11y.loop_already_clear");
            project->clearLoopRange();
            message = TR("a11y.loop_cleared");
        }
    }
    else if (commandID != CommandIDs::a11yToggleLoop)
        return {};
    else if (current.enabled)
    {
        project->setLoopEnabled(false);
        message = TR("a11y.loop_off");
    }
    else if (current.endSeconds > current.startSeconds + kMinLoopSpanSeconds)
    {
        project->setLoopEnabled(true);
        message = TR("a11y.loop_on");
    }
    else
    {
        double start = maxBound, end = minBound;
        const auto include = [&](double first, double last) {
            start = std::min(start, first);
            end = std::max(end, last);
        };
        if (owner_.isPolyphonicActive())
        {
            const auto& layer = owner_.getPolyphonicLayer();
            for (int key : layer.getSelection())
                if (const auto note = layer.getNoteInfo(key))
                    include(note->startSeconds, note->endSeconds);
        }
        else
        {
            for (const auto& note : project->getNotes())
                if (!note.isRest() && note.isSelected())
                    include(framesToSeconds(note.getStartFrame()), framesToSeconds(note.getEndFrame()));
        }
        start = std::clamp(start, minBound, maxBound);
        end = std::clamp(end, minBound, maxBound);
        if (end <= start + kMinLoopSpanSeconds)
            return TR("a11y.loop_no_range");
        project->setLoopRange(start, end);
        message = TR("a11y.loop_on_selection");
    }

    const auto range = project->getLoopRange();
    message = message.replace("{start}", formatProjectSeconds(range.startSeconds))
                     .replace("{end}", formatProjectSeconds(range.endSeconds));
    if (owner_.onLoopRangeChanged)
        owner_.onLoopRangeChanged(range);
    owner_.repaint();
    return message;
}

bool PianoRollAccessibilityController::executeCommand(juce::CommandID commandID)
{
    ensureChordNavigationValid();
    if (dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr)
        return false;

    validateProperty(activeProperty_, availableProperties());
    switch (commandID)
    {
        case CommandIDs::a11ySetLoopStart:
        case CommandIDs::a11ySetLoopEnd:
        case CommandIDs::a11yToggleLoop:
        case CommandIDs::a11yClearLoop:
            flushPendingCommit();
            announce(editLoop(commandID));
            return true;

        case CommandIDs::a11yNextLandmark:
        case CommandIDs::a11yPrevLandmark:
            flushPendingCommit();
            if (onCycleLandmarkFocus)
            {
                onCycleLandmarkFocus(commandID == CommandIDs::a11yPrevLandmark);
                return true;
            }
            return false;

        case CommandIDs::a11ySpeakHelp:
            speakShortcutHelp();
            return true;

        case CommandIDs::a11yRestoreMenu:
            flushPendingCommit();
            return openRestoreContextMenu();

        case CommandIDs::a11yPrevProperty:
            flushPendingCommit();
            cycleProperty(-1);
            return true;

        case CommandIDs::a11yNextProperty:
            flushPendingCommit();
            cycleProperty(1);
            return true;

        case CommandIDs::a11ySpeakPitch:
            speakSelectedPitchAndCents();
            return true;

        case CommandIDs::a11yToggleFinePitch:
            flushPendingCommit();
            setPropertyMode(activeProperty_ == PropertyMode::FinePitch
                                ? PropertyMode::Pitch
                                : PropertyMode::FinePitch);
            return true;

        case CommandIDs::a11ySpeakInspector:
            if (breathNavigationMode_ && !owner_.isPolyphonicActive())
                return previewOrInspectBreath(false);
            speakFullNoteInspector();
            return true;

        case CommandIDs::a11ySpeakTimeline:
            speakTimelineStatus();
            return true;

        case CommandIDs::a11yStepPlayheadBack:
        case CommandIDs::a11yStepPlayheadFineBack:
            flushPendingCommit();
            return stepPlayhead(-1, commandID == CommandIDs::a11yStepPlayheadFineBack);

        case CommandIDs::a11yStepPlayheadForward:
        case CommandIDs::a11yStepPlayheadFineForward:
            flushPendingCommit();
            return stepPlayhead(1, commandID == CommandIDs::a11yStepPlayheadFineForward);

        case CommandIDs::a11yAddPitchAnchor:
            if (!isPitchDrawingModeActive())
                return true;
            return addDrawingAnchorForKeyboard(!owner_.hasUnappliedDrawing());

        case CommandIDs::a11yPreviewNote:
            flushPendingCommit();
            if (breathNavigationMode_ && !owner_.isPolyphonicActive())
                return previewOrInspectBreath(true);
            return auditionSelectedNote();

        case CommandIDs::a11yToggleAutoPreview:
            flushPendingCommit();
            autoPreviewOnNavigate_ = !autoPreviewOnNavigate_;
            announce(autoPreviewOnNavigate_ ? TR("a11y.auto_preview_on")
                                            : TR("a11y.auto_preview_off"));
            return true;

        case CommandIDs::a11yPlayheadToNote:
            flushPendingCommit();
            return movePlayheadToSelectedNote();

        case CommandIDs::a11yNoteAtPlayhead:
            flushPendingCommit();
            return selectNoteAtPlayhead();

        case CommandIDs::a11ySnapPitch:
            if (owner_.hasUnappliedDrawing())
            {
                announce(TR("a11y.pitch_drawing_blocked_edit"));
                return true;
            }
            flushPendingCommit();
            if (chordNavigationMode_)
            {
                announce(TR("a11y.chord_mode_blocked_edit"));
                return true;
            }
            return quickSnapSelectedNotes(/*valueOnly=*/false);

        case CommandIDs::a11yCorrectPitchMacro:
            if (owner_.hasUnappliedDrawing())
            {
                announce(TR("a11y.pitch_drawing_blocked_edit"));
                return true;
            }
            flushPendingCommit();
            if (chordNavigationMode_)
            {
                announce(TR("a11y.chord_mode_blocked_edit"));
                return true;
            }
            if (onRequestPitchMacroPopup && !owner_.isPolyphonicActive())
            {
                onRequestPitchMacroPopup();
                return true;
            }
            return false;

        case CommandIDs::a11ySplitNote:
            flushPendingCommit();
            return splitOrMergeSelectedNotes(false);

        case CommandIDs::a11yMergeNotes:
            flushPendingCommit();
            return splitOrMergeSelectedNotes(true);

        case CommandIDs::a11yResetProperty:
            flushPendingCommit();
            if (chordNavigationMode_)
            {
                announce(TR("a11y.chord_mode_blocked_edit"));
                return true;
            }
            return resetSelectedNotes(false);

        case CommandIDs::a11yResetAllEdits:
            flushPendingCommit();
            if (chordNavigationMode_)
            {
                announce(TR("a11y.chord_mode_blocked_edit"));
                return true;
            }
            return resetSelectedNotes(true);

        case CommandIDs::a11yToggleBreathMode:
            flushPendingCommit();
            if (owner_.isPolyphonicActive())
            {
                announce(TR(owner_.isPolyphonicAssignmentMode()
                                ? "a11y.candidates_included"
                                : "a11y.no_breaths"));
                return true;
            }
            chordNavigationMode_ = false;
            focusedChordIndex_ = -1;
            breathNavigationMode_ = !breathNavigationMode_;
            focusedBreathKey_ = -1;
            if (!breathNavigationMode_ && activeProperty_ == PropertyMode::Amplitude)
                activeProperty_ = PropertyMode::Pitch;
            announce(breathNavigationMode_
                         ? TR("a11y.breath_mode_on")
                         : TR("a11y.breath_mode_off"));
            return true;

        case CommandIDs::a11yToggleChordMode:
            flushPendingCommit();
            if (!owner_.isChordLaneVisible())
            {
                chordNavigationMode_ = false;
                focusedChordIndex_ = -1;
                focusedChordTime_ = -1.0;
                announce(TR("a11y.chord_lane_hidden"));
                return true;
            }
            if (owner_.isPolyphonicAssignmentMode())
            {
                announce(TR("a11y.leave_assignment_mode"));
                return true;
            }
            breathNavigationMode_ = false;
            focusedBreathKey_ = -1;
            chordNavigationMode_ = !chordNavigationMode_;
            focusedChordIndex_ = -1;
            focusedChordTime_ = -1.0;
            announce(chordNavigationMode_ ? TR("a11y.chord_mode_on")
                                          : TR("a11y.chord_mode_off"));
            return true;

        case CommandIDs::a11yPropPitch:           setPropertyMode(PropertyMode::Pitch); return true;
        case CommandIDs::a11yPropFinePitch:       setPropertyMode(PropertyMode::FinePitch); return true;
        case CommandIDs::a11yPropNoteStart:       setPropertyMode(PropertyMode::NoteStart); return true;
        case CommandIDs::a11yPropNoteEnd:         setPropertyMode(PropertyMode::NoteEnd); return true;
        case CommandIDs::a11yPropNoteDuration:    setPropertyMode(PropertyMode::NoteDuration); return true;
        case CommandIDs::a11yPropPitchDrift:      setPropertyMode(PropertyMode::PitchDrift); return true;
        case CommandIDs::a11yPropVibrato:         setPropertyMode(PropertyMode::Vibrato); return true;
        case CommandIDs::a11yPropFormant:         setPropertyMode(PropertyMode::Formant); return true;
        case CommandIDs::a11yPropAmplitude:       setPropertyMode(PropertyMode::Amplitude); return true;
        case CommandIDs::a11yPropSibilantBalance: setPropertyMode(PropertyMode::SibilantBalance); return true;

        case CommandIDs::a11yNudgePitchUpChromatic:
            if (owner_.hasUnappliedDrawing())
            {
                announce(TR("a11y.pitch_drawing_blocked_edit"));
                return true;
            }
            if (chordNavigationMode_)
            {
                announce(TR("a11y.chord_mode_blocked_edit"));
                return true;
            }
            return adjustPitchChromaticStep(1);

        case CommandIDs::a11yNudgePitchDownChromatic:
            if (owner_.hasUnappliedDrawing())
            {
                announce(TR("a11y.pitch_drawing_blocked_edit"));
                return true;
            }
            if (chordNavigationMode_)
            {
                announce(TR("a11y.chord_mode_blocked_edit"));
                return true;
            }
            return adjustPitchChromaticStep(-1);

        case CommandIDs::a11yNextOutOfTuneNote:
            flushPendingCommit();
            return navigateOutOfTuneNotes(1);

        case CommandIDs::a11yPrevOutOfTuneNote:
            flushPendingCommit();
            return navigateOutOfTuneNotes(-1);

        case CommandIDs::a11yNextReferenceMismatch:
            return navigateReferenceMismatch(1);
        case CommandIDs::a11yPrevReferenceMismatch:
            return navigateReferenceMismatch(-1);
        case CommandIDs::a11ySplitAtReference:
            return splitSelectedNoteAtReferenceBoundary();

        case CommandIDs::a11yCompareReference:
            flushPendingCommit();
            return speakReferenceComparison();

        case CommandIDs::a11yNextChordGroup:
            flushPendingCommit();
            return navigatePolyphonicChordGroup(1);

        case CommandIDs::a11yPrevChordGroup:
            flushPendingCommit();
            return navigatePolyphonicChordGroup(-1);

        default:
            return false;
    }
}

bool PianoRollAccessibilityController::isPitchDrawingModeActive() const
{
    return owner_.getEditMode() == EditMode::PitchDrawing && !owner_.isPolyphonicActive() &&
           owner_.getPitchDrawingHandler() != nullptr;
}

int PianoRollAccessibilityController::ensureFocusedDrawingAnchorId(const DrawingAnchors& anchors) const
{
    if (std::none_of(anchors.begin(), anchors.end(),
                     [this](const auto& a) { return a.id == focusedDrawingAnchorId_; }))
        focusedDrawingAnchorId_ = anchors.empty() ? -1 : anchors.front().id;
    return focusedDrawingAnchorId_;
}

int PianoRollAccessibilityController::focusedDrawingIndex(const DrawingAnchors& anchors) const
{
    const int id = ensureFocusedDrawingAnchorId(anchors);
    const auto it = std::find_if(anchors.begin(), anchors.end(),
                                 [id](const auto& a) { return a.id == id; });
    return static_cast<int>(it - anchors.begin());
}

juce::String PianoRollAccessibilityController::formatDrawingAnchorPitch(float midi) const
{
    const auto* project = owner_.getProject();
    if (project == nullptr)
        return {};
    return MusicalSpeechFormatter::formatPitchAndCents(
        midi + project->getGlobalPitchOffset(), project->getPitchReferenceHz());
}

juce::String PianoRollAccessibilityController::formatDrawingAnchorAnnouncement(
    const DrawingAnchors& anchors, int anchorId) const
{
    const auto it = std::find_if(anchors.begin(), anchors.end(),
                                 [anchorId](const auto& a) { return a.id == anchorId; });
    if (it == anchors.end())
        return {};
    return TR("a11y.pitch_drawing_point")
        .replace("{index}", juce::String(static_cast<int>(it - anchors.begin()) + 1))
        .replace("{total}", juce::String(static_cast<int>(anchors.size())))
        .replace("{time}", formatProjectSeconds(framesToSeconds(it->frame)))
        .replace("{pitch}", formatDrawingAnchorPitch(it->midi));
}

bool PianoRollAccessibilityController::addDrawingAnchorForKeyboard(bool initialFromSelectedNote)
{
    flushPendingCommit();
    auto* handler = owner_.getPitchDrawingHandler();
    const auto anchors = handler->getAnchors();
    const auto notes = getOrderedVocalNotes();
    if (notes.empty())
    {
        announce(TR("a11y.pitch_drawing_no_space"));
        return true;
    }

    int first = 0;
    int end = static_cast<int>(owner_.getProject()->getAudioData().f0.size());
    int target = 0;
    if (initialFromSelectedNote || anchors.empty())
    {
        int index = findFocusedVocalIndex(notes);
        if (index < 0)
            index = vocalFocusIndex_ >= 0 && vocalFocusIndex_ < static_cast<int>(notes.size())
                        ? vocalFocusIndex_ : 0;
        const auto* note = notes[index];
        first = std::max(first, note->getStartFrame());
        end = std::min(end, note->getEndFrame());
        target = (first + end) / 2;
    }
    else
    {
        const auto i = static_cast<size_t>(focusedDrawingIndex(anchors));
        target = anchors[i].frame + 4;
        if (i + 1 < anchors.size() && target >= anchors[i + 1].frame)
            target = (anchors[i].frame + anchors[i + 1].frame) / 2;
    }

    // Skip silent ranges rather than testing every frame in a long project.
    int frame = -1;
    float fallbackMidi = 0.0f;
    for (int direction : {1, -1})
    {
        for (size_t n = 0; n < notes.size() && frame < 0; ++n)
        {
            const auto* note = notes[direction > 0 ? n : notes.size() - 1 - n];
            const int lo = std::max(first, note->getStartFrame());
            const int hi = std::min(end, note->getEndFrame());
            for (int f = direction > 0 ? std::max(lo, target) : std::min(hi, target) - 1;
                 f >= lo && f < hi; f += direction)
            {
                if (handler->canPlaceAnchorAtFrame(f) &&
                    std::none_of(anchors.begin(), anchors.end(), [f](const auto& a) { return a.frame == f; }))
                {
                    frame = f;
                    fallbackMidi = note->getMidiNote();
                    break;
                }
            }
        }
    }
    if (frame < 0)
    {
        announce(TR("a11y.pitch_drawing_no_space"));
        return true;
    }
    focusedDrawingAnchorId_ = handler->addOrUpdateAnchorAtFrame(
        frame, handler->getCurveMidiAtFrame(frame).value_or(fallbackMidi));
    announce(formatDrawingAnchorAnnouncement(handler->getAnchors(), focusedDrawingAnchorId_));
    return true;
}

bool PianoRollAccessibilityController::navigateDrawingAnchors(int direction, bool jumpToEdge)
{
    const auto anchors = owner_.getPitchDrawingHandler()->getAnchors();
    const int index = focusedDrawingIndex(anchors);
    const int last = static_cast<int>(anchors.size()) - 1;
    const int next = jumpToEdge ? (direction > 0 ? last : 0) : index + direction;
    if (next >= 0 && next <= last && next != index)
    {
        focusedDrawingAnchorId_ = anchors[next].id;
        announce(formatDrawingAnchorAnnouncement(anchors, focusedDrawingAnchorId_));
    }
    return true;
}

void PianoRollAccessibilityController::moveDrawingAnchor(int frame, float midi)
{
    if (pendingKind_ != PendingKind::PitchDrawingPreview)
        flushPendingCommit();
    if (owner_.getPitchDrawingHandler()->moveAnchorById(focusedDrawingAnchorId_, frame, midi, false))
    {
        pendingKind_ = PendingKind::PitchDrawingPreview;
        pendingProject_ = owner_.getProject();
        startTimer(kCoalesceDelayMs);
    }
}

bool PianoRollAccessibilityController::adjustDrawingAnchorTime(int direction, bool fine)
{
    auto* handler = owner_.getPitchDrawingHandler();
    const auto anchors = handler->getAnchors();
    const auto i = static_cast<size_t>(focusedDrawingIndex(anchors));
    const auto& cur = anchors[i];
    const int step = fine ? 1 : 4;
    int frame = cur.frame;
    for (int n = 0; n < step; ++n)
    {
        const int next = frame + direction;
        if ((i > 0 && next <= anchors[i - 1].frame) ||
            (i + 1 < anchors.size() && next >= anchors[i + 1].frame) ||
            !handler->canPlaceAnchorAtFrame(next))
            break;
        frame = next;
    }
    if (frame != cur.frame)
        moveDrawingAnchor(frame, cur.midi);
    auto message = formatProjectSeconds(framesToSeconds(frame));
    if (frame != cur.frame + direction * step)
        message += " " + TR("a11y.limit");
    announce(message);
    return true;
}

bool PianoRollAccessibilityController::adjustDrawingAnchorPitch(int direction, bool fine, bool octave)
{
    const auto anchors = owner_.getPitchDrawingHandler()->getAnchors();
    const auto& cur = anchors[focusedDrawingIndex(anchors)];
    const float requested = cur.midi + direction * (octave ? 12.0f : fine ? 0.05f : 1.0f);
    const float midi = juce::jlimit(float(MIN_MIDI_NOTE), float(MAX_MIDI_NOTE), requested);
    if (midi != cur.midi)
        moveDrawingAnchor(cur.frame, midi);
    auto message = formatDrawingAnchorPitch(midi);
    if (midi != requested)
        message += " " + TR("a11y.limit");
    announce(message);
    return true;
}

bool PianoRollAccessibilityController::removeFocusedDrawingAnchor()
{
    flushPendingCommit();
    auto* handler = owner_.getPitchDrawingHandler();
    const auto index = static_cast<size_t>(focusedDrawingIndex(handler->getAnchors()));
    handler->removeAnchorById(focusedDrawingAnchorId_);
    const auto anchors = handler->getAnchors();
    if (anchors.empty())
    {
        focusedDrawingAnchorId_ = -1;
        announce(TR("a11y.pitch_drawing_cancelled"));
    }
    else
    {
        focusedDrawingAnchorId_ = anchors[std::min(index, anchors.size() - 1)].id;
        announce(formatDrawingAnchorAnnouncement(anchors, focusedDrawingAnchorId_));
    }
    return true;
}

bool PianoRollAccessibilityController::applyDrawingFromKeyboard()
{
    flushPendingCommit();
    if (!owner_.applyPitchDrawingPreview())
    {
        announce(TR("a11y.pitch_drawing_no_space"));
        return true;
    }
    focusedDrawingAnchorId_ = -1;
    if (!owner_.hasKeyboardFocus(true))
        owner_.grabKeyboardFocus();
    announce(TR("a11y.pitch_drawing_applied"));
    return true;
}

bool PianoRollAccessibilityController::cancelPitchDrawingIfActive()
{
    return owner_.hasUnappliedDrawing() && cancelDrawingFromKeyboard();
}

bool PianoRollAccessibilityController::cancelDrawingFromKeyboard()
{
    // Discard any pending drawing preview without triggering a throwaway render.
    if (pendingKind_ == PendingKind::PitchDrawingPreview)
    {
        stopTimer();
        pendingKind_ = PendingKind::None;
        pendingProject_ = nullptr;
    }
    else
    {
        flushPendingCommit();
    }
    owner_.cancelPitchDrawingPreview();
    focusedDrawingAnchorId_ = -1;
    if (!owner_.hasKeyboardFocus(true))
        owner_.grabKeyboardFocus();
    announce(TR("a11y.pitch_drawing_cancelled"));
    return true;
}

bool PianoRollAccessibilityController::handleKeyPress(const juce::KeyPress& key)
{
    ensureChordNavigationValid();
    if (dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr)
        return false;

    validateProperty(activeProperty_, availableProperties());
    const auto mods = key.getModifiers();
    const bool ctrl = mods.isCommandDown() || mods.isCtrlDown();
    const bool alt = mods.isAltDown();
    const bool shift = mods.isShiftDown();
    const int keyCode = key.getKeyCode();

    const bool drawing = isPitchDrawingModeActive();
    const bool hasPoints = drawing && owner_.hasUnappliedDrawing();
    if (!hasPoints)
        focusedDrawingAnchorId_ = -1;
    using Key = juce::KeyPress;
    if (drawing && !ctrl && !alt && (keyCode == Key::returnKey || keyCode == Key::insertKey))
    {
        if (shift && keyCode == Key::returnKey && owner_.isCommandKeyMapped)
            return false;
        if (hasPoints && !shift && keyCode == Key::returnKey)
            return applyDrawingFromKeyboard();
        return addDrawingAnchorForKeyboard(!hasPoints);
    }
    if (hasPoints)
    {
        if (!ctrl && !alt && !shift)
        {
            if (keyCode == Key::escapeKey)
                return cancelDrawingFromKeyboard();
            if (keyCode == Key::deleteKey || keyCode == Key::backspaceKey)
                return removeFocusedDrawingAnchor();
        }
        if (!alt && (keyCode == Key::leftKey || keyCode == Key::rightKey))
        {
            const int dir = keyCode == Key::rightKey ? 1 : -1;
            if (ctrl)
                return adjustDrawingAnchorTime(dir, shift);
            if (!shift)
                return navigateDrawingAnchors(dir);
            return true;
        }
        if (ctrl && !alt && !shift && (keyCode == Key::homeKey || keyCode == Key::endKey))
            return navigateDrawingAnchors(keyCode == Key::endKey ? 1 : -1, true);
        if (keyCode == Key::upKey || keyCode == Key::downKey)
        {
            const int dir = keyCode == Key::upKey ? 1 : -1;
            if (ctrl && !alt)
                return adjustDrawingAnchorPitch(dir, shift, false);
            if (!ctrl && alt && shift)
                return adjustDrawingAnchorPitch(dir, false, true);
        }
    }

    if (owner_.isPolyphonicActive() && owner_.isPolyphonicAssignmentMode() && !alt)
    {
        if (!ctrl && !shift && keyCode == juce::KeyPress::returnKey)
            return editAssignment(0);
        if (ctrl && (keyCode == juce::KeyPress::upKey || keyCode == juce::KeyPress::downKey))
            return editAssignment(keyCode == juce::KeyPress::upKey ? 1 : -1);
    }

    // Windows Applications / Menu key (VK_APPS == 0x5D) shares its virtual key
    // code with ASCII ']', so require textCharacter == 0 to avoid hijacking ']'.
    if (!ctrl && !alt && !shift && keyCode == 0x5D && key.getTextCharacter() == 0)
    {
        flushPendingCommit();
        return openRestoreContextMenu();
    }

    // Command/Ctrl-based navigation and editing (avoids conflicts with DAW cursor keys)
    if (ctrl && !alt)
    {
        if (keyCode == juce::KeyPress::homeKey || keyCode == juce::KeyPress::endKey)
        {
            flushPendingCommit();
            const bool toLast = keyCode == juce::KeyPress::endKey;
            if (chordNavigationMode_)
                return navigateChords(toLast ? 1 : -1, true);
            return navigateFirstOrLast(toLast);
        }
        // Ctrl+Left/Right edits the end; Ctrl+Shift+Left/Right edits the start.
        if (keyCode == juce::KeyPress::leftKey || keyCode == juce::KeyPress::rightKey)
        {
            flushPendingCommit();
            const int dir = keyCode == juce::KeyPress::rightKey ? 1 : -1;
            if (chordNavigationMode_)
                return adjustFocusedChordBoundary(shift, dir);
            const bool editStart = shift;
            const bool editEnd = !shift;
            if (owner_.isPolyphonicActive())
            {
                return adjustPolyphonicProperty(
                    editStart ? PropertyMode::NoteStart : PropertyMode::NoteEnd, dir, false, false);
            }
            return adjustVocalTiming(editStart, editEnd, dir, false, false);
        }
        // Ctrl+Up/Down = standard edit step, Ctrl+Shift+Up/Down = fine step (1 cent / fine)
        if (keyCode == juce::KeyPress::upKey || keyCode == juce::KeyPress::downKey)
        {
            if (chordNavigationMode_)
            {
                announce(TR("a11y.chord_mode_blocked_edit"));
                return true;
            }
            const int dir = keyCode == juce::KeyPress::upKey ? 1 : -1;
            return adjustActiveProperty(dir, mods);
        }
        return false;
    }

    // Bracket keys for playhead stepping. Checked before the Alt/Ctrl+Alt guards so
    // layouts where '[' / ']' / '{' / '}' require AltGr (Ctrl+Alt on Windows) or
    // Option (Alt on macOS) still step the playhead.
    const juce::juce_wchar rawChar = key.getTextCharacter();
    // Respect removed defaults while retaining layout and standalone fallbacks.
    if (alt || !owner_.isCommandKeyMapped || (keyCode != '[' && keyCode != ']'))
    {
        if (rawChar == '[' || rawChar == '{')
            return executeCommand(shift || rawChar == '{' ? CommandIDs::a11yStepPlayheadFineBack
                                                          : CommandIDs::a11yStepPlayheadBack);
        if (rawChar == ']' || rawChar == '}')
            return executeCommand(shift || rawChar == '}' ? CommandIDs::a11yStepPlayheadFineForward
                                                          : CommandIDs::a11yStepPlayheadForward);
    }

    // Alt+Shift+Up/Down: coarse step (octave). Chromatic semitone is on the remappable
    // Ctrl+Alt+Up/Down command; Alt+Shift+Left/Right stay free for DAW grid cursor keys.
    if (alt && !ctrl)
    {
        if (shift && (keyCode == juce::KeyPress::upKey || keyCode == juce::KeyPress::downKey))
        {
            if (chordNavigationMode_)
            {
                announce(TR("a11y.chord_mode_blocked_edit"));
                return true;
            }
            const int dir = keyCode == juce::KeyPress::upKey ? 1 : -1;
            return adjustActiveProperty(dir, mods);
        }

        return false;
    }

    if (ctrl || alt)
        return false;

    // Unmodified or Shift-only navigation & continuous keys inside the Piano Roll:
    if (keyCode == juce::KeyPress::leftKey || keyCode == juce::KeyPress::rightKey)
    {
        flushPendingCommit();
        const int dir = keyCode == juce::KeyPress::rightKey ? 1 : -1;
        if (chordNavigationMode_ && owner_.isChordLaneVisible())
            return navigateChords(dir);
        if (breathNavigationMode_ && !owner_.isPolyphonicActive() && !shift)
            return navigateBreaths(dir);
        return navigateNotes(dir, shift);
    }

    if (keyCode == juce::KeyPress::upKey || keyCode == juce::KeyPress::downKey)
    {
        if (chordNavigationMode_)
        {
            announce(TR("a11y.chord_mode_blocked_edit"));
            return true;
        }
        // Plain Up/Down do not edit notes accidentally; instead they remind the user
        // of the modifier shortcut.
        announce(localizeModifierNames(TR("a11y.hint_edit_modifier")));
        return true;
    }

    if (keyCode == juce::KeyPress::returnKey && !ctrl && !alt && !shift)
    {
        flushPendingCommit();
        if (chordNavigationMode_ && owner_.isChordLaneVisible())
            return activateFocusedChordEditor();
        if (!breathNavigationMode_)
            return toggleOrActivateActiveProperty();
    }

    if (keyCode == juce::KeyPress::deleteKey || keyCode == juce::KeyPress::backspaceKey)
    {
        flushPendingCommit();
        if (chordNavigationMode_)
        {
            announce(TR("a11y.chord_mode_blocked_edit"));
            return true;
        }
        if (owner_.isPolyphonicActive())
        {
            auto& layer = owner_.getPolyphonicLayer();
            if (layer.getSelection().empty())
            {
                announce(TR("param.no_selection"));
                return true;
            }
            layer.toggleMuteSelection();
            owner_.repaint();
            if (layer.isAssignmentMode())
            {
                announce(TR("a11y.deactivated_notes"));
            }
            else if (!layer.getSelection().empty())
            {
                const auto info = layer.getNoteInfo(getFocusedPolyNoteKey(layer, polyFocusOrderIndex_));
                announce(info && info->muted ? TR("a11y.muted") : TR("a11y.unmuted"));
            }
            else
            {
                announce(TR("a11y.deleted_copy"));
            }
            return true;
        }
        return false;
    }

    return false;
}

void PianoRollAccessibilityController::rememberAssignmentKey(int key)
{
    const auto* project = owner_.getProject();
    const auto take = project ? project->getPolyphonicTake() : nullptr;
    focusedAssignmentKey_ = take ? key : -1;
    focusedAssignmentAnalysis_ = take ? take->analysis : nullptr;
}

int PianoRollAccessibilityController::currentAssignmentKey() const
{
    const auto& layer = owner_.getPolyphonicLayer();
    // Refresh the layer before reading selection; candidates have no selection.
    const auto info = layer.getNoteInfo(focusedAssignmentKey_);
    const auto& selection = layer.getSelection();
    if (!selection.empty())
        return selection.count(focusedAssignmentKey_) ? focusedAssignmentKey_ : *selection.begin();
    const auto* project = owner_.getProject();
    const auto take = project ? project->getPolyphonicTake() : nullptr;
    return info && info->isCandidate && take && focusedAssignmentAnalysis_.lock() == take->analysis
               ? focusedAssignmentKey_ : -1;
}

bool PianoRollAccessibilityController::editAssignment(int direction)
{
    flushPendingCommit();
    auto& layer = owner_.getPolyphonicLayer();
    const auto info = layer.getNoteInfo(currentAssignmentKey());
    if (!info || (direction != 0 && info->isCandidate))
    {
        announce(TR(info ? "a11y.assignment_activate_first" : "param.no_selection"));
        return true;
    }
    const int refHz = owner_.getProject()->getPitchReferenceHz();
    if (direction == 0)
    {
        if (layer.toggleAssignmentNoteActive(info->key))
        {
            rememberAssignmentKey(info->key);
            announce(TR(info->isCandidate ? "a11y.assignment_activated" : "a11y.assignment_deactivated")
                         .replace("{pitch}", MusicalSpeechFormatter::formatPitchAndCents(info->midi, refHz)));
        }
        return true;
    }
    auto targets = layer.getAssignmentTargetsForNote(info->key);
    if (direction < 0)
        std::reverse(targets.begin(), targets.end());
    for (const auto& target : targets)
    {
        if ((target.midi - info->midi) * direction <= 0.0f)
            continue;
        const auto tone = layer.reassignNoteToTarget(info->key, target);
        if (!tone)
            break;
        if (owner_.onAssignmentKeyAuditionRequested)
            owner_.onAssignmentKeyAuditionRequested(*tone);
        const auto pitch = MusicalSpeechFormatter::formatPitchAndCents(target.midi, refHz);
        if (target.candidate >= 0)
        {
            rememberAssignmentKey(target.candidate);
            announce(TR("a11y.assignment_moved_candidate").replace("{pitch}", pitch));
        }
        else
        {
            const auto ratio = target.ratio > 1.0f ? "x" + juce::String(juce::roundToInt(target.ratio))
                                                   : "/" + juce::String(juce::roundToInt(1.0f / target.ratio));
            announce(TR("a11y.assignment_moved_harmonic").replace("{pitch}", pitch).replace("{ratio}", ratio));
        }
        return true;
    }
    announce(TR("a11y.assignment_no_target"));
    return true;
}

bool PianoRollAccessibilityController::focusAssignmentItem(int key)
{
    auto& layer = owner_.getPolyphonicLayer();
    if (const auto info = layer.getNoteInfo(key))
    {
        if (info->isCandidate)
            layer.clearSelection();
        else
            layer.select(key, false);
        rememberAssignmentKey(key);
        ensureNoteVisibleInViewport(info->startSeconds, info->endSeconds, info->midi);
        owner_.repaint();
        if (autoPreviewOnNavigate_ && owner_.onAssignmentKeyAuditionRequested)
            if (const auto audition = layer.getAssignmentAuditionForKey(key))
                owner_.onAssignmentKeyAuditionRequested(*audition);
        announce(getFocusSummaryString());
    }
    return true;
}

bool PianoRollAccessibilityController::navigateNotes(int direction, bool extendSelection)
{
    resetLastTimingEdge();
    breathNavigationMode_ = false;
    focusedBreathKey_ = -1;
    auto* proj = owner_.getProject();
    if (proj == nullptr)
    {
        announce(TR("a11y.no_audio"));
        return true;
    }

    const int refHz = proj->getPitchReferenceHz();

    // Polyphonic mode navigation
    if (owner_.isPolyphonicActive())
    {
        auto& layer = owner_.getPolyphonicLayer();
        const auto ordered = layer.getOrderedNotesForNavigation();
        if (ordered.empty())
        {
            announce(TR("a11y.no_notes"));
            return true;
        }

        const auto& currentSel = layer.getSelection();
        int curIdx = polyFocusOrderIndex_;
        if (layer.isAssignmentMode())
        {
            curIdx = -1;
            const int key = currentAssignmentKey();
            for (size_t i = 0; i < ordered.size(); ++i)
                if (ordered[i].key == key)
                    curIdx = static_cast<int>(i);
        }
        else if (curIdx < 0 || curIdx >= static_cast<int>(ordered.size()) ||
            currentSel.count(ordered[static_cast<size_t>(curIdx)].key) == 0)
        {
            curIdx = -1;
            if (!currentSel.empty())
            {
                for (size_t i = 0; i < ordered.size(); ++i)
                {
                    if (currentSel.count(ordered[i].key) > 0)
                    {
                        curIdx = static_cast<int>(i);
                        break;
                    }
                }
            }
        }

        int nextIdx = 0;
        if (curIdx < 0)
        {
            const double cursor = owner_.getCursorTime();
            if (direction >= 0)
            {
                nextIdx = 0;
                for (size_t i = 0; i < ordered.size(); ++i)
                {
                    if (ordered[i].startSeconds >= cursor - 1.0e-3)
                    {
                        nextIdx = static_cast<int>(i);
                        break;
                    }
                }
            }
            else
            {
                nextIdx = static_cast<int>(ordered.size()) - 1;
                for (int i = static_cast<int>(ordered.size()) - 1; i >= 0; --i)
                {
                    if (ordered[static_cast<size_t>(i)].startSeconds <= cursor + 1.0e-3)
                    {
                        nextIdx = i;
                        break;
                    }
                }
            }
            polyAnchorOrderIndex_ = nextIdx;
        }
        else
        {
            nextIdx = juce::jlimit(0, static_cast<int>(ordered.size()) - 1, curIdx + direction);
            // Stay silent at list boundaries; do not re-select or re-audition the same note.
            if (nextIdx == curIdx)
                return true;
        }

        if (layer.isAssignmentMode())
        {
            polyFocusOrderIndex_ = polyAnchorOrderIndex_ = nextIdx;
            return focusAssignmentItem(ordered[static_cast<size_t>(nextIdx)].key);
        }
        if (extendSelection && curIdx >= 0 &&
            (polyAnchorOrderIndex_ < 0 || polyAnchorOrderIndex_ >= static_cast<int>(ordered.size()) ||
             !currentSel.count(ordered[static_cast<size_t>(polyAnchorOrderIndex_)].key)))
            polyAnchorOrderIndex_ = curIdx;
        if (!extendSelection || polyAnchorOrderIndex_ < 0 ||
            polyAnchorOrderIndex_ >= static_cast<int>(ordered.size()))
        {
            polyAnchorOrderIndex_ = nextIdx;
            polyFocusOrderIndex_ = nextIdx;
            layer.select(ordered[static_cast<size_t>(nextIdx)].key, false);
        }
        else
        {
            polyFocusOrderIndex_ = nextIdx;
            layer.clearSelection();
            const int lo = std::min(polyAnchorOrderIndex_, polyFocusOrderIndex_);
            const int hi = std::max(polyAnchorOrderIndex_, polyFocusOrderIndex_);
            for (int i = lo; i <= hi; ++i)
                layer.select(ordered[static_cast<size_t>(i)].key, true);
        }

        const double prevStartSec = (curIdx >= 0 && curIdx < static_cast<int>(ordered.size()))
                                        ? ordered[static_cast<size_t>(curIdx)].startSeconds
                                        : -1.0e9;

        const auto& target = ordered[static_cast<size_t>(nextIdx)];
        ensureNoteVisibleInViewport(target.startSeconds, target.endSeconds, target.midi);
        owner_.repaint();

        if (autoPreviewOnNavigate_ && !target.muted)
            playPolyphonicPreview(target.key, target.startSeconds, target.endSeconds);

        juce::String msg = MusicalSpeechFormatter::formatPitchAndCents(target.midi, refHz);
        if (target.muted)
            msg += ", " + TR("a11y.muted");
        // In polyphony, announce entering a new chord (note cluster within 30 ms) so
        // users can distinguish moving to a new chord from stepping within the same chord.
        if (std::abs(target.startSeconds - prevStartSec) > 0.03)
        {
            int clusterCount = 0;
            for (const auto& entry : ordered)
            {
                if (std::abs(entry.startSeconds - target.startSeconds) <= 0.03)
                    ++clusterCount;
            }
            if (clusterCount > 1)
                msg += ", " + TR("a11y.chord_group").replace("{count}", juce::String(clusterCount));
        }
        if (extendSelection && layer.getSelection().size() > 1)
            msg = TR("a11y.notes_prefix")
                      .replace("{count}", juce::String(layer.getSelection().size()))
                      .replace("{info}", msg);
        announce(msg);
        return true;
    }

    // Vocal mode navigation
    const auto ordered = getOrderedVocalNotes();
    if (ordered.empty())
    {
        announce(TR("a11y.no_notes"));
        return true;
    }

    const int curIdx = findFocusedVocalIndex(ordered);
    int nextIdx = 0;

    if (curIdx < 0)
    {
        const double cursor = owner_.getCursorTime();
        if (direction >= 0)
        {
            nextIdx = 0;
            for (size_t i = 0; i < ordered.size(); ++i)
            {
                if (framesToSeconds(ordered[i]->getStartFrame()) >= cursor - 1.0e-3)
                {
                    nextIdx = static_cast<int>(i);
                    break;
                }
            }
        }
        else
        {
            nextIdx = static_cast<int>(ordered.size()) - 1;
            for (int i = static_cast<int>(ordered.size()) - 1; i >= 0; --i)
            {
                if (framesToSeconds(ordered[static_cast<size_t>(i)]->getStartFrame()) <= cursor + 1.0e-3)
                {
                    nextIdx = i;
                    break;
                }
            }
        }
        vocalAnchorIndex_ = nextIdx;
    }
    else
    {
        nextIdx = juce::jlimit(0, static_cast<int>(ordered.size()) - 1, curIdx + direction);
        // Stay silent at list boundaries; do not re-select or re-audition the same note.
        if (nextIdx == curIdx)
            return true;
    }

    if (extendSelection && curIdx >= 0 &&
        (vocalAnchorIndex_ < 0 || vocalAnchorIndex_ >= static_cast<int>(ordered.size()) ||
         !ordered[static_cast<size_t>(vocalAnchorIndex_)]->isSelected()))
        vocalAnchorIndex_ = curIdx;
    proj->deselectAllNotes();
    if (!extendSelection || vocalAnchorIndex_ < 0 ||
        vocalAnchorIndex_ >= static_cast<int>(ordered.size()))
    {
        vocalAnchorIndex_ = nextIdx;
        vocalFocusIndex_ = nextIdx;
        ordered[static_cast<size_t>(nextIdx)]->setSelected(true);
    }
    else
    {
        vocalFocusIndex_ = nextIdx;
        const int lo = std::min(vocalAnchorIndex_, vocalFocusIndex_);
        const int hi = std::max(vocalAnchorIndex_, vocalFocusIndex_);
        for (int i = lo; i <= hi; ++i)
            ordered[static_cast<size_t>(i)]->setSelected(true);
    }

    Note* focusedNote = ordered[static_cast<size_t>(nextIdx)];
    const double startSec = framesToSeconds(focusedNote->getStartFrame());
    const double endSec = framesToSeconds(focusedNote->getEndFrame());
    ensureNoteVisibleInViewport(startSec, endSec, focusedNote->getAdjustedMidiNote());

    owner_.updatePitchToolHandlesFromSelection();
    owner_.updatePreviewButtonBounds();
    if (owner_.onNoteSelected)
        owner_.onNoteSelected(focusedNote);
    owner_.repaint();

    if (autoPreviewOnNavigate_)
        playSingleNoteAutoPreview(focusedNote->getStartFrame(), focusedNote->getEndFrame());

    juce::String msg = MusicalSpeechFormatter::formatPitchAndCents(
        focusedNote->getAdjustedMidiNote(), refHz);
    if (focusedNote->hasLyric())
        msg += ", " + focusedNote->getLyric();
    if (activeProperty_ != PropertyMode::Pitch && activeProperty_ != PropertyMode::FinePitch)
        msg += ", " + propertyName(activeProperty_) + " " + currentPropertyValueString(activeProperty_);
    if (extendSelection)
    {
        const int selCount = std::abs(vocalFocusIndex_ - vocalAnchorIndex_) + 1;
        if (selCount > 1)
            msg = TR("a11y.notes_prefix")
                      .replace("{count}", juce::String(selCount))
                      .replace("{info}", msg);
    }
    announce(msg);
    return true;
}

bool PianoRollAccessibilityController::navigateFirstOrLast(bool toLast)
{
    resetLastTimingEdge();
    breathNavigationMode_ = false;
    focusedBreathKey_ = -1;
    auto* proj = owner_.getProject();
    if (proj == nullptr)
    {
        announce(TR("a11y.no_audio"));
        return true;
    }

    const int refHz = proj->getPitchReferenceHz();
    if (owner_.isPolyphonicActive())
    {
        auto& layer = owner_.getPolyphonicLayer();
        const auto ordered = layer.getOrderedNotesForNavigation();
        if (ordered.empty())
        {
            announce(TR("a11y.no_notes"));
            return true;
        }
        const int idx = toLast ? static_cast<int>(ordered.size()) - 1 : 0;
        polyAnchorOrderIndex_ = idx;
        polyFocusOrderIndex_ = idx;
        if (layer.isAssignmentMode())
            return focusAssignmentItem(ordered[static_cast<size_t>(idx)].key);
        layer.select(ordered[static_cast<size_t>(idx)].key, false);
        ensureNoteVisibleInViewport(ordered[static_cast<size_t>(idx)].startSeconds,
                                    ordered[static_cast<size_t>(idx)].endSeconds,
                                    ordered[static_cast<size_t>(idx)].midi);
        owner_.repaint();
        if (autoPreviewOnNavigate_ && !ordered[static_cast<size_t>(idx)].muted)
        {
            const auto& target = ordered[static_cast<size_t>(idx)];
            playPolyphonicPreview(target.key, target.startSeconds, target.endSeconds);
        }
        announce(TR(toLast ? "a11y.last_note" : "a11y.first_note")
                     .replace("{info}",
                              MusicalSpeechFormatter::formatPitchAndCents(
                                  ordered[static_cast<size_t>(idx)].midi, refHz)));
        return true;
    }

    const auto ordered = getOrderedVocalNotes();
    if (ordered.empty())
    {
        announce(TR("a11y.no_notes"));
        return true;
    }

    const int idx = toLast ? static_cast<int>(ordered.size()) - 1 : 0;
    proj->deselectAllNotes();
    vocalAnchorIndex_ = idx;
    vocalFocusIndex_ = idx;
    Note* note = ordered[static_cast<size_t>(idx)];
    note->setSelected(true);
    ensureNoteVisibleInViewport(framesToSeconds(note->getStartFrame()),
                                framesToSeconds(note->getEndFrame()),
                                note->getAdjustedMidiNote());
    owner_.updatePitchToolHandlesFromSelection();
    owner_.updatePreviewButtonBounds();
    if (owner_.onNoteSelected)
        owner_.onNoteSelected(note);
    owner_.repaint();

    if (autoPreviewOnNavigate_)
        playSingleNoteAutoPreview(note->getStartFrame(), note->getEndFrame());

    announce(TR(toLast ? "a11y.last_note" : "a11y.first_note")
                 .replace("{info}",
                          MusicalSpeechFormatter::formatPitchAndCents(note->getAdjustedMidiNote(), refHz)));
    return true;
}

bool PianoRollAccessibilityController::previewOrInspectBreath(bool preview)
{
    const auto* proj = owner_.getProject();
    if (proj == nullptr)
        return false;

    const auto breaths = collectDrawnBreathNotes(*proj);
    const auto* breath = breathnotes::find(breaths, focusedBreathKey_);
    if (breath == nullptr)
    {
        announce(TR("a11y.no_breath_selected"));
        return true;
    }
    if (preview)
    {
        playSingleNoteAutoPreview(breath->firstFrame(), breath->lastFrame());
        return true;
    }

    const int ms = juce::roundToInt(framesToSeconds(breath->right - breath->left) * 1000.0f);
    announce(TR("a11y.breath_of")
                 .replace("{index}", juce::String(static_cast<int>(breath - breaths.data()) + 1))
                 .replace("{total}", juce::String(breaths.size()))
                 .replace("{gain}", MusicalSpeechFormatter::formatDecibels(
                                        breathnotes::gainDb(proj->getAudioData(), *breath)))
                 .replace("{time}", formatProjectSeconds(framesToSeconds(breath->left), true)) +
             ", " + TR("a11y.inspector_duration").replace("{duration}", juce::String(ms) + " ms"));
    return true;
}

bool PianoRollAccessibilityController::navigateBreaths(int direction)
{
    resetLastTimingEdge();
    auto* proj = owner_.getProject();
    if (proj == nullptr)
        return false;

    const auto breaths = collectDrawnBreathNotes(*proj);
    if (breaths.empty())
    {
        announce(TR("a11y.no_breaths"));
        return true;
    }

    int curIdx = -1;
    for (size_t i = 0; i < breaths.size(); ++i)
    {
        if (breaths[i].key() == focusedBreathKey_)
        {
            curIdx = static_cast<int>(i);
            break;
        }
    }

    int nextIdx = 0;
    if (curIdx < 0)
        nextIdx = direction >= 0 ? 0 : static_cast<int>(breaths.size()) - 1;
    else
    {
        nextIdx = juce::jlimit(0, static_cast<int>(breaths.size()) - 1, curIdx + direction);
        if (nextIdx == curIdx)
            return true;
    }

    const auto& breath = breaths[static_cast<size_t>(nextIdx)];
    focusedBreathKey_ = breath.key();
    activeProperty_ = PropertyMode::Amplitude;

    const double startSec = framesToSeconds(breath.left);
    const double endSec = framesToSeconds(breath.right);
    const float midi = breath.anchor != nullptr ? breath.anchor->getAdjustedMidiNote() : 60.0f;
    ensureNoteVisibleInViewport(startSec, endSec, midi);

    const float db = breathnotes::gainDb(proj->getAudioData(), breath);
    announce(TR("a11y.breath_of")
                 .replace("{index}", juce::String(nextIdx + 1))
                 .replace("{total}", juce::String(breaths.size()))
                 .replace("{gain}", MusicalSpeechFormatter::formatDecibels(db))
                 .replace("{time}", formatProjectSeconds(startSec)));
    return true;
}

void PianoRollAccessibilityController::ensureChordNavigationValid() const
{
    if (chordNavigationMode_ && (!owner_.isChordLaneVisible() || owner_.isPolyphonicAssignmentMode()))
    {
        chordNavigationMode_ = false;
        focusedChordIndex_ = -1;
        focusedChordTime_ = -1.0;
    }
}

void PianoRollAccessibilityController::onChordSegmentationChanged()
{
    ensureChordNavigationValid();
    if (!chordNavigationMode_ || owner_.chordLane == nullptr || focusedChordTime_ < 0.0)
        return;
    focusedChordIndex_ = findChordIndexAtTime(focusedChordTime_);
    const auto& spans = owner_.chordLane->getChords(owner_.getChordGrid());
    if (focusedChordIndex_ >= 0 && focusedChordIndex_ < static_cast<int>(spans.size()))
    {
        const auto& s = spans[static_cast<size_t>(focusedChordIndex_)];
        focusedChordTime_ = 0.5 * (s.startSeconds + s.endSeconds);
    }
}

bool PianoRollAccessibilityController::canEditChords() const
{
    return owner_.isChordLaneVisible() && owner_.isPolyphonicActive() &&
           !owner_.isPolyphonicAssignmentMode() && owner_.getProject() != nullptr &&
           owner_.chordLane != nullptr && !owner_.chordLane->showsHostChords();
}

bool PianoRollAccessibilityController::announceChordEditRefusal() const
{
    if (owner_.chordLane == nullptr)
        announce(TR("a11y.no_chords"));
    else if (owner_.chordLane->showsHostChords())
        announce(TR("a11y.host_chords_readonly"));
    else if (owner_.isPolyphonicAssignmentMode())
        announce(TR("a11y.leave_assignment_mode"));
    else if (!owner_.isPolyphonicActive())
        return false;
    else
        announce(TR("a11y.no_chords"));
    return true;
}

juce::String PianoRollAccessibilityController::describeChordSpan(const polyphonic::ChordSpan& span,
                                                                 const juce::String& format) const
{
    const juce::String chord = polyphonic::chordName(span.chord, owner_.chordLane->prefersFlats());
    const double startSec = std::isfinite(span.startSeconds) ? span.startSeconds : 0.0;
    return (format.isEmpty() ? TR("a11y.chord_item") : format)
        .replace("{chord}", chord.isEmpty() ? TR("a11y.chord_none") : chord)
        .replace("{time}", formatProjectSeconds(startSec));
}

int PianoRollAccessibilityController::findChordIndexAtTime(double projectSeconds) const
{
    const auto& spans = owner_.chordLane->getChords(owner_.getChordGrid());
    int nearest = -1;
    double nearestDistance = std::numeric_limits<double>::infinity();
    for (size_t i = 0; i < spans.size(); ++i)
    {
        const auto& span = spans[i];
        if (projectSeconds >= span.startSeconds && projectSeconds < span.endSeconds)
            return static_cast<int>(i);
        const double distance = std::max(span.startSeconds - projectSeconds,
                                         projectSeconds - span.endSeconds);
        if (nearest < 0 || distance < nearestDistance)
        {
            nearest = static_cast<int>(i);
            nearestDistance = distance;
        }
    }
    return nearest;
}

bool PianoRollAccessibilityController::navigateChords(int direction, bool jumpToEdge)
{
    resetLastTimingEdge();
    auto* proj = owner_.getProject();
    if (proj == nullptr || owner_.chordLane == nullptr)
        return false;

    const auto& spans = owner_.chordLane->getChords(owner_.getChordGrid());
    if (spans.empty())
    {
        announce(TR("a11y.no_chords"));
        return true;
    }

    int nextIdx = 0;
    if (jumpToEdge)
        nextIdx = direction < 0 ? 0 : static_cast<int>(spans.size()) - 1;
    else if (focusedChordIndex_ < 0 || focusedChordIndex_ >= static_cast<int>(spans.size()))
        nextIdx = direction >= 0 ? 0 : static_cast<int>(spans.size()) - 1;
    else
    {
        nextIdx = juce::jlimit(0, static_cast<int>(spans.size()) - 1, focusedChordIndex_ + direction);
        if (nextIdx == focusedChordIndex_)
            return true;
    }

    focusedChordIndex_ = nextIdx;
    const auto& span = spans[static_cast<size_t>(nextIdx)];
    const double startSec = std::isfinite(span.startSeconds) ? span.startSeconds : 0.0;
    const double endSec = std::isfinite(span.endSeconds) ? span.endSeconds : (startSec + 1.0);
    focusedChordTime_ = 0.5 * (startSec + endSec);
    ensureNoteVisibleInViewport(startSec, endSec, 60.0f);

    if (autoPreviewOnNavigate_)
    {
        const double previewEnd = std::min(endSec, startSec + 0.6);
        const int startFrame = std::max(0, secondsToFrames(static_cast<float>(startSec)));
        const int endFrame = std::max(startFrame + 1, secondsToFrames(static_cast<float>(previewEnd)));
        playSingleNoteAutoPreview(startFrame, endFrame);
    }

    announce(describeChordSpan(span));
    return true;
}

bool PianoRollAccessibilityController::splitOrMergeFocusedChord(bool merge)
{
    if (!canEditChords())
        return announceChordEditRefusal();

    auto& lane = *owner_.chordLane;
    const auto grid = owner_.getChordGrid();
    const auto& spans = lane.getChords(grid);
    const auto beforeCount = spans.size();
    if (beforeCount == 0)
    {
        announce(TR("a11y.no_chords"));
        return true;
    }

    const int idx = juce::jlimit(0, static_cast<int>(beforeCount) - 1, focusedChordIndex_);
    const auto span = spans[static_cast<size_t>(idx)];
    double anchorTime = span.startSeconds;
    if (!merge)
    {
        const auto resolved = resolveEffectiveCursor();
        if (resolved.status == CursorResolution::OutsideActiveRegion)
        {
            announce(TR("a11y.cursor_outside_clip"));
            return true;
        }
        const double cursor = resolved.projectSeconds;
        std::optional<double> splitTime;
        if (cursor > span.startSeconds && cursor < span.endSeconds)
            splitTime = owner_.chordSplitTime(cursor, span);
        if (!splitTime)
            splitTime = owner_.chordSplitTime(0.5 * (span.startSeconds + span.endSeconds), span);
        if (!splitTime)
        {
            announce(TR("a11y.chord_too_short"));
            return true;
        }
        anchorTime = *splitTime;
        owner_.splitChordAt(anchorTime);
    }
    else
    {
        const auto boundaries = lane.isSegmentedByUser() ? owner_.getProject()->getChordBoundaries()
                                                          : lane.getShownBoundaries(grid);
        if (beforeCount < 2 || boundaries.size() < 3)
        {
            announce(TR("a11y.chord_cannot_merge"));
            return true;
        }
        const auto interiorEnd = std::prev(boundaries.end());
        const auto findInterior = [&](double edge) {
            return std::find_if(std::next(boundaries.begin()), interiorEnd,
                                [edge](double t) { return std::abs(t - edge) < 1.0e-6; });
        };
        auto boundary = idx > 0 ? findInterior(span.startSeconds) : interiorEnd;
        if (boundary == interiorEnd)
            boundary = findInterior(span.endSeconds);
        if (boundary == interiorEnd)
        {
            announce(TR("a11y.chord_cannot_merge"));
            return true;
        }
        owner_.mergeChordsAt(*boundary);
    }

    const auto& newSpans = lane.getChords(grid);
    if (newSpans.empty() || newSpans.size() == beforeCount)
    {
        announce(merge ? TR("a11y.chord_cannot_merge") : TR("a11y.chord_too_short"));
        return true;
    }
    focusedChordIndex_ = findChordIndexAtTime(anchorTime);
    const auto& focusedSpan = newSpans[static_cast<size_t>(focusedChordIndex_)];
    focusedChordTime_ = 0.5 * (focusedSpan.startSeconds + focusedSpan.endSeconds);
    announce(describeChordSpan(focusedSpan,
                               merge ? TR("a11y.chord_merged") : TR("a11y.chord_split")));
    return true;
}

bool PianoRollAccessibilityController::adjustFocusedChordBoundary(bool editStart, int direction)
{
    if (!canEditChords())
        return announceChordEditRefusal();

    auto& lane = *owner_.chordLane;
    auto& project = *owner_.getProject();
    const auto grid = owner_.getChordGrid();
    const auto& spans = lane.getChords(grid);
    if (spans.empty())
    {
        announce(TR("a11y.no_chords"));
        return true;
    }

    focusedChordIndex_ = juce::jlimit(0, static_cast<int>(spans.size()) - 1, focusedChordIndex_);
    const auto span = spans[static_cast<size_t>(focusedChordIndex_)];
    const double targetEdge = editStart ? span.startSeconds : span.endSeconds;
    auto boundaries = lane.isSegmentedByUser() ? project.getChordBoundaries() : lane.getShownBoundaries(grid);
    const auto boundary = std::find_if(boundaries.begin(), boundaries.end(), [targetEdge](double t) {
        return std::abs(t - targetEdge) < 1.0e-6;
    });
    const auto i = static_cast<size_t>(boundary - boundaries.begin());
    if (boundary == boundaries.end() || (editStart ? i + 1 >= boundaries.size() : i == 0))
    {
        announce(TR("a11y.chord_cannot_resize"));
        return true;
    }

    constexpr double minChord = 0.05;
    double step = owner_.timelineDisplayMode == TimelineDisplayMode::Beats
                    ? owner_.getTimelineGridSeconds() : minChord;
    if (step <= 0.0)
        step = minChord;

    // Keep at least minChord for an adjacent chord sharing this boundary, while
    // still allowing an edge next to silence to close a gap.
    const bool sharedWithPrev = editStart && focusedChordIndex_ > 0 &&
        std::abs(spans[static_cast<size_t>(focusedChordIndex_ - 1)].endSeconds - targetEdge) < 1.0e-6;
    const bool sharedWithNext = !editStart && focusedChordIndex_ + 1 < static_cast<int>(spans.size()) &&
        std::abs(spans[static_cast<size_t>(focusedChordIndex_ + 1)].startSeconds - targetEdge) < 1.0e-6;

    const double lo = editStart ? (i > 0 ? boundaries[i - 1] + (sharedWithPrev ? minChord : 0.0)
                                         : owner_.getTimelineStart())
                                : boundaries[i - 1] + minChord;
    const double audioDuration = project.getAudioData().getDuration();
    const double hi = editStart ? boundaries[i + 1] - minChord
                                : i + 1 < boundaries.size()
                                      ? boundaries[i + 1] - (sharedWithNext ? minChord : 0.0)
                                      : audioDuration > 0.0 ? std::max(lo, audioDuration)
                                                            : std::numeric_limits<double>::max();
    if (lo > hi)
    {
        announce(TR("a11y.chord_cannot_resize"));
        return true;
    }

    const double requested = *boundary + direction * step;
    const double clamped = juce::jlimit(lo, hi, requested);
    const bool hitLimit = std::abs(clamped - requested) > 1.0e-6;
    if (std::abs(clamped - *boundary) > 1.0e-6)
    {
        *boundary = clamped;
        boundaries.erase(std::unique(boundaries.begin(), boundaries.end()), boundaries.end());
        owner_.setChordSegmentation(std::move(boundaries), TR("chord_track.resize"));
        focusedChordIndex_ = findChordIndexAtTime(editStart ? clamped : span.startSeconds);
        const auto& updatedSpans = lane.getChords(grid);
        if (focusedChordIndex_ >= 0 && focusedChordIndex_ < static_cast<int>(updatedSpans.size()))
        {
            const auto& s = updatedSpans[static_cast<size_t>(focusedChordIndex_)];
            focusedChordTime_ = 0.5 * (s.startSeconds + s.endSeconds);
        }
    }
    announce(formatProjectSeconds(clamped) + (hitLimit ? " " + TR("a11y.limit") : juce::String{}));
    return true;
}

bool PianoRollAccessibilityController::activateFocusedChordEditor()
{
    auto* proj = owner_.getProject();
    if (proj == nullptr || owner_.chordLane == nullptr)
        return false;

    const auto& spans = owner_.chordLane->getChords(owner_.getChordGrid());
    if (spans.empty())
    {
        announce(TR("a11y.no_chords_to_edit"));
        return true;
    }
    if (owner_.chordLane->showsHostChords())
    {
        announce(TR("a11y.host_chords_readonly"));
        return true;
    }

    const int idx = juce::jlimit(0, static_cast<int>(spans.size()) - 1,
                                 focusedChordIndex_ < 0 ? 0 : focusedChordIndex_);
    focusedChordIndex_ = idx;
    const auto& span = spans[static_cast<size_t>(idx)];
    const double startSec = std::isfinite(span.startSeconds) ? span.startSeconds : 0.0;
    const double endSec = std::isfinite(span.endSeconds) ? span.endSeconds : (startSec + 1.0);
    const double midTime = 0.5 * (startSec + endSec);
    owner_.showChordEditor(midTime);
    announce(TR("a11y.edit_chord_prompt"));
    return true;
}

bool PianoRollAccessibilityController::stepPlayhead(int direction, bool fullBar)
{
    double stepSeconds = 0.1;
    if (owner_.timelineDisplayMode == TimelineDisplayMode::Beats)
    {
        stepSeconds = fullBar ? owner_.getTimelineBarSeconds()
                              : owner_.getTimelineGridSeconds();
        if (stepSeconds <= 1.0e-4)
            stepSeconds = 0.25;
    }
    else
    {
        stepSeconds = fullBar ? 1.0 : 0.1;
    }

    const double minTime = owner_.getTimelineStart();
    const double maxTime = std::max(minTime, owner_.getTimelineDuration());
    double targetTime = owner_.getCursorTime() + static_cast<double>(direction) * stepSeconds;
    if (owner_.timelineDisplayMode == TimelineDisplayMode::Beats && owner_.coordMapper != nullptr)
    {
        targetTime = owner_.coordMapper->snapProjectTimeToTimelineGrid(targetTime, stepSeconds);
    }
    targetTime = juce::jlimit(minTime, maxTime, targetTime);

    if (onRequestSeek)
        onRequestSeek(targetTime);
    else
        owner_.setCursorTime(targetTime);

    juce::String msg = formatProjectSeconds(targetTime);
    if (auto* proj = owner_.getProject())
    {
        const int refHz = proj->getPitchReferenceHz();
        if (owner_.isPolyphonicActive())
        {
            const auto ordered = owner_.getPolyphonicLayer().getOrderedNotesForNavigation();
            int soundingCount = 0;
            juce::String firstPitch;
            for (const auto& info : ordered)
            {
                if (!info.muted && targetTime >= info.startSeconds && targetTime < info.endSeconds)
                {
                    if (soundingCount == 0)
                        firstPitch = MusicalSpeechFormatter::formatPitchAndCents(info.midi, refHz);
                    ++soundingCount;
                }
            }
            if (soundingCount == 1)
                msg += ", " + firstPitch;
            else if (soundingCount > 1)
                msg += ", " + TR("a11y.playhead_notes")
                                  .replace("{count}", juce::String(soundingCount))
                                  .replace("{pitch}", firstPitch);
        }
        else
        {
            const int frame = secondsToFrames(static_cast<float>(targetTime));
            if (Note* note = proj->getNoteAtFrame(frame); note != nullptr && !note->isRest())
            {
                msg += ", " + MusicalSpeechFormatter::formatPitchAndCents(
                                  note->getAdjustedMidiNote(), refHz);
            }
        }
    }

    announce(msg);
    return true;
}

bool PianoRollAccessibilityController::movePlayheadToSelectedNote()
{
    auto* proj = owner_.getProject();
    if (proj == nullptr)
        return false;

    double targetSec = -1.0;
    juce::String noteDesc;
    const int refHz = proj->getPitchReferenceHz();

    if (owner_.isPolyphonicActive())
    {
        const auto& layer = owner_.getPolyphonicLayer();
        if (!layer.getSelection().empty())
        {
            if (const auto info = layer.getNoteInfo(getFocusedPolyNoteKey(layer, polyFocusOrderIndex_)))
            {
                targetSec = info->startSeconds;
                noteDesc = MusicalSpeechFormatter::formatPitchAndCents(info->midi, refHz);
            }
        }
    }
    else
    {
        const auto ordered = getOrderedVocalNotes();
        const int idx = findFocusedVocalIndex(ordered);
        if (idx >= 0)
        {
            targetSec = framesToSeconds(ordered[static_cast<size_t>(idx)]->getStartFrame());
            noteDesc = MusicalSpeechFormatter::formatPitchAndCents(
                ordered[static_cast<size_t>(idx)]->getAdjustedMidiNote(), refHz);
        }
    }

    if (targetSec < 0.0)
    {
        announce(TR("param.no_selection"));
        return true;
    }

    if (onRequestSeek)
        onRequestSeek(targetSec);
    else
        owner_.setCursorTime(targetSec);

    announce(TR("a11y.playhead_at")
                 .replace("{note}", noteDesc)
                 .replace("{time}", formatProjectSeconds(targetSec)));
    return true;
}

bool PianoRollAccessibilityController::isProjectTimeInActiveRegion(const Project& project, double seconds) const
{
    const auto& ranges = project.getAudioData().playbackRegionRanges;
    if (!ranges.empty())
        return std::any_of(ranges.begin(), ranges.end(), [seconds](const auto& span) {
            return span.second > span.first && seconds >= span.first - kRangeEps && seconds <= span.second + kRangeEps;
        });

    const double duration = project.getAudioData().getDuration();
    return duration > 0.0 && seconds >= -kRangeEps && seconds <= duration + kRangeEps;
}

PianoRollAccessibilityController::ResolvedCursor PianoRollAccessibilityController::resolveEffectiveCursor() const
{
    if (onQueryHostCursorSeconds)
    {
        const auto hostSec = onQueryHostCursorSeconds();
        if (hostSec && std::isfinite(*hostSec))
        {
            const double projectSec = owner_.timelineToProject(*hostSec);
            if (auto* proj = owner_.getProject(); proj && isProjectTimeInActiveRegion(*proj, projectSec))
                return {CursorResolution::ValidHost, projectSec};
            return {CursorResolution::OutsideActiveRegion, projectSec};
        }
    }
    return {CursorResolution::Local, owner_.getCursorTime()};
}

double PianoRollAccessibilityController::getEffectiveCursorProjectSeconds() const
{
    return resolveEffectiveCursor().projectSeconds;
}

static bool isMostlyUnvoicedOrSibilant(const Note& note, const AudioData& audioData)
{
    const int sf = std::max(0, note.getStartFrame());
    const int ef = std::min(static_cast<int>(audioData.voicedMask.size()), note.getEndFrame());
    const int len = ef - sf;
    if (len <= 0)
        return false;
    int cleanVoiced = 0;
    for (int f = sf; f < ef; ++f)
    {
        const auto i = static_cast<size_t>(f);
        if (audioData.voicedMask[i] && (i >= audioData.breathSibilance.size() || audioData.breathSibilance[i] == 0))
            ++cleanVoiced;
    }
    return cleanVoiced < 3 && static_cast<float>(cleanVoiced) / static_cast<float>(len) < 0.35f;
}

static bool skipVocalFragment(const Note& note, const AudioData& audioData)
{
    return framesToSeconds(note.getDurationFrames()) < 0.06 || isMostlyUnvoicedOrSibilant(note, audioData);
}

bool PianoRollAccessibilityController::navigateOutOfTuneNotes(int direction)
{
    resetLastTimingEdge();
    breathNavigationMode_ = false;
    focusedBreathKey_ = -1;
    auto* proj = owner_.getProject();
    if (proj == nullptr)
    {
        announce(TR("a11y.no_audio"));
        return true;
    }

    const int refHz = proj->getPitchReferenceHz();
    const float refOffset = ScaleUtils::getReferenceOffsetSemitones(refHz);
    const int step = direction >= 0 ? 1 : -1;
    const double cursor = owner_.getCursorTime();

    struct OutOfTuneCheck
    {
        bool isOutOfTune = false;
        juce::String reason;
    };

    // Target cascade: visible MIDI reference note -> active scale -> nearest semitone.
    auto checkOutOfTune = [&](float midi, double startSec, double endSec, float threshold) -> OutOfTuneCheck
    {
        if (owner_.midiReferenceVisible && !owner_.midiReferenceNotes.empty())
        {
            const auto placement = owner_.getMidiReferencePlacement();
            const double s = std::max<double>(placement.start, startSec);
            const double e = std::min<double>(placement.end, endSec);
            if (e > s)
            {
                const auto refTarget = MidiReference::findPitchWithGreatestOverlap(
                    owner_.midiReferenceNotes, s - placement.origin, e - placement.origin);
                if (refTarget.has_value())
                {
                    const float targetMidi = static_cast<float>(*refTarget) + refOffset;
                    if (std::abs(midi - targetMidi) > threshold)
                    {
                        return {true, TR("a11y.ref_target")
                                          .replace("{note}", MusicalSpeechFormatter::midiNoteName(*refTarget))};
                    }
                    return {};
                }
            }
        }

        const bool hasScale = owner_.selectedScaleMode != ScaleMode::Chromatic &&
                              owner_.selectedScaleMode != ScaleMode::None &&
                              owner_.selectedScaleRootNote >= 0;
        if (hasScale)
        {
            const float targetMidi = ScaleUtils::snapMidiToScale(
                midi, owner_.selectedScaleMode, owner_.selectedScaleRootNote, refHz);
            if (std::abs(midi - targetMidi) > threshold)
            {
                const int roundedMidi = static_cast<int>(std::round(midi - refOffset));
                juce::String reason;
                if (!ScaleUtils::isPitchClassInScale(
                        owner_.selectedScaleMode, roundedMidi, owner_.selectedScaleRootNote))
                {
                    const int targetNote = static_cast<int>(std::round(targetMidi - refOffset));
                    reason = TR("a11y.out_of_scale_target")
                                 .replace("{note}", MusicalSpeechFormatter::midiNoteName(targetNote));
                }
                return {true, reason};
            }
            return {};
        }

        const float targetMidi = ScaleUtils::snapMidiToSemitone(midi, refHz);
        if (std::abs(midi - targetMidi) > threshold)
            return {true, {}};
        return {};
    };

    auto formatHitMessage = [&](int index, int total, float midi, const juce::String& reason, bool wrapped)
    {
        juce::String msg;
        if (wrapped)
            msg += TR(step > 0 ? "a11y.wrapped_from_start" : "a11y.wrapped_from_end") + ": ";
        msg += TR("a11y.note_of")
                   .replace("{index}", juce::String(index + 1))
                   .replace("{total}", juce::String(total)) +
               ", " + MusicalSpeechFormatter::formatPitchAndCents(midi, refHz);
        if (reason.isNotEmpty())
            msg += ", " + reason;
        return msg;
    };

    if (owner_.isPolyphonicActive())
    {
        auto& layer = owner_.getPolyphonicLayer();
        const auto ordered = layer.getOrderedNotesForNavigation();
        if (ordered.empty())
        {
            announce(TR("a11y.no_notes"));
            return true;
        }

        const int total = static_cast<int>(ordered.size());
        const bool hasFocus = polyFocusOrderIndex_ >= 0 && polyFocusOrderIndex_ < total;
        int startIdx = 0;
        if (hasFocus)
        {
            startIdx = polyFocusOrderIndex_ + step;
        }
        else if (step > 0)
        {
            startIdx = 0;
            for (int i = 0; i < total; ++i)
            {
                if (ordered[static_cast<size_t>(i)].startSeconds >= cursor - 1.0e-3)
                {
                    startIdx = i;
                    break;
                }
            }
        }
        else
        {
            startIdx = total - 1;
            for (int i = total - 1; i >= 0; --i)
            {
                if (ordered[static_cast<size_t>(i)].startSeconds <= cursor + 1.0e-3)
                {
                    startIdx = i;
                    break;
                }
            }
        }

        const int maxChecks = hasFocus ? (total - 1) : total;
        bool wrapped = false;
        int idx = startIdx;
        for (int checked = 0; checked < maxChecks; ++checked, idx += step)
        {
            if (idx >= total)
            {
                idx = 0;
                wrapped = true;
            }
            else if (idx < 0)
            {
                idx = total - 1;
                wrapped = true;
            }

            const auto& n = ordered[static_cast<size_t>(idx)];
            if (n.muted)
                continue;
            const auto res = checkOutOfTune(n.midi, n.startSeconds, n.endSeconds, 0.15f);
            if (res.isOutOfTune)
            {
                polyAnchorOrderIndex_ = idx;
                polyFocusOrderIndex_ = idx;
                if (layer.isAssignmentMode())
                    return focusAssignmentItem(n.key);
                layer.select(n.key, false);
                ensureNoteVisibleInViewport(n.startSeconds, n.endSeconds, n.midi);
                owner_.repaint();
                if (autoPreviewOnNavigate_)
                    playPolyphonicPreview(n.key, n.startSeconds, n.endSeconds);
                announce(formatHitMessage(idx, total, n.midi, res.reason, wrapped));
                return true;
            }
        }

        announce(TR("a11y.all_notes_in_tune"));
        return true;
    }

    const auto ordered = getOrderedVocalNotes();
    if (ordered.empty())
    {
        announce(TR("a11y.no_notes"));
        return true;
    }

    const auto& audioData = proj->getAudioData();
    const int total = static_cast<int>(ordered.size());
    const int curIdx = findFocusedVocalIndex(ordered);
    const bool hasFocus = curIdx >= 0 && curIdx < total;

    int startIdx = 0;
    if (hasFocus)
    {
        startIdx = curIdx + step;
    }
    else if (step > 0)
    {
        startIdx = 0;
        for (int i = 0; i < total; ++i)
        {
            if (framesToSeconds(ordered[static_cast<size_t>(i)]->getStartFrame()) >= cursor - 1.0e-3)
            {
                startIdx = i;
                break;
            }
        }
    }
    else
    {
        startIdx = total - 1;
        for (int i = total - 1; i >= 0; --i)
        {
            if (framesToSeconds(ordered[static_cast<size_t>(i)]->getStartFrame()) <= cursor + 1.0e-3)
            {
                startIdx = i;
                break;
            }
        }
    }

    const int maxChecks = hasFocus ? (total - 1) : total;
    bool wrapped = false;
    int idx = startIdx;
    for (int checked = 0; checked < maxChecks; ++checked, idx += step)
    {
        if (idx >= total)
        {
            idx = 0;
            wrapped = true;
        }
        else if (idx < 0)
        {
            idx = total - 1;
            wrapped = true;
        }

        Note* note = ordered[static_cast<size_t>(idx)];
        const double durSec = framesToSeconds(note->getDurationFrames());
        if (skipVocalFragment(*note, audioData))
            continue;

        const float threshold = (durSec < 0.13) ? 0.30f : 0.15f;
        const float midi = note->getAdjustedMidiNote();
        const double startSec = framesToSeconds(note->getStartFrame());
        const double endSec = framesToSeconds(note->getEndFrame());
        const auto res = checkOutOfTune(midi, startSec, endSec, threshold);
        if (res.isOutOfTune)
        {
            proj->deselectAllNotes();
            vocalAnchorIndex_ = idx;
            vocalFocusIndex_ = idx;
            note->setSelected(true);
            ensureNoteVisibleInViewport(startSec, endSec, midi);
            owner_.updatePitchToolHandlesFromSelection();
            owner_.updatePreviewButtonBounds();
            if (owner_.onNoteSelected)
                owner_.onNoteSelected(note);
            owner_.repaint();
            if (autoPreviewOnNavigate_)
                playSingleNoteAutoPreview(note->getStartFrame(), note->getEndFrame());
            announce(formatHitMessage(idx, total, midi, res.reason, wrapped));
            return true;
        }
    }

    announce(TR("a11y.all_notes_in_tune"));
    return true;
}

bool PianoRollAccessibilityController::navigatePolyphonicChordGroup(int direction)
{
    auto* proj = owner_.getProject();
    if (proj == nullptr || !owner_.isPolyphonicActive())
        return false;

    auto& layer = owner_.getPolyphonicLayer();
    const auto ordered = layer.getOrderedNotesForNavigation();
    if (ordered.empty())
    {
        announce(TR("a11y.no_notes"));
        return true;
    }

    const int refHz = proj->getPitchReferenceHz();
    const int step = direction >= 0 ? 1 : -1;
    const int curIdx = (polyFocusOrderIndex_ >= 0 && polyFocusOrderIndex_ < static_cast<int>(ordered.size()))
                           ? polyFocusOrderIndex_
                           : (step > 0 ? -1 : static_cast<int>(ordered.size()));

    const double curStart = (curIdx >= 0 && curIdx < static_cast<int>(ordered.size()))
                                ? ordered[static_cast<size_t>(curIdx)].startSeconds
                                : -1.0e9;

    int targetIdx = -1;
    for (int i = curIdx + step; i >= 0 && i < static_cast<int>(ordered.size()); i += step)
    {
        if (std::abs(ordered[static_cast<size_t>(i)].startSeconds - curStart) > 0.03)
        {
            targetIdx = i;
            break;
        }
    }

    if (targetIdx < 0)
        return true; // Stay silent at chord list boundaries.

    // When stepping backward, land on the first note of the target cluster.
    if (step < 0)
    {
        const double clusterStart = ordered[static_cast<size_t>(targetIdx)].startSeconds;
        while (targetIdx > 0 &&
               std::abs(ordered[static_cast<size_t>(targetIdx - 1)].startSeconds - clusterStart) <= 0.03)
        {
            --targetIdx;
        }
    }

    const auto& target = ordered[static_cast<size_t>(targetIdx)];
    polyAnchorOrderIndex_ = targetIdx;
    polyFocusOrderIndex_ = targetIdx;
    if (layer.isAssignmentMode())
        return focusAssignmentItem(target.key);
    layer.select(target.key, false);
    ensureNoteVisibleInViewport(target.startSeconds, target.endSeconds, target.midi);
    owner_.repaint();

    int clusterCount = 0;
    std::vector<int> clusterKeys;
    double clusterStart = target.startSeconds;
    double clusterEnd = target.endSeconds;
    for (const auto& entry : ordered)
    {
        if (std::abs(entry.startSeconds - target.startSeconds) <= 0.03)
        {
            ++clusterCount;
            if (!entry.muted)
            {
                clusterKeys.push_back(entry.key);
                clusterStart = std::min(clusterStart, entry.startSeconds);
                clusterEnd = std::max(clusterEnd, entry.endSeconds);
            }
        }
    }

    if (autoPreviewOnNavigate_ && !clusterKeys.empty())
        playPolyphonicPreview(clusterKeys, clusterStart, clusterEnd);

    juce::String msg = MusicalSpeechFormatter::formatPitchAndCents(target.midi, refHz);
    if (clusterCount > 1)
        msg += ", " + TR("a11y.chord_group").replace("{count}", juce::String(clusterCount));
    announce(msg);
    return true;
}

bool PianoRollAccessibilityController::selectNoteAtPlayhead()
{
    resetLastTimingEdge();
    breathNavigationMode_ = false;
    focusedBreathKey_ = -1;
    auto* proj = owner_.getProject();
    if (proj == nullptr)
        return false;

    const auto resolved = resolveEffectiveCursor();
    if (resolved.status == CursorResolution::OutsideActiveRegion)
    {
        announce(TR("a11y.cursor_outside_clip"));
        return true;
    }
    const double cursor = resolved.projectSeconds;
    const auto& ranges = proj->getAudioData().playbackRegionRanges;
    const auto isCandidate = [&](double start, double end) {
        return resolved.status != CursorResolution::ValidHost || ranges.empty() ||
               std::any_of(ranges.begin(), ranges.end(), [=](const auto& span) {
                   return span.second > span.first && end > span.first + kRangeEps && start < span.second - kRangeEps;
               });
    };
    const int refHz = proj->getPitchReferenceHz();

    if (owner_.isPolyphonicActive())
    {
        auto& layer = owner_.getPolyphonicLayer();
        const auto ordered = layer.getOrderedNotesForNavigation();
        int bestIdx = -1;
        double bestDist = std::numeric_limits<double>::max();
        for (size_t i = 0; i < ordered.size(); ++i)
        {
            const auto& info = ordered[i];
            if (!isCandidate(info.startSeconds, info.endSeconds))
                continue;
            const double dist = (cursor >= info.startSeconds && cursor <= info.endSeconds)
                                    ? 0.0
                                    : std::min(std::abs(cursor - info.startSeconds),
                                               std::abs(cursor - info.endSeconds));
            if (dist < bestDist)
            {
                bestDist = dist;
                bestIdx = static_cast<int>(i);
            }
        }

        if (bestIdx < 0)
        {
            announce(TR("a11y.no_notes"));
            return true;
        }
        polyAnchorOrderIndex_ = bestIdx;
        polyFocusOrderIndex_ = bestIdx;
        if (layer.isAssignmentMode())
            return focusAssignmentItem(ordered[static_cast<size_t>(bestIdx)].key);
        layer.select(ordered[static_cast<size_t>(bestIdx)].key, false);
        ensureNoteVisibleInViewport(ordered[static_cast<size_t>(bestIdx)].startSeconds,
                                    ordered[static_cast<size_t>(bestIdx)].endSeconds,
                                    ordered[static_cast<size_t>(bestIdx)].midi);
        owner_.repaint();
        announce(MusicalSpeechFormatter::formatPitchAndCents(
            ordered[static_cast<size_t>(bestIdx)].midi, refHz));
        return true;
    }

    const auto ordered = getOrderedVocalNotes();
    int bestIdx = -1;
    double bestDist = std::numeric_limits<double>::max();
    for (size_t i = 0; i < ordered.size(); ++i)
    {
        const double s = framesToSeconds(ordered[i]->getStartFrame());
        const double e = framesToSeconds(ordered[i]->getEndFrame());
        if (!isCandidate(s, e))
            continue;
        const double dist = (cursor >= s && cursor <= e)
                                ? 0.0
                                : std::min(std::abs(cursor - s), std::abs(cursor - e));
        if (dist < bestDist)
        {
            bestDist = dist;
            bestIdx = static_cast<int>(i);
        }
    }

    if (bestIdx < 0)
    {
        announce(TR("a11y.no_notes"));
        return true;
    }
    proj->deselectAllNotes();
    vocalAnchorIndex_ = bestIdx;
    vocalFocusIndex_ = bestIdx;
    Note* note = ordered[static_cast<size_t>(bestIdx)];
    note->setSelected(true);
    ensureNoteVisibleInViewport(framesToSeconds(note->getStartFrame()),
                                framesToSeconds(note->getEndFrame()),
                                note->getAdjustedMidiNote());
    owner_.updatePitchToolHandlesFromSelection();
    owner_.updatePreviewButtonBounds();
    if (owner_.onNoteSelected)
        owner_.onNoteSelected(note);
    owner_.repaint();
    if (autoPreviewOnNavigate_)
        playSingleNoteAutoPreview(note->getStartFrame(), note->getEndFrame());
    announce(MusicalSpeechFormatter::formatPitchAndCents(note->getAdjustedMidiNote(), refHz));
    return true;
}

void PianoRollAccessibilityController::playPolyphonicPreview(int key, double startSeconds, double endSeconds)
{
    playPolyphonicPreview(std::vector<int>{key}, startSeconds, endSeconds);
}

void PianoRollAccessibilityController::playPolyphonicPreview(const std::vector<int>& keys,
                                                             double startSeconds, double endSeconds)
{
    if (!keys.empty() && owner_.onPolyphonicKeyAuditionRequested &&
        owner_.onPolyphonicKeyAuditionRequested(keys, false))
        return;
    const int start = std::max(0, secondsToFrames(static_cast<float>(startSeconds)));
    playSingleNoteAutoPreview(start, std::max(start + 1, secondsToFrames(static_cast<float>(endSeconds))));
}

void PianoRollAccessibilityController::playSingleNoteAutoPreview(int startFrame, int endFrame)
{
    const int safeStart = std::max(0, startFrame);
    const int safeEnd = std::max(safeStart, endFrame);
    if (safeEnd <= safeStart)
        return;

    owner_.setPreviewPlaybackState(true, safeStart, safeEnd);
    if (owner_.onPreviewRegionRequested)
        owner_.onPreviewRegionRequested(safeStart, safeEnd);
}

void PianoRollAccessibilityController::cycleProperty(int direction)
{
    const auto props = availableProperties();
    if (props.empty())
        return;

    int cur = 0;
    for (size_t i = 0; i < props.size(); ++i)
    {
        if (props[i] == activeProperty_)
        {
            cur = static_cast<int>(i);
            break;
        }
    }
    const int count = static_cast<int>(props.size());
    const int next = ((cur + direction) % count + count) % count;
    setPropertyMode(props[static_cast<size_t>(next)], true);
}

void PianoRollAccessibilityController::setPropertyMode(PropertyMode mode, bool speak)
{
    resetLastTimingEdge();
    const auto props = availableProperties();
    if (std::find(props.begin(), props.end(), mode) == props.end())
    {
        if (speak)
            announce(TR("a11y.prop_unavailable").replace("{property}", propertyName(mode)));
        return;
    }

    activeProperty_ = mode;
    if (speak)
        announce(propertyName(activeProperty_) + ", " + currentPropertyValueString(activeProperty_));
}

bool PianoRollAccessibilityController::adjustActiveProperty(int direction,
                                                            const juce::ModifierKeys& mods)
{
    // Ctrl/Cmd+Up/Down = standard step, Ctrl/Cmd+Shift = fine step (1 cent / fine),
    // Alt/Option+Shift+Up/Down = coarse step (octave / 10x).
    const bool shift = mods.isShiftDown();
    const bool alt = mods.isAltDown();
    const bool ctrl = mods.isCommandDown() || mods.isCtrlDown();
    const bool fine = ctrl && shift && !alt;
    const bool coarse = alt && shift;

    if (breathNavigationMode_ && focusedBreathKey_ >= 0 && !owner_.isPolyphonicActive())
        return adjustBreathGain(direction, coarse, fine);

    if (owner_.isPolyphonicActive())
    {
        PropertyMode effectiveMode = activeProperty_;
        if (effectiveMode == PropertyMode::Pitch && fine)
            effectiveMode = PropertyMode::FinePitch;
        return adjustPolyphonicProperty(effectiveMode, direction, coarse, fine);
    }

    switch (activeProperty_)
    {
        case PropertyMode::Pitch:
        {
            if (fine)
                return adjustVocalPitchSemitones(static_cast<float>(direction) * 0.01f, true);
            const int steps = coarse ? 12 : 1;
            return adjustVocalPitchSemitones(static_cast<float>(direction * steps), false);
        }

        case PropertyMode::FinePitch:
        {
            const float cents = coarse ? 10.0f : 1.0f;
            return adjustVocalPitchSemitones(static_cast<float>(direction) * (cents / 100.0f), true);
        }

        case PropertyMode::NoteStart:
            return adjustVocalTiming(true, false, direction, coarse, fine);

        case PropertyMode::NoteEnd:
            return adjustVocalTiming(false, true, direction, coarse, fine);

        case PropertyMode::NoteDuration:
            return adjustVocalTiming(false, true, direction, coarse, fine, true);

        case PropertyMode::NotePosition:
            return adjustVocalTiming(true, true, direction, coarse, fine);

        case PropertyMode::Amplitude:
            return adjustVocalGainOrSibilant(false, direction, coarse, fine);

        case PropertyMode::SibilantBalance:
            return adjustVocalGainOrSibilant(true, direction, coarse, fine);

        case PropertyMode::PitchDrift:
        case PropertyMode::Vibrato:
        case PropertyMode::Formant:
        case PropertyMode::TiltLeft:
        case PropertyMode::TiltRight:
        case PropertyMode::SmoothLeft:
        case PropertyMode::SmoothRight:
            return adjustVocalTransform(activeProperty_, direction, coarse, fine);
    }
    return false;
}

bool PianoRollAccessibilityController::toggleOrActivateActiveProperty()
{
    if (owner_.isPolyphonicAssignmentMode())
        return false;

    const auto mode = activeProperty_;
    if (mode == PropertyMode::Pitch || mode == PropertyMode::FinePitch)
        return quickSnapSelectedNotes();

    auto* proj = owner_.getProject();
    if (proj == nullptr || owner_.isPolyphonicActive())
        return false;

    if (mode == PropertyMode::NoteStart || mode == PropertyMode::NoteEnd ||
        mode == PropertyMode::NoteDuration || mode == PropertyMode::NotePosition ||
        mode == PropertyMode::Formant || mode == PropertyMode::Amplitude)
        return false;

    auto selected = proj->getSelectedNotes();
    if (selected.empty())
    {
        announce(TR("param.no_selection"));
        return true;
    }

    if (mode == PropertyMode::SibilantBalance)
    {
        const bool allMuted = std::all_of(selected.begin(), selected.end(), [](const Note* note)
        {
            return note->getSibilantBalance() <= -1.0f;
        });
        std::vector<float> volumes, before;
        for (const auto* note : selected)
        {
            volumes.push_back(note->getVolumeDb());
            before.push_back(note->getSibilantBalance());
        }
        auto action = gainedit::noteGains(
            *proj, selected, volumes, volumes, before,
            std::vector<float>(selected.size(), allMuted ? 0.0f : -1.0f),
            owner_.pitchToolController ? owner_.pitchToolController->onAmplitudeEdited
                                       : std::function<void()>{},
            "Change Sibilant Balance");
        action->redo();
        if (owner_.undoManager)
            owner_.undoManager->addAction(std::move(action));
        owner_.updatePitchToolHandlesFromSelection();
        owner_.repaint();
    }
    else
    {
        const auto rebuildForNotes = [proj](const std::vector<Note*>& notes)
        {
            PitchCurveProcessor::rebuildBaseFromNotes(*proj);
            int start = std::numeric_limits<int>::max();
            int end = std::numeric_limits<int>::min();
            for (auto* note : notes)
            {
                if (!note)
                    continue;
                note->markSynthDirty();
                start = std::min(start, note->getStartFrame());
                end = std::max(end, note->getEndFrame());
            }
            proj->markNoteEditDirtyRange(start, end);
        };

        if (mode == PropertyMode::SmoothLeft || mode == PropertyMode::SmoothRight)
        {
            const bool left = mode == PropertyMode::SmoothLeft;
            const auto getter = left ? &Note::getSmoothLeftFrames : &Note::getSmoothRightFrames;
            const auto setter = left ? &Note::setSmoothLeftFrames : &Note::setSmoothRightFrames;
            std::vector<TransformParams> before, after;
            int start = std::numeric_limits<int>::max();
            int end = std::numeric_limits<int>::min();
            for (auto* note : selected)
            {
                before.push_back(TransformParams::fromNote(*note));
                (note->*setter)((note->*getter)() != 0 ? 0 : 1);
                note->markDirty();
                after.push_back(TransformParams::fromNote(*note));
                start = std::min(start, note->getStartFrame());
                end = std::max(end, note->getEndFrame());
            }
            if (owner_.undoManager)
                owner_.undoManager->addAction(std::make_unique<PitchToolAction>(
                    proj, selected, before, after));
            PitchCurveProcessor::rebuildBaseFromNotes(*proj);
            proj->markNoteEditDirtyRange(start, end);
            owner_.updatePitchToolHandlesFromSelection();
        }
        else
        {
            std::unique_ptr<UndoableAction> action;
            if (mode == PropertyMode::Vibrato || mode == PropertyMode::PitchDrift)
            {
                const bool drift = mode == PropertyMode::PitchDrift;
                const auto getter = drift ? &Note::getPitchDrift : &Note::getVibrato;
                const auto setter = drift ? &Note::setPitchDrift : &Note::setVibrato;
                const float newScale = std::abs((selected.front()->*getter)() - 1.0f) < 0.001f
                                           ? 0.0f : 1.0f;
                std::vector<float> before;
                for (const auto* note : selected)
                    before.push_back((note->*getter)());
                action = std::make_unique<MultiNoteFloatPropertyAction>(
                    *proj, selected, before, std::vector<float>(selected.size(), newScale),
                    setter, drift ? "Toggle Pitch Drift" : "Toggle Vibrato", rebuildForNotes);
            }
            else if (mode == PropertyMode::TiltLeft || mode == PropertyMode::TiltRight)
            {
                const bool left = mode == PropertyMode::TiltLeft;
                const auto side = left ? TiltResetAction::TiltSide::Left : TiltResetAction::TiltSide::Right;
                std::vector<float> oldTilts, oldMidis;
                for (const auto* note : selected)
                {
                    oldTilts.push_back(left ? note->getTiltLeft() : note->getTiltRight());
                    oldMidis.push_back(note->getMidiNote());
                }
                action = std::make_unique<TiltResetAction>(
                    *proj, selected, side, oldTilts, oldMidis, rebuildForNotes);
            }
            else
            {
                return false;
            }

            action->redo();
            if (owner_.undoManager)
                owner_.undoManager->addAction(std::move(action));
            owner_.updatePitchToolHandlesFromSelection();
        }
        if (owner_.onPitchEdited)
            owner_.onPitchEdited();
        if (owner_.onPitchEditFinished)
            owner_.onPitchEditFinished();
        owner_.repaint();
    }

    announce(currentPropertyValueString(mode));
    return true;
}

bool PianoRollAccessibilityController::adjustPitchChromaticStep(int direction)
{
    const int dir = direction >= 0 ? 1 : -1;
    if (owner_.isPolyphonicActive())
        return adjustPolyphonicProperty(PropertyMode::Pitch, dir, false, false, /*bypassScaleSnap=*/true);
    return adjustVocalPitchSemitones(static_cast<float>(dir), false, /*bypassScaleSnap=*/true);
}

bool PianoRollAccessibilityController::adjustVocalPitchSemitones(float deltaSemitones,
                                                                 bool fineCents,
                                                                 bool bypassScaleSnap)
{
    auto* proj = owner_.getProject();
    if (proj == nullptr || std::abs(deltaSemitones) < 1.0e-6f)
        return false;

    auto selected = proj->getSelectedNotes();
    if (selected.empty())
    {
        announce(TR("param.no_selection"));
        return true;
    }

    beginVocalMidiCoalesce(selected);

    const int refHz = proj->getPitchReferenceHz();
    const bool useScaleSteps = !fineCents &&
                               !bypassScaleSnap &&
                               std::abs(std::abs(deltaSemitones) - 1.0f) < 1.0e-4f &&
                               owner_.snapToSemitoneDrag &&
                               owner_.dragSnapMode == DragSnapMode::Scale &&
                               owner_.selectedScaleMode != ScaleMode::Chromatic &&
                               owner_.selectedScaleMode != ScaleMode::None;

    const bool anyMoved = owner_.nudgeSelectedNotesBySemitones(
        deltaSemitones, useScaleSteps, /*commitNow=*/false);

    if (!anyMoved)
    {
        announce(MusicalSpeechFormatter::formatPitchAndCents(
            selected.front()->getAdjustedMidiNote(), refHz));
        return true;
    }

    scheduleCommit();

    const auto ordered = getOrderedVocalNotes();
    const int focusIdx = findFocusedVocalIndex(ordered);
    const Note* primary = (focusIdx >= 0 && focusIdx < static_cast<int>(ordered.size()))
                              ? ordered[static_cast<size_t>(focusIdx)]
                              : selected.front();
    if (owner_.onNoteDragAudition)
        owner_.onNoteDragAudition(*primary);
    ensureNoteVisibleInViewport(framesToSeconds(primary->getStartFrame()),
                                framesToSeconds(primary->getEndFrame()),
                                primary->getAdjustedMidiNote());
    announce(MusicalSpeechFormatter::formatPitchAndCents(primary->getAdjustedMidiNote(), refHz));
    return true;
}

bool PianoRollAccessibilityController::adjustVocalTiming(bool moveStart,
                                                         bool moveEnd,
                                                         int direction,
                                                         bool coarse,
                                                         bool bypassSnap,
                                                         bool speakDuration)
{
    auto* proj = owner_.getProject();
    if (proj == nullptr || owner_.timingHandler_ == nullptr)
        return false;

    auto selected = proj->getSelectedNotes();
    if (selected.empty())
    {
        announce(TR("param.no_selection"));
        return true;
    }

    int frameStep = 1;
    if (coarse)
    {
        if (owner_.timelineDisplayMode == TimelineDisplayMode::Beats)
            frameStep = std::max(1, secondsToFrames(static_cast<float>(owner_.getTimelineBeatSeconds())));
        else
            frameStep = 10;
    }
    else if (owner_.timelineDragSnap && !bypassSnap &&
             owner_.timelineDisplayMode == TimelineDisplayMode::Beats)
    {
        frameStep = std::max(1, secondsToFrames(static_cast<float>(owner_.getTimelineGridSeconds())));
    }

    const bool changed = owner_.timingHandler_->nudgeNotesTiming(
        selected, moveStart, moveEnd, direction * frameStep);

    const auto ordered = getOrderedVocalNotes();
    const int idx = findFocusedVocalIndex(ordered);
    const Note* primary = (idx >= 0 && idx < static_cast<int>(ordered.size()))
                              ? ordered[static_cast<size_t>(idx)]
                              : selected.front();
    const double startSec = framesToSeconds(primary->getStartFrame());
    const double endSec = framesToSeconds(primary->getEndFrame());

    ensureNoteVisibleInViewport(startSec, endSec, primary->getAdjustedMidiNote());

    juce::String msg;
    const bool isEdgeAdjust = (moveStart != moveEnd) && !speakDuration;
    if (moveStart && moveEnd)
        msg = formatProjectSeconds(startSec);
    else if (speakDuration)
        msg = MusicalSpeechFormatter::formatDuration(endSec - startSec);
    else
        msg = formatProjectSeconds(moveStart ? startSec : endSec);

    if (!changed)
        msg += " " + TR("a11y.limit");
    else if (isEdgeAdjust)
    {
        // Front-load the reference delta so rapid nudging speaks "+14 ms" / "in sync" first.
        if (const auto refHint = buildReferenceEdgeHint(startSec, endSec, primary->getAdjustedMidiNote(), moveStart);
            refHint.isNotEmpty())
            msg = refHint + ", " + msg;
    }

    if (isEdgeAdjust)
    {
        // Announce which edge is moving only on the first nudge or when switching edges/notes.
        const auto edge = moveStart ? LastTimingEdge::Start : LastTimingEdge::End;
        if (lastTimingEdge_ != edge || lastTimingFocusId_ != idx)
        {
            msg = propertyName(moveStart ? PropertyMode::NoteStart : PropertyMode::NoteEnd) + ", " + msg;
            lastTimingEdge_ = edge;
            lastTimingFocusId_ = idx;
        }
    }
    else
    {
        lastTimingEdge_ = LastTimingEdge::None;
        lastTimingFocusId_ = -1;
    }
    announce(msg);
    return true;
}

bool PianoRollAccessibilityController::adjustVocalTransform(PropertyMode mode,
                                                            int direction,
                                                            bool coarse,
                                                            bool fine)
{
    auto* proj = owner_.getProject();
    if (proj == nullptr)
        return false;

    auto selected = proj->getSelectedNotes();
    if (selected.empty())
    {
        announce(TR("param.no_selection"));
        return true;
    }

    beginVocalToolCoalesce(selected);

    const float dir = static_cast<float>(direction);
    int minFrame = std::numeric_limits<int>::max();
    int maxFrame = std::numeric_limits<int>::min();

    for (auto* note : selected)
    {
        if (!note || note->isRest())
            continue;

        switch (mode)
        {
            case PropertyMode::PitchDrift:
            {
                const float step = fine ? 0.01f : (coarse ? 0.20f : 0.05f);
                note->setPitchDrift(note->getPitchDrift() + dir * step);
                break;
            }
            case PropertyMode::Vibrato:
            {
                const float step = fine ? 0.01f : (coarse ? 0.20f : 0.05f);
                note->setVibrato(note->getVibrato() + dir * step);
                break;
            }
            case PropertyMode::Formant:
            {
                const float step = fine ? 0.1f : (coarse ? 2.0f : 0.5f);
                note->setFormantShift(std::round((note->getFormantShift() + dir * step) * 10.0f) / 10.0f);
                break;
            }
            case PropertyMode::TiltLeft:
            {
                const float step = fine ? 0.05f : (coarse ? 1.0f : 0.25f);
                const float oldMean = 0.5f * (note->getTiltLeft() + note->getTiltRight());
                const float baselineMidi = note->getMidiNote() - oldMean;
                note->setTiltLeft(juce::jlimit(-12.0f, 12.0f, note->getTiltLeft() + dir * step));
                const float newMean = 0.5f * (note->getTiltLeft() + note->getTiltRight());
                note->setMidiNote(baselineMidi + newMean);
                break;
            }
            case PropertyMode::TiltRight:
            {
                const float step = fine ? 0.05f : (coarse ? 1.0f : 0.25f);
                const float oldMean = 0.5f * (note->getTiltLeft() + note->getTiltRight());
                const float baselineMidi = note->getMidiNote() - oldMean;
                note->setTiltRight(juce::jlimit(-12.0f, 12.0f, note->getTiltRight() + dir * step));
                const float newMean = 0.5f * (note->getTiltLeft() + note->getTiltRight());
                note->setMidiNote(baselineMidi + newMean);
                break;
            }
            case PropertyMode::SmoothLeft:
            {
                const int step = fine ? 1 : (coarse ? 10 : 2);
                int next = note->getSmoothLeftFrames() + direction * step;
                if (direction > 0 && next > 0 && next < 5)
                    next = 5;
                if (direction < 0 && next < 5)
                    next = 0;
                note->setSmoothLeftFrames(juce::jlimit(0, 50, next));
                break;
            }
            case PropertyMode::SmoothRight:
            {
                const int step = fine ? 1 : (coarse ? 10 : 2);
                int next = note->getSmoothRightFrames() + direction * step;
                if (direction > 0 && next > 0 && next < 5)
                    next = 5;
                if (direction < 0 && next < 5)
                    next = 0;
                note->setSmoothRightFrames(juce::jlimit(0, 50, next));
                break;
            }
            default:
                break;
        }

        note->markDirty();
        minFrame = std::min(minFrame, note->getStartFrame());
        maxFrame = std::max(maxFrame, note->getEndFrame());
    }

    PitchCurveProcessor::rebuildDeltaForNotes(*proj, selected);
    if (minFrame <= maxFrame)
        proj->markNoteEditDirtyRange(minFrame, maxFrame);
    owner_.updatePitchToolHandlesFromSelection();
    if (owner_.onPitchEdited)
        owner_.onPitchEdited();
    owner_.repaint();

    scheduleCommit();
    announce(currentPropertyValueString(mode));
    return true;
}

bool PianoRollAccessibilityController::adjustVocalGainOrSibilant(bool sibilant,
                                                                 int direction,
                                                                 bool coarse,
                                                                 bool fine)
{
    flushPendingCommit();
    auto* proj = owner_.getProject();
    if (proj == nullptr)
        return false;

    auto selected = proj->getSelectedNotes();
    if (selected.empty())
    {
        announce(TR("param.no_selection"));
        return true;
    }

    if (!sibilant)
    {
        const float stepDb = fine ? 0.1f : (coarse ? 3.0f : 0.5f);
        std::vector<float> before, after;
        before.reserve(selected.size());
        after.reserve(selected.size());
        for (const auto* n : selected)
        {
            const float oldDb = n->getVolumeDb();
            const float newDb = juce::jlimit(
                -60.0f, 24.0f, std::round((oldDb + static_cast<float>(direction) * stepDb) * 10.0f) / 10.0f);
            before.push_back(oldDb);
            after.push_back(newDb);
        }
        if (before != after)
        {
            auto action = std::make_unique<AmplitudeAction>(
                *proj, selected, before, after, owner_.onAmplitudeEdited);
            action->redo();
            if (owner_.undoManager != nullptr)
                owner_.undoManager->addAction(std::move(action));
            owner_.invalidateWaveformCache();
            owner_.updatePitchToolHandlesFromSelection();
            owner_.repaint();
        }
        announce(currentPropertyValueString(PropertyMode::Amplitude));
        return true;
    }

    const float stepBal = fine ? 0.01f : (coarse ? 0.20f : 0.05f);
    std::vector<float> volumes, before, after;
    volumes.reserve(selected.size());
    before.reserve(selected.size());
    after.reserve(selected.size());
    for (const auto* n : selected)
    {
        volumes.push_back(n->getVolumeDb());
        const float oldBal = n->getSibilantBalance();
        const float newBal = juce::jlimit(
            -1.0f, 1.0f, std::round((oldBal + static_cast<float>(direction) * stepBal) * 100.0f) / 100.0f);
        before.push_back(oldBal);
        after.push_back(newBal);
    }
    if (before != after)
    {
        auto action = gainedit::noteGains(
            *proj, selected, volumes, volumes, before, after,
            owner_.onAmplitudeEdited, "Change Sibilant Balance");
        action->redo();
        if (owner_.undoManager != nullptr)
            owner_.undoManager->addAction(std::move(action));
        owner_.invalidateWaveformCache();
        owner_.updatePitchToolHandlesFromSelection();
        owner_.repaint();
    }
    announce(currentPropertyValueString(PropertyMode::SibilantBalance));
    return true;
}

bool PianoRollAccessibilityController::adjustBreathGain(int direction, bool coarse, bool fine)
{
    flushPendingCommit();
    auto* proj = owner_.getProject();
    if (proj == nullptr)
        return false;

    const auto breaths = collectDrawnBreathNotes(*proj);
    auto it = std::find_if(breaths.begin(), breaths.end(),
                           [this](const breathnotes::Placement& p) { return p.key() == focusedBreathKey_; });
    if (it == breaths.end())
    {
        announce(TR("a11y.no_breath_selected"));
        return true;
    }

    const float stepDb = fine ? 0.1f : (coarse ? 3.0f : 0.5f);
    const float oldDb = breathnotes::gainDb(proj->getAudioData(), *it);
    const float newDb = juce::jlimit(
        -60.0f, 24.0f, std::round((oldDb + static_cast<float>(direction) * stepDb) * 10.0f) / 10.0f);

    if (std::abs(newDb - oldDb) > 1.0e-4f)
    {
        const int sourceFirst = static_cast<int>(std::lround(it->start - it->shift));
        const int sourceLast = static_cast<int>(std::lround(it->end - it->shift));
        gainedit::BreathChange change;
        change.sourceFirst = sourceFirst;
        change.sourceLast = sourceLast;
        change.firstSample = it->firstFrame() * HOP_SIZE;
        change.lastSample = it->lastFrame() * HOP_SIZE;
        change.before = oldDb;
        change.after = newDb;

        auto action = gainedit::breathGains(
            *proj, { change }, owner_.onAmplitudeEdited, "Change Breath Level");
        action->redo();
        if (owner_.undoManager != nullptr)
            owner_.undoManager->addAction(std::move(action));
        owner_.invalidateWaveformCache();
        owner_.repaint();
    }

    announce(MusicalSpeechFormatter::formatDecibels(newDb));
    return true;
}

bool PianoRollAccessibilityController::adjustPolyphonicProperty(PropertyMode mode,
                                                                int direction,
                                                                bool coarse,
                                                                bool fine,
                                                                bool bypassScaleSnap)
{
    auto* proj = owner_.getProject();
    if (proj == nullptr || !owner_.isPolyphonicActive())
        return false;

    auto& layer = owner_.getPolyphonicLayer();
    if (layer.getSelection().empty())
    {
        announce(TR("param.no_selection"));
        return true;
    }

    if (layer.isAssignmentMode())
    {
        announce(TR("a11y.leave_assignment_mode"));
        return true;
    }

    if (mode == PropertyMode::Pitch || mode == PropertyMode::FinePitch)
    {
        float deltaSemis = 0.0f;
        if (mode == PropertyMode::FinePitch)
        {
            const float cents = (!coarse && !fine) ? 1.0f : (coarse ? 10.0f : 1.0f);
            deltaSemis = static_cast<float>(direction) * (cents / 100.0f);
        }
        else
        {
            deltaSemis = static_cast<float>(direction * (coarse ? 12 : 1));
            if (!coarse && !bypassScaleSnap && owner_.snapToSemitoneDrag &&
                owner_.dragSnapMode == DragSnapMode::Scale)
            {
                if (const auto info = layer.getNoteInfo(getFocusedPolyNoteKey(layer, polyFocusOrderIndex_)))
                    deltaSemis = owner_.stepMidiInScale(info->midi, direction, owner_.selectedScaleMode,
                                                       owner_.selectedScaleRootNote, proj->getPitchReferenceHz()) - info->midi;
            }
        }

        if (pendingKind_ != PendingKind::PolyPitchShift ||
            pendingProject_ != proj ||
            pendingPolySelection_ != layer.getSelection())
        {
            flushPendingCommit();
            pendingKind_ = PendingKind::PolyPitchShift;
            pendingProject_ = proj;
            pendingPolySelection_ = layer.getSelection();
            pendingPolySemitoneDelta_ = 0.0f;
        }

        pendingPolySemitoneDelta_ = juce::jlimit(-24.0f, 24.0f, pendingPolySemitoneDelta_ + deltaSemis);
        layer.previewSelectionShift(pendingPolySemitoneDelta_);
        if (owner_.onPolyphonicDragAudition)
            if (const auto keys = layer.getDraggedNotes(); !keys.empty())
                owner_.onPolyphonicDragAudition(keys);
        owner_.repaint();
        scheduleCommit();
        announce(currentPropertyValueString(mode));
        return true;
    }

    if (mode == PropertyMode::Amplitude)
    {
        const float stepDb = fine ? 0.1f : (coarse ? 3.0f : 0.5f);
        if (pendingKind_ != PendingKind::PolyGain ||
            pendingProject_ != proj ||
            pendingPolySelection_ != layer.getSelection())
        {
            flushPendingCommit();
            pendingKind_ = PendingKind::PolyGain;
            pendingProject_ = proj;
            pendingPolySelection_ = layer.getSelection();
            const auto currentDb = layer.getSelectionGainDb();
            pendingPolyTargetGainDb_ = (currentDb && std::isfinite(*currentDb)) ? *currentDb : 0.0f;
        }
        pendingPolyTargetGainDb_ = juce::jlimit(
            -24.0f, 12.0f,
            std::round((pendingPolyTargetGainDb_ + static_cast<float>(direction) * stepDb) * 10.0f) / 10.0f);
        layer.previewSelectionGain(pendingPolyTargetGainDb_);
        owner_.repaint();
        scheduleCommit();
        announce(MusicalSpeechFormatter::formatDecibels(pendingPolyTargetGainDb_));
        return true;
    }

    flushPendingCommit();
    const int focusKey = getFocusedPolyNoteKey(layer, polyFocusOrderIndex_);
    double stepSec = 0.02;
    if (coarse)
    {
        stepSec = owner_.timelineDisplayMode == TimelineDisplayMode::Beats
                      ? owner_.getTimelineBeatSeconds()
                      : 0.10;
    }
    else if (!fine && owner_.shouldSnapTimeDrag({}))
    {
        if (const auto info = layer.getNoteInfo(focusKey))
        {
            const bool end = mode == PropertyMode::NoteEnd || mode == PropertyMode::NoteDuration;
            const double edge = end ? info->endSeconds : info->startSeconds;
            stepSec = direction * (owner_.snapDragTime(edge, {}) - edge);
            // Mouse stretches round to 1%: don't get stuck just short of a line.
            const double tolerance = mode == PropertyMode::NotePosition ? 0.0 : info->stretchStepSeconds * 0.5;
            if (stepSec < tolerance + 1.0e-6)
                stepSec += owner_.getTimelineGridSeconds();
        }
    }

    bool changed = false;
    if (mode == PropertyMode::NoteStart)
        changed = layer.stretchSelectionEdgeSeconds(true, static_cast<double>(direction) * stepSec);
    else if (mode == PropertyMode::NoteEnd || mode == PropertyMode::NoteDuration)
        changed = layer.stretchSelectionEdgeSeconds(false, static_cast<double>(direction) * stepSec);
    else if (mode == PropertyMode::NotePosition)
        changed = layer.shiftSelectionTimeSeconds(static_cast<double>(direction) * stepSec);

    owner_.repaint();
    juce::String msg = currentPropertyValueString(mode);
    const bool isEdgeAdjust = (mode == PropertyMode::NoteStart || mode == PropertyMode::NoteEnd);
    if (changed && owner_.onPolyphonicKeyAuditionRequested)
        owner_.onPolyphonicKeyAuditionRequested({focusKey}, true);
    if (!changed)
        msg += " " + TR("a11y.limit");
    else if (isEdgeAdjust && focusKey >= 0)
    {
        if (const auto info = layer.getNoteInfo(focusKey))
        {
            if (const auto refHint = buildReferenceEdgeHint(
                    info->startSeconds, info->endSeconds, info->midi, mode == PropertyMode::NoteStart);
                refHint.isNotEmpty())
                msg = refHint + ", " + msg;
        }
    }
    if (isEdgeAdjust)
    {
        const auto edge = (mode == PropertyMode::NoteStart) ? LastTimingEdge::Start : LastTimingEdge::End;
        if (lastTimingEdge_ != edge || lastTimingFocusId_ != focusKey)
        {
            msg = propertyName(mode) + ", " + msg;
            lastTimingEdge_ = edge;
            lastTimingFocusId_ = focusKey;
        }
    }
    else
    {
        lastTimingEdge_ = LastTimingEdge::None;
        lastTimingFocusId_ = -1;
    }
    announce(msg);
    return true;
}

bool PianoRollAccessibilityController::auditionSelectedNote()
{
    auto* proj = owner_.getProject();
    if (proj == nullptr)
        return false;

    if (isPitchDrawingModeActive() && owner_.hasUnappliedDrawing())
    {
        flushPendingCommit();
        const auto anchors = owner_.getPitchDrawingHandler()->getAnchors();
        if (!anchors.empty())
        {
            const auto& cur = anchors[static_cast<size_t>(focusedDrawingIndex(anchors))];
            for (const auto* n : getOrderedVocalNotes())
            {
                if (cur.frame >= n->getStartFrame() && cur.frame < n->getEndFrame())
                {
                    owner_.setPreviewPlaybackState(true, n->getStartFrame(), n->getEndFrame());
                    if (owner_.onPreviewRegionRequested)
                        owner_.onPreviewRegionRequested(n->getStartFrame(), n->getEndFrame());
                    announce(TR("a11y.preview_pitch")
                                 .replace("{pitch}", formatDrawingAnchorPitch(cur.midi)));
                    return true;
                }
            }
        }
    }

    if (chordNavigationMode_ && owner_.isChordLaneVisible() && owner_.chordLane != nullptr)
    {
        const auto& spans = owner_.chordLane->getChords(owner_.getChordGrid());
        if (spans.empty())
        {
            announce(TR("a11y.no_chords"));
            return true;
        }
        focusedChordIndex_ = juce::jlimit(0, static_cast<int>(spans.size()) - 1,
                                          focusedChordIndex_ < 0 ? 0 : focusedChordIndex_);
        const auto& span = spans[static_cast<size_t>(focusedChordIndex_)];
        const double startSec = std::isfinite(span.startSeconds) ? span.startSeconds : 0.0;
        const double endSec = std::isfinite(span.endSeconds) ? span.endSeconds : (startSec + 1.0);
        const int startFrame = std::max(0, secondsToFrames(static_cast<float>(startSec)));
        const int endFrame = std::max(startFrame + 1, secondsToFrames(static_cast<float>(endSec)));
        playSingleNoteAutoPreview(startFrame, endFrame);
        announce(describeChordSpan(span));
        return true;
    }

    const int refHz = proj->getPitchReferenceHz();
    if (owner_.isPolyphonicActive() && owner_.isPolyphonicAssignmentMode())
    {
        auto& layer = owner_.getPolyphonicLayer();
        auto info = layer.getNoteInfo(currentAssignmentKey());
        if (!info)
        {
            const auto ordered = layer.getOrderedNotesForNavigation();
            if (ordered.empty())
            {
                announce(TR("a11y.no_notes"));
                return true;
            }
            info = ordered.front();
            layer.select(info->isCandidate ? -1 : info->key, false);
            rememberAssignmentKey(info->key);
        }
        if (owner_.onAssignmentKeyAuditionRequested)
            if (const auto audition = layer.getAssignmentAuditionForKey(info->key))
                owner_.onAssignmentKeyAuditionRequested(*audition);
        announce(TR(info->isCandidate ? "a11y.assignment_candidate_preview" : "a11y.preview_pitch")
                     .replace("{pitch}", MusicalSpeechFormatter::formatPitchAndCents(info->midi, refHz)));
        return true;
    }

    if (owner_.isPolyphonicActive())
    {
        const auto& sel = owner_.getPolyphonicLayer().getSelection();
        if (sel.empty())
        {
            announce(TR("param.no_selection"));
            return true;
        }
        const auto& layer = owner_.getPolyphonicLayer();
        if (const auto info = layer.getNoteInfo(getFocusedPolyNoteKey(layer, polyFocusOrderIndex_)))
        {
            flushPendingCommit();
            playPolyphonicPreview(info->key, info->startSeconds, info->endSeconds);
            announce(TR("a11y.preview_pitch")
                         .replace("{pitch}",
                                  MusicalSpeechFormatter::formatPitchAndCents(info->midi, refHz)));
            return true;
        }
        return false;
    }

    const auto ordered = getOrderedVocalNotes();
    const int idx = findFocusedVocalIndex(ordered);
    if (idx < 0)
    {
        announce(TR("param.no_selection"));
        return true;
    }

    Note* note = ordered[static_cast<size_t>(idx)];
    owner_.triggerPreviewForNote(*note);
    announce(TR("a11y.preview_pitch")
                 .replace("{pitch}",
                          MusicalSpeechFormatter::formatPitchAndCents(note->getAdjustedMidiNote(), refHz)));
    return true;
}

bool PianoRollAccessibilityController::quickSnapSelectedNotes(bool valueOnly)
{
    auto* proj = owner_.getProject();
    if (proj == nullptr)
        return false;

    const int refHz = proj->getPitchReferenceHz();

    if (owner_.isPolyphonicActive())
    {
        auto& layer = owner_.getPolyphonicLayer();
        if (layer.getSelection().empty())
        {
            announce(TR("param.no_selection"));
            return true;
        }
        layer.snapSelectionPitch();
        owner_.repaint();
        const auto value = currentPropertyValueString(PropertyMode::Pitch);
        announce(valueOnly ? value : TR("a11y.snapped").replace("{pitch}", value));
        return true;
    }

    auto selected = proj->getSelectedNotes();
    if (selected.empty())
    {
        announce(TR("param.no_selection"));
        return true;
    }

    std::vector<Note*> notesToSnap;
    std::vector<float> oldMidis, oldOffsets, newMidis;
    int dirtyStart = std::numeric_limits<int>::max();
    int dirtyEnd = std::numeric_limits<int>::min();

    for (auto* note : selected)
    {
        if (!note || note->isRest())
            continue;
        const float oldMidi = note->getMidiNote();
        const float oldOffset = note->getPitchOffset();
        const float adjusted = oldMidi + oldOffset;
        const float snapped = owner_.getDoubleClickSnapTarget(*note);
        if (std::abs(snapped - adjusted) <= 0.001f)
            continue;

        notesToSnap.push_back(note);
        oldMidis.push_back(oldMidi);
        oldOffsets.push_back(oldOffset);
        newMidis.push_back(snapped);
        dirtyStart = std::min(dirtyStart, note->getStartFrame());
        dirtyEnd = std::max(dirtyEnd, note->getEndFrame());
    }

    if (!notesToSnap.empty())
    {
        if (owner_.undoManager != nullptr)
        {
            auto action = std::make_unique<MultiNoteSnapToSemitoneAction>(
                *proj, notesToSnap, oldMidis, oldOffsets, newMidis,
                [proj, dirtyStart, dirtyEnd](const std::vector<Note*>& changedNotes)
                {
                    PitchCurveProcessor::rebuildBaseFromNotes(*proj);
                    for (auto* n : changedNotes)
                        if (n)
                            n->markSynthDirty();
                    proj->markNoteEditDirtyRange(dirtyStart, dirtyEnd);
                });
            owner_.undoManager->addAction(std::move(action));
        }

        for (size_t i = 0; i < notesToSnap.size(); ++i)
        {
            notesToSnap[i]->setMidiNote(newMidis[i]);
            notesToSnap[i]->setPitchOffset(0.0f);
            notesToSnap[i]->markDirty();
            notesToSnap[i]->markSynthDirty();
        }

        PitchCurveProcessor::rebuildBaseFromNotes(*proj);
        owner_.invalidateBasePitchCache();
        proj->markNoteEditDirtyRange(dirtyStart, dirtyEnd);
        owner_.updatePitchToolHandlesFromSelection();
        if (owner_.onPitchEdited)
            owner_.onPitchEdited();
        if (owner_.onPitchEditFinished)
            owner_.onPitchEditFinished();
        owner_.repaint();
    }

    if (valueOnly)
        announce(currentPropertyValueString(activeProperty_));
    else
        announce(TR("a11y.snapped").replace(
            "{pitch}", MusicalSpeechFormatter::formatPitchAndCents(
                           selected.front()->getAdjustedMidiNote(), refHz)));
    return true;
}

bool PianoRollAccessibilityController::splitOrMergeSelectedNotes(bool merge)
{
    if (owner_.isTimingDragActive())
        return true;
    resetLastTimingEdge();
    if (owner_.hasUnappliedDrawing())
    {
        announce(TR("a11y.pitch_drawing_blocked_edit"));
        return true;
    }
    if (chordNavigationMode_ && splitOrMergeFocusedChord(merge))
        return true;
    auto* proj = owner_.getProject();
    if (owner_.isPolyphonicActive() && owner_.isPolyphonicAssignmentMode())
    {
        auto& layer = owner_.getPolyphonicLayer();
        const auto info = layer.getNoteInfo(currentAssignmentKey());
        if (!info || info->isCandidate)
        {
            announce(TR(info ? "a11y.assignment_activate_first" : "param.no_selection"));
            return true;
        }
        const auto resolved = merge ? ResolvedCursor{} : resolveEffectiveCursor();
        if (!merge && resolved.status == CursorResolution::OutsideActiveRegion)
        {
            announce(TR("a11y.cursor_outside_clip"));
            return true;
        }
        const bool done = merge ? layer.mergeAssignmentNoteWithPartner(info->key)
                                : layer.splitAssignmentNoteAt(info->key, resolved.projectSeconds);
        if (done && !layer.getSelection().empty())
            rememberAssignmentKey(*layer.getSelection().begin());
        if (merge)
            announce(TR(done ? "a11y.assignment_merged_done" : "a11y.assignment_cannot_merge"));
        else
            announce(TR(done ? "a11y.assignment_split_done" : "a11y.assignment_cannot_split"));
        return true;
    }
    if (owner_.isPolyphonicActive())
        return true;
    if (proj == nullptr || owner_.noteSplitter == nullptr)
        return false;

    auto selected = proj->getSelectedNotes();
    if (selected.empty())
    {
        announce(TR("param.no_selection"));
        return true;
    }

    const int refHz = proj->getPitchReferenceHz();

    if (merge)
    {
        if (selected.size() < 2)
        {
            announce(TR("a11y.merge_need_two"));
            return true;
        }
        std::sort(selected.begin(), selected.end(),
                  [](const Note* a, const Note* b) { return a->getStartFrame() < b->getStartFrame(); });

        if (!owner_.noteSplitter->mergeNotes(selected[0], selected[1]))
        {
            announce(TR("a11y.cannot_merge"));
            return true;
        }

        const int mergedStart = selected[0]->getStartFrame();
        proj->deselectAllNotes();
        const auto ordered = getOrderedVocalNotes();
        for (size_t i = 0; i < ordered.size(); ++i)
        {
            if (ordered[i]->getStartFrame() == mergedStart)
            {
                ordered[i]->setSelected(true);
                vocalAnchorIndex_ = static_cast<int>(i);
                vocalFocusIndex_ = static_cast<int>(i);
                owner_.updatePitchToolHandlesFromSelection();
                owner_.repaint();
                announce(TR("a11y.merged_notes_pitch")
                             .replace("{pitch}",
                                      MusicalSpeechFormatter::formatPitchAndCents(
                                          ordered[i]->getAdjustedMidiNote(), refHz)));
                return true;
            }
        }
        owner_.repaint();
        announce(TR("a11y.merged_notes"));
        return true;
    }

    const auto resolved = resolveEffectiveCursor();
    if (resolved.status == CursorResolution::OutsideActiveRegion)
    {
        announce(TR("a11y.cursor_outside_clip"));
        return true;
    }
    const double cursor = resolved.projectSeconds;
    Note* target = getSplitTarget(selected, cursor);
    const int startFrame = target->getStartFrame();
    const int endFrame = target->getEndFrame();
    if (endFrame - startFrame < 2)
    {
        announce(TR("a11y.note_too_short_split"));
        return true;
    }

    int splitFrame = secondsToFrames(static_cast<float>(cursor));
    bool usedCursor = (splitFrame > startFrame + 1 && splitFrame < endFrame - 1);
    bool usedPitchJump = false;

    if (!usedCursor)
    {
        // When the playhead is outside the note, split at the largest voiced F0 pitch
        // jump inside the note rather than blindly bisecting it.
        const auto& f0 = proj->getAudioData().f0;
        const int margin = std::max(2, (endFrame - startFrame) / 8);
        const int searchStart = std::max(startFrame + margin, 1);
        const int searchEnd = std::min(endFrame - margin, static_cast<int>(f0.size()) - 1);
        double bestJumpSemitones = 0.05;
        int bestFrame = -1;
        for (int f = searchStart; f < searchEnd; ++f)
        {
            const float prev = f0[static_cast<size_t>(f - 1)];
            const float cur = f0[static_cast<size_t>(f)];
            if (prev > 20.0f && cur > 20.0f)
            {
                const double jump = std::abs(12.0 * std::log2(static_cast<double>(cur) / static_cast<double>(prev)));
                if (jump > bestJumpSemitones)
                {
                    bestJumpSemitones = jump;
                    bestFrame = f;
                }
            }
        }
        if (bestFrame > startFrame && bestFrame < endFrame)
        {
            splitFrame = bestFrame;
            usedPitchJump = true;
        }
        else
        {
            splitFrame = startFrame + (endFrame - startFrame) / 2;
        }
    }

    const char* key = usedCursor ? "a11y.split_at_cursor"
                                 : (usedPitchJump ? "a11y.split_at_pitch_jump" : "a11y.split_note_pitch");
    return splitAndFocus(target, splitFrame, key);
}

Note* PianoRollAccessibilityController::getSplitTarget(const std::vector<Note*>& selected, double cursor) const
{
    if (selected.size() > 1)
    {
        for (auto* note : selected)
            if (cursor >= framesToSeconds(note->getStartFrame()) && cursor < framesToSeconds(note->getEndFrame()))
                return note;
        const auto ordered = getOrderedVocalNotes();
        const int focus = findFocusedVocalIndex(ordered);
        if (focus >= 0)
            return ordered[static_cast<size_t>(focus)];
    }
    return selected.front();
}

bool PianoRollAccessibilityController::splitAndFocus(Note* target, int splitFrame, const char* messageKey, int offsetMs)
{
    auto* proj = owner_.getProject();
    const int refHz = proj->getPitchReferenceHz();
    if (!owner_.noteSplitter->splitNoteAtFrame(target, splitFrame))
    {
        announce(TR("a11y.could_not_split"));
        return true;
    }

    proj->deselectAllNotes();
    const auto ordered = getOrderedVocalNotes();
    for (size_t i = 0; i < ordered.size(); ++i)
    {
        if (ordered[i]->getStartFrame() == splitFrame)
        {
            ordered[i]->setSelected(true);
            vocalAnchorIndex_ = static_cast<int>(i);
            vocalFocusIndex_ = static_cast<int>(i);
            owner_.updatePitchToolHandlesFromSelection();
            owner_.repaint();
            const auto pitchStr = MusicalSpeechFormatter::formatPitchAndCents(
                ordered[i]->getAdjustedMidiNote(), refHz);
            announce(TR(messageKey).replace("{ms}", juce::String(offsetMs)).replace("{pitch}", pitchStr));
            return true;
        }
    }

    owner_.repaint();
    announce(TR("a11y.split_note"));
    return true;
}

namespace
{
struct RefNoteEntry
{
    double startSec = 0.0;
    double endSec = 0.0;
    float midi = 0.0f;
};

struct RefTrackGroup
{
    juce::String groupKey;
    juce::String name;
    std::vector<RefNoteEntry> notes;
};

constexpr int kSyncThresholdMs = 13;
constexpr double kStartTolerance = 0.030;
constexpr double kEndTolerance = 0.050;
constexpr float kPitchTolerance = 0.35f + 1.0e-4f;

juce::String formatIntervalLabel(float diffSemitones, bool includeResidualCents = false)
{
    const int rounded = static_cast<int>(std::lround(diffSemitones));
    const int absSt = std::abs(rounded);
    if (absSt == 0)
    {
        const int cents = static_cast<int>(std::lround(diffSemitones * 100.0f));
        if (std::abs(cents) <= 2)
            return TR("a11y.ref.unison");
        const juce::String sign = cents > 0 ? "+" : "";
        return TR("a11y.ref.unison") + " (" + sign + juce::String(cents) + " " + TR("a11y.cents") + ")";
    }

    const juce::String sign = rounded > 0 ? "+" : "-";
    const char* key = nullptr;
    switch (absSt)
    {
        case 1:  key = "a11y.ref.interval_m2"; break;
        case 2:  key = "a11y.ref.interval_M2"; break;
        case 3:  key = "a11y.ref.interval_m3"; break;
        case 4:  key = "a11y.ref.interval_M3"; break;
        case 5:  key = "a11y.ref.interval_P4"; break;
        case 6:  key = "a11y.ref.interval_tritone"; break;
        case 7:  key = "a11y.ref.interval_P5"; break;
        case 8:  key = "a11y.ref.interval_m6"; break;
        case 9:  key = "a11y.ref.interval_M6"; break;
        case 10: key = "a11y.ref.interval_m7"; break;
        case 11: key = "a11y.ref.interval_M7"; break;
        case 12: key = "a11y.ref.interval_octave"; break;
        default: break;
    }
    auto label = key != nullptr ? sign + TR(key) : TR("a11y.ref.interval_semitones")
        .replace("{sign}", sign).replace("{count}", juce::String(absSt));
    if (includeResidualCents)
    {
        const int cents = static_cast<int>(std::lround((diffSemitones - rounded) * 100.0f));
        if (std::abs(cents) > 5)
            label += juce::String(cents > 0 ? " +" : " ") + juce::String(cents) + " " + TR("a11y.cents");
    }
    return label;
}

juce::String formatEdgeDeltaDetailed(int diffMs, bool isStart)
{
    if (std::abs(diffMs) <= kSyncThresholdMs)
        return TR(isStart ? "a11y.ref.start_sync" : "a11y.ref.end_sync");
    if (isStart)
        return TR(diffMs > 0 ? "a11y.ref.start_later" : "a11y.ref.start_earlier")
            .replace("{ms}", juce::String(std::abs(diffMs)));
    return TR(diffMs > 0 ? "a11y.ref.end_later" : "a11y.ref.end_earlier")
        .replace("{ms}", juce::String(std::abs(diffMs)));
}

juce::String formatEdgeDeltaShort(int diffMs)
{
    if (std::abs(diffMs) <= kSyncThresholdMs)
        return TR("a11y.ref.in_sync");
    return TR("a11y.ref.ms_short")
        .replace("{sign}", diffMs > 0 ? "+" : "-")
        .replace("{ms}", juce::String(std::abs(diffMs)));
}

void collectReferenceTracks(const PianoRollComponent& owner,
                            bool trackViewMode,
                            const MainViewRegionPreviewList& regionPreviews,
                            bool midiReferenceVisible,
                            const std::vector<MidiReference::Note>& midiReferenceNotes,
                            const MidiReference::Placement& placement,
                            int refHz,
                            std::vector<RefTrackGroup>& outGroups)
{
    outGroups.clear();

    // 1. Pinned ARA reference tracks (active only in Track View).
    if (trackViewMode && regionPreviews != nullptr)
    {
        for (const auto& region : *regionPreviews)
        {
            if (!region.pinned)
                continue;
            const juce::String trackName =
                region.name.isNotEmpty() ? region.name : TR("tooltip.reference_track");
            const juce::String groupKey =
                region.trackKey.isNotEmpty() ? region.trackKey : trackName;
            RefTrackGroup* group = nullptr;
            for (auto& existing : outGroups)
            {
                if (existing.groupKey == groupKey)
                {
                    group = &existing;
                    break;
                }
            }
            if (group == nullptr)
            {
                outGroups.push_back({groupKey, trackName, {}});
                group = &outGroups.back();
            }
            if (!region.notes.empty())
            {
                for (const auto& n : region.notes)
                {
                    const double s = owner.timelineToProject(n.startSeconds);
                    const double e = owner.timelineToProject(n.endSeconds);
                    if (e > s + 1.0e-4)
                        group->notes.push_back({s, e, n.midi});
                }
            }
            else if (region.project != nullptr)
            {
                // Restored polyphonic takes keep drawing notes in region.project while
                // region.notes stays empty until full analysis runs.
                const double shift = region.projectHostOffsetSeconds;
                if (const auto take = region.project->getPolyphonicTake();
                    take != nullptr && take->hasAnalysis())
                {
                    const auto& analysis = *take->analysis;
                    const auto& edits = region.project->getPolyphonicEdits();
                    polyphonic::forEachNoteAsEdited(
                        analysis, edits, [&](int, int i, const polyphonic::NoteEdit& edit)
                        {
                            if (edit.mute)
                                return;
                            const auto& note = analysis.notes[static_cast<size_t>(i)];
                            const auto map = polyphonic::stretchMap(analysis, i, edit);
                            const double lastOut =
                                map.cuts() ? map.end + 1.0 : map.outputFrame(note.endFrame + 1.0);
                            const double hostStart = std::max(
                                region.startSeconds,
                                analysis.frameToSeconds(note.startFrame) + edit.timeOffsetSeconds + shift);
                            const double hostEnd = std::min(
                                region.endSeconds,
                                analysis.frameToSeconds(lastOut) + edit.timeOffsetSeconds + shift);
                            const double s = owner.timelineToProject(hostStart);
                            const double e = owner.timelineToProject(hostEnd);
                            if (e > s + 1.0e-4)
                                group->notes.push_back({s, e, note.medianMidi() + edit.semitones});
                        });
                }
                else
                {
                    for (const auto& note : region.project->getNotes())
                    {
                        if (note.isRest())
                            continue;
                        const double hostStart = std::max(
                            region.startSeconds, framesToSeconds(note.getVisualStartFrame()) + shift);
                        const double hostEnd = std::min(
                            region.endSeconds, framesToSeconds(note.getVisualEndFrame()) + shift);
                        const double s = owner.timelineToProject(hostStart);
                        const double e = owner.timelineToProject(hostEnd);
                        if (e > s + 1.0e-4)
                            group->notes.push_back({s, e, note.getAdjustedMidiNote()});
                    }
                }
            }
        }
    }

    // 2. MIDI Reference (when loaded and visible).
    if (midiReferenceVisible && !midiReferenceNotes.empty() &&
        owner.getProject() != nullptr)
    {
        const float refOffset = ScaleUtils::getReferenceOffsetSemitones(refHz);
        RefTrackGroup midiGroup { "midi", TR("param.midi_ref"), {} };
        for (const auto& n : midiReferenceNotes)
        {
            const double s = std::max(placement.start, n.startSeconds + placement.origin);
            const double e = std::min(placement.end, n.endSeconds + placement.origin);
            if (e > s + 1.0e-4)
                midiGroup.notes.push_back({s, e, static_cast<float>(n.midiPitch) + refOffset});
        }
        if (!midiGroup.notes.empty())
            outGroups.push_back(std::move(midiGroup));
    }
    outGroups.erase(std::remove_if(outGroups.begin(), outGroups.end(),
        [](const auto& group) { return group.notes.empty(); }), outGroups.end());
}

double referenceOverlap(const RefNoteEntry& n, double start, double end)
{
    if (n.endSec <= n.startSec || end <= start)
        return 0.0;
    const double overlap = std::min(end, n.endSec) - std::max(start, n.startSec);
    return overlap > std::min(0.045, std::min(end - start, n.endSec - n.startSec) * 0.35) ? overlap : 0.0;
}

using ReferenceClusters = std::vector<std::vector<RefNoteEntry>>;

ReferenceClusters clusterReferenceNotes(const RefTrackGroup& group, double noteStartSec, double noteEndSec)
{
    const auto effectiveStart = [noteStartSec](const auto& n) { return std::max(noteStartSec, n.startSec); };
    std::vector<RefNoteEntry> overlapping;
    for (const auto& n : group.notes)
        if (referenceOverlap(n, noteStartSec, noteEndSec) > 0.0)
            overlapping.push_back(n);
    std::sort(overlapping.begin(), overlapping.end(), [&](const RefNoteEntry& a, const RefNoteEntry& b)
    {
        if (effectiveStart(a) != effectiveStart(b))
            return effectiveStart(a) < effectiveStart(b);
        return a.midi < b.midi;
    });

    // Treat onsets within 35 ms of the first onset as a chord.
    ReferenceClusters clusters;
    for (const auto& n : overlapping)
    {
        if (clusters.empty() || effectiveStart(n) - effectiveStart(clusters.back().front()) > 0.035)
            clusters.push_back({n});
        else
            clusters.back().push_back(n);
    }
    if (clusters.size() < 2)
        return clusters;

    const double duration = noteEndSec - noteStartSec;
    const double minOverlap = duration * 0.20;
    const RefNoteEntry* dominant = nullptr;
    int substantial = 0;
    bool firstClusterMatches = false;
    bool onlyTailBleed = true;
    const auto firstClusterSize = clusters.front().size();
    for (size_t i = 0; i < overlapping.size(); ++i)
    {
        const auto& n = overlapping[i];
        const bool matches = std::abs(n.startSec - noteStartSec) <= kStartTolerance &&
                             std::abs(n.endSec - noteEndSec) <= kEndTolerance;
        const double overlap = referenceOverlap(n, noteStartSec, noteEndSec);
        if (i < firstClusterSize)
            firstClusterMatches |= matches;
        else if (matches || overlap >= minOverlap)
            onlyTailBleed = false;
        if (overlap >= minOverlap)
            ++substantial;
        if (overlap >= duration * 0.75)
            dominant = &n;
    }

    // Merge sustained voices without extending coverage beyond the active note.
    ReferenceClusters sequential;
    double prevEnd = 0.0;
    for (auto& cluster : clusters)
    {
        const double start = effectiveStart(cluster.front());
        double curEnd = start;
        for (const auto& n : cluster)
            curEnd = std::max(curEnd, std::min(noteEndSec, n.endSec));
        if (sequential.empty() || prevEnd <= start + 0.050 ||
            std::min(prevEnd, curEnd) - start < (curEnd - start) * 0.5)
        {
            sequential.push_back(std::move(cluster));
            prevEnd = curEnd;
        }
        else
        {
            sequential.back().insert(sequential.back().end(), cluster.begin(), cluster.end());
            prevEnd = std::max(prevEnd, curEnd);
        }
    }
    if (firstClusterSize > 1 && firstClusterMatches && onlyTailBleed)
    {
        sequential.front().erase(sequential.front().begin() + firstClusterSize, sequential.front().end());
        sequential.resize(1);
        return sequential;
    }
    if (dominant != nullptr && substantial == 1)
        return {{*dominant}};
    return sequential;
}

int nearestReferenceFrame(double seconds)
{
    return static_cast<int>(std::lround(seconds * SAMPLE_RATE / HOP_SIZE));
}

int findReferenceSplitFrame(const ReferenceClusters& clusters, int startFrame, int endFrame)
{
    for (size_t i = 1; i < clusters.size(); ++i)
    {
        const int frame = nearestReferenceFrame(clusters[i].front().startSec);
        if (frame >= startFrame + 3 && frame <= endFrame - 3)
            return frame;
    }
    return -1;
}

int splitOffsetMs(int frame, double noteStartSec)
{
    return static_cast<int>(std::lround((framesToSeconds(frame) - noteStartSec) * 1000.0));
}

enum class ReferenceReport { brief, detailed, mismatch };

juce::String formatReferenceReport(const std::vector<RefTrackGroup>& groups, double noteStartSec,
                                   double noteEndSec, float noteMidi, int refHz, ReferenceReport report)
{
    const bool brief = report == ReferenceReport::brief;
    const bool mismatch = report == ReferenceReport::mismatch;
    juce::StringArray parts;
    juce::String firstOverlapMismatch;
    juce::String firstSilenceMismatch;
    for (const auto& group : groups)
    {
        const auto clusters = clusterReferenceNotes(group, noteStartSec, noteEndSec);
        juce::String info;
        bool isSilence = false;
        if (clusters.empty())
        {
            if (brief)
                continue;
            isSilence = true;
            // Search for the nearest reference note within 150 ms to catch early/late entries.
            const RefNoteEntry* nearest = nullptr;
            double bestDist = 0.15;
            bool isLater = false;
            for (const auto& n : group.notes)
            {
                if (n.startSec >= noteEndSec && (n.startSec - noteEndSec) < bestDist)
                {
                    bestDist = n.startSec - noteEndSec;
                    nearest = &n;
                    isLater = true;
                }
                else if (n.endSec <= noteStartSec && (noteStartSec - n.endSec) < bestDist)
                {
                    bestDist = noteStartSec - n.endSec;
                    nearest = &n;
                    isLater = false;
                }
            }
            info = TR("a11y.ref.silence");
            if (nearest != nullptr)
            {
                const int ms = static_cast<int>(std::lround(bestDist * 1000.0));
                info += ", " + TR(isLater ? "a11y.ref.nearest_later" : "a11y.ref.nearest_earlier")
                                   .replace("{note}", MusicalSpeechFormatter::splitMidiToNoteAndCents(nearest->midi, refHz).noteName)
                                   .replace("{ms}", juce::String(ms));
            }
        }
        else if (clusters.size() == 1 && (mismatch || clusters[0].size() == 1))
        {
            // Check both timing and pitch against the nearest chord tone.
            const auto& ref = *std::min_element(clusters[0].begin(), clusters[0].end(),
                [noteMidi](const auto& a, const auto& b)
                {
                    return std::abs(noteMidi - a.midi) < std::abs(noteMidi - b.midi);
                });
            const juce::String refPitch = MusicalSpeechFormatter::splitMidiToNoteAndCents(ref.midi, refHz).noteName;
            const juce::String interval = formatIntervalLabel(noteMidi - ref.midi, !brief);
            const double startDiffSec = noteStartSec - ref.startSec;
            const double endDiffSec = noteEndSec - ref.endSec;
            const int startDiffMs = static_cast<int>(std::lround(startDiffSec * 1000.0));
            const int endDiffMs = static_cast<int>(std::lround(endDiffSec * 1000.0));

            if (mismatch)
            {
                juce::StringArray differences;
                if (std::abs(noteMidi - ref.midi) > kPitchTolerance)
                {
                    const auto target = groups.size() == 1 ? TR("a11y.ref_target").replace("{note}", refPitch) : refPitch;
                    differences.add(target + ", " + interval);
                }
                if (std::abs(startDiffSec) > kStartTolerance)
                    differences.add(formatEdgeDeltaDetailed(startDiffMs, true));
                if (std::abs(endDiffSec) > kEndTolerance)
                    differences.add(formatEdgeDeltaDetailed(endDiffMs, false));
                if (differences.isEmpty())
                    return {}; // Matched this active reference track cleanly.
                info = differences.joinIntoString(", ");
            }
            else if (brief)
            {
                info = refPitch + " " + interval + ", " + formatEdgeDeltaShort(startDiffMs);
            }
            else
            {
                info = refPitch + ", " + interval + ", " + formatEdgeDeltaDetailed(startDiffMs, true)
                       + ", " + formatEdgeDeltaDetailed(endDiffMs, false);
            }
        }
        else if (clusters.size() == 1 && clusters[0].size() > 1)
        {
            // Case 4: polyphonic reference chord.
            auto chord = clusters[0];
            std::sort(chord.begin(), chord.end(),
                      [](const RefNoteEntry& a, const RefNoteEntry& b) { return a.midi < b.midi; });
            juce::StringArray names;
            const RefNoteEntry* nearest = &chord[0];
            float bestDiff = std::abs(noteMidi - chord[0].midi);
            for (const auto& n : chord)
            {
                if (names.size() < 5)
                    names.add(MusicalSpeechFormatter::splitMidiToNoteAndCents(n.midi, refHz).noteName);
                const float d = std::abs(noteMidi - n.midi);
                if (d < bestDiff)
                {
                    bestDiff = d;
                    nearest = &n;
                }
            }
            const juce::String chordStr = names.joinIntoString(", ");
            const juce::String nearestName = MusicalSpeechFormatter::splitMidiToNoteAndCents(nearest->midi, refHz).noteName;
            if (bestDiff <= kPitchTolerance)
                info = TR("a11y.ref.chord_match")
                           .replace("{notes}", chordStr)
                           .replace("{note}", nearestName);
            else
                info = TR("a11y.ref.chord_nearest")
                           .replace("{notes}", chordStr)
                           .replace("{note}", nearestName)
                           .replace("{interval}", formatIntervalLabel(noteMidi - nearest->midi, !brief));
            if (report == ReferenceReport::detailed)
            {
                const int startDiffMs = static_cast<int>(std::lround((noteStartSec - nearest->startSec) * 1000.0));
                const int endDiffMs = static_cast<int>(std::lround((noteEndSec - nearest->endSec) * 1000.0));
                info += ", " + formatEdgeDeltaDetailed(startDiffMs, true)
                      + ", " + formatEdgeDeltaDetailed(endDiffMs, false);
            }
        }
        else
        {
            // Case 2: one selected note spans 2+ consecutive reference syllables.
            juce::StringArray noteNames;
            for (const auto& c : clusters)
            {
                if (noteNames.size() < 5)
                    noteNames.add(MusicalSpeechFormatter::splitMidiToNoteAndCents(c.front().midi, refHz).noteName);
            }
            const int splitFrame = findReferenceSplitFrame(clusters, nearestReferenceFrame(noteStartSec),
                                                            nearestReferenceFrame(noteEndSec));
            if (brief || splitFrame < 0)
            {
                info = TR("a11y.ref.multi_notes_brief")
                           .replace("{count}", juce::String(clusters.size()))
                           .replace("{notes}", noteNames.joinIntoString(", "));
            }
            else
            {
                info = TR("a11y.ref.multi_notes")
                           .replace("{count}", juce::String(clusters.size()))
                           .replace("{notes}", noteNames.joinIntoString(", "))
                           .replace("{ms}", juce::String(splitOffsetMs(splitFrame, noteStartSec)));
            }
            if (report == ReferenceReport::detailed)
            {
                const int startDiffMs = static_cast<int>(
                    std::lround((noteStartSec - clusters.front().front().startSec) * 1000.0));
                double lastEndSec = clusters.back().front().endSec;
                for (const auto& n : clusters.back())
                    lastEndSec = std::max(lastEndSec, n.endSec);
                const int endDiffMs = static_cast<int>(
                    std::lround((noteEndSec - lastEndSec) * 1000.0));
                info += ", " + formatEdgeDeltaDetailed(startDiffMs, true) +
                        ", " + formatEdgeDeltaDetailed(endDiffMs, false);
            }
        }

        if (!mismatch || groups.size() > 1)
            info = TR("a11y.ref.prefix").replace("{name}", group.name).replace("{info}", info);
        if (mismatch)
        {
            if (isSilence)
            {
                if (firstSilenceMismatch.isEmpty())
                    firstSilenceMismatch = info;
            }
            else if (firstOverlapMismatch.isEmpty())
            {
                firstOverlapMismatch = info;
            }
            continue;
        }
        parts.add(info);
    }

    if (mismatch)
        return firstOverlapMismatch.isNotEmpty() ? firstOverlapMismatch : firstSilenceMismatch;

    return parts.joinIntoString("; ");
}
} // namespace

juce::String PianoRollAccessibilityController::buildReferenceSummary(double noteStartSec,
                                                                     double noteEndSec,
                                                                     float noteMidi,
                                                                     int refHz,
                                                                     bool brief) const
{
    std::vector<RefTrackGroup> groups;
    const auto placement = owner_.getProject() != nullptr
                               ? owner_.getMidiReferencePlacement()
                               : MidiReference::Placement{};
    collectReferenceTracks(owner_, owner_.trackViewMode, owner_.regionPreviews,
                           owner_.midiReferenceVisible, owner_.midiReferenceNotes,
                           placement, refHz, groups);
    return formatReferenceReport(groups, noteStartSec, noteEndSec, noteMidi, refHz,
                                 brief ? ReferenceReport::brief : ReferenceReport::detailed);
}

bool PianoRollAccessibilityController::navigateReferenceMismatch(int direction)
{
    resetLastTimingEdge();
    flushPendingCommit();
    breathNavigationMode_ = false;
    focusedBreathKey_ = -1;
    chordNavigationMode_ = false;
    focusedChordIndex_ = -1;
    auto* proj = owner_.getProject();
    if (proj == nullptr)
    {
        announce(TR("a11y.no_audio"));
        return true;
    }

    const int refHz = proj->getPitchReferenceHz();
    std::vector<RefTrackGroup> groups;
    collectReferenceTracks(owner_, owner_.trackViewMode, owner_.regionPreviews,
                           owner_.midiReferenceVisible, owner_.midiReferenceNotes,
                           owner_.getMidiReferencePlacement(), refHz, groups);
    if (groups.empty())
    {
        announce(TR(owner_.trackViewMode ? "a11y.ref.none" : "a11y.ref.need_track_view"));
        return true;
    }

    const int step = direction >= 0 ? 1 : -1;
    const double cursor = owner_.getCursorTime();
    auto search = [&](int total, int focus, auto noteAt, auto selectNote)
    {
        if (total == 0)
        {
            announce(TR("a11y.no_notes"));
            return;
        }
        const bool hasFocus = focus >= 0 && focus < total;
        int idx = hasFocus ? focus + step : (step > 0 ? 0 : total - 1);
        bool wrapped = false;
        if (!hasFocus)
        {
            bool foundStart = false;
            for (int i = idx; i >= 0 && i < total; i += step)
            {
                if ((noteAt(i).startSec - cursor) * step >= -1.0e-3)
                {
                    idx = i;
                    foundStart = true;
                    break;
                }
            }
            if (!foundStart)
                wrapped = true;
        }
        // Check all total notes so that if the currently focused note is the only
        // remaining mismatch, we wrap back to it instead of falsely reporting all matched.
        for (int checked = 0; checked < total; ++checked, idx += step)
        {
            if (idx >= total || idx < 0)
            {
                idx = step > 0 ? 0 : total - 1;
                wrapped = true;
            }
            const auto note = noteAt(idx);
            if (note.muted)
                continue;
            const auto reason = formatReferenceReport(groups, note.startSec, note.endSec, note.midi,
                                                       refHz, ReferenceReport::mismatch);
            if (reason.isEmpty())
                continue;
            selectNote(idx);
            juce::String msg;
            if (wrapped)
                msg = TR(step > 0 ? "a11y.wrapped_from_start" : "a11y.wrapped_from_end") + ": ";
            msg += TR("a11y.note_of").replace("{index}", juce::String(idx + 1))
                                     .replace("{total}", juce::String(total));
            announce(msg + ", " + MusicalSpeechFormatter::formatPitchAndCents(note.midi, refHz) + ", " + reason);
            return;
        }
        announce(TR("a11y.ref.no_mismatches"));
    };

    struct Candidate { double startSec, endSec; float midi; bool muted; };
    if (owner_.isPolyphonicActive())
    {
        auto& layer = owner_.getPolyphonicLayer();
        const auto ordered = layer.getOrderedNotesForNavigation();
        const auto& sel = layer.getSelection();
        int curIdx = -1;
        if (polyFocusOrderIndex_ >= 0 && polyFocusOrderIndex_ < static_cast<int>(ordered.size()) &&
            sel.count(ordered[static_cast<size_t>(polyFocusOrderIndex_)].key) != 0)
        {
            curIdx = polyFocusOrderIndex_;
        }
        else
        {
            for (int i = 0; i < static_cast<int>(ordered.size()); ++i)
            {
                if (sel.count(ordered[static_cast<size_t>(i)].key) != 0)
                {
                    curIdx = i;
                    break;
                }
            }
        }
        search(static_cast<int>(ordered.size()), curIdx, [&](int i)
        {
            const auto& n = ordered[static_cast<size_t>(i)];
            return Candidate{n.startSeconds, n.endSeconds, n.midi, n.muted};
        }, [&](int i)
        {
            const auto& n = ordered[static_cast<size_t>(i)];
            polyAnchorOrderIndex_ = polyFocusOrderIndex_ = i;
            layer.select(n.key, false);
            ensureNoteVisibleInViewport(n.startSeconds, n.endSeconds, n.midi);
            owner_.repaint();
            if (autoPreviewOnNavigate_)
                playPolyphonicPreview(n.key, n.startSeconds, n.endSeconds);
        });
    }
    else
    {
        const auto ordered = getOrderedVocalNotes();
        search(static_cast<int>(ordered.size()), findFocusedVocalIndex(ordered), [&](int i)
        {
            const auto* n = ordered[static_cast<size_t>(i)];
            return Candidate{framesToSeconds(n->getStartFrame()), framesToSeconds(n->getEndFrame()),
                             n->getAdjustedMidiNote(), skipVocalFragment(*n, proj->getAudioData())};
        }, [&](int i)
        {
            auto* n = ordered[static_cast<size_t>(i)];
            proj->deselectAllNotes();
            vocalAnchorIndex_ = vocalFocusIndex_ = i;
            n->setSelected(true);
            ensureNoteVisibleInViewport(framesToSeconds(n->getStartFrame()), framesToSeconds(n->getEndFrame()),
                                        n->getAdjustedMidiNote());
            owner_.updatePitchToolHandlesFromSelection();
            owner_.updatePreviewButtonBounds();
            if (owner_.onNoteSelected)
                owner_.onNoteSelected(n);
            owner_.repaint();
            if (autoPreviewOnNavigate_)
                playSingleNoteAutoPreview(n->getStartFrame(), n->getEndFrame());
        });
    }
    return true;
}

bool PianoRollAccessibilityController::splitSelectedNoteAtReferenceBoundary()
{
    if (owner_.isTimingDragActive())
        return true;
    if (owner_.hasUnappliedDrawing())
    {
        announce(TR("a11y.pitch_drawing_blocked_edit"));
        return true;
    }
    flushPendingCommit();
    breathNavigationMode_ = false;
    focusedBreathKey_ = -1;
    chordNavigationMode_ = false;
    focusedChordIndex_ = -1;
    auto* proj = owner_.getProject();
    if (proj == nullptr)
    {
        announce(TR("a11y.no_audio"));
        return true;
    }
    if (owner_.isPolyphonicActive())
    {
        announce(TR("a11y.ref.split_vocal_only"));
        return true;
    }
    if (owner_.noteSplitter == nullptr)
    {
        announce(TR("a11y.could_not_split"));
        return true;
    }
    const auto selected = proj->getSelectedNotes();
    if (selected.empty())
    {
        announce(TR("param.no_selection"));
        return true;
    }
    // Split by reference syllable ignores playhead position, so always target the
    // focused note rather than whatever selected note happens to sit under the cursor.
    Note* target = selected.front();
    if (selected.size() > 1)
    {
        const auto ordered = getOrderedVocalNotes();
        const int focus = findFocusedVocalIndex(ordered);
        if (focus >= 0)
            target = ordered[static_cast<size_t>(focus)];
    }
    const int startFrame = target->getStartFrame();
    const int endFrame = target->getEndFrame();
    if (endFrame - startFrame < 2)
    {
        announce(TR("a11y.note_too_short_split"));
        return true;
    }
    std::vector<RefTrackGroup> groups;
    collectReferenceTracks(owner_, owner_.trackViewMode, owner_.regionPreviews,
                           owner_.midiReferenceVisible, owner_.midiReferenceNotes,
                           owner_.getMidiReferencePlacement(), proj->getPitchReferenceHz(), groups);
    if (groups.empty())
    {
        announce(TR(owner_.trackViewMode ? "a11y.ref.none" : "a11y.ref.need_track_view"));
        return true;
    }
    const double noteStartSec = framesToSeconds(startFrame);
    for (const auto& group : groups)
    {
        const auto clusters = clusterReferenceNotes(group, noteStartSec, framesToSeconds(endFrame));
        const int splitFrame = findReferenceSplitFrame(clusters, startFrame, endFrame);
        if (splitFrame >= 0)
            return splitAndFocus(target, splitFrame, "a11y.split_at_reference", splitOffsetMs(splitFrame, noteStartSec));
    }
    announce(TR("a11y.ref.no_split_boundary"));
    return true;
}

juce::String PianoRollAccessibilityController::buildReferenceEdgeHint(double noteStartSec,
                                                                      double noteEndSec,
                                                                      float noteMidi,
                                                                      bool isStartEdge) const
{
    auto* proj = owner_.getProject();
    if (proj == nullptr)
        return {};
    std::vector<RefTrackGroup> groups;
    const auto placement = owner_.getMidiReferencePlacement();
    collectReferenceTracks(owner_, owner_.trackViewMode, owner_.regionPreviews,
                           owner_.midiReferenceVisible, owner_.midiReferenceNotes,
                           placement, proj->getPitchReferenceHz(), groups);
    if (groups.empty())
        return {};

    const RefNoteEntry* best = nullptr;
    const double minOverlap = (noteEndSec - noteStartSec) * 0.5;
    for (const auto& group : groups)
    {
        double bestOverlap = 0.0;
        float bestPitchDiff = 0.0f;
        for (const auto& n : group.notes)
        {
            const double overlap = referenceOverlap(n, noteStartSec, noteEndSec);
            if (overlap <= 0.0)
                continue;
            const float pitchDiff = std::abs(noteMidi - n.midi);
            const bool pitchEligible = overlap >= minOverlap;
            const bool bestPitchEligible = bestOverlap >= minOverlap;
            if (best == nullptr || (pitchEligible != bestPitchEligible ? pitchEligible :
                pitchEligible && pitchDiff != bestPitchDiff ? pitchDiff < bestPitchDiff : overlap > bestOverlap))
            {
                bestOverlap = overlap;
                bestPitchDiff = pitchDiff;
                best = &n;
            }
        }
        if (best != nullptr)
            break;
    }
    if (best == nullptr)
        return {};
    const double delta = isStartEdge ? noteStartSec - best->startSec : noteEndSec - best->endSec;
    return formatEdgeDeltaShort(static_cast<int>(std::lround(delta * 1000.0)));
}

bool PianoRollAccessibilityController::speakReferenceComparison() const
{
    auto* proj = owner_.getProject();
    if (proj == nullptr)
    {
        announce(TR("a11y.no_audio"));
        return true;
    }

    const int refHz = proj->getPitchReferenceHz();
    double startSec = 0.0;
    double endSec = 0.0;
    float midi = 60.0f;

    if (owner_.isPolyphonicActive())
    {
        const auto& layer = owner_.getPolyphonicLayer();
        const auto& sel = layer.getSelection();
        if (sel.empty())
        {
            announce(TR("param.no_selection"));
            return true;
        }
        const auto info = layer.getNoteInfo(getFocusedPolyNoteKey(layer, polyFocusOrderIndex_));
        if (!info)
        {
            announce(TR("param.no_selection"));
            return true;
        }
        startSec = info->startSeconds;
        endSec = info->endSeconds;
        midi = info->midi;
    }
    else
    {
        const auto ordered = getOrderedVocalNotes();
        const int idx = findFocusedVocalIndex(ordered);
        if (idx < 0 || ordered.empty())
        {
            announce(TR("param.no_selection"));
            return true;
        }
        const Note* note = ordered[static_cast<size_t>(idx)];
        startSec = framesToSeconds(note->getStartFrame());
        endSec = framesToSeconds(note->getEndFrame());
        midi = note->getAdjustedMidiNote();
    }

    const auto summary = buildReferenceSummary(startSec, endSec, midi, refHz, /*brief=*/false);
    if (summary.isNotEmpty())
    {
        announce(summary);
        return true;
    }

    // In Clip View reference track previews are cleared to nullptr; prompt to enable Track View.
    if (!owner_.trackViewMode)
    {
        announce(TR("a11y.ref.need_track_view"));
        return true;
    }
    announce(TR("a11y.ref.none"));
    return true;
}

bool PianoRollAccessibilityController::resetSelectedNotes(bool restoreAll)
{
    if (owner_.hasUnappliedDrawing())
    {
        announce(TR("a11y.pitch_drawing_blocked_edit"));
        return true;
    }
    auto* proj = owner_.getProject();
    if (proj == nullptr)
        return false;

    if (breathNavigationMode_ && focusedBreathKey_ >= 0 && !owner_.isPolyphonicActive())
    {
        owner_.resetBreathLevel(focusedBreathKey_);
        announce(TR("a11y.reset_breath_level"));
        return true;
    }

    if (owner_.isPolyphonicActive())
    {
        auto& layer = owner_.getPolyphonicLayer();
        if (layer.getSelection().empty())
        {
            announce(TR("param.no_selection"));
            return true;
        }
        if (restoreAll)
        {
            layer.restoreSelection();
            owner_.repaint();
            announce(TR("a11y.restored_all"));
            return true;
        }
        if (activeProperty_ == PropertyMode::Amplitude)
            layer.restoreSelection(PolyphonicNoteLayer::RestoreAspect::amplitude);
        else if (activeProperty_ == PropertyMode::NoteStart ||
                 activeProperty_ == PropertyMode::NoteEnd ||
                 activeProperty_ == PropertyMode::NoteDuration ||
                 activeProperty_ == PropertyMode::NotePosition)
            layer.restoreSelection(PolyphonicNoteLayer::RestoreAspect::timing);
        else
            layer.restoreSelection(PolyphonicNoteLayer::RestoreAspect::pitch);
        owner_.repaint();
        announce(TR("a11y.restored_property")
                     .replace("{property}", propertyName(activeProperty_))
                     .replace("{value}", currentPropertyValueString(activeProperty_)));
        return true;
    }

    auto selected = proj->getSelectedNotes();
    if (selected.empty())
    {
        announce(TR("param.no_selection"));
        return true;
    }

    Note* primary = selected.front();
    if (restoreAll)
    {
        owner_.resetNoteEdits(*primary, PianoRollComponent::NoteRestoreMode::All);
        announce(TR("a11y.restored_all_pitch")
                     .replace("{pitch}", currentPropertyValueString(PropertyMode::Pitch)));
        return true;
    }

    switch (activeProperty_)
    {
        case PropertyMode::NoteStart:
        case PropertyMode::NoteEnd:
        case PropertyMode::NoteDuration:
        case PropertyMode::NotePosition:
            owner_.resetNoteTiming(*primary);
            announce(TR("a11y.restored_timing")
                         .replace("{value}", currentPropertyValueString(activeProperty_)));
            return true;

        case PropertyMode::Formant:
            owner_.resetNoteEdits(*primary, PianoRollComponent::NoteRestoreMode::Formant);
            announce(TR("a11y.restored_formant"));
            return true;

        case PropertyMode::Amplitude:
        case PropertyMode::SibilantBalance:
            owner_.resetNoteEdits(*primary, PianoRollComponent::NoteRestoreMode::Amplitude);
            announce(TR("a11y.restored_amplitude"));
            return true;

        default:
            owner_.resetNoteEdits(*primary, PianoRollComponent::NoteRestoreMode::Pitch);
            announce(TR("a11y.restored_pitch")
                         .replace("{pitch}", currentPropertyValueString(PropertyMode::Pitch)));
            return true;
    }
}

bool PianoRollAccessibilityController::openRestoreContextMenu()
{
    if (owner_.hasUnappliedDrawing())
    {
        announce(TR("a11y.pitch_drawing_blocked_edit"));
        return true;
    }
    auto* proj = owner_.getProject();
    if (chordNavigationMode_)
    {
        if (!canEditChords())
            return announceChordEditRefusal();
        if (!owner_.chordLane->isSegmentedByUser())
        {
            announce(TR("a11y.chord_already_detected"));
            return true;
        }

        const auto& spans = owner_.chordLane->getChords(owner_.getChordGrid());
        const auto anchor = spans.empty() ? getEffectiveCursorProjectSeconds()
            : spans[static_cast<size_t>(juce::jlimit(0, static_cast<int>(spans.size()) - 1,
                                                    focusedChordIndex_))].startSeconds;
        juce::Component::SafePointer<PianoRollComponent> safeOwner(&owner_);
        owner_.showChordLaneMenu([safeOwner, proj, anchor] {
            if (safeOwner != nullptr && safeOwner->getProject() == proj)
                if (auto* controller = safeOwner->getAccessibilityController();
                    controller != nullptr && controller->chordNavigationMode_)
                    controller->focusedChordIndex_ = controller->findChordIndexAtTime(anchor);
        });
        return true;
    }

    if (proj == nullptr)
        return false;

    if (owner_.isPolyphonicActive())
    {
        const auto& sel = owner_.getPolyphonicLayer().getSelection();
        if (sel.empty())
        {
            announce(TR("param.no_selection"));
            return true;
        }
        const auto& layer = owner_.getPolyphonicLayer();
        if (const auto info = layer.getNoteInfo(getFocusedPolyNoteKey(layer, polyFocusOrderIndex_)))
        {
            owner_.showPolyphonicMenu(owner_.timeToX(info->startSeconds),
                                      owner_.midiToY(info->midi));
            return true;
        }
        return false;
    }

    auto selected = proj->getSelectedNotes();
    if (selected.empty())
    {
        announce(TR("param.no_selection"));
        return true;
    }

    if (!owner_.hasResettableEdits(*selected.front()))
    {
        announce(TR("a11y.no_edits_to_restore"));
        return true;
    }

    owner_.showResetMenu(*selected.front());
    return true;
}

void PianoRollAccessibilityController::speakSelectedPitchAndCents() const
{
    auto* proj = owner_.getProject();
    if (proj == nullptr)
    {
        announce(TR("a11y.no_audio"));
        return;
    }

    const int refHz = proj->getPitchReferenceHz();

    if (breathNavigationMode_ && focusedBreathKey_ >= 0 && !owner_.isPolyphonicActive())
    {
        announce(TR("a11y.breath_gain")
                     .replace("{gain}",
                              MusicalSpeechFormatter::formatDecibels(
                                  breathGainDbByKey(*proj, focusedBreathKey_))));
        return;
    }

    if (owner_.isPolyphonicActive())
    {
        const auto& sel = owner_.getPolyphonicLayer().getSelection();
        if (sel.empty())
        {
            announce(TR("param.no_selection"));
            return;
        }
        const auto& layer = owner_.getPolyphonicLayer();
        if (const auto info = layer.getNoteInfo(getFocusedPolyNoteKey(layer, polyFocusOrderIndex_)))
        {
            juce::String msg = MusicalSpeechFormatter::formatPitchAndCents(info->midi, refHz);
            if (sel.size() > 1)
                msg = TR("a11y.notes_prefix")
                          .replace("{count}", juce::String(sel.size()))
                          .replace("{info}", msg);
            announce(msg);
            return;
        }
        announce(TR("param.no_selection"));
        return;
    }

    const auto ordered = getOrderedVocalNotes();
    const int idx = findFocusedVocalIndex(ordered);
    if (idx < 0)
    {
        announce(TR("param.no_selection"));
        return;
    }

    const Note* note = ordered[static_cast<size_t>(idx)];
    juce::String msg = MusicalSpeechFormatter::formatPitchAndCents(note->getAdjustedMidiNote(), refHz);
    const auto selected = proj->getSelectedNotes();
    if (selected.size() > 1)
        msg = TR("a11y.notes_prefix")
                  .replace("{count}", juce::String(selected.size()))
                  .replace("{info}", msg);
    announce(msg);
}

void PianoRollAccessibilityController::speakFullNoteInspector() const
{
    auto* proj = owner_.getProject();
    if (proj == nullptr)
    {
        announce(TR("a11y.no_audio"));
        return;
    }

    const int refHz = proj->getPitchReferenceHz();

    if (owner_.isPolyphonicActive())
    {
        const auto& layer = owner_.getPolyphonicLayer();
        const auto ordered = layer.getOrderedNotesForNavigation();
        const auto& sel = layer.getSelection();
        if (sel.empty() || ordered.empty())
        {
            announce(TR("a11y.poly_take_none_selected")
                         .replace("{count}", juce::String(ordered.size())));
            return;
        }

        const int key = getFocusedPolyNoteKey(layer, polyFocusOrderIndex_, ordered);
        const auto it = std::find_if(ordered.begin(), ordered.end(),
                                     [key](const auto& note) { return note.key == key; });
        if (it == ordered.end())
        {
            announce(TR("param.no_selection"));
            return;
        }
        const int orderIdx = static_cast<int>(it - ordered.begin());
        const auto& info = *it;
        juce::String msg = TR("a11y.note_of")
                               .replace("{index}", juce::String(orderIdx + 1))
                               .replace("{total}", juce::String(ordered.size())) +
                           ", " + MusicalSpeechFormatter::formatPitchAndCents(info.midi, refHz) +
                           ", " + TR("a11y.inspector_original")
                                      .replace("{pitch}", MusicalSpeechFormatter::formatPitchAndCents(info.originalMidi, refHz)) +
                           ", " + formatProjectSeconds(info.startSeconds) +
                           ", " + TR("a11y.inspector_duration")
                                      .replace("{duration}", MusicalSpeechFormatter::formatDuration(info.endSeconds - info.startSeconds)) +
                           ", " + TR("a11y.inspector_level")
                                      .replace("{level}", MusicalSpeechFormatter::formatDecibels(info.gainDb));
        if (info.muted)
            msg += ", " + TR("a11y.muted");
        if (const auto refBrief = buildReferenceSummary(info.startSeconds, info.endSeconds, info.midi, refHz, true);
            refBrief.isNotEmpty())
            msg += ", " + refBrief;
        announce(msg);
        return;
    }

    const auto ordered = getOrderedVocalNotes();
    const int idx = findFocusedVocalIndex(ordered);
    if (idx < 0 || ordered.empty())
    {
        announce(TR("a11y.vocal_take_none_selected")
                     .replace("{count}", juce::String(ordered.size())));
        return;
    }

    const Note* note = ordered[static_cast<size_t>(idx)];
    const double startSec = framesToSeconds(note->getStartFrame());
    const double endSec = framesToSeconds(note->getEndFrame());

    juce::String msg = TR("a11y.note_of")
                           .replace("{index}", juce::String(idx + 1))
                           .replace("{total}", juce::String(ordered.size())) +
                       ", " + MusicalSpeechFormatter::formatPitchAndCents(note->getAdjustedMidiNote(), refHz) +
                       ", " + TR("a11y.inspector_detected")
                                  .replace("{pitch}", MusicalSpeechFormatter::formatPitchAndCents(note->getOriginalMidiNote(), refHz)) +
                       ", " + formatProjectSeconds(startSec) +
                       ", " + TR("a11y.inspector_duration")
                                  .replace("{duration}", MusicalSpeechFormatter::formatDuration(endSec - startSec));
    if (note->hasLyric())
        msg += ", " + TR("a11y.inspector_lyric").replace("{lyric}", note->getLyric());
    if (std::abs(note->getFormantShift()) > 0.01f)
        msg += ", " + TR("a11y.inspector_formant")
                          .replace("{value}", MusicalSpeechFormatter::formatSemitones(note->getFormantShift(), 1));
    if (std::abs(note->getVolumeDb()) > 0.01f)
        msg += ", " + TR("a11y.inspector_gain")
                          .replace("{value}", MusicalSpeechFormatter::formatDecibels(note->getVolumeDb()));
    if (std::abs(note->getPitchDrift() - 1.0f) > 0.01f)
        msg += ", " + TR("a11y.inspector_drift")
                          .replace("{value}", MusicalSpeechFormatter::formatPercent(note->getPitchDrift()));
    if (std::abs(note->getVibrato() - 1.0f) > 0.01f)
        msg += ", " + TR("a11y.inspector_modulation")
                          .replace("{value}", MusicalSpeechFormatter::formatPercent(note->getVibrato()));
    if (std::abs(note->getSibilantBalance()) > 0.01f)
        msg += ", " + TR("a11y.inspector_sibilant")
                          .replace("{value}", MusicalSpeechFormatter::formatPercent(note->getSibilantBalance(), true));
    if (const auto refBrief = buildReferenceSummary(startSec, endSec, note->getAdjustedMidiNote(), refHz, true);
        refBrief.isNotEmpty())
        msg += ", " + refBrief;

    announce(msg);
}

void PianoRollAccessibilityController::speakTimelineStatus() const
{
    auto* proj = owner_.getProject();
    const auto resolved = resolveEffectiveCursor();
    juce::String msg = TR("a11y.timeline_playhead")
                           .replace("{time}", formatProjectSeconds(resolved.projectSeconds));
    if (resolved.status == CursorResolution::OutsideActiveRegion)
        msg += ", " + TR("a11y.cursor_outside_clip");
    msg += ", " + juce::String(owner_.timelineTempoBpm, 1) + " BPM, " +
           juce::String(owner_.timelineBeatNumerator) + "/" +
           juce::String(owner_.timelineBeatDenominator);
    msg += ", " + TR("a11y.timeline_scale")
                      .replace("{scale}", MusicalSpeechFormatter::formatScale(
                                              owner_.selectedScaleMode, owner_.selectedScaleRootNote));
    msg += ", " + TR("a11y.timeline_property")
                      .replace("{property}", propertyName(activeProperty_));

    if (proj != nullptr)
    {
        if (owner_.isPolyphonicActive())
        {
            const auto count = owner_.getPolyphonicLayer().getOrderedNotesForNavigation().size();
            msg += ", " + TR("a11y.timeline_poly_notes").replace("{count}", juce::String(count));
        }
        else
        {
            msg += ", " + TR("a11y.timeline_vocal_notes")
                              .replace("{count}", juce::String(getOrderedVocalNotes().size()));
        }
    }
    announce(msg);
}

void PianoRollAccessibilityController::speakShortcutHelp() const
{
    announce(localizeModifierNames(TR("a11y.help_full")));
}

} // namespace AccessibilityUI
