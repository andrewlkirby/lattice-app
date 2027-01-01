#pragma once

#include <juce_data_structures/juce_data_structures.h>

namespace lattice::setrepair
{

/** Puts right what in a loaded document nothing that edits one could have written, so a damaged (or
    hand-edited) file never reaches the engine or the views as numbers they don't expect. A set the
    app saved isn't changed at all. Not undoable: it's part of loading.

    Numbers: one outside its range takes the nearest value in it, one that isn't a number (or is
    infinite) its default; a device parameter that isn't a number is left out, so it has its default
    (the range of each is the device's to keep: ParameterSpec::constrain). */
void repairValues(const juce::ValueTree& tree);

/** repairValues(), and what only a whole set has: every ID is there and used once (a second use gets a
    new one), nextId is above them all, and a track is only in a group it follows directly. */
void repairSet(juce::ValueTree liveSet);

} // namespace lattice::setrepair
