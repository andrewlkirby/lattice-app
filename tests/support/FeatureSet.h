#pragma once

// A set that uses every kind of thing the set format can hold: what the fuzz tests damage, and what
// the saved set of each format version (tests/data/sets) is made from.

#include "core/model/LiveSet.h"
#include "devices/effects/Compressor.h"
#include "devices/external/ExternalDevices.h"
#include "devices/effects/EqEight.h"
#include "devices/effects/Limiter.h"
#include "devices/effects/Reverb.h"
#include "devices/instruments/Sampler.h"
#include "hosting/PluginHost.h"
#include "support/FactoryPresets.h"

namespace lattice::test
{

/** Replaces the set: a group of two tracks, a rack with macros and mappings, a Drum Rack, a sidechain,
    sends, scenes with their own tempo and signature, clips with follow actions, and a plugin that
    isn't installed anywhere (so it loads the same on every machine). */
inline void buildFeatureSet(LiveSet& set)
{
    set.resetToDefault(5, 3);
    set.setTempo(97.5);
    set.setTimeSignature(7, 8);
    set.setGlobalQuantization(Quantization::Half);
    set.setMetronomeVolumeDb(-9.0);
    set.setFixedRecordBars(2);
    set.setMasterVolumeDb(-1.5);

    while (set.numReturns() < 2)
        set.addReturn();
    set.insertDevice(LiveSet::chainOf(set.returnTrack(0)), -1, ReverbDevice::typeId);
    set.setReturnPreFader(1, true);
    set.insertDevice(LiveSet::chainOf(set.master()), -1, LimiterDevice::typeId);

    const auto emptyChain = [&set](int track) {
        auto chain = LiveSet::chainOf(set.track(track));
        while (chain.getNumChildren() > 0)
            set.removeDevice(chain.getChild(0));
        return chain;
    };

    // 0: a synth on its own tuning, ducked by track 2.
    set.setTrackName(0, "Lead");
    set.setTrackTuning(0, "builtin.colundi");
    set.setTrackNoteOffset(0, -3);
    set.setTrackBendMode(0, 1);
    set.setTrackBendRangeSteps(0, 5.0);
    set.setSendLevel(0, 0, -12.0);
    set.setHighlight(set.track(0), {0, 3, 7});
    auto eq = set.insertDevice(LiveSet::chainOf(set.track(0)), -1, EqEightDevice::typeId);
    set.setDeviceEnabled(eq, false);
    set.setDeviceName(eq, "Tilt");
    auto comp = set.insertDevice(LiveSet::chainOf(set.track(0)), -1, CompressorDevice::typeId);
    set.setDeviceParameter(comp, "comp.sidechain", 1.0);
    comp.getOrCreateChildWithName(ids::deviceState, set.undoManager())
        .setProperty(ids::sidechainTrack, static_cast<juce::int64>(set.trackId(2)), set.undoManager());

    // 1 and 2: an Instrument Rack with macros and mappings, and a Drum Rack.
    for (const auto& preset : factoryPresets())
    {
        if (preset.name == "Colundi Arp Chords")
            preset.build(set, emptyChain(1));
        else if (preset.name == "Colundi Kit")
            preset.build(set, emptyChain(2));
    }

    // 3: a sampler whose file isn't there.
    auto sampler = set.insertDevice(emptyChain(3), -1, SamplerDevice::typeId);
    sampler.getOrCreateChildWithName(ids::deviceState, set.undoManager()).setProperty("file", "Samples/missing.wav", set.undoManager());

    // 4: a plugin that isn't installed, with saved state and a page.
    hosting::scan::ScannedPlugin plugin;
    plugin.description.name = "Absent Synth";
    plugin.description.pluginFormatName = "CLAP";
    plugin.description.manufacturerName = "Nobody";
    plugin.description.fileOrIdentifier = "absent.clap";
    plugin.description.isInstrument = true;
    plugin.description.uniqueId = 1234;
    plugin.midiInputs = 1;
    plugin.midiOutputs = 0;
    plugin.mpe = 1;
    auto hosted = set.insertDevice(emptyChain(4), -1, pluginTypes::instrument);
    hosting::PluginHost::describeDevice(set, hosted, plugin);
    hosted.getChildWithName(ids::deviceState).setProperty(pluginTypes::data, "TGF0dGljZQ==", set.undoManager());
    hosted.getChildWithName(ids::deviceState).setProperty(pluginTypes::configured, "1 2", set.undoManager());
    set.setDeviceParameter(hosted, "1", 0.25);

    // Hardware (6d): 3 has a MIDI output for when it has no instrument, and an outboard effect; 4 an
    // External Instrument behind the plugin. Nothing by these names is connected.
    set.setTrackMidiOutput(3, "Absent Synth Port");
    set.setTrackMidiOutputChannel(3, 7);
    HardwareProfile profile;
    profile.name = "Mono Bass";
    profile.method = RetuneMethod::monoBend;
    profile.bendRange = 12;
    profile.glideMs = 40.0;
    set.track(3).appendChild(profile.toTree(), set.undoManager());
    auto outboard = set.insertDevice(LiveSet::chainOf(set.track(3)), -1, ExternalEffectDevice::typeId);
    set.setDeviceParameter(outboard, "extFx.mix", 0.5);
    set.setDeviceParameter(outboard, "extFx.latency", 2.5);
    auto outboardState = outboard.getChildWithName(ids::deviceState);
    outboardState.setProperty(externalIds::outputLeft, 2, set.undoManager());
    outboardState.setProperty(externalIds::outputRight, 3, set.undoManager());
    outboardState.setProperty(externalIds::inputLeft, 2, set.undoManager());
    outboardState.setProperty(externalIds::inputRight, 3, set.undoManager());
    auto hardware = set.insertDevice(LiveSet::chainOf(set.track(4)), -1, ExternalInstrumentDevice::typeId);
    auto hardwareState = hardware.getChildWithName(ids::deviceState);
    hardwareState.setProperty(externalIds::port, "Absent Synth Port", set.undoManager());
    hardwareState.setProperty(externalIds::channel, 2, set.undoManager());
    profile.name = {};
    profile.method = RetuneMethod::perNote;
    hardwareState.appendChild(profile.toTree(), set.undoManager());

    // Clips, on every track.
    for (int t = 0; t < 5; ++t)
        for (int s = 0; s < 2; ++s)
        {
            auto clip = set.createClip(t, s, 7.0, "Clip " + juce::String(t) + "." + juce::String(s));
            for (int i = 0; i < 6; ++i)
            {
                NoteData n;
                n.pitch = 36 + (i * 7 + t * 5) % 48;
                n.start = i * 0.5;
                n.length = 0.4;
                n.velocity = 60 + i * 10;
                set.addNote(clip, n);
            }
        }
    auto clip = set.clip(0, 0);
    set.setClipLoop(clip, 1.0, 5.5);
    set.setClipTimeSignature(clip, 3, 4);
    set.setHighlight(clip, {1, 5});
    set.setClipProperty(clip, ids::followA, static_cast<int>(FollowAction::Next));
    set.setClipProperty(clip, ids::followChanceA, 62.5);
    set.setClipProperty(clip, ids::launchMode, static_cast<int>(LaunchMode::Gate));

    set.setSceneName(1, "Chorus");
    set.setSceneTempo(1, 140.0);
    set.setSceneTimeSignature(2, 3, 4);
    set.setHasStopButton(3, 2, false);
    set.setTrackPan(1, 0.25);
    set.setTrackMonitoring(1, Monitoring::In);
    set.setTrackMidiChannel(1, 3);
    set.groupTracks(1, 2);
}

} // namespace lattice::test
