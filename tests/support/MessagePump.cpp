#include "support/MessagePump.h"

#ifdef __APPLE__

#include <CoreFoundation/CoreFoundation.h>

// JUCE's queue on macOS is a source in the main run loop.
bool lattice::test::pumpMessage()
{
    return CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.0, true) == kCFRunLoopRunHandledSource;
}

#else

namespace juce::detail
{
bool dispatchNextMessageOnSystemQueue(bool returnIfNoPendingMessages); // juce_events' own message pump
}

bool lattice::test::pumpMessage() { return juce::detail::dispatchNextMessageOnSystemQueue(true); }

#endif
