#include "ui/tuning/TuningVerifierView.h"

#include "devices/external/ExternalDevices.h"
#include "ui/theme/LatticeLookAndFeel.h"

#include <algorithm>
#include <cmath>

namespace lattice::ui
{
namespace
{
juce::String signedCents(double cents)
{
    return (cents >= 0.0 ? "+" : juce::String::fromUTF8("\xe2\x88\x92")) + juce::String(std::abs(cents), 2);
}

bool hasExternalInstrument(const juce::ValueTree& tree)
{
    if (tree[ids::deviceType].toString() == ExternalInstrumentDevice::typeId)
        return true;
    return std::any_of(tree.begin(), tree.end(), hasExternalInstrument);
}
} // namespace

// --- The chart: cents off, by note ------------------------------------------------------------------

class TuningVerifierView::Chart final : public juce::Component
{
public:
    explicit Chart(TuningVerifierView& o) : owner(o)
    {
        setTitle("Cents off, by note");
        setHelpText("How far each note is from the tuning. The list beside it says the same in numbers.");
    }

    void paint(juce::Graphics& g) override
    {
        const auto& t = themeOf(*this);
        g.setColour(t.surfaceSunken);
        g.fillRect(getLocalBounds());
        const auto& notes = owner.checker.notes();
        const auto plot = plotArea();
        const double edge = owner.threshold(), most = range();
        const auto yOf = [&](double cents) {
            return plot.getCentreY() - static_cast<float>(juce::jlimit(-1.0, 1.0, cents / most)) * plot.getHeight() * 0.5f;
        };

        // What's in tune, the zero line and the edges of the scale.
        g.setColour(t.accent.withAlpha(0.12f));
        g.fillRect(juce::Rectangle<float>::leftTopRightBottom(plot.getX(), yOf(edge), plot.getRight(), yOf(-edge)));
        g.setFont(t.font(t.fontSmall));
        for (const double c : {most, 0.0, -most})
        {
            g.setColour(t.border);
            g.fillRect(plot.getX(), yOf(c), plot.getWidth(), 1.0f);
            g.setColour(t.textDim);
            const auto text = c == 0.0 ? juce::String("0") : (c > 0.0 ? "+" : juce::String::fromUTF8("\xe2\x88\x92")) + juce::String(juce::roundToInt(most));
            g.drawText(text, juce::Rectangle<float>(0.0f, yOf(c) - t.fontSmall, plot.getX() - t.spacing, t.fontSmall * 2.0f), juce::Justification::centredRight);
        }
        if (notes.empty())
        {
            g.drawText("Start plays the notes one at a time and shows how far off each is, in cents.", plot, juce::Justification::centred);
            return;
        }
        g.drawText("#" + juce::String(notes.front().note), plot.withY(plot.getBottom()).withHeight(t.fontSmall * 1.6f), juce::Justification::centredLeft);
        g.drawText("#" + juce::String(notes.back().note), plot.withY(plot.getBottom()).withHeight(t.fontSmall * 1.6f), juce::Justification::centredRight);

        // The line above: the note under the mouse, else what the marks mean.
        auto header = getLocalBounds().toFloat().removeFromTop(plot.getY()).withTrimmedLeft(plot.getX());
        if (hovered >= 0 && hovered < static_cast<int>(notes.size()))
        {
            g.setColour(t.text);
            g.drawText(owner.rowText(hovered), header, juce::Justification::centredLeft);
        }
        else
            for (const auto& [state, name] : {std::pair{0, "in tune"}, std::pair{1, "off"}, std::pair{2, "not measured"}})
            {
                mark(g, t, {header.getX() + 5.0f, header.getCentreY()}, state);
                g.setColour(t.textDim);
                g.drawText(name, header.withTrimmedLeft(14.0f), juce::Justification::centredLeft);
                header.removeFromLeft(t.fontSmall * 7.5f);
            }

        for (int i = 0; i < static_cast<int>(notes.size()); ++i)
        {
            const auto& n = notes[static_cast<std::size_t>(i)];
            if (n.outcome == TuningVerifier::Outcome::waiting)
            {
                if (n.note == owner.checker.playing())
                {
                    g.setColour(t.play.withAlpha(0.5f));
                    g.fillRect(xOf(i) - 0.5f, plot.getY(), 1.0f, plot.getHeight());
                }
                continue;
            }
            const bool measured = n.outcome == TuningVerifier::Outcome::measured;
            mark(g, t, {xOf(i), measured ? yOf(n.cents()) : plot.getCentreY()}, !measured ? 2 : n.isOff(edge) ? 1 : 0, i == hovered);
        }
    }

