#pragma once

#include <juce_data_structures/juce_data_structures.h>

#include <cstdint>
#include <vector>

namespace lattice
{

/** How a hardware synth is made to play a tuning (docs/07-m6-plugins-external.md, 6d, "Retuning
    external hardware"). Saved as numbers: new ones go at the end. */
enum class RetuneMethod : std::uint8_t
{
    none,     // plain notes: the synth plays its own 12 notes
    perNote,  // each note on a channel of its own with its own pitch bend (MPE, or a range of channels)
    mts,      // MIDI Tuning Standard SysEx: full polyphony on one channel
    monoBend, // one channel, one note at a time, bent into place
    count
};

/** A synth's settings, saved in the set with the device or track that uses it, and by name in the
    user's library (HardwareProfiles). */
struct HardwareProfile
{
    juce::String name; // empty: made here, not one from the library
    RetuneMethod method = RetuneMethod::perNote;
    /** The synth's own bend range either way, in semitones: it must match what the synth is set to
        (48 is MPE's own). */
    int bendRange = 48;
    /** perNote: the channels notes go to (1 to 16). */
    int firstChannel = 2, lastChannel = 16;
    /** perNote: the synth is in MPE mode, with channel 1 for what's every note's. */
    bool mpe = true;
    /** Tell the synth its bend range (and its MPE zone) when it connects. Many listen; a synth
        that doesn't must be set by hand. */
    bool sendsSetup = true;
    /** monoBend: how long a note played over another takes to slide from it. */
    double glideMs = 0.0;

    bool operator==(const HardwareProfile&) const = default;

    static constexpr int minBendRange = 1, maxBendRange = 96;
    static constexpr double maxGlideMs = 5000.0;
    static const juce::Identifier nodeType; // HARDWARE

    /** Every value in its range, whatever a file said. */
    void repair();
    juce::ValueTree toTree() const;
    /** The defaults for an invalid tree. */
    static HardwareProfile fromTree(const juce::ValueTree& tree);

    /** "Bend Each Note, MPE, ±48": what the menus show. */
    juce::String description() const;
    static juce::String methodName(RetuneMethod m);
};

/** A MIDI channel (1 to 16) from a set, whatever the file said. */
int midiChannelFrom(const juce::ValueTree& tree, const juce::Identifier& id);

/** The user's saved profiles, one file each (<userdata>/Hardware Profiles). Message thread. */
class HardwareProfiles
{
public:
    explicit HardwareProfiles(juce::File folderToUse) : folder(std::move(folderToUse)) {}

    std::vector<HardwareProfile> all() const;
    /** Saved under its name (a file of that name is replaced). False if it couldn't be written. */
    bool save(const HardwareProfile& profile) const;
    bool remove(const juce::String& name) const;

    static constexpr const char* extension = ".lattice-hardware";

private:
    juce::File fileFor(const juce::String& name) const;
    juce::File folder;
};

} // namespace lattice
