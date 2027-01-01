// External Instrument's and External Audio Effect's panels (docs/07-m6-plugins-external.md, 6d): the
// synth's MIDI output and profile, the interface's inputs and outputs, and measuring the latency.

#include "devices/external/ExternalDevices.h"
#include "ui/device/DevicePanels.h"
#include "ui/external/HardwareControls.h"
#include "ui/theme/LatticeLookAndFeel.h"

namespace lattice::ui::panels
{
namespace
{
/** One channel or a pair of the interface's, from a device's STATE. */
struct ChannelChoice
{
    juce::String name;
    int left = -1, right = -1;
};

class ExternalBody final : public DeviceBody, private juce::Timer
{
public:
    ExternalBody(DeviceContext& c, const juce::ValueTree& device) : DeviceBody(c, device), state(device.getChildWithName(ids::deviceState))
    {
        const bool instrument = device[ids::deviceType].toString() == ExternalInstrumentDevice::typeId;
        latencyId = instrument ? "extInst.latency" : "extFx.latency";
        if (instrument)
        {
            hardware = std::make_unique<HardwareControls>(context.session, context.session.audioEngine(), HardwareRouteNode::ofDevice(context.session, device),
                                                          HardwareControls::Layout::twoRows);
            addAndMakeVisible(*hardware);
        }
        else
        {
            to = channelBox("externalTo", "Audio To", false, externalIds::outputLeft, externalIds::outputRight);
            addAndMakeVisible(*to);
        }
        from = channelBox("externalFrom", "Audio From", true, externalIds::inputLeft, externalIds::inputRight);
        addAndMakeVisible(*from);
        controls.addParameters(context.set(), device, prototype(),
                               instrument ? juce::StringArray{"extInst.gain", "extInst.latency"}
                                          : juce::StringArray{"extFx.send", "extFx.return", "extFx.mix", "extFx.latency"});
        addAndMakeVisible(controls);
        measure.setTitle("Measure latency");
        measure.setTooltip(instrument ? "Plays a few notes and times their sound coming back. Use a sound with a sharp start."
                                      : "Sends a few clicks and times them coming back.");
        measure.onClick = [this] { toggleMeasuring(); };
        addAndMakeVisible(measure);
        status.setJustificationType(juce::Justification::topLeft);
        addAndMakeVisible(status);
        timerCallback();
        startTimer(200);
    }
    ~ExternalBody() override
    {
        if (measuring)
            if (auto* d = live())
                d->probe().cancel();
    }

    int preferredWidth(int height) const override { return routesWidth() + gap() + controls.preferredWidth(height); }

    void resized() override
    {
        const auto& t = themeOf(*this);
        const int h = juce::roundToInt(t.controlHeight);
        auto r = getLocalBounds();
        auto routes = r.removeFromLeft(routesWidth());
        r.removeFromLeft(gap());
        controls.setBounds(r);
        if (hardware != nullptr)
            hardware->setBounds(routes.removeFromTop(2 * h + gap()));
        else
            to->setBounds(routes.removeFromTop(h));
        routes.removeFromTop(gap());
        from->setBounds(routes.removeFromTop(h));
        routes.removeFromTop(gap());
        measure.setBounds(routes.removeFromTop(h));
        routes.removeFromTop(gap());
        status.setBounds(routes);
    }

private:
    int gap() const { return juce::roundToInt(themeOf(*this).spacing); }
    int routesWidth() const { return juce::roundToInt(themeOf(*this).controlHeight * 9.0f); }
    ExternalDevice* live() const { return dynamic_cast<ExternalDevice*>(context.session.snapshots().deviceFor(LiveSet::idOf(node))); }

