#pragma once

#include "engine/SessionController.h"
#include "engine/midiout/HardwareOut.h"
#include "ui/widgets/NumberBox.h"
#include "ui/widgets/Toggle.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <vector>

namespace lattice::ui
{

/** Where a hardware route is in the document: a track (its MIDI To) or an External Instrument's STATE.
    Both keep the synth's profile in a HARDWARE child. */
struct HardwareRouteNode
{
    juce::ValueTree node;
    juce::Identifier port, channel;
    std::function<HardwareOut*()> live; // the engine's, or null

    static HardwareRouteNode ofTrack(SessionController& session, int track);
    static HardwareRouteNode ofDevice(SessionController& session, const juce::ValueTree& device);

    HardwareProfile profile() const { return HardwareProfile::fromTree(node.getChildWithName(HardwareProfile::nodeType)); }
    /** Part of the current undo step. */
    void setProfile(const HardwareProfile& profile, juce::UndoManager* undo) const;

    /** What the user should know about it ("" if all is well): no port, notes not retuned, or out of
        the synth's reach. */
    juce::String warning(SessionController& session, int unreachable) const;
};

/** A box for a route's channel. */
std::unique_ptr<NumberBox> makeHardwareChannelBox(SessionController& session, const HardwareRouteNode& route);

/** The user's saved Hardware Profiles. */
HardwareProfiles hardwareProfileLibrary();

/** A hardware synth's settings (docs/07-m6-plugins-external.md, 6d): how it's retuned, its bend range
    and channels, glide; loading and saving them by name; and sending the synth its setup again. Shown
    in a callout from HardwareControls. */
class HardwareProfileEditor final : public juce::Component, private juce::ValueTree::Listener
{
public:
    HardwareProfileEditor(SessionController& session, HardwareRouteNode route);
    ~HardwareProfileEditor() override;

    juce::PopupMenu libraryMenu();
    /** Saves the settings under a name, and calls them that. */
    bool saveAs(const juce::String& name);

    NumberBox& methodBox() noexcept { return *method; }

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    void valueTreePropertyChanged(juce::ValueTree&, const juce::Identifier&) override { refresh(); }
    void valueTreeChildAdded(juce::ValueTree&, juce::ValueTree&) override { refresh(); }
    void valueTreeChildRemoved(juce::ValueTree&, juce::ValueTree&, int) override { refresh(); }
    void refresh();
    void load(const HardwareProfile& profile);
    std::unique_ptr<ValueBinding> bind(ParameterSpec spec, std::function<double(const HardwareProfile&)> get,
                                       std::function<void(HardwareProfile&, double)> set);

    SessionController& session;
    HardwareRouteNode route;
    juce::TextButton library, resend{"Send Setup Again"}, save{"Save"};
    juce::TextEditor saveName;
    std::unique_ptr<NumberBox> channel, method, range, first, last, glide;
    std::unique_ptr<Toggle> mpe, setup;
    std::vector<std::pair<juce::String, juce::Component*>> rows;
    juce::String hint;
};

/** The route's controls: the MIDI output, the channel, and the synth's profile (a button showing how
    it's retuned, outlined when there's a warning; it opens the HardwareProfileEditor). */
class HardwareControls final : public juce::Component, private juce::Timer, private MidiOutputs::Listener, private juce::ValueTree::Listener
{
public:
    enum class Layout : std::uint8_t
    {
        oneRow, // the output and the profile (a mixer strip); the channel is in the editor
        twoRows // the output; the channel and the profile
    };

    HardwareControls(SessionController& session, AudioEngine& engine, HardwareRouteNode route, Layout layout);
    ~HardwareControls() override;

    NumberBox* portBox() noexcept { return port.get(); }
    NumberBox* channelBox() noexcept { return channel.get(); }
    juce::TextButton& profileButton() noexcept { return profile; }
    const juce::String& warningText() const noexcept { return warning; }
    /** Reads the warning again now (otherwise twice a second, while there's an output). */
    void refresh();
    /** Tests: whether it looks for warnings by itself (it costs idle CPU). */
    bool isWatching() const noexcept { return isTimerRunning(); }

    void paintOverChildren(juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override { refresh(); }
    void midiOutputsChanged() override;
    void valueTreePropertyChanged(juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeChildAdded(juce::ValueTree&, juce::ValueTree&) override { refresh(); }
    void valueTreeChildRemoved(juce::ValueTree&, juce::ValueTree&, int) override { refresh(); }
    void makePortBox();

    SessionController& session;
    AudioEngine& engine;
    HardwareRouteNode route;
    const Layout layout;
    juce::StringArray portNames; // what the box offers; the first is none
    std::unique_ptr<NumberBox> port, channel;
    juce::TextButton profile;
    juce::String warning;
    int unreachable = 0; // in the last while
    int quietChecks = 0;
};

} // namespace lattice::ui