    void mouseMove(const juce::MouseEvent& e) override { hover(indexAt(static_cast<float>(e.x))); }
    void mouseExit(const juce::MouseEvent&) override { hover(-1); }

private:
    /** In tune: a dot. Off: a diamond, so it isn't told by colour alone. Not measured: a ring. */
    static void mark(juce::Graphics& g, const Theme& t, juce::Point<float> at, int state, bool big = false)
    {
        const float r = big ? 6.0f : 4.0f;
        const auto area = juce::Rectangle<float>(2.0f * r, 2.0f * r).withCentre(at);
        if (state == 2)
        {
            g.setColour(t.textDim);
            g.drawEllipse(area.reduced(0.75f), 1.5f);
            return;
        }
        juce::Path p;
        if (state == 1)
            p.addQuadrilateral(at.x, at.y - r * 1.3f, at.x + r * 1.3f, at.y, at.x, at.y + r * 1.3f, at.x - r * 1.3f, at.y);
        else
            p.addEllipse(area);
        g.setColour(t.surfaceSunken); // neighbours stay apart
        g.strokePath(p, juce::PathStrokeType(3.0f));
        g.setColour(state == 1 ? t.error : t.accent);
        g.fillPath(p);
    }

    juce::Rectangle<float> plotArea() const
    {
        const auto& t = themeOf(*this);
        return getLocalBounds().toFloat().withTrimmedLeft(t.fontSmall * 3.5f).withTrimmedRight(t.padding + 6.0f).withTrimmedTop(t.fontSmall * 2.4f).withTrimmedBottom(t.fontSmall * 2.0f);
    }
    float xOf(int i) const
    {
        const auto plot = plotArea().reduced(8.0f, 0.0f);
        const int last = owner.getNumRows() - 1;
        return last > 0 ? plot.getX() + plot.getWidth() * static_cast<float>(i) / static_cast<float>(last) : plot.getCentreX();
    }
    int indexAt(float x) const
    {
        const auto plot = plotArea().reduced(8.0f, 0.0f);
        const int last = owner.getNumRows() - 1;
        return last < 0 ? -1 : juce::jlimit(0, last, juce::roundToInt((x - plot.getX()) / juce::jmax(1.0f, plot.getWidth()) * static_cast<float>(last)));
    }
    /** The edge of the scale: round, past the threshold, and 200 cents at most (a mark further off
        stays at the edge). */
    double range() const
    {
        double most = owner.threshold() * 1.5;
        for (const auto& n : owner.checker.notes())
            if (n.outcome == TuningVerifier::Outcome::measured)
                most = std::max(most, std::abs(n.cents()));
        for (const double round : {1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0})
            if (most <= round)
                return round;
        return 200.0;
    }
    void hover(int i)
    {
        if (i == hovered)
            return;
        hovered = i;
        repaint();
    }

