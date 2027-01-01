#include "engine/midiout/HardwareOut.h"

#include "devices/framework/DeviceTypes.h"
#include "tuning/external/TuningExport.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

namespace lattice
{

namespace
{
/** How often a glide's bend moves. */
constexpr double glideStepSeconds = 0.002;
/** The highest pitch MTS can say: note 127 and 16382/16384 of a semitone. */
constexpr double highestMts = 127.0 + 16382.0 / 16384.0;

double steadyNow() noexcept
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

double semitonesOf(double hz) noexcept
{
    return 69.0 + 12.0 * std::log2(hz / 440.0);
}

int sevenBits(float unit) noexcept
{
    return std::clamp(static_cast<int>(std::lround(unit * 127.0f)), 0, 127);
}
} // namespace

HardwareOut::HardwareOut(const TrackTuning& trackTuning) : tuning(trackTuning)
{
}

HardwareOut::~HardwareOut()
{
    // The audio thread is done with this: its notes end after the last message already queued.
    endVoices(std::max(steadyNow(), lastDue));
    if (outputs != nullptr)
        outputs->removeListener(this);
}

void HardwareOut::setOutputs(MidiOutputs* newOutputs)
{
    RT_ASSERT_NOT_AUDIO_THREAD();
    if (newOutputs == outputs)
        return;
    if (outputs != nullptr)
        outputs->removeListener(this);
    outputs = newOutputs;
    if (outputs != nullptr)
        outputs->addListener(this);
    connect();
}

void HardwareOut::setRoute(const Route& newRoute)
{
    RT_ASSERT_NOT_AUDIO_THREAD();
    auto next = newRoute;
    next.profile.repair();
    next.channel = std::clamp(next.channel, 1, 16);
    if (next == wanted)
        return;
    wanted = std::move(next);
    port = nullptr; // published again, whatever port it gets
    connect();
}

void HardwareOut::connect()
{
    auto next = outputs != nullptr && isRouted() ? outputs->open(wanted.port) : nullptr;
    const auto before = configs.published();
    const bool hadPort = before != nullptr && before->port != nullptr;
    if (next == nullptr ? !hadPort : next == port)
    {
        port = std::move(next);
        return;
    }
    port = std::move(next);
    auto config = std::make_shared<Config>();
    config->port = port;
    config->channel = wanted.channel - 1;
    config->profile = wanted.profile;
    configs.publish(std::move(config));
    sendSetup();
}

void HardwareOut::sendSetup()
{
    RT_ASSERT_NOT_AUDIO_THREAD();
    tableSent = false;
    if (port == nullptr)
        return;
    sendChannelSetup();
    followTuning();
}

void HardwareOut::sendChannelSetup()
{
    const auto& p = wanted.profile;
    if (!p.sendsSetup || (p.method != RetuneMethod::perNote && p.method != RetuneMethod::monoBend))
        return;
    const double now = steadyNow();
    const auto controller = [&](int channel, int number, int value) {
        OutgoingMidi m;
        m.due = now;
        m.bytes[0] = static_cast<std::uint8_t>(0xb0 | channel);
        m.bytes[1] = static_cast<std::uint8_t>(number);
        m.bytes[2] = static_cast<std::uint8_t>(value);
        m.size = 3;
        port->queue(m);
    };
    const auto registered = [&](int channel, int parameter, int value) {
        controller(channel, 101, 0);
        controller(channel, 100, parameter);
        controller(channel, 6, value);
        controller(channel, 38, 0);
        controller(channel, 101, 127); // and no parameter selected, so nothing later changes it
        controller(channel, 100, 127);
    };
    int first = wanted.channel - 1, last = first;
    if (p.method == RetuneMethod::perNote)
    {
        first = p.firstChannel - 1;
        last = p.lastChannel - 1;
        if (p.mpe)
            registered(0, 6, last - first + 1); // the MPE Configuration Message: a lower zone this wide
    }
    for (int c = first; c <= last; ++c)
        registered(c, 0, p.bendRange); // pitch bend sensitivity
    port->wake();
}

std::array<double, 128> HardwareOut::currentTable() const
{
    std::array<double, 128> t{};
    for (int n = 0; n < 128; ++n)
        t[static_cast<std::size_t>(n)] = tuning.hzFor(n);
    return t;
}

void HardwareOut::followTuning()
{
    RT_ASSERT_NOT_AUDIO_THREAD();
    configs.collect();
    if (port == nullptr || wanted.profile.method != RetuneMethod::mts)
        return;
    const auto now = currentTable();
    if (tableSent && now == sentTable)
        return;
    TuningTable table;
    table.hz = now;
    if (const auto& t = tuning.getTuning())
        table.name = t->name;
    if (tableSent && sounding.load(std::memory_order_relaxed) > 0)
    {
        std::vector<int> moved;
        for (int n = 0; n < 128; ++n)
            if (now[static_cast<std::size_t>(n)] != sentTable[static_cast<std::size_t>(n)])
                moved.push_back(n);
        for (auto& m : tuning_export::noteChanges(table, moved))
            port->sendSysex(std::move(m));
    }
    else
        port->sendSysex(tuning_export::bulkDump(table));
    sentTable = now;
    tableSent = true;
}

void HardwareOut::prepare(double newSampleRate)
{
    RT_ASSERT_NOT_AUDIO_THREAD();
    endVoices(std::max(steadyNow(), lastDue));
    sampleRate = newSampleRate;
    settledOn = nullptr;
    active = nullptr;
    configs.resetReader();
    channels.fill({});
    expression.reset();
    channelBend = 0.0f;
    lastDue = 0.0;
    glideOffset = 0.0;
    ending.store(false);
}

// --- Audio thread ---------------------------------------------------------------------------------------

void HardwareOut::send(int status, int channel, int data1, int data2, double due) noexcept
{
    OutgoingMidi m;
    m.due = due;
    m.bytes[0] = static_cast<std::uint8_t>(status | channel);
    m.bytes[1] = static_cast<std::uint8_t>(data1);
    m.bytes[2] = static_cast<std::uint8_t>(data2);
    m.size = status == 0xc0 || status == 0xd0 ? 2 : 3;
    active->port->queue(m);
    lastDue = std::max(lastDue, due);
    queued = true;
}

void HardwareOut::sendBend(int channel, double semitones, double due) noexcept
{
    const int value = std::clamp(8192 + static_cast<int>(std::lround(semitones / active->profile.bendRange * 8192.0)), 0, 16383);
    auto& c = channels[static_cast<std::size_t>(channel)];
    if (value == c.bend)
        return;
    c.bend = value;
    send(0xe0, channel, value & 0x7f, value >> 7, due);
}

void HardwareOut::sendToAll(const TimedMidi& e, double due) noexcept
{
    int first = active->channel, last = first;
    if (active->profile.method == RetuneMethod::perNote)
    {
        first = active->profile.mpe ? 0 : active->profile.firstChannel - 1; // MPE: the zone's own channel
        last = active->profile.mpe ? 0 : active->profile.lastChannel - 1;
    }
    for (int c = first; c <= last; ++c)
        send(e.bytes[0] & 0xf0, c, e.bytes[1], e.bytes[2], due);
}

bool HardwareOut::pitchOf(const Voice& v, double& semitones) const noexcept
{
    double steps = 0.0, cents = 0.0;
    tuning.bendOffsets(channelBend, steps, cents);
    if (v.perNote)
        steps += expression.steps(v.sourceChannel);
    const double hz = tuning.hzAt(v.note + steps, cents);
    if (hz <= 0.0)
        return false;
    semitones = semitonesOf(hz);
    return true;
}

HardwareOut::Voice* HardwareOut::newestVoice() noexcept
{
    Voice* found = nullptr;
    for (auto& v : voices)
        if (v.on && (found == nullptr || v.started > found->started))
            found = &v;
    return found;
}

HardwareOut::Voice* HardwareOut::oldestVoice() noexcept
{
    Voice* found = nullptr;
    for (auto& v : voices)
        if (v.on && (found == nullptr || v.started < found->started))
            found = &v;
    return found;
}

int HardwareOut::chooseChannel(double due) noexcept
{
    const int first = active->profile.firstChannel - 1, last = active->profile.lastChannel - 1;
    int best = -1;
    for (int c = first; c <= last; ++c)
        if (const auto& channel = channels[static_cast<std::size_t>(c)];
            channel.notes == 0 && (best < 0 || channel.released < channels[static_cast<std::size_t>(best)].released))
            best = c;
    if (best >= 0)
        return best;
    auto* oldest = oldestVoice();
    const int freed = oldest->outChannel;
    stop(*oldest, 64, due);
    return freed;
}

void HardwareOut::forget(Voice& v) noexcept
{
    v.on = false;
    sounding.fetch_sub(1, std::memory_order_relaxed);
    auto& c = channels[v.outChannel];
    --c.notes;
    c.released = ++clock;
}

void HardwareOut::stop(Voice& v, int velocity, double due) noexcept
{
    forget(v);
    send(0x80, v.outChannel, v.outNote, velocity, due);
}

void HardwareOut::endVoices(double due) noexcept
{
    if (active == nullptr || active->port == nullptr)
        return; // nothing ever started
    const auto* heard = isMono() ? newestVoice() : nullptr;
    for (auto& v : voices)
        if (v.on)
        {
            if (!isMono() || &v == heard)
                stop(v, 64, due);
            else
                forget(v); // held silently under the one that sounds
        }
    glideOffset = 0.0;
    if (queued)
        active->port->wake();
    queued = false;
}

void HardwareOut::noteOn(const TimedMidi& e, double due) noexcept
{
    const auto& p = active->profile;
    Voice v;
    v.on = true;
    v.perNote = PerNoteExpression::isPerNote(e);
    v.sourceChannel = e.bytes[0] & 0x0f;
    v.note = e.bytes[1];
    v.velocity = e.bytes[2];
    v.outChannel = static_cast<std::uint8_t>(active->channel);
    v.outNote = e.bytes[1];
    double semitones = 0.0;
    if (p.method != RetuneMethod::none)
    {
        bool reachable = pitchOf(v, semitones);
        if (p.method == RetuneMethod::mts)
            reachable = reachable && semitones >= 0.0 && semitones <= highestMts;
        else if (reachable)
        {
            // The nearest semitone to its pitch before any bend, so slides have room both ways.
            const double hz = tuning.hzFor(v.note);
            const double base = std::clamp(std::round(hz > 0.0 ? semitonesOf(hz) : semitones), 0.0, 127.0);
            reachable = std::abs(semitones - base) <= p.bendRange;
            v.outNote = static_cast<std::uint8_t>(base);
        }
        if (!reachable)
        {
            unreachable.fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }

    if (p.method == RetuneMethod::perNote)
        v.outChannel = static_cast<std::uint8_t>(chooseChannel(due));
    auto* slot = std::find_if(voices.data(), voices.data() + voices.size(), [](const Voice& x) { return !x.on; });
    if (slot == voices.data() + voices.size()) // 128 held: the oldest makes way
    {
        slot = oldestVoice();
        if (isMono())
            forget(*slot);
        else
            stop(*slot, 64, due);
    }

    // Mono: what sounds now ends once the new note has begun, so the synth plays it legato; but
    // the same key has to go up before it can go down again.
    const Voice* before = isMono() ? newestVoice() : nullptr;
    bool endBefore = before != nullptr;
    const Voice ended = before != nullptr ? *before : Voice{};
    if (bends())
    {
        double from = 0.0;
        if (before != nullptr && p.glideMs > 0.0 && pitchOf(*before, from))
        {
            glideOffset += from - semitones;
            glideStep = std::abs(glideOffset) * glideStepSeconds / (p.glideMs * 0.001);
        }
        else
            glideOffset = 0.0;
        if (endBefore && ended.outNote == v.outNote)
        {
            send(0x80, ended.outChannel, ended.outNote, 64, due);
            endBefore = false;
        }
        sendBend(v.outChannel, semitones + glideOffset - v.outNote, due);
    }
    if (v.perNote && p.method == RetuneMethod::perNote)
    {
        // The channel starts with this note's expression, not the last one's.
        send(0xb0, v.outChannel, 74, sevenBits(expression.timbreOf(v.sourceChannel)), due);
        send(0xd0, v.outChannel, sevenBits(expression.pressureOf(v.sourceChannel)), 0, due);
    }
    v.started = ++clock;
    *slot = v;
    sounding.fetch_add(1, std::memory_order_relaxed);
    ++channels[v.outChannel].notes;
    send(0x90, v.outChannel, v.outNote, v.velocity, due);
    if (endBefore)
        send(0x80, ended.outChannel, ended.outNote, 64, due);
}

void HardwareOut::noteOff(const TimedMidi& e, double due) noexcept
{
    Voice* v = nullptr;
    for (auto& x : voices) // the one struck first
        if (x.on && x.note == e.bytes[1] && x.sourceChannel == (e.bytes[0] & 0x0f) && (v == nullptr || x.started < v->started))
            v = &x;
    if (v == nullptr)
        return;
    const int velocity = (e.bytes[0] & 0xf0) == 0x80 ? e.bytes[2] : 64;
    if (!isMono())
    {
        stop(*v, velocity, due);
        return;
    }

    const bool heard = v == newestVoice();
    forget(*v);
    if (!heard)
        return;
    glideOffset = 0.0;
    const auto* under = newestVoice();
    double semitones = 0.0;
    if (under == nullptr || !pitchOf(*under, semitones))
    {
        send(0x80, v->outChannel, v->outNote, velocity, due);
        return;
    }
    const bool sameKey = under->outNote == v->outNote;
    if (sameKey)
        send(0x80, v->outChannel, v->outNote, velocity, due);
    sendBend(under->outChannel, semitones - under->outNote, due);
    send(0x90, under->outChannel, under->outNote, under->velocity, due);
    if (!sameKey)
        send(0x80, v->outChannel, v->outNote, velocity, due);
}

void HardwareOut::retune(double due) noexcept
{
    if (!bends() || sounding.load(std::memory_order_relaxed) == 0)
        return;
    const Voice* only = isMono() ? newestVoice() : nullptr;
    for (const auto& v : voices)
    {
        double semitones = 0.0;
        if (v.on && (only == nullptr || &v == only) && pitchOf(v, semitones))
            sendBend(v.outChannel, semitones + glideOffset - v.outNote, due);
    }
}

void HardwareOut::glideTo(double sample, double firstDue) noexcept
{
    while (glideOffset != 0.0 && glideWait < sample)
    {
        glideOffset = glideOffset > 0.0 ? std::max(0.0, glideOffset - glideStep) : std::min(0.0, glideOffset + glideStep);
        retune(firstDue + glideWait / sampleRate);
        glideWait += glideStepSeconds * sampleRate;
    }
}

void HardwareOut::take(const TimedMidi& e, double due) noexcept
{
    const int status = e.bytes[0] & 0xf0;
    const int source = e.bytes[0] & 0x0f;
    if (isNoteOn(e))
        noteOn(e, due);
    else if (isNoteOff(e))
        noteOff(e, due);
    else if (expression.handle(e))
    {
        // One note's own: its bend is part of its pitch; its pressure and timbre go to its channel.
        if (status == 0xe0)
            retune(due);
        else if (active->profile.method == RetuneMethod::perNote)
            for (const auto& v : voices)
                if (v.on && v.perNote && v.sourceChannel == source)
                    send(status, v.outChannel, e.bytes[1], e.bytes[2], due);
    }
    else if (status == 0xf0 || (e.flags & TimedMidi::perNote) != 0)
    {
        // Nothing a synth is sent.
    }
    else if (status == 0xe0 && bends())
    {
        channelBend = std::clamp(static_cast<float>(((e.bytes[2] << 7) | e.bytes[1]) - 8192) / 8191.0f, -1.0f, 1.0f);
        retune(due);
    }
    else if (status == 0xa0)
    {
        for (const auto& v : voices)
            if (v.on && v.note == e.bytes[1] && v.sourceChannel == source)
            {
                if (active->profile.method == RetuneMethod::perNote)
                    send(0xd0, v.outChannel, e.bytes[2], 0, due);
                else
                    send(0xa0, v.outChannel, v.outNote, e.bytes[2], due);
            }
    }
    else
        sendToAll(e, due);
}

void HardwareOut::process(const TimedMidi* events, int count, int numSamples, double firstDue) noexcept
{
    if (const auto* latest = configs.latest(); latest != settledOn)
    {
        endVoices(std::max(firstDue, lastDue)); // on the port they were played on
        channels.fill({});
        settledOn = latest;
        active = latest->object.get();
        configs.settle(latest);
    }
    if (ending.exchange(false, std::memory_order_relaxed))
        endVoices(firstDue);
    if (active == nullptr || active->port == nullptr)
        return;

    retune(firstDue); // the tuning may have changed while notes are held
    for (int i = 0; i < count; ++i)
    {
        const int at = events[i].sampleOffset;
        glideTo(at, firstDue);
        const double before = glideOffset;
        take(events[i], firstDue + at / sampleRate);
        if (glideOffset != before)
            glideWait = at + glideStepSeconds * sampleRate;
    }
    glideTo(numSamples, firstDue);
    glideWait = std::max(0.0, glideWait - numSamples);

    if (queued)
        active->port->wake();
    queued = false;
}

} // namespace lattice
