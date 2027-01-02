#pragma once

#include "core/model/LiveSet.h"
#include "core/model/MidiImport.h"
#include "engine/AudioEngine.h"
#include "engine/SnapshotBuilder.h"
#include "tuning/TuningRegistry.h"

#include <juce_data_structures/juce_data_structures.h>
#include <juce_events/juce_events.h>

#include <array>
#include <deque>
#include <map>
#include <optional>
#include <memory>
#include <vector>

namespace lattice
{

/** The message-thread side of the session (docs/03-m2-engine-session.md): owns the document and its
    undo history, keeps the engine's snapshot up to date, turns user actions into engine commands,
    and turns what the engine reports (recorded notes, scene tempos) back into document edits.

    Every surface (the UI, the Virtual Push and Push in M5) drives the
    session through this one API, so they all behave the same. Message thread only. */
class SessionController final : private juce::Timer, private juce::AsyncUpdater
{
public:
    /** The engine's events are read timerHz times a second while the transport runs, a clip
        records or events come in, and calmHz times a second once nothing has for calmAfterSeconds
        (idle CPU, charter §1); the engine's activity (AudioEngine::noteActivity) wakes it. */
    static constexpr int timerHz = 30;
    static constexpr int calmHz = 4;
    static constexpr double calmAfterSeconds = 0.5;

    SessionController(AudioEngine& engine, TuningRegistry& tunings,
                      const DeviceRegistry& devices = DeviceRegistry::builtin());
    ~SessionController() override;

    AudioEngine& audioEngine() noexcept { return engine; }
    TuningRegistry& tunings() noexcept { return registry; }
    LiveSet& set() noexcept { return liveSet; }
    const LiveSet& set() const noexcept { return liveSet; }
    juce::UndoManager& undoManager() noexcept { return undo; }
    SnapshotBuilder& snapshots() noexcept { return builder; }
    /** The device types this session creates devices from. */
    const DeviceRegistry& deviceRegistry() const noexcept { return deviceTypes; }

    /** Begins an undo step named for what's done and where, as `where` is now (undoNames):
        "Rename device · Synth · 2 MIDI". An invalid `where` (the whole set): the action alone. */
    void beginEdit(const juce::String& action, const juce::ValueTree& where = {});
    /** The name beginEdit gives. */
    juce::String editName(const juce::String& action, const juce::ValueTree& where) const;

    /** Publishes any pending document change to the engine now. */
    void flush() { builder.rebuildIfNeeded(); }

    // --- Auto-arm (docs/05-m4-ui.md, 4b) -----------------------------------------------------------
    /** The selected track, armed while no track is armed by hand (0: none). The UI sets it as the
        selection moves, when auto-arm is on. It isn't in the document. */
    void setAutoArmTrack(std::int64_t trackId) { builder.setAutoArmTrack(trackId); }
    /** Armed by hand, or auto-armed. */
    bool isArmed(int trackIndex) const;
    /** Armed only by auto-arm. */
    bool isAutoArmed(int trackIndex) const;

    // --- Engine commands --------------------------------------------------------------------------
    /** On a group track's slot: launches the clips in that row on every track in the group (and
        stops those whose slot is empty). Otherwise, as clicking a slot: launches its clip; on an
        empty slot, starts recording if the track is armed,
        otherwise presses the slot's stop button. Clicking a clip that is recording ends it. */
    void launchSlot(int trackIndex, int sceneIndex);
    /** Releasing a slot's launch button (Gate clips). */
    void releaseSlot(int trackIndex, int sceneIndex);
    /** What pressing a slot's launch button sends, when it can go straight to the engine from a
        controller's input thread (docs/06-m5-controllers.md, "Fast path for pads"): launching a
        clip (and releasing it, for Gate clips), or the slot's stop button. Nothing when the press
        needs this controller: a group's slot, or starting or ending a recording. The commands
        refer to the snapshot published now, so this flushes first. */
    struct DirectLaunch
    {
        EngineCommand down;
        std::optional<EngineCommand> up;
    };
    std::optional<DirectLaunch> directLaunch(int trackIndex, int sceneIndex);
    void launchScene(int sceneIndex);
    void stopTrack(int trackIndex);
    void stopAllClips();
    void play();
    void continuePlayback();
    void stop();
    void togglePlayStop();
    /** Session record (F9): overdubs into clips playing on armed tracks; armed tracks with nothing
        playing start recording in the selected scene's slot (or the next empty slot below it). */
    void setSessionRecord(bool on, int selectedScene);
    bool isSessionRecordOn() const noexcept { return transport().sessionRecord; }
    void setRandomSeed(std::uint64_t seed);

