#include "tools/TuningVerifier.h"

#include "devices/external/ExternalDevices.h"
#include "tools/PitchDetector.h"

#include <algorithm>
#include <cmath>

namespace lattice
{
namespace
{
constexpr double noiseSeconds = 0.15;   // listening to how loud it is at rest
constexpr double calmSeconds = 0.05;    // this long quiet: the last note is over
constexpr double longestTail = 5.0;     // a longer release isn't waited for
constexpr double answerSeconds = 1.5;   // nothing by then: silent
constexpr double settleSeconds = 0.2;   // an attack's pitch often isn't steady
constexpr double ringSeconds = 4.0;
constexpr int silentToGiveUp = 3;
constexpr double unsteady = 0.25;       // pitch::Result::unevenness

double centsBetween(double a, double b) { return 1200.0 * std::log2(a / b); }

float peakOf(const std::vector<float>& l, const std::vector<float>& r, std::int64_t from, std::int64_t to)
{
    float peak = 0.0f;
    for (auto i = static_cast<std::size_t>(std::max<std::int64_t>(0, from)); i < static_cast<std::size_t>(std::max<std::int64_t>(0, to)); ++i)
        peak = std::max({peak, std::abs(l[i]), std::abs(r[i])});
    return peak;
}

/** How long to listen once it's steady: enough periods for a fine answer. */
double listenSeconds(double hz) { return hz > 0.0 && hz < 80.0 ? 0.8 : 0.4; }

juce::ValueTree findDevice(const juce::ValueTree& tree, const juce::String& type)
{
    if (tree[ids::deviceType].toString() == type)
        return tree;
    for (const auto& child : tree)
        if (auto found = findDevice(child, type); found.isValid())
            return found;
    return {};
}
} // namespace

double TuningVerifier::Note::cents() const
{
    return heardHz > 0.0 && expectedHz > 0.0 ? centsBetween(heardHz, expectedHz) : 0.0;
}

bool TuningVerifier::Bend::isOff() const
{
    const double off = std::abs(heardCents - expectedCents);
    return outcome == Outcome::measured && off > 1.0 && off > std::abs(expectedCents) * 0.03;
}

TuningVerifier::TuningVerifier(SessionController& s, JobPool* pool) : session(s), jobs(pool) {}

TuningVerifier::~TuningVerifier()
{
    onChange = nullptr;
    stop();
}

juce::ValueTree TuningVerifier::externalInstrument() const
{
    const int t = index();
    return t >= 0 ? findDevice(LiveSet::chainOf(session.set().track(t)), ExternalInstrumentDevice::typeId) : juce::ValueTree();
}

juce::String TuningVerifier::start(int trackIndex, const Settings& wanted)
{
    stop();
    if (trackIndex < 0 || trackIndex >= session.set().numTracks() || session.set().isGroupTrack(trackIndex))
        return "Choose a track with an instrument first.";
    session.flush();
    processor = session.processorForTrack(trackIndex);
    const auto chain = processor != nullptr ? processor->chain() : nullptr;
    if (chain == nullptr || !chain->hasInstrument)
        return "This track has no instrument. To check a synth on a cable, use an External Instrument with its audio coming back.";
    if (session.transport().playing)
        return "Stop playback first: the clips would be heard too.";

    track = session.set().trackId(trackIndex);
    const auto& tuning = processor->tuning();
    sampleRate = tuning.getSampleRate();
    if (sampleRate <= 0.0)
        return "The audio device isn't running.";
    ExternalDevice* external = nullptr;
    if (const auto node = externalInstrument(); node.isValid())
    {
        external = dynamic_cast<ExternalDevice*>(session.snapshots().deviceFor(LiveSet::idOf(node)));
        if (external != nullptr && !external->hasReturn())
            return "Choose where the synth's audio comes back (Audio From) first.";
    }

    settings = wanted;
    results.clear();
    bendResult.reset();
    latency.reset();
    trouble.clear();
    for (int n = std::max(0, std::min(settings.from, settings.to)); n <= std::min(127, std::max(settings.from, settings.to)); ++n)
        if (const double hz = tuning.hzFor(n); hz >= pitch::lowestHz)
            results.push_back({.note = n, .expectedHz = hz});
    if (results.empty())
        return "None of these notes sounds in this track's tuning.";

    if (settings.bend)
    {
        // A small bend: with a note's own on top, still within the smallest range a synth has.
        bendNote = results[results.size() / 2].note;
        const double plain = tuning.hzFor(bendNote), most = tuning.hzFor(bendNote, 1.0f);
        const double whole = most > 0.0 ? std::abs(centsBetween(most, plain)) : 0.0;
        if (whole > 1.0)
        {
            const double part = std::min(1.0, 50.0 / whole);
            bendWheel = 8192 + juce::roundToInt(part * 8191.0);
            bendResult = Bend{.expectedCents = centsBetween(tuning.hzFor(bendNote, static_cast<float>((bendWheel - 8192) / 8191.0)), plain)};
            if (auto* hardware = dynamic_cast<ExternalInstrumentDevice*>(external))
                if (const auto profile = HardwareProfile::fromTree(
                        externalInstrument().getChildWithName(ids::deviceState).getChildWithName(HardwareProfile::nodeType));
                    hardware != nullptr && (profile.method == RetuneMethod::perNote || profile.method == RetuneMethod::monoBend))
                    bendResult->profileRange = profile.bendRange;
        }
    }

    capture = std::make_shared<AudioCapture>(static_cast<int>(samples(ringSeconds)));
    processor->setCapture(capture);
    step = 0;
    waitingFor = 0;
    silentInARow = 0;
    firstQuiet = true;
    noise = loudest = 0.0f;
    if (settings.latency && external != nullptr)
    {
        external->probe().start();
        enter(Phase::latency);
    }
    else
        enter(Phase::quiet);
    return {};
}

void TuningVerifier::enter(Phase p)
{
    phase = p;
    left.clear();
    right.clear();
    onset = -1;
    if (onChange)
        onChange();
}

void TuningVerifier::stop()
{
    if (phase != Phase::off)
        finish("Stopped.");
}

void TuningVerifier::finish(const juce::String& why)
{
    if (phase == Phase::latency)
        if (const auto node = externalInstrument(); node.isValid())
            if (auto* d = dynamic_cast<ExternalDevice*>(session.snapshots().deviceFor(LiveSet::idOf(node))))
                d->probe().cancel();
    release();
    if (processor != nullptr)
        processor->setCapture(nullptr);
    processor = nullptr;
    capture = nullptr;
    alive = std::make_shared<int>(0); // answers still to come aren't wanted
    trouble = why;
    enter(Phase::off);
}

void TuningVerifier::release()
{
    if (held < 0)
        return;
    if (const int t = index(); t >= 0)
    {
        session.previewNote(t, held, 0);
        if (isBendStep())
            session.previewBend(t, 8192);
    }
    held = -1;
}

void TuningVerifier::playNext()
{
    held = isBendStep() ? bendNote : results[step].note;
    if (isBendStep())
        session.previewBend(index(), bendWheel);
    session.previewNote(index(), held, settings.velocity);
    enter(Phase::sounding);
}

void TuningVerifier::advance()
{
    if (phase == Phase::off)
        return;
    const int t = index();
    if (t < 0 || session.processorForTrack(t) != processor)
        return finish("The track went away.");
    if (session.transport().playing)
        return finish("Playback started, so the clips would be heard too.");
    if (processor->tuning().getSampleRate() != sampleRate)
        return finish("The sample rate changed.");

    if (phase == Phase::latency)
    {
        const auto node = externalInstrument();
        auto* device = node.isValid() ? dynamic_cast<ExternalDevice*>(session.snapshots().deviceFor(LiveSet::idOf(node))) : nullptr;
        if (device == nullptr)
            return finish("The External Instrument went away.");
        std::vector<float> l, r;
        capture->read(l, r); // not for us
        const auto state = device->probe().state();
        if (state == LatencyProbe::State::running)
            return;
        if (state != LatencyProbe::State::done)
            return finish("No sound came back. Check the cables, the input, and that the synth plays C4 with a sharp start.");
        latency = device->measuredLatencyMs();
        session.beginEdit("Measure Hardware Latency", node);
        session.set().setDeviceParameter(node, "extInst.latency", *latency);
        return enter(Phase::quiet);
    }

    const bool whole = capture->read(left, right);
    const auto heard = static_cast<std::int64_t>(left.size());
    if (phase == Phase::quiet)
    {
        if (firstQuiet)
        {
            if (heard < samples(noiseSeconds))
                return;
            noise = peakOf(left, right, heard - samples(noiseSeconds), heard);
            if (noise > 0.05f && heard < samples(longestTail))
                return; // a note played just before may be dying away
            if (noise > 0.05f)
                return finish("Something is already sounding on this track. Wait until it's quiet.");
            firstQuiet = false;
            return playNext();
        }
        const float quiet = std::max({noise * 2.0f, loudest * 0.001f, 0.00003f});
        if ((heard >= samples(calmSeconds) && peakOf(left, right, heard - samples(calmSeconds), heard) <= quiet) || heard >= samples(longestTail))
            playNext();
    }
    else if (phase == Phase::sounding)
    {
        if (!whole)
        {
            // The message thread was held up: this note again.
            release();
            return enter(Phase::quiet);
        }
        const float threshold = std::max(noise * 4.0f, 0.001f);
        for (std::int64_t i = 0; onset < 0 && i < heard; ++i)
            if (std::max(std::abs(left[static_cast<std::size_t>(i)]), std::abs(right[static_cast<std::size_t>(i)])) > threshold)
                onset = i;
        const double expected = isBendStep() ? 440.0 : results[step].expectedHz;
        if (onset >= 0 ? heard - onset < samples(settleSeconds + listenSeconds(expected)) : heard < samples(answerSeconds))
            return;
        loudest = std::max(loudest, peakOf(left, right, std::max<std::int64_t>(0, onset), heard));
        silentInARow = onset >= 0 ? 0 : silentInARow + 1;
        analyse();
        release();
        ++step;
        if (silentInARow == silentToGiveUp)
            return finish("No sound came back from the instrument.");
        enter(step < results.size() || (step == results.size() && bendResult.has_value()) ? Phase::quiet : Phase::analysing);
    }
    if (phase == Phase::analysing && waitingFor == 0)
        finish({});
}

void TuningVerifier::analyse()
{
    if (onset < 0)
        return take(step, {0.0, Outcome::silent});
    // The louder side alone: the two can cancel.
    const auto& side = peakOf(left, left, onset, static_cast<std::int64_t>(left.size())) >=
                               peakOf(right, right, onset, static_cast<std::int64_t>(right.size()))
                           ? left
                           : right;
    std::vector<float> sound(side.begin() + static_cast<std::ptrdiff_t>(onset), side.end());
    auto found = std::make_shared<Found>();
    auto work = [found, sound = std::move(sound), rate = sampleRate, skip = static_cast<std::size_t>(samples(settleSeconds)),
                 least = std::max(noise * 4.0f, 0.001f)] {
        // A plucked sound may be over by the time others are steady: then from its start.
        const auto level = [&](std::size_t from) {
            float peak = 0.0f;
            for (auto i = from; i < sound.size(); ++i)
                peak = std::max(peak, std::abs(sound[i]));
            return peak;
        };
        const std::size_t from = level(skip + (sound.size() - skip) / 2) > least ? skip : skip / 10;
        const auto p = pitch::detect(sound.data() + from, static_cast<int>(sound.size() - from), rate);
        found->hz = p.hz;
        found->outcome = p.hz > 0.0 && p.unevenness < unsteady ? Outcome::measured : Outcome::unclear;
    };
    if (jobs == nullptr)
    {
        work();
        return take(step, *found);
    }
    ++waitingFor;
    jobs->submit("Measuring pitch", [work = std::move(work)](JobPool::Context&) { work(); },
                 [this, found, at = step, still = std::weak_ptr<int>(alive)](bool cancelled) {
                     if (still.expired())
                         return;
                     --waitingFor;
                     if (!cancelled)
                         take(at, *found);
                     if (onChange)
                         onChange();
                 });
}

void TuningVerifier::take(std::size_t at, const Found& found)
{
    if (at < results.size())
    {
        results[at].outcome = found.outcome;
        results[at].heardHz = found.hz;
    }
    else if (bendResult.has_value())
    {
        bendResult->outcome = found.outcome;
        bendResult->heardCents = 0.0;
        bendResult->heardRange = found.hz; // until the plain note is known, below
    }
    if (!bendResult.has_value() || results.empty())
        return;
    // The bend against the same note without it: both have to be in, in whichever order.
    auto& b = *bendResult;
    const auto plain = std::find_if(results.begin(), results.end(), [this](const Note& n) { return n.note == bendNote; });
    if (b.outcome != Outcome::measured || plain == results.end() || plain->outcome == Outcome::waiting || b.heardCents != 0.0)
        return;
    if (plain->outcome != Outcome::measured)
    {
        b.outcome = Outcome::unclear;
        return;
    }
    b.heardCents = centsBetween(b.heardRange, plain->heardHz);
    b.heardRange = b.profileRange * b.heardCents / b.expectedCents;
}

juce::String TuningVerifier::summary(double threshold) const
{
    int measured = 0, off = 0, silent = 0, unclear = 0;
    const Note* worst = nullptr;
    for (const auto& n : results)
    {
        silent += n.outcome == Outcome::silent ? 1 : 0;
        unclear += n.outcome == Outcome::unclear ? 1 : 0;
        if (n.outcome != Outcome::measured)
            continue;
        ++measured;
        off += n.isOff(threshold) ? 1 : 0;
        if (worst == nullptr || std::abs(n.cents()) > std::abs(worst->cents()))
            worst = &n;
    }
    juce::StringArray lines;
    if (trouble.isNotEmpty())
        lines.add(trouble);
    const auto count = [](int n, const char* one, const char* many) { return juce::String(n) + " " + (n == 1 ? one : many); };
    if (measured > 0)
    {
        auto line = off == 0 ? count(measured, "note", "notes") + " measured, " + (measured == 1 ? "" : "all ") + "within " + juce::String(threshold, 1) + " cents."
                             : juce::String(off) + " of " + count(measured, "note", "notes") + " off by more than " + juce::String(threshold, 1) + " cents.";
        line << " The furthest off: #" << worst->note << ", " << (worst->cents() >= 0.0 ? "+" : "") << juce::String(worst->cents(), 2) << " cents.";
        lines.add(line);
    }
    if (silent > 0)
        lines.add(count(silent, "note was", "notes were") + " silent.");
    if (unclear > 0)
        lines.add(count(unclear, "note has", "notes have") + " no steady pitch: use a plain sound, without vibrato, detune or noise.");
    if (bendResult.has_value() && bendResult->outcome != Outcome::waiting)
    {
        const auto& b = *bendResult;
        if (b.outcome != Outcome::measured)
            lines.add("The bend couldn't be measured.");
        else if (!b.isOff())
            lines.add("Bends are right.");
        else if (b.profileRange > 0)
            lines.add("The synth's bend range looks like " + juce::String::fromUTF8("\xc2\xb1") + juce::String(juce::roundToInt(std::abs(b.heardRange))) +
                      " semitones, but its profile says " + juce::String::fromUTF8("\xc2\xb1") + juce::String(b.profileRange) + ". Make them the same.");
        else
            lines.add("A bend of " + juce::String(b.expectedCents, 0) + " cents came out as " + juce::String(b.heardCents, 1) +
                      ": the instrument's bend range isn't the track's.");
    }
    if (latency.has_value())
        lines.add("Latency set to " + juce::String(*latency, 1) + " ms.");
    return lines.joinIntoString("\n");
}

} // namespace lattice