    TuningVerifierView& owner;
    int hovered = -1;
};

// --- The window ---------------------------------------------------------------------------------------

TuningVerifierView::TuningVerifierView(SessionController& s, SessionSelectionModel& sel, JobPool& jobs)
    : session(s), selection(sel), checker(s, &jobs)
{
    setTitle("Tuning Verifier");
    const auto note = [](float v) { return "#" + juce::String(juce::roundToInt(v)); };
    from = box(ParameterSpec::integer("from", "From", 0, 127, 36).withFormatter(note));
    to = box(ParameterSpec::integer("to", "To", 0, 127, 84).withFormatter(note));
    limit = box(ParameterSpec::continuous("threshold", "Flag over", 0.1f, 50.0f, static_cast<float>(TuningVerifier::defaultThreshold))
                    .withInterval(0.1f)
                    .withFormatter([](float v) { return juce::String(v, 1) + " ct"; }));
    bend = toggle("bend", "Check bends", true, "Bends");
    bend->setTooltip("Plays one note bent as well: that shows a synth set to another bend range than its profile says.");
    latency = toggle("latency", "Measure latency", false, "Latency");
    latency->setTooltip("Times a few notes first and sets the External Instrument's latency. Use a sound with a sharp start.");
    for (auto* l : {&fromLabel, &toLabel, &thresholdLabel})
    {
        l->setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(*l);
    }
    fromLabel.setText("From", juce::dontSendNotification);
    toLabel.setText("to", juce::dontSendNotification);
    thresholdLabel.setText("Flag over", juce::dontSendNotification);
    addAndMakeVisible(title);
    status.setJustificationType(juce::Justification::topLeft);
    addAndMakeVisible(status);
    start.onClick = [this] { startOrStop(); };
    addAndMakeVisible(start);
    copy.setTooltip("Copies the list as tab-separated text.");
    copy.onClick = [this] { juce::SystemClipboard::copyTextToClipboard(tableText()); };
    addAndMakeVisible(copy);
    chart = std::make_unique<Chart>(*this);
    addAndMakeVisible(*chart);
    list.setModel(this);
    list.setTitle("Notes");
    addAndMakeVisible(list);
    checker.onChange = [this] { refresh(); };
    selection.addListener(this);
    setSize(820, 440);
    refresh();
}

TuningVerifierView::~TuningVerifierView()
{
    checker.onChange = nullptr;
    selection.removeListener(this);
    list.setModel(nullptr);
}

std::unique_ptr<NumberBox> TuningVerifierView::box(ParameterSpec spec)
{
    const juce::Identifier id(spec.id);
    options.setProperty(id, spec.defaultValue, nullptr);
    auto b = std::make_unique<NumberBox>(ValueBinding::property(std::move(spec), nullptr, options, id, [this, id](double v) {
        options.setProperty(id, v, nullptr);
        refresh();
    }));
    addAndMakeVisible(*b);
    return b;
}

std::unique_ptr<Toggle> TuningVerifierView::toggle(const juce::String& id, const juce::String& name, bool on, const juce::String& caption)
{
    options.setProperty(id, on, nullptr);
    auto b = std::make_unique<Toggle>(ValueBinding::property(ParameterSpec::toggle(id, name, on), nullptr, options, id,
                                                             [this, id = juce::Identifier(id)](double v) { options.setProperty(id, v > 0.5, nullptr); }),
                                      Toggle::Role::accent, caption);
    addAndMakeVisible(*b);
    return b;
}

int TuningVerifierView::selectedTrack() const
{
    const auto& s = selection.get();
    const bool fits = s.kind != SessionSelection::Kind::scene && s.track >= 0 && s.track < session.set().numTracks() && !session.set().isGroupTrack(s.track);
    return fits ? s.track : -1;
}

double TuningVerifierView::threshold() const
{
    return options["threshold"];
}

void TuningVerifierView::startOrStop()
{
    refusal.clear();
    if (checker.isRunning())
        checker.stop();
    else
    {
        refusal = checker.start(selectedTrack(), {.from = juce::roundToInt(static_cast<double>(options["from"])),
                                                              .to = juce::roundToInt(static_cast<double>(options["to"])),
                                                              .bend = options["bend"],
                                                              .latency = latency->isVisible() && static_cast<bool>(options["latency"])});
        if (checker.isRunning())
            startTimerHz(40);
    }
    refresh();
}

void TuningVerifierView::timerCallback()
{
    checker.advance();
    if (!checker.isRunning())
        stopTimer(); // nothing moves until the next start
}

void TuningVerifierView::refresh()
{
    const bool running = checker.isRunning();
    const int shown = running ? session.set().trackIndexForId(checker.trackId()) : selectedTrack();
    const bool usable = shown >= 0;
    title.setText(usable ? session.set().track(shown)[ids::name].toString() : juce::String("Select the track to check."), juce::dontSendNotification);
    start.setButtonText(running ? "Stop" : "Start");
    start.setEnabled(running || usable);
    latency->setVisible(usable && hasExternalInstrument(LiveSet::chainOf(session.set().track(shown))));
    for (auto* c : std::initializer_list<juce::Component*>{from.get(), to.get(), bend.get(), latency.get()})
        c->setEnabled(!running);
    copy.setEnabled(!checker.notes().empty());

    const auto text = refusal.isNotEmpty() ? refusal
                      : running            ? checker.playing() >= 0 ? "Listening to #" + juce::String(checker.playing()) + "..." : juce::String("Listening...")
                                           : checker.summary(threshold());
    status.setText(text, juce::dontSendNotification);
    list.updateContent();
    list.repaint();
    chart->repaint();
}

juce::String TuningVerifierView::rowText(int row) const
{
    const auto& notes = checker.notes();
    if (row < 0 || row >= static_cast<int>(notes.size()))
        return {};
    const auto& n = notes[static_cast<std::size_t>(row)];
    auto text = "#" + juce::String(n.note) + "  " + juce::String(n.expectedHz, 2) + " Hz  ";
    switch (n.outcome)
    {
    case TuningVerifier::Outcome::waiting: break;
    case TuningVerifier::Outcome::measured: text << signedCents(n.cents()) << " cents" << (n.isOff(threshold()) ? "  off" : ""); break;
    case TuningVerifier::Outcome::silent: text << "silent"; break;
    case TuningVerifier::Outcome::unclear: text << "no steady pitch"; break;
    }
    return text;
}

juce::String TuningVerifierView::tableText() const
{
    juce::String out = "Note\tTuning (Hz)\tHeard (Hz)\tCents off\n";
    for (const auto& n : checker.notes())
    {
        const bool measured = n.outcome == TuningVerifier::Outcome::measured;
        out << n.note << "\t" << juce::String(n.expectedHz, 4) << "\t" << (measured ? juce::String(n.heardHz, 4) : juce::String()) << "\t"
            << (measured ? juce::String(n.cents(), 3) : juce::String()) << "\n";
    }
    return out;
}

void TuningVerifierView::paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool)
{
    const auto& t = themeOf(*this);
    const auto& notes = checker.notes();
    if (row < 0 || row >= static_cast<int>(notes.size()))
        return;
    const auto& n = notes[static_cast<std::size_t>(row)];
    g.setColour(n.isOff(threshold()) ? t.error : n.outcome == TuningVerifier::Outcome::measured ? t.text : t.textDim);
    g.setFont(t.font(t.fontSmall));
    g.drawText(rowText(row), juce::Rectangle<int>(width, height).reduced(juce::roundToInt(t.spacing), 0), juce::Justification::centredLeft);
}

