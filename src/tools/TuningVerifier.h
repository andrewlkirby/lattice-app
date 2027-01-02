#pragma once

#include "core/JobPool.h"
#include "engine/AudioCapture.h"
#include "engine/SessionController.h"

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace lattice
{

/** Checks that what plays a track really plays its tuning (docs/07-m6-plugins-external.md, 6e): a
    synth on a cable, a plugin or one of Lattice's own. It plays the track's instrument one note at a
    time, listens to what comes out of it (before the track's effects), and measures each note's
    pitch against the tuning. It can also play a known bend, which shows a synth set to another bend
    range than its profile says, and time the synth's answer for External Instrument's latency.

    Message thread. advance() moves it on: call it often (20 times a second or more) while it runs.
    The pitches are worked out on the job pool (at once, without one). */
class TuningVerifier
{
public:
    struct Settings
    {
        int from = 36, to = 84; // MIDI notes, both included
        int velocity = 100;
        bool bend = true;
        bool latency = false; // External Instrument only
    };
    enum class Outcome : std::uint8_t
    {
        waiting,  // not played yet
        measured,
        silent,   // nothing was heard
        unclear   // something was, but not a steady pitch
    };
    struct Note
    {
        int note = 0;
        double expectedHz = 0.0, heardHz = 0.0;
        Outcome outcome = Outcome::waiting;
        /** How far off it is (positive: sharp). */
        double cents() const;
        bool isOff(double threshold) const { return outcome == Outcome::measured && std::abs(cents()) > threshold; }
    };
    struct Bend
    {
        Outcome outcome = Outcome::waiting;
        double expectedCents = 0.0, heardCents = 0.0;
        /** The range the synth seems set to and the one its profile says, in semitones; 0 when
            there's no such profile (a plugin, a built-in instrument). */
        double heardRange = 0.0;
        int profileRange = 0;
        /** Off by more than 3% and more than a cent: another range, not a rounded bend. */
        bool isOff() const;
    };

    static constexpr double defaultThreshold = 3.0; // cents

    explicit TuningVerifier(SessionController& session, JobPool* jobs = nullptr);
    ~TuningVerifier();

    /** Empty if it started, else why not. */
    juce::String start(int track, const Settings& settings);
    void stop();
    void advance();
    bool isRunning() const noexcept { return phase != Phase::off; }

    /** One for each note that sounds in this tuning. */
    const std::vector<Note>& notes() const noexcept { return results; }
    const std::optional<Bend>& bend() const noexcept { return bendResult; }
    /** The latency set (ms), if it was measured. */
    std::optional<float> latencyMs() const noexcept { return latency; }
    std::int64_t trackId() const noexcept { return track; }
    /** The note playing, or -1. */
    int playing() const noexcept { return held; }
    /** Why it ended early ("" if it didn't). */
    const juce::String& problem() const noexcept { return trouble; }
    /** What it found, in a line or two. */
    juce::String summary(double threshold) const;

    /** Anything above changed. */
    std::function<void()> onChange;

private:
    enum class Phase : std::uint8_t
    {
        off,
        latency,
        quiet,     // until the last note has died away
        sounding,
        analysing  // all played; the last pitches are being worked out
    };
    struct Found // shared with the job
    {
        double hz = 0.0;
        Outcome outcome = Outcome::unclear;
    };

    int index() const { return session.set().trackIndexForId(track); }
    juce::ValueTree externalInstrument() const;
    void enter(Phase p);
    void playNext();
    void release();
    void analyse();
    void take(std::size_t step, const Found& found);
    void finish(const juce::String& why);
    bool isBendStep() const noexcept { return step >= results.size(); }
    std::int64_t samples(double seconds) const noexcept { return static_cast<std::int64_t>(seconds * sampleRate); }

    SessionController& session;
    JobPool* const jobs;
    std::shared_ptr<int> alive = std::make_shared<int>(0); // a job's answer after we've gone, or started again, is dropped

    Settings settings;
    std::int64_t track = 0;
    std::shared_ptr<TrackProcessor> processor;
    std::shared_ptr<AudioCapture> capture;
    double sampleRate = 48000.0;

    std::vector<Note> results;
    std::optional<Bend> bendResult;
    std::optional<float> latency;
    juce::String trouble;

    Phase phase = Phase::off;
    std::size_t step = 0;    // results.size(): the bend
    int held = -1;
    int bendNote = -1, bendWheel = 8192;
    int waitingFor = 0;      // pitches being worked out
    int silentInARow = 0;
    bool firstQuiet = true;
    float noise = 0.0f, loudest = 0.0f;
    std::int64_t onset = -1;
    std::vector<float> left, right; // since the phase began
};

} // namespace lattice
