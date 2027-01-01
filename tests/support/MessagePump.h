#pragma once

namespace lattice::test
{
/** Delivers one waiting message on the message thread, without waiting for any; false if there was
    none. JUCE's own way to run its loop for a while needs JUCE_MODAL_LOOPS_PERMITTED, which the
    app is built without. */
bool pumpMessage();
} // namespace lattice::test