void TuningVerifierView::paint(juce::Graphics& g)
{
    const auto& t = themeOf(*this);
    g.fillAll(t.surface);
    for (auto* l : {&title, &status})
        l->setColour(juce::Label::textColourId, t.text);
    for (auto* l : {&fromLabel, &toLabel, &thresholdLabel})
        l->setColour(juce::Label::textColourId, t.textDim);
    list.setColour(juce::ListBox::backgroundColourId, t.surfaceSunken);
}

void TuningVerifierView::resized()
{
    const auto& t = themeOf(*this);
    const int h = juce::roundToInt(t.controlHeight), gap = juce::roundToInt(t.spacing);
    auto area = getLocalBounds().reduced(juce::roundToInt(t.padding) * 2);
    auto top = area.removeFromTop(h);
    const auto take = [&](juce::Component& c, float heights) {
        c.setBounds(top.removeFromRight(juce::roundToInt(static_cast<float>(h) * heights)));
        top.removeFromRight(gap);
    };
    take(start, 3.0f);
    take(*latency, 3.0f);
    take(*bend, 2.5f);
    take(*limit, 2.5f);
    take(thresholdLabel, 3.0f);
    take(*to, 2.0f);
    take(toLabel, 1.2f);
    take(*from, 2.0f);
    take(fromLabel, 2.0f);
    title.setBounds(top);
    area.removeFromTop(gap * 2);

    auto bottom = area.removeFromBottom(h * 3);
    copy.setBounds(bottom.removeFromRight(h * 3).removeFromTop(h).translated(0, gap * 2));
    status.setBounds(bottom.withTrimmedTop(gap * 2));
    list.setRowHeight(juce::roundToInt(static_cast<float>(h) * 0.85f));
    list.setBounds(area.removeFromRight(juce::jmin(h * 11, area.getWidth() * 2 / 5)));
    area.removeFromRight(gap * 2);
    chart->setBounds(area);
}

} // namespace lattice::ui