    /** Auditions a note on a track's instrument (clicking a note or a key in the piano roll), whatever
        the track's arm and monitoring; it isn't recorded. velocity 0 ends it. */
    void previewNote(int trackIndex, int pitch, int velocity);
    /** Ends every note previewNote() started and hasn't ended. */
    /** The pitch wheel on the track's instrument (8192: none), for the Tuning Verifier. */
    void previewBend(int trackIndex, int wheel);
    void endPreviews();

    /** Tap tempo: the average of the last 4 intervals; a pause of more than 2 s starts over.
        nowSeconds is for tests; by default the current time is used. */
    void tapTempo(double nowSeconds = -1.0);

    // --- State for the UI -------------------------------------------------------------------------
    SlotState slotState(int trackIndex, int sceneIndex) const;
    TransportState transport() const noexcept { return engine.session().transportState(); }
    TrackPlayState trackState(int trackIndex) const;
    std::array<float, 2> takeTrackPeaks(int trackIndex);
    std::array<float, 2> takeMasterPeaks() { return engine.session().takeMasterPeaks(); }
    std::array<float, 2> takeReturnPeaks(int returnIndex) { return engine.session().takeReturnPeaks(returnIndex); }
    int lastNoteOn(int trackIndex) const;
    std::shared_ptr<TrackProcessor> processorForTrack(int trackIndex) const;

    /** Applies what the engine reported (the timer calls this; tests call it directly). */
    /** Returns true if any event came. */
    bool processEngineEvents();

    // --- Files ------------------------------------------------------------------------------------
    void newSet(int numTracks = LiveSet::defaultTracks, int numScenes = LiveSet::defaultScenes);
    juce::Result saveSet(const juce::File& file);
    juce::Result loadSet(const juce::File& file);
    /** Opens a recovery copy (docs/05-m4-ui.md, 4g) as the set it was made from: named as
        `original` (none: never saved), and unsaved until it's saved again. */
    juce::Result restoreSet(const juce::File& copy, const juce::File& original);
    const juce::File& currentFile() const noexcept { return file; }
    /** True if the document changed since it was last saved or loaded. */
    bool hasUnsavedChanges() const noexcept;
    /** Treats the document as it is now as saved, and clears the undo history (after setting up a
        new set's defaults). */
    void markClean();

    MidiImportResult importMidiFile(const juce::File& midiFile, int trackIndex, int sceneIndex);

    /** Called after a different set was loaded or created (the UI rebuilds itself). */
    std::function<void()> onSetReplaced;

private:
    struct OpenNote
    {
        double position = 0.0;
        double beat = 0.0;
        int velocity = 100;
    };

    /** Notes being recorded into one clip. */
    struct Capture
    {
        std::map<int, OpenNote> open; // by pitch
        std::vector<juce::ValueTree> added;
    };

    void timerCallback() override;
    void handleAsyncUpdate() override;
    void send(const EngineCommand& command);
    void startRecording(int trackIndex, int sceneIndex);
    void closeNote(std::int64_t clipId, Capture& capture, int pitch, double endBeat);
    void finishCapture(std::int64_t clipId, double finalLength);
    void afterReplacingSet();
    std::int64_t trackIdOf(int trackIndex) const { return liveSet.trackId(trackIndex); }

    AudioEngine& engine;
    TuningRegistry& registry;
    bool calm = false;
    double lastBusySeconds = 0.0;
    const DeviceRegistry& deviceTypes;
    juce::UndoManager undo;
    LiveSet liveSet{&undo};
    SnapshotBuilder builder;
    juce::File file;
    juce::ValueTree savedState;

    std::map<std::int64_t, Capture> captures;   // by clip ID
    std::map<std::int64_t, bool> newRecordings; // clip ID -> open-ended; clips created to record into
    std::deque<double> taps;
    std::vector<std::pair<std::int64_t, int>> previews; // (track ID, pitch) sounding
};

} // namespace lattice
