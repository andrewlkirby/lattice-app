# JUCE patch: text fields don't keep the mouse polled (docs/10-review-follow-ups.md, B1, idle CPU).
#
# Every TextEditor registers a global mouse listener as it's made, and while the Desktop has one it
# looks at the mouse ten times a second, whatever happens: about 0.08% of a core in an idle Lattice,
# over a quarter of the budget. Only setClicksOutsideDismissVirtualKeyboard (on-screen keyboards)
# uses what the listener hears, so this registers it when that is switched on.
#
# Run as JUCE's patch step, like juce-vblank-1.cmake (which says how the versions work).

set(folder "modules/juce_gui_basics/widgets")
file(READ "${folder}/juce_TextEditor.h" header)
file(READ "${folder}/juce_TextEditor.cpp" source)
if(header MATCHES "Lattice patch")
    return()
endif()

function(replace_in variable from to)
    string(FIND "${${variable}}" "${from}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "JUCE mouse poll patch: '${from}' not found; JUCE has changed, check cmake/patches")
    endif()
    string(REPLACE "${from}" "${to}" replaced "${${variable}}")
    set(${variable} "${replaced}" PARENT_SCOPE)
endfunction()

replace_in(header "explicit GlobalMouseListener (Component& e) : editor (e) { Desktop::getInstance().addGlobalMouseListener    (this); }"
"explicit GlobalMouseListener (Component& e) : editor (e) {}
        void listen() { Desktop::getInstance().addGlobalMouseListener (this); } // Lattice patch (cmake/patches)")
replace_in(header "const GlobalMouseListener globalMouseListener { *this };" "GlobalMouseListener globalMouseListener { *this };")
replace_in(source "    clicksOutsideDismissVirtualKeyboard = newValue;"
"    clicksOutsideDismissVirtualKeyboard = newValue;
    if (newValue)
        globalMouseListener.listen(); // Lattice patch: only now, as listening keeps the mouse polled")

file(WRITE "${folder}/juce_TextEditor.h" "${header}")
file(WRITE "${folder}/juce_TextEditor.cpp" "${source}")
message(STATUS "JUCE mouse poll patch applied")
