#pragma once

#include "tools/TuningVerifier.h"
#include "ui/session/SessionSelectionModel.h"
#include "ui/widgets/NumberBox.h"
#include "ui/widgets/Toggle.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>

namespace lattice::ui
{

/** The Tuning Verifier's window (docs/07-m6-plugins-external.md, 6e): which notes of the selected
    track to check, a chart of how far off each is, the same as a list, and what it found. */
class TuningVerifierView final : public juce::Component,
                                 private juce::ListBoxModel,
                                 private SessionSelectionModel::Listener,
                                 private juce::Timer
{
public:
    TuningVerifierView(SessionController& session, SessionSelectionModel& selection, JobPool& jobs);
    ~TuningVerifierView() override;

    /** Starts on the selected track, or stops. */
    void startOrStop();
    TuningVerifier& verifier() noexcept { return checker; }
    juce::String statusText() const { return status.getText(); }
    /** One note's line in the list. */
    juce::String rowText(int row) const;
    /** Every note, tab-separated, with a header line. */
    juce::String tableText() const;
    double threshold() const;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    class Chart;

    int getNumRows() override { return static_cast<int>(checker.notes().size()); }
    void paintListBoxItem(int row, juce::Graphics&, int width, int height, bool selected) override;
    juce::String getNameForRow(int row) override { return rowText(row); }
    void selectionChanged(const SessionSelection&) override { refresh(); }
    void timerCallback() override;
    int selectedTrack() const; // -1: none that can be checked
    void refresh();
    std::unique_ptr<NumberBox> box(ParameterSpec spec);
    std::unique_ptr<Toggle> toggle(const juce::String& id, const juce::String& name, bool on, const juce::String& caption);

    SessionController& session;
    SessionSelectionModel& selection;
    TuningVerifier checker;
    juce::ValueTree options{"OPTIONS"}; // this window's, not the set's

    juce::Label title, fromLabel, toLabel, thresholdLabel, status;
    std::unique_ptr<NumberBox> from, to, limit;
    std::unique_ptr<Toggle> bend, latency;
    juce::TextButton start, copy{"Copy"};
    std::unique_ptr<Chart> chart;
    juce::ListBox list;
    juce::String refusal; // why it wouldn't start
};

} // namespace lattice::ui