    /** None, each pair, and each channel alone; then what's set, if the interface hasn't got it. */
    std::unique_ptr<NumberBox> channelBox(const juce::String& id, const juce::String& name, bool inputs, const juce::Identifier& left,
                                          const juce::Identifier& right)
    {
        const auto channels = context.session.audioEngine().interfaceChannels(inputs);
        const int count = static_cast<int>(channels.size());
        const auto openness = [&](int l, int r) {
            return channels[static_cast<std::size_t>(l)].open && (r < 0 || channels[static_cast<std::size_t>(r)].open) ? juce::String() : juce::String(" (off)");
        };
        std::vector<ChannelChoice> choices{{inputs ? "No Audio In" : "No Audio Out", -1, -1}};
        for (int i = 0; i + 1 < count; i += 2)
            choices.push_back({(inputs ? "In " : "Out ") + juce::String(i + 1) + "/" + juce::String(i + 2) + openness(i, i + 1), i, i + 1});
        for (int i = 0; i < count; ++i)
            choices.push_back({(inputs ? "In " : "Out ") + juce::String(i + 1) + openness(i, -1), i, -1});
        const auto current = [s = state, left, right] {
            return std::pair{static_cast<int>(s.getProperty(left, -1)), static_cast<int>(s.getProperty(right, -1))};
        };
        const auto indexOf = [](const std::vector<ChannelChoice>& all, std::pair<int, int> wanted) {
            for (std::size_t i = 0; i < all.size(); ++i)
                if (all[i].left == wanted.first && all[i].right == wanted.second)
                    return static_cast<int>(i);
            return -1;
        };
        if (const auto c = current(); indexOf(choices, c) < 0)
            choices.push_back({(inputs ? "In " : "Out ") + juce::String(c.first + 1) + (c.second >= 0 ? "/" + juce::String(c.second + 1) : juce::String()) +
                                   " (not there)", c.first, c.second});
        juce::StringArray names;
        for (const auto& c : choices)
            names.add(c.name);
        auto* undo = &context.undo();
        auto box = std::make_unique<NumberBox>(std::make_unique<ValueBinding>(
            ParameterSpec::choice(id, name, names, 0), [choices, current, indexOf] { return static_cast<double>(juce::jmax(0, indexOf(choices, current()))); },
            [choices, s = state, left, right, undo](double v) mutable {
                const auto& c = choices[static_cast<std::size_t>(juce::jlimit(0, static_cast<int>(choices.size()) - 1, juce::roundToInt(v)))];
                s.setProperty(left, c.left, undo);
                s.setProperty(right, c.right, undo);
            },
            undo, state, [s = state, left, right](const juce::ValueTree& tree, const juce::Identifier& p) { return tree == s && (p == left || p == right); }));
        box->setTooltip("The audio interface's channels. Ones marked (off) are switched on in Preferences > Audio.");
        return box;
    }

    void toggleMeasuring()
    {
        auto* d = live();
        if (d == nullptr)
            return;
        if (measuring)
        {
            d->probe().cancel();
            measuring = false;
            outcome = {};
        }
        else if (!d->hasReturn())
            outcome = "Choose where its audio comes back first.";
        else
        {
            d->probe().start();
            measuring = true;
        }
        timerCallback();
    }

    void timerCallback() override
    {
        auto* d = live();
        if (measuring && (d == nullptr || d->probe().state() != LatencyProbe::State::running))
        {
            measuring = false;
            if (d != nullptr && d->probe().state() == LatencyProbe::State::done)
            {
                const auto ms = d->measuredLatencyMs();
                context.beginEdit("Measure Hardware Latency", node);
                context.set().setDeviceParameter(node, latencyId, ms);
                outcome = "Measured: " + juce::String(ms, 1) + " ms.";
            }
            else
                outcome = hardware != nullptr ? "No sound came back. Check the cables, the input, and that the synth plays C4 with a sharp start."
                                              : "No sound came back. Check the cables, the channels and the effect's mix.";
        }
        measure.setButtonText(measuring ? "Stop Measuring" : "Measure Latency");
        measure.setEnabled(d != nullptr);
        auto text = measuring ? juce::String("Listening...") : outcome;
        if (!measuring && hardware != nullptr && hardware->warningText().isNotEmpty())
            text = hardware->warningText();
        status.setText(text, juce::dontSendNotification);
    }

    juce::ValueTree state;
    juce::String latencyId, outcome;
    std::unique_ptr<HardwareControls> hardware;
    std::unique_ptr<NumberBox> from, to;
    ParameterSection controls;
    juce::TextButton measure;
    juce::Label status;
    bool measuring = false;
};
} // namespace

std::unique_ptr<DeviceBody> external(DeviceContext& c, const juce::ValueTree& d)
{
    return std::make_unique<ExternalBody>(c, d);
}

} // namespace lattice::ui::panels
