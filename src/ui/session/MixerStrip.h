#pragma once

#include "engine/SessionController.h"
#include "ui/external/HardwareControls.h"
#include "ui/feed/EngineStateFeed.h"
#include "ui/tuning/TrackTuningControls.h"
#include "ui/widgets/Fader.h"
#include "ui/widgets/Knob.h"
#include "ui/widgets/NumberBox.h"
#include "ui/widgets/Toggle.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <memory>
#include <vector>

namespace lattice::ui
{

/** One column of the Session view's mixer (docs/05-m4-ui.md, 4b, "Mixer section"), under its
    track, return or the master:

    - I/O (a MIDI track's): where its live MIDI comes from (every input, the computer keyboard, or
      one MIDI input), on which channel, and its monitoring (In, Auto, Off); where its MIDI goes when
      it has no instrument (HardwareControls: a MIDI output, channel and retuning); then its tuning, high
      notes and pitch bend (TrackTuningControls, 4f), given the tuning registry.
    - Sends: a knob per return, with the return's name and the level in dB (the M3 hands-on
      checks found unlabelled sends hard to use).
    - Main: pan; the fader with its meter and a dB box; the track activator (lit while the track
      is on, showing its number), solo, and arm (not on a group or a return; ringed while the
      track is auto-armed); "Pre" on a return
      (its sends are taken before the faders). A track that feeds a sidechain shows "SC".

    Every control is a bound widget, so it's one undo step per gesture and follows the document.
    The meter follows the engine state feed. */
class MixerStrip final : public juce::Component
{
public:
    enum class Kind : std::uint8_t
    {
        track,
        returnTrack,
        master
    };

    MixerStrip(SessionController& session, Kind kind, int index, TuningRegistry* tunings = nullptr);

    /** The mixer's values (MIDI Map uses the same, so a mapped fader matches the on-screen one). */
    static ParameterSpec volumeSpec();
    static ParameterSpec panSpec();
    static ParameterSpec sendSpec(const juce::String& returnName);

    Kind kind() const noexcept { return stripKind; }
    int index() const noexcept { return stripIndex; }
    void setShowsSends(bool show);
    void setShowsIO(bool show);

    /** The MIDI inputs the I/O section offers (identifier, name). The system's, by default. */
    struct MidiInputInfo
    {
        juce::String identifier, name;
    };
    static std::vector<MidiInputInfo> availableMidiInputs();

    /** The meter's levels for this frame (the Session view hands them over from the feed). */
    void showLevels(std::array<float, 2> peaks, double frameSeconds);

    /** The height the strip wants with the I/O and sends shown or not, in the theme's sizes. */
    static int heightFor(const juce::Component& themed, int numReturns, bool showSends, bool showIO);
    /** The I/O section's rows: MIDI from and its channel, monitoring, MIDI to, and the tuning
        settings'. */
    static constexpr int ioRows = 3 + TrackTuningControls::stackedRows;

    Fader* fader() noexcept { return volume.get(); }
    Knob* panKnob() noexcept { return pan.get(); }
    NumberBox* volumeBox() noexcept { return volumeText.get(); }
    Toggle* activator() noexcept { return on.get(); }
    Toggle* soloButton() noexcept { return solo.get(); }
    Toggle* armButton() noexcept { return arm.get(); }
    Toggle* preFaderButton() noexcept { return pre.get(); }
    const std::vector<std::unique_ptr<Knob>>& sendKnobs() const noexcept { return sends; }
    NumberBox* inputBox() noexcept { return input.get(); }
    NumberBox* channelBox() noexcept { return channel.get(); }
    /** Where the track's MIDI goes (a MIDI track's). */
    HardwareControls* midiOut() noexcept { return hardware.get(); }
    /** The monitoring button for Auto, In or Off. */
    Toggle* monitorButton(Monitoring m) noexcept { return monitor[static_cast<std::size_t>(m)].get(); }
    /** The track's tuning settings (a MIDI track's, given the registry). */
    TrackTuningControls* tuningControls() noexcept { return tuning.get(); }
    bool feedsSidechain() const noexcept { return sidechainBadge; }

    void paint(juce::Graphics&) override;
    /** A ring round the arm button while the track is auto-armed. */
    void paintOverChildren(juce::Graphics&) override;
    void resized() override;
    void parentHierarchyChanged() override;

private:
    SessionController& session;
    Kind stripKind;
    int stripIndex;
    bool showSends = true;
    bool showIO = true;
    bool sidechainBadge = false;

    std::vector<std::unique_ptr<Knob>> sends;
    std::unique_ptr<Knob> pan;
    std::unique_ptr<Fader> volume;
    std::unique_ptr<NumberBox> volumeText;
    std::unique_ptr<Toggle> on, solo, arm, pre;
    std::unique_ptr<NumberBox> input, channel;
    std::array<std::unique_ptr<Toggle>, 3> monitor; // by Monitoring
    std::unique_ptr<HardwareControls> hardware;
    std::unique_ptr<TrackTuningControls> tuning;
};

} // namespace lattice::ui
