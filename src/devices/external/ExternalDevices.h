#pragma once

#include "devices/dsp/DelayLine.h"
#include "devices/external/LatencyProbe.h"
#include "devices/framework/StudioDevice.h"
#include "engine/midiout/HardwareOut.h"

#include <atomic>
#include <vector>

namespace lattice
{

/** STATE properties of the external devices. Audio channels are the interface's, from 0; absent or -1
    is none. (External Instrument also has a HARDWARE child: HardwareProfile.) */
namespace externalIds
{
inline const juce::Identifier port{"port"};       // a MIDI output's name
inline const juce::Identifier channel{"channel"}; // 1 to 16
inline const juce::Identifier inputLeft{"inputLeft"}, inputRight{"inputRight"};
inline const juce::Identifier outputLeft{"outputLeft"}, outputRight{"outputRight"};
} // namespace externalIds

/** One of the STATE's interface channels: -1 for anything that can't be one. */
int interfaceChannelFrom(const juce::ValueTree& state, const juce::Identifier& id);

/** What both external devices do: a stereo return from the interface's inputs, and a latency made of
    the interface's round trip and the hardware's own delay (a parameter), which the probe measures. */
class ExternalDevice : public StudioDevice
{
public:
    static constexpr float minLatencyMs = -100.0f, maxLatencyMs = 400.0f;

    /** Message thread: measures the hardware's delay. Poll probe().state(); once it's done,
        measuredLatencyMs() is the value for the latency parameter. */
    LatencyProbe& probe() noexcept { return prober; }
    float measuredLatencyMs() const noexcept;
    /** Whether it has audio coming back (an input chosen). */
    bool hasReturn() const noexcept { return returnLeft.load(std::memory_order_relaxed) >= 0 || returnRight.load(std::memory_order_relaxed) >= 0; }

    void applyDocumentValue(int index, const juce::var* documentValue) override;
    int latencyReserve() const noexcept override;

protected:
    ExternalDevice(const juce::String& type, const juce::String& displayName, DeviceKind what, std::vector<ParameterSpec> specs,
                   int latencyParameter, const InterfaceTiming* interfaceTiming);

    /** The interface's part of the latency. */
    virtual int roundTrip(const InterfaceTiming& t) const noexcept = 0;
    void prepare(double sampleRate, int maxBlockSize) override;
    void stateChanged(const juce::ValueTree& state) override;

    /** Audio thread: the two sides of the return this block (null: silence). One input alone plays
        on both sides. */
    void findReturn(const DeviceTimeInfo& time, const float*& left, const float*& right) const noexcept LATTICE_NONBLOCKING;
    static float gainOf(float db) noexcept LATTICE_NONBLOCKING;

private:
    int wantedLatency() const noexcept;

    const int latencyIndex;
    const InterfaceTiming* const timing;
    std::atomic<int> returnLeft{-1}, returnRight{-1};
    LatencyProbe prober;
};

/** Instrument "lattice.externalInstrument" (docs/07-m6-plugins-external.md, 6d): plays a hardware
    synth in the track's tuning through a MIDI output (HardwareOut), and brings its sound back from
    the audio interface.

    With a return, notes go out as soon as they steadily can, and the device's latency is how long
    their sound takes to come back, so delay compensation lines everything else up with it. With none
    (the synth is heard another way) notes wait to be in time with what the computer plays. */
class ExternalInstrumentDevice final : public ExternalDevice
{
public:
    static constexpr const char* typeId = "lattice.externalInstrument";
    struct Param
    {
        enum : std::uint8_t
        {
            gain, latency, numParams
        };
    };
    /** The note the probe plays. */
    static constexpr int probeNote = 60;

    explicit ExternalInstrumentDevice(const DeviceCreateContext& context);

    HardwareOut& hardware() noexcept { return synth; }

    void processInChain(DeviceBuffers& io, const DeviceTimeInfo& time) noexcept override;
    void releaseAllNotes() noexcept override { synth.endNotes(); }
    void tuningMayHaveChanged() override { synth.followTuning(); }

protected:
    int roundTrip(const InterfaceTiming& t) const noexcept override { return hasReturn() ? t.midiRoundTrip() : 0; }
    void prepare(double sampleRate, int maxBlockSize) override;
    void process(DeviceBuffers& io, const DeviceTimeInfo& time) noexcept override;
    void stateChanged(const juce::ValueTree& state) override;

private:
    HardwareOut synth;
    dsp::LinearRamp gain;
    bool pinging = false; // the probe's note is down
};

/** Audio effect "lattice.externalEffect": sends the track's audio out of the interface to an
    outboard effect and brings it back, lined up with the rest. */
class ExternalEffectDevice final : public ExternalDevice
{
public:
    static constexpr const char* typeId = "lattice.externalEffect";
    struct Param
    {
        enum : std::uint8_t
        {
            sendGain, returnGain, mix, latency, numParams
        };
    };

    explicit ExternalEffectDevice(const DeviceCreateContext& context);

protected:
    int roundTrip(const InterfaceTiming& t) const noexcept override { return hasReturn() ? t.audioRoundTrip() : 0; }
    void prepare(double sampleRate, int maxBlockSize) override;
    void process(DeviceBuffers& io, const DeviceTimeInfo& time) noexcept override;
    void reset() noexcept override;
    void stateChanged(const juce::ValueTree& state) override;

private:
    std::atomic<int> sendLeft{-1}, sendRight{-1};
    juce::AudioBuffer<float> sendBuffer; // the chunk's
    ExternalSend send;
    dsp::DelayLine dry[2];
    dsp::LinearRamp sendGain, wetGain, dryGain;
};

} // namespace lattice
