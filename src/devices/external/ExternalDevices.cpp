#include "devices/external/ExternalDevices.h"

#include <algorithm>
#include <cmath>

namespace lattice
{

namespace
{
/** An interface channel from a STATE node: none for anything that can't be one. */
int channelFrom(const juce::ValueTree& state, const juce::Identifier& id)
{
    const auto text = state.getProperty(id, -1).toString();
    const int channel = text.containsOnly("0123456789") && text.isNotEmpty() && text.length() < 6 ? text.getIntValue() : -1;
    return channel;
}

ParameterSpec latencySpec(const juce::String& id)
{
    return ParameterSpec::continuous(id, "Hardware Latency", ExternalDevice::minLatencyMs, ExternalDevice::maxLatencyMs, 0.0f,
                                     ParamUnit::Milliseconds)
        .notModulatable();
}

std::vector<ParameterSpec> instrumentSpecs()
{
    return {ParameterSpec::continuous("extInst.gain", "Gain", -70.0f, 24.0f, 0.0f, ParamUnit::Decibels).withCentre(0.0f).inGroup("External"),
            latencySpec("extInst.latency").inGroup("External")};
}

std::vector<ParameterSpec> effectSpecs()
{
    return {ParameterSpec::continuous("extFx.send", "Send", -70.0f, 24.0f, 0.0f, ParamUnit::Decibels).withCentre(0.0f).inGroup("External"),
            ParameterSpec::continuous("extFx.return", "Return", -70.0f, 24.0f, 0.0f, ParamUnit::Decibels).withCentre(0.0f).inGroup("External"),
            ParameterSpec::continuous("extFx.mix", "Dry/Wet", 0.0f, 1.0f, 1.0f, ParamUnit::Percent).inGroup("External"),
            latencySpec("extFx.latency").inGroup("External")};
}
} // namespace

// --- ExternalDevice ---------------------------------------------------------------------------------------

ExternalDevice::ExternalDevice(const juce::String& type, const juce::String& displayName, DeviceKind deviceKind,
                               std::vector<ParameterSpec> specs, int latencyParameter, const InterfaceTiming* interfaceTiming)
    : StudioDevice(type, displayName, deviceKind, std::move(specs)), latencyIndex(latencyParameter), timing(interfaceTiming)
{
}

float ExternalDevice::gainOf(float db) noexcept
{
    return db <= -69.95f ? 0.0f : std::pow(10.0f, db / 20.0f);
}

int ExternalDevice::wantedLatency() const noexcept
{
    if (!hasReturn())
        return 0; // nothing comes back to wait for
    const int own = static_cast<int>(std::lround(value(latencyIndex) * 0.001 * sampleRate()));
    return std::max(0, own + (timing != nullptr ? roundTrip(*timing) : 0));
}

int ExternalDevice::latencyReserve() const noexcept
{
    // Any setting of the parameter, and a return chosen later.
    return static_cast<int>((maxLatencyMs - minLatencyMs) * 0.001 * sampleRate()) + (timing != nullptr ? timing->audioRoundTrip() : 0);
}

void ExternalDevice::prepare(double rate, int)
{
    prober.prepare(rate);
    setLatency(wantedLatency());
}

void ExternalDevice::applyDocumentValue(int index, const juce::var* documentValue)
{
    StudioDevice::applyDocumentValue(index, documentValue);
    if (index == latencyIndex)
        changeLatency(wantedLatency()); // (the builder sees it change and has the delays follow)
}

void ExternalDevice::stateChanged(const juce::ValueTree& state)
{
    returnLeft = channelFrom(state, externalIds::inputLeft);
    returnRight = channelFrom(state, externalIds::inputRight);
    changeLatency(wantedLatency());
}

float ExternalDevice::measuredLatencyMs() const noexcept
{
    const int outside = prober.result() - (timing != nullptr ? roundTrip(*timing) : 0);
    return std::clamp(static_cast<float>(outside / sampleRate() * 1000.0), minLatencyMs, maxLatencyMs);
}

void ExternalDevice::findReturn(const DeviceTimeInfo& time, const float*& left, const float*& right) const noexcept
{
    left = right = nullptr;
    if (time.io == nullptr)
        return;
    const auto find = [&](int channel) {
        const auto* in = time.io->input(channel);
        return in != nullptr ? in + time.sidechainOffset : nullptr;
    };
    const int l = returnLeft.load(std::memory_order_relaxed), r = returnRight.load(std::memory_order_relaxed);
    left = find(l >= 0 ? l : r);
    right = find(r >= 0 ? r : l);
}

// --- ExternalInstrumentDevice -----------------------------------------------------------------------------

ExternalInstrumentDevice::ExternalInstrumentDevice(const DeviceCreateContext& context)
    : ExternalDevice(typeId, "External Instrument", DeviceKind::Instrument, instrumentSpecs(), Param::latency, context.interfaceTiming),
      synth(*context.tuning)
{
    synth.setOutputs(context.midiOutputs);
}

void ExternalInstrumentDevice::prepare(double rate, int maxBlockSize)
{
    ExternalDevice::prepare(rate, maxBlockSize);
    synth.prepare(rate);
    gain.prepare(rate, 0.02);
    gain.setImmediately(gainOf(value(Param::gain)));
    pinging = false;
}

void ExternalInstrumentDevice::stateChanged(const juce::ValueTree& state)
{
    ExternalDevice::stateChanged(state);
    HardwareOut::Route route;
    route.port = state[externalIds::port].toString();
    route.channel = juce::jlimit(1, 16, static_cast<int>(state.getProperty(externalIds::channel, 1)));
    route.profile = HardwareProfile::fromTree(state.getChildWithName(HardwareProfile::nodeType));
    synth.setRoute(route);
}

void ExternalInstrumentDevice::processInChain(DeviceBuffers& io, const DeviceTimeInfo& time) noexcept
{
    double due = static_cast<double>(time.blockStartSample) / time.sampleRate; // outside an engine
    if (time.io != nullptr)
    {
        due = time.io->chunkSeconds + time.sidechainOffset / time.sampleRate;
        due += hasReturn() ? time.io->bufferSeconds : time.io->outputSeconds + time.mixDelaySeconds;
    }

    auto& p = probe();
    if (p.update())
    {
        TimedMidi on;
        on.bytes[0] = 0x90;
        on.bytes[1] = probeNote;
        on.bytes[2] = 127;
        on.size = 3;
        synth.process(&on, 1, io.numSamples, due);
        pinging = true;
    }
    else if (pinging && !p.isListening())
    {
        synth.endNotes();
        synth.process(nullptr, 0, io.numSamples, due);
        pinging = false;
    }
    else if (isEnabled() && !p.isRunning() && io.midiIn != nullptr)
        synth.process(io.midiIn->events, io.midiIn->count, io.numSamples, due);
    else
    {
        // Switched off (StudioDevice wouldn't call process()), or being measured: no note stays on.
        if (!p.isRunning())
            synth.endNotes();
        synth.process(nullptr, 0, io.numSamples, due);
    }
    if (p.isRunning())
    {
        const float *left = nullptr, *right = nullptr;
        findReturn(time, left, right);
        p.listen(left, right, io.numSamples);
    }
    StudioDevice::processInChain(io, time);
}

void ExternalInstrumentDevice::process(DeviceBuffers& io, const DeviceTimeInfo& time) noexcept
{
    const float *left = nullptr, *right = nullptr;
    findReturn(time, left, right);
    gain.setTarget(gainOf(value(Param::gain)));
    for (int i = 0; i < io.numSamples; ++i)
    {
        const float g = gain.next();
        io.channels[0][i] = left != nullptr ? left[i] * g : 0.0f;
        io.channels[1][i] = right != nullptr ? right[i] * g : 0.0f;
    }
}

// --- ExternalEffectDevice -----------------------------------------------------------------------------------

ExternalEffectDevice::ExternalEffectDevice(const DeviceCreateContext& context)
    : ExternalDevice(typeId, "External Audio Effect", DeviceKind::AudioEffect, effectSpecs(), Param::latency, context.interfaceTiming)
{
}

void ExternalEffectDevice::prepare(double rate, int maxBlockSize)
{
    ExternalDevice::prepare(rate, maxBlockSize);
    sendBuffer.setSize(2, maxBlockSize, false, true, false);
    sendBuffer.clear();
    for (int ch = 0; ch < 2; ++ch)
    {
        send.channels[ch] = sendBuffer.getReadPointer(ch);
        dry[ch].prepare(latencySamples() + latencyReserve() + 1);
    }
    for (auto* ramp : {&sendGain, &wetGain, &dryGain})
        ramp->prepare(rate, 0.02);
    const float mix = value(Param::mix);
    sendGain.setImmediately(gainOf(value(Param::sendGain)));
    wetGain.setImmediately(mix * gainOf(value(Param::returnGain)));
    dryGain.setImmediately(1.0f - mix);
}

void ExternalEffectDevice::reset() noexcept
{
    dry[0].reset();
    dry[1].reset();
}

void ExternalEffectDevice::stateChanged(const juce::ValueTree& state)
{
    ExternalDevice::stateChanged(state);
    sendLeft = channelFrom(state, externalIds::outputLeft);
    sendRight = channelFrom(state, externalIds::outputRight);
}

void ExternalEffectDevice::process(DeviceBuffers& io, const DeviceTimeInfo& time) noexcept
{
    const int n = io.numSamples, start = time.sidechainOffset;
    auto& p = probe();
    const bool ping = p.update();

    // Out. A rack runs the chunk in pieces; the engine takes the whole chunk once, at the end.
    if (start + n <= sendBuffer.getNumSamples())
    {
        if (start == 0 && time.io != nullptr)
        {
            sendBuffer.clear();
            send.outputs[0] = sendLeft.load(std::memory_order_relaxed);
            send.outputs[1] = sendRight.load(std::memory_order_relaxed);
            time.io->send(send);
        }
        // Switching the device off fades the send as StudioDevice fades its output.
        sendGain.setTarget(isEnabled() ? gainOf(value(Param::sendGain)) : 0.0f);
        float* out[2] = {sendBuffer.getWritePointer(0) + start, sendBuffer.getWritePointer(1) + start};
        for (int i = 0; i < n; ++i)
        {
            const float g = sendGain.next();
            out[0][i] = io.channels[0][i] * g;
            out[1][i] = io.channels[1][i] * g;
        }
        if (p.isRunning()) // being measured: only the click
            for (int ch = 0; ch < 2; ++ch)
            {
                std::fill_n(out[ch], n, 0.0f);
                if (ping)
                    std::fill_n(out[ch], std::min(n, 8), 0.5f);
            }
    }

    // Back.
    const float* in[2] = {nullptr, nullptr};
    findReturn(time, in[0], in[1]);
    p.listen(in[0], in[1], n);
    const float mix = value(Param::mix);
    wetGain.setTarget(mix * gainOf(value(Param::returnGain)));
    dryGain.setTarget(1.0f - mix);
    const int delay = std::min(latencySamples(), dry[0].capacity());
    for (int i = 0; i < n; ++i)
    {
        const float wet = wetGain.next(), straight = dryGain.next();
        for (int ch = 0; ch < 2; ++ch)
        {
            dry[ch].push(io.channels[ch][i]);
            io.channels[ch][i] = (in[ch] != nullptr ? in[ch][i] * wet : 0.0f) + dry[ch].tap(delay) * straight;
        }
    }
}

} // namespace lattice
