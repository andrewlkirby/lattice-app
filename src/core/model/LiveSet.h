#pragma once

#include "core/model/SessionTypes.h"

#include <juce_data_structures/juce_data_structures.h>

#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace lattice
{

/** Identifiers of the project document (docs/03-m2-engine-session.md, part 2a). */
namespace ids
{
// Node types
inline const juce::Identifier liveSet{"LIVESET"};
inline const juce::Identifier tracks{"TRACKS"};
inline const juce::Identifier track{"TRACK"};
inline const juce::Identifier slots{"SLOTS"};
inline const juce::Identifier slot{"SLOT"};
inline const juce::Identifier clip{"CLIP"};
inline const juce::Identifier notes{"NOTES"};
inline const juce::Identifier note{"NOTE"};
inline const juce::Identifier scenes{"SCENES"};
inline const juce::Identifier scene{"SCENE"};
inline const juce::Identifier master{"MASTER"};
inline const juce::Identifier returns{"RETURNS"};
inline const juce::Identifier returnTrack{"RETURN"};
inline const juce::Identifier sends{"SENDS"};
inline const juce::Identifier send{"SEND"};
inline const juce::Identifier devices{"DEVICES"};
inline const juce::Identifier device{"DEVICE"};
inline const juce::Identifier params{"PARAMS"};
inline const juce::Identifier deviceState{"STATE"};
inline const juce::Identifier rackChains{"CHAINS"};
inline const juce::Identifier rackChain{"CHAIN"};
inline const juce::Identifier mappings{"MAPPINGS"};
inline const juce::Identifier mapping{"MAPPING"};

// Set
inline const juce::Identifier formatVersion{"formatVersion"};
inline const juce::Identifier nextId{"nextId"};
inline const juce::Identifier tempo{"tempo"};
inline const juce::Identifier timeSigNum{"timeSigNum"};
inline const juce::Identifier timeSigDen{"timeSigDen"};
inline const juce::Identifier globalQuantization{"globalQuantization"};
inline const juce::Identifier metronomeOn{"metronomeOn"};
inline const juce::Identifier metronomeVolumeDb{"metronomeVolumeDb"};
inline const juce::Identifier selectNextSceneOnLaunch{"selectNextSceneOnLaunch"};
inline const juce::Identifier fixedRecordBars{"fixedRecordBars"};
inline const juce::Identifier quantizeGrid{"quantizeGrid"};     // the controllers' Quantize: a grid (clipActions::grids), not undoable
inline const juce::Identifier quantizeAmount{"quantizeAmount"}; // and its amount, 0..100 %
inline const juce::Identifier reducedLatencyWhenMonitoring{"reducedLatencyWhenMonitoring"};

// Shared
inline const juce::Identifier id{"id"};
inline const juce::Identifier name{"name"};
inline const juce::Identifier colour{"colour"};

// Track and master
inline const juce::Identifier volumeDb{"volumeDb"};
inline const juce::Identifier pan{"pan"};
inline const juce::Identifier mute{"mute"};
inline const juce::Identifier solo{"solo"};
inline const juce::Identifier arm{"arm"};
inline const juce::Identifier tuningId{"tuningId"};
inline const juce::Identifier noteOffset{"noteOffset"};
inline const juce::Identifier highNotePolicy{"highNotePolicy"};
inline const juce::Identifier bendMode{"bendMode"};             // 0 cents, 1 table steps (BendMode)
inline const juce::Identifier bendRangeCents{"bendRangeCents"}; // the bend's reach in Cents mode
inline const juce::Identifier bendRangeSteps{"bendRangeSteps"}; // and in Table Steps mode
inline const juce::Identifier trackKind{"kind"};  // "group" for a group track; absent for a MIDI track
inline const juce::Identifier groupId{"groupId"}; // the ID of the group track a track is in (0: none)
inline const juce::Identifier folded{"folded"};   // a group track shown folded (not undoable)
inline const juce::Identifier midiInput{"midiInput"};     // "" all inputs, "computer", or an input's identifier
inline const juce::Identifier midiChannel{"midiChannel"}; // 0 all channels, or 1-16
inline const juce::Identifier monitoring{"monitoring"};   // Monitoring
// Where the track's MIDI goes when it has no instrument (M6, 6d). How that synth is retuned is a
// HARDWARE child of the track (HardwareProfile).
inline const juce::Identifier midiOutput{"midiOutput"};               // a MIDI output's name; absent or "": none
inline const juce::Identifier midiOutputChannel{"midiOutputChannel"}; // 1-16

// Return track (also id, name, colour, volumeDb, pan, mute, solo) and send
inline const juce::Identifier preFader{"preFader"};
inline const juce::Identifier returnId{"returnId"};
inline const juce::Identifier levelDb{"levelDb"};

// Device sidechain (in a device's STATE)
inline const juce::Identifier sidechainTrack{"sidechainTrack"}; // a track ID, 0 = none
inline const juce::Identifier sidechainPreFx{"sidechainPreFx"};

// Slot
inline const juce::Identifier hasStopButton{"hasStopButton"};

// Clip
inline const juce::Identifier startMarker{"startMarker"};
inline const juce::Identifier loopStart{"loopStart"};
inline const juce::Identifier loopEnd{"loopEnd"};
inline const juce::Identifier looping{"looping"};
inline const juce::Identifier launchMode{"launchMode"};
inline const juce::Identifier quantization{"quantization"};
inline const juce::Identifier legato{"legato"};
inline const juce::Identifier followA{"followA"};
inline const juce::Identifier followB{"followB"};
inline const juce::Identifier followChanceA{"followChanceA"};
inline const juce::Identifier followTime{"followTime"};
inline const juce::Identifier clipTimeSigNum{"timeSigNum"}; // the clip's own grid signature (absent: the set's)
inline const juce::Identifier clipTimeSigDen{"timeSigDen"};
inline const juce::Identifier noteLayout{"noteLayout"}; // on a TRACK: its Note mode layout (M5), saved, not undoable
inline const juce::Identifier highlight{"highlight"}; // on a CLIP or a TRACK: table indices the piano roll marks

// Note
inline const juce::Identifier pitch{"pitch"};
inline const juce::Identifier start{"start"};
inline const juce::Identifier length{"length"};
inline const juce::Identifier velocity{"velocity"};
inline const juce::Identifier muted{"muted"};

// Device (also name: the user's name for it, absent for the type's; folded: shown as a narrow
// strip in the Device view, not undoable)
inline const juce::Identifier deviceType{"type"};
inline const juce::Identifier enabled{"enabled"};
inline const juce::Identifier showAll{"showAll"}; // the Device view shows every parameter (not undoable)
inline const juce::Identifier padStart{"padStart"}; // a Drum Rack's first pad on show (not undoable)
inline const juce::Identifier padPage{"padPage"};   // a Drum Rack's pads per page: 16, 32, 64; 0 fits (not undoable)

// Rack chain (also volumeDb, pan, mute, solo, name)
inline const juce::Identifier keyLow{"keyLow"};
inline const juce::Identifier keyHigh{"keyHigh"};
inline const juce::Identifier keyFadeLow{"keyFadeLow"};
inline const juce::Identifier keyFadeHigh{"keyFadeHigh"};
inline const juce::Identifier velocityLow{"velocityLow"};
inline const juce::Identifier velocityHigh{"velocityHigh"};
inline const juce::Identifier velocityFadeLow{"velocityFadeLow"};
inline const juce::Identifier velocityFadeHigh{"velocityFadeHigh"};
inline const juce::Identifier receiveNote{"receiveNote"};
inline const juce::Identifier playNote{"playNote"};
inline const juce::Identifier chokeGroup{"chokeGroup"};

// Macro mapping
inline const juce::Identifier macro{"macro"};
inline const juce::Identifier targetDevice{"targetDevice"};
inline const juce::Identifier parameter{"parameter"};
inline const juce::Identifier minimum{"minimum"};
inline const juce::Identifier maximum{"maximum"};
inline const juce::Identifier curve{"curve"};

// Scene
inline const juce::Identifier sceneTempo{"sceneTempo"};           // 0 = none
inline const juce::Identifier sceneTimeSigNum{"sceneTimeSigNum"}; // 0 = none
inline const juce::Identifier sceneTimeSigDen{"sceneTimeSigDen"};
} // namespace ids

/** One MIDI note of a clip. Times are in beats (quarter notes) from the clip's start. */
struct NoteData
{
    int pitch = 60;
    double start = 0.0;
    double length = 1.0;
    int velocity = 100;
    bool muted = false;

    bool operator==(const NoteData&) const = default;
};

/** The project document: a juce::ValueTree with typed accessors and operations
    (docs/03-m2-engine-session.md, part 2a).

        LIVESET  tempo, time signature, global quantization, metronome, ...
         ├─ TRACKS / TRACK  id, name, colour, mixer values, tuning; kind and groupId for groups
         │     ├─ SLOTS / SLOT (one per scene)  hasStopButton, optional CLIP
         │     │                 └─ CLIP  loop, launch settings, follow actions
         │     │                       └─ NOTES / NOTE  pitch, start, length, velocity, muted
         │     ├─ DEVICES / DEVICE  id, type, enabled   (the device chain, in order)
         │     │              ├─ PARAMS  one property per parameter ID: its plain value
         │     │              └─ STATE   the device's own state (sample files, pads, ...)
         │     └─ SENDS / SEND  returnId, levelDb
         ├─ RETURNS / RETURN  id, name, colour, mixer values, preFader; DEVICES
         ├─ SCENES / SCENE  id, name, colour, optional tempo and time signature
         └─ MASTER  volumeDb, pan; DEVICES

    Message thread only. Every operation goes through the UndoManager given at construction
    (when there is one), except where a method says otherwise; callers group edits into
    transactions with UndoManager::beginNewTransaction(). Tracks, clips and scenes have IDs that
    never change and are never reused within a set. */
class LiveSet
{
public:
    /** 1: M2. 2: device chains (M3); tracks of older sets get the default instrument.
        3: return tracks, sends and the master's chain (older sets get none of the first two). */
    static constexpr int currentFormatVersion = 3;
    static constexpr int defaultReturns = 2;
    static constexpr int maxReturns = 12;
    static constexpr double minTempo = 20.0;
    static constexpr double maxTempo = 999.0;
    static constexpr double minVolumeDb = -70.0; // the fader's bottom: silence
    static constexpr double maxVolumeDb = 6.0;
    static constexpr double minLoopLength = 1.0 / 16.0; // beats
    static constexpr int defaultTracks = 4;
    static constexpr int defaultScenes = 8;

    /** The instrument new tracks get. Set once at startup (before any LiveSet is created) by
        whoever knows the devices; the model itself does not. */
    static juce::String& defaultInstrumentType();
    /** What a new track starts with (the Preferences' Tuning tab, docs/05-m4-ui.md, 4g): its tuning
        (empty: 12-TET) and high-note policy. For every set made from now on, like the default
        instrument. */
    struct NewTrackDefaults
    {
        juce::String tuningId;
        int highNotePolicy = 0;
    };
    static NewTrackDefaults& newTrackDefaults();

    explicit LiveSet(juce::UndoManager* undoManager = nullptr);

    juce::ValueTree& state() noexcept { return root; }
    const juce::ValueTree& state() const noexcept { return root; }
    juce::UndoManager* undoManager() const noexcept { return undo; }

    // --- Whole document (none of these are undoable; each clears the undo history) -------------
    /** A new set with numTracks MIDI tracks (the first armed) and numScenes scenes. */
    void resetToDefault(int numTracks = defaultTracks, int numScenes = defaultScenes);
    juce::Result loadFromXml(const juce::XmlElement& xml);
    std::unique_ptr<juce::XmlElement> toXml() const;
    /** Brings what devices keep outside the document into it (a plugin's own state), before the
        document is read whole or a device in it is copied: toXml() and insertDeviceCopy() call it,
        and so does anything else that copies devices (a preset, the clipboard). Set by the plugin
        host (docs/07-m6-plugins-external.md, 6b); unset, it does nothing. */
    std::function<void()> onFlushDeviceState;
    void flushDeviceState() const
    {
        if (onFlushDeviceState)
            onFlushDeviceState();
    }
    /** relativePaths: files inside the set's folder are named relative to it (setfiles); a
        recovery copy, kept elsewhere, names them in full. */
    juce::Result saveToFile(const juce::File& file, bool relativePaths = true) const;
    juce::Result loadFromFile(const juce::File& file);

    // --- Set ---------------------------------------------------------------------------------
    double tempo() const;
    void setTempo(double bpm, bool undoable = true);
    int timeSigNumerator() const;
    int timeSigDenominator() const;
    void setTimeSignature(int numerator, int denominator, bool undoable = true);
    /** Length of one bar in beats (quarter notes): numerator × 4 / denominator. */
    double beatsPerBar() const;
    Quantization globalQuantization() const;
    void setGlobalQuantization(Quantization q);
    bool metronomeOn() const;
    void setMetronomeOn(bool on);
    double metronomeVolumeDb() const;
    void setMetronomeVolumeDb(double db);
    bool selectNextSceneOnLaunch() const;
    void setSelectNextSceneOnLaunch(bool on);
    /** Fixed recording length in bars (1, 2, 4, 8 or 16), or 0 for open-ended recording. */
    int fixedRecordBars() const;
    void setFixedRecordBars(int bars);

    // --- Tracks --------------------------------------------------------------------------------
    int numTracks() const;
    juce::ValueTree track(int index) const;
    std::int64_t trackId(int index) const;
    int trackIndexForId(std::int64_t id) const; // -1 if none

    /** Inserts a MIDI track (at the end when insertIndex is out of range). Returns its index. It
        joins the group it lands in (see "Group tracks" below). */
    int addTrack(int insertIndex = -1);
    /** Deletes a track; a group track goes with its members. A set always keeps a track that isn't
        a group, so deleting everything else is refused. */
    void deleteTrack(int index);
    /** Copies a track (with its clips, under new IDs) to just after it, a group with its members.
        Returns the copy's index. */
    int duplicateTrack(int index);
    /** Copies tracks first..last (whole blocks at one level, as for groupTracks) to just after the
        last one, in order. Returns the first copy's index, or -1 if the range isn't whole blocks. */
    int duplicateTracks(int first, int last);
    /** Moves a track (a group with its members) to where track `to` is: before it when moving up,
        after it when moving down. It joins the group it lands in. */
    void moveTrack(int from, int to);

    // --- Group tracks (docs/05-m4-ui.md, 4b) ----------------------------------------------------------
    // A group track is a summing bus with its own audio effects and mixer; it has no instrument and
    // no clips. Its members follow it in the track list, so a group and everything in it are one
    // contiguous block, and groups nest. Adding or moving a track puts it in the group it lands in:
    // right after a group's own track means inside that group; otherwise it joins the group of the
    // track that follows it (none at the end of the list).
    static bool isGroup(const juce::ValueTree& track);
    bool isGroupTrack(int index) const;
    /** The index of the group track a track is in, or -1. */
    int parentGroupOf(int index) const;
    /** How many groups a track is inside (0 at the top). */
    int groupDepth(int index) const;
    /** One past the last track of the block that starts at `index` (index + 1 for a plain track). */
    int blockEnd(int index) const;
    /** The tracks directly in a group (not their members), in order. */
    std::vector<int> groupMembers(int groupIndex) const;
    /** The plain (non-group) tracks inside a group, at any depth, in order. */
    std::vector<int> groupLeaves(int groupIndex) const;
    /** Puts tracks first..last into a new group track inserted before them, as one undo step for
        the caller. The range must be whole blocks at one level (no group cut in two). Returns the
        group's index, or -1 if the range isn't one. */
    int groupTracks(int first, int last);
    /** Takes a group's members out of it (into its own group, if it's inside one) and deletes the
        group track with its devices. */
    void ungroup(int groupIndex);
    void setGroupFolded(int groupIndex, bool fold);

    void setTrackName(int index, const juce::String& name);
    void setTrackVolumeDb(int index, double db);
    void setTrackPan(int index, double pan); // -1 (left) .. 1 (right)
    void setTrackMute(int index, bool mute);
    /** With additive false (a plain click), turning solo on clears every other track's solo.
        additive (Ctrl+click) adds to the current set. The same rule applies to arm. */
    void setTrackSolo(int index, bool solo, bool additive);
    void setTrackArm(int index, bool arm, bool additive);
    void setTrackTuning(int index, const juce::String& tuningId);
    void setTrackNoteOffset(int index, int offset);
    void setTrackHighNotePolicy(int index, int policy);
    /** Pitch bend: 0 in cents, 1 in table steps (BendMode), and how far a full bend reaches in
        each (both are kept, so switching back finds the range used before). */
    void setTrackBendMode(int index, int mode);
    void setTrackBendRangeCents(int index, double cents);
    void setTrackBendRangeSteps(int index, double steps);
    static constexpr double defaultBendRangeCents = 200.0, maxBendRangeCents = 4800.0;
    static constexpr double defaultBendRangeSteps = 2.0, maxBendRangeSteps = 48.0;
    /** A track's bend settings, with the defaults for sets saved before they existed. */
    static int bendModeOf(const juce::ValueTree& track) { return static_cast<int>(track.getProperty(ids::bendMode, 0)); }
    static double bendRangeCentsOf(const juce::ValueTree& track)
    {
        return static_cast<double>(track.getProperty(ids::bendRangeCents, defaultBendRangeCents));
    }
    static double bendRangeStepsOf(const juce::ValueTree& track)
    {
        return static_cast<double>(track.getProperty(ids::bendRangeSteps, defaultBendRangeSteps));
    }
    /** Where a track's live MIDI comes from: "" for every input, "computer" for the computer and
        on-screen keyboards, or a MIDI input's identifier. */
    void setTrackMidiInput(int index, const juce::String& input);
    /** 0 for every channel, or 1-16. */
    void setTrackMidiChannel(int index, int channel);
    void setTrackMonitoring(int index, Monitoring monitoring);
    /** Where its MIDI goes when it has no instrument: a MIDI output's name ("": nowhere), and a
        channel, 1-16. */
    void setTrackMidiOutput(int index, const juce::String& portName);
    void setTrackMidiOutputChannel(int index, int channel);
    static constexpr auto computerKeyboardInput = "computer";

    juce::ValueTree master() const;
    void setMasterVolumeDb(double db);
    void setMasterPan(double pan);

    // --- Return tracks and sends ---------------------------------------------------------------------
    int numReturns() const;
    juce::ValueTree returnTrack(int index) const;
    std::int64_t returnId(int index) const;
    int returnIndexForId(std::int64_t id) const; // -1 if none
    /** Adds a return track at the end (at most maxReturns). Returns its index, or -1. */
    int addReturn();
    /** Deletes a return and every track's send to it. */
    void deleteReturn(int index);
    void setReturnName(int index, const juce::String& name);
    void setReturnVolumeDb(int index, double db);
    void setReturnPan(int index, double pan);
    void setReturnMute(int index, bool mute);
    void setReturnSolo(int index, bool solo);
    /** Sends to this return are taken before the tracks' faders (true) or after them (false). */
    void setReturnPreFader(int index, bool pre);
    /** A track's send to a return, in dB (minVolumeDb = off). */
    double sendLevel(int trackIndex, int returnIndex) const;
    void setSendLevel(int trackIndex, int returnIndex, double db);

    // --- Scenes --------------------------------------------------------------------------------
    int numScenes() const;
    juce::ValueTree scene(int index) const;
    /** Inserts a scene (and a slot in every track). Returns its index. */
    int addScene(int insertIndex = -1);
    void deleteScene(int index);
    int duplicateScene(int index);
    void moveScene(int from, int to);
    void setSceneName(int index, const juce::String& name);
    /** 0 removes the scene's tempo. */
    void setSceneTempo(int index, double bpm);
    /** numerator 0 removes the scene's time signature. */
    void setSceneTimeSignature(int index, int numerator, int denominator);

    // --- Slots and clips -----------------------------------------------------------------------
    juce::ValueTree slot(int trackIndex, int sceneIndex) const;
    /** The slot's clip, or an invalid tree if the slot is empty. */
    juce::ValueTree clip(int trackIndex, int sceneIndex) const;
    bool hasStopButton(int trackIndex, int sceneIndex) const;
    void setHasStopButton(int trackIndex, int sceneIndex, bool has);

    /** Creates an empty, looping clip of lengthBeats (replacing any clip in the slot). */
    juce::ValueTree createClip(int trackIndex, int sceneIndex, double lengthBeats,
                               const juce::String& name = {}, bool undoable = true);
    void deleteClip(int trackIndex, int sceneIndex, bool undoable = true);
    /** Copies the clip into the next empty slot below it. Returns that scene index, or -1 if there
        is no empty slot below. */
    int duplicateClip(int trackIndex, int sceneIndex);
    /** Moves a clip, replacing whatever is at the destination (never into a group track). */
    void moveClip(int fromTrack, int fromScene, int toTrack, int toScene);
    struct ClipMove
    {
        int fromTrack, fromScene, toTrack, toScene;
    };
    /** Moves several clips at once, each replacing whatever is at its destination; the sources may
        overlap the destinations (moving a block one row down). Moves into group tracks and from
        empty slots are skipped. The clips keep their IDs. */
    void moveClips(const std::vector<ClipMove>& moves);
    /** Puts a copy of a clip (under new IDs) into a slot, replacing whatever is there. Returns it,
        or an invalid tree for a group track or a slot that doesn't exist. */
    juce::ValueTree putClipCopy(int trackIndex, int sceneIndex, const juce::ValueTree& clip);

    // --- Colours -------------------------------------------------------------------------------------
    /** The colours tracks, scenes and clips are given and offered, in order. */
    static int paletteSize() noexcept;
    /** As ARGB (the model has no graphics: juce::Colour takes it as it is). */
    static juce::uint32 paletteColour(int index) noexcept;
    /** Sets a track's, scene's, return's or clip's colour, as ARGB (one undo action). */
    void setColour(juce::ValueTree node, juce::uint32 argb);

    /** Location (track, scene) of a clip by ID, or (-1, -1). */
    std::pair<int, int> findClip(std::int64_t clipId) const;
    juce::ValueTree clipById(std::int64_t clipId) const;
    static std::int64_t idOf(const juce::ValueTree& node);

    void setClipProperty(juce::ValueTree clip, const juce::Identifier& property, const juce::var& value,
                         bool undoable = true);
    void setClipLoop(juce::ValueTree clip, double loopStart, double loopEnd, bool undoable = true);
    /** The clip's time signature, which its piano roll's bars follow: its own, or the set's.
        Launching and quantizing follow the set's (as in Live). */
    std::pair<int, int> clipTimeSignature(const juce::ValueTree& clip) const;
    /** numerator 0 goes back to the set's. */
    void setClipTimeSignature(juce::ValueTree clip, int numerator, int denominator);

    // --- Highlighted rows (docs/05-m4-ui.md, 4c) -------------------------------------------------
    // Table indices a piano roll marks, like Live's scale highlighting but for any tuning. A clip
    // can have its own; otherwise it shows its track's. M5's pads read the same sets.
    /** The node's own set (a CLIP or a TRACK), sorted; empty if it has none. */
    static std::vector<int> highlightOf(const juce::ValueTree& node);
    /** What a clip's piano roll shows: its own set, or its track's. */
    static std::vector<int> effectiveHighlight(const juce::ValueTree& clip);
    /** Sets a clip's or track's set (empty removes it). One undo action. */
    void setHighlight(juce::ValueTree node, std::vector<int> tableIndices);

    // --- Notes -----------------------------------------------------------------------------------
    juce::ValueTree addNote(const juce::ValueTree& clip, const NoteData& note, bool undoable = true);
    void removeNote(const juce::ValueTree& clip, const juce::ValueTree& note, bool undoable = true);
    void setNote(juce::ValueTree note, const NoteData& data);
    static NoteData noteData(const juce::ValueTree& note);
    static std::vector<NoteData> notesOf(const juce::ValueTree& clip);

    // --- Devices ----------------------------------------------------------------------------------
    /** The device chain (DEVICES node) of a track (later also returns and the master). */
    static juce::ValueTree chainOf(const juce::ValueTree& owner);
    /** Inserts a new device of the given type at index (the end when out of range). The caller
        decides where it may go (see devices/ChainEditing.h). */
    juce::ValueTree insertDevice(juce::ValueTree chain, int index, const juce::String& typeId);
    /** Inserts a copy of a device tree (a preset, a pasted device) with new IDs. */
    juce::ValueTree insertDeviceCopy(juce::ValueTree chain, int index, const juce::ValueTree& device);
    void removeDevice(const juce::ValueTree& device);
    void moveDevice(const juce::ValueTree& device, juce::ValueTree toChain, int toIndex);
    void setDeviceEnabled(juce::ValueTree device, bool on);
    /** The user's name for a device (an empty name goes back to its type's). */
    void setDeviceName(juce::ValueTree device, const juce::String& name);
    /** How the Device view shows a device: folded to a strip, or with every parameter instead of
        its own panel. Saved with the set, but not undoable (like a group's fold). */
    static void setDeviceFolded(juce::ValueTree device, bool folded);
    static void setDeviceShowsAll(juce::ValueTree device, bool all);
    /** Sets a parameter's plain value. Consecutive changes of one parameter within one transaction
        become one undo step (dragging a knob). */
    void setDeviceParameter(juce::ValueTree device, const juce::String& parameterId, double value);
    /** The saved value, or `fallback` (the parameter's default) when none is saved. */
    static double deviceParameter(const juce::ValueTree& device, const juce::String& parameterId, double fallback);
    juce::ValueTree deviceById(std::int64_t id) const;
    /** The TRACK (or other chain owner) a device belongs to, or an invalid tree. */
    static juce::ValueTree chainOwnerOf(const juce::ValueTree& node);
    /** A new DEVICE node (not yet in the document). */
    juce::ValueTree makeDevice(const juce::String& typeId);

    /** A new ID, unique within this set. Not undoable (IDs are never reused). */
    std::int64_t allocateId();

private:
    juce::UndoManager* um(bool undoable) const noexcept { return undoable ? undo : nullptr; }
    juce::ValueTree tracksNode() const;
    juce::ValueTree scenesNode() const;
    juce::ValueTree returnsNode() const;
    juce::ValueTree makeReturn(int number);
    juce::ValueTree makeTrack(int number);
    juce::ValueTree makeScene();
    /** The group a track inserted at insertIndex would join (0: none). */
    juce::int64 groupAt(int insertIndex) const;
    juce::ValueTree makeSlot() const;
    /** Gives every TRACK, CLIP and SCENE in tree a new ID. */
    void reassignIds(const juce::ValueTree& tree);
    void setExclusiveFlag(int index, const juce::Identifier& flag, bool on, bool additive);

    juce::ValueTree root;
    juce::UndoManager* undo = nullptr;
};

} // namespace lattice
