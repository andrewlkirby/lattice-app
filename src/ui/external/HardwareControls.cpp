#include "ui/external/HardwareControls.h"

#include "devices/external/ExternalDevices.h"
#include "platform/Platform.h"
#include "ui/theme/LatticeLookAndFeel.h"

#include <cmath>

namespace lattice::ui
{

// --- HardwareRouteNode ------------------------------------------------------------------------------------

HardwareRouteNode HardwareRouteNode::ofTrack(SessionController& session, int track)
{
    const auto node = session.set().track(track);
    return {node, ids::midiOutput, ids::midiOutputChannel, [&session, id = LiveSet::idOf(node)]() -> HardwareOut* {
                const int index = session.set().trackIndexForId(id);
                const auto processor = index >= 0 ? session.processorForTrack(index) : nullptr;
                return processor != nullptr ? &processor->midiOut() : nullptr;
            }};
}

HardwareRouteNode HardwareRouteNode::ofDevice(SessionController& session, const juce::ValueTree& device)
{
    return {device.getChildWithName(ids::deviceState), externalIds::port, externalIds::channel,
            [&session, id = LiveSet::idOf(device)]() -> HardwareOut* {
                auto* found = dynamic_cast<ExternalInstrumentDevice*>(session.snapshots().deviceFor(id));
                return found != nullptr ? &found->hardware() : nullptr;
            }};
}

void HardwareRouteNode::setProfile(const HardwareProfile& p, juce::UndoManager* undo) const
{
    auto n = node;
    const auto values = p.toTree();
    if (auto child = n.getChildWithName(HardwareProfile::nodeType); child.isValid())
        child.copyPropertiesFrom(values, undo);
    else
        n.appendChild(values, undo);
}

juce::String HardwareRouteNode::warning(SessionController& session, int unreachable) const
{
    if (node[port].toString().isEmpty())
        return {};
    auto* out = live != nullptr ? live() : nullptr;
    if (out != nullptr && out->isRouted() && !out->isConnected())
        return "This MIDI output isn't connected, or a control surface or another program is using it.";
    if (profile().method == RetuneMethod::none)
    {
        auto track = node;
        while (track.isValid() && !track.hasType(ids::track))
            track = track.getParent();
        const auto tuning = session.tunings().findById(track[ids::tuningId].toString());
        if (tuning != nullptr && tuning->id != "builtin.12tet")
            return "Not retuned: the synth plays its own notes, not " + tuning->name + ". Choose how to retune it.";
    }
    if (unreachable > 0)
        return "Some notes aren't played: the synth can't reach their pitch with these settings.";
    return {};
}

std::unique_ptr<NumberBox> makeHardwareChannelBox(SessionController& session, const HardwareRouteNode& route)
{
    auto* undo = &session.undoManager();
    juce::StringArray channels;
    for (int ch = 1; ch <= 16; ++ch)
        channels.add("Ch. " + juce::String(ch));
    auto channel = std::make_unique<NumberBox>(std::make_unique<ValueBinding>(
        ParameterSpec::choice("midiOutputChannel", "MIDI To Channel", channels, 0).inGroup("I/O"),
        [n = route.node, id = route.channel] { return static_cast<double>(midiChannelFrom(n, id) - 1); },
        [n = route.node, id = route.channel, undo](double v) mutable { n.setProperty(id, juce::jlimit(1, 16, juce::roundToInt(v) + 1), undo); }, undo,
        route.node, [n = route.node, id = route.channel](const juce::ValueTree& tree, const juce::Identifier& p) { return tree == n && p == id; }));
    channel->setTooltip("The synth's MIDI channel (bending each note uses the profile's channels instead).");
    return channel;
}

HardwareProfiles hardwareProfileLibrary()
{
    return HardwareProfiles(platform::userDataFolder().getChildFile("Hardware Profiles"));
}

// --- HardwareProfileEditor --------------------------------------------------------------------------------

std::unique_ptr<ValueBinding> HardwareProfileEditor::bind(ParameterSpec spec, std::function<double(const HardwareProfile&)> get,
                                                          std::function<void(HardwareProfile&, double)> set)
{
    auto* undo = &session.undoManager();
    return std::make_unique<ValueBinding>(
        std::move(spec).inGroup("Hardware"), [r = route, get = std::move(get)] { return get(r.profile()); },
        [r = route, set = std::move(set), undo](double v) {
            auto p = r.profile();
            set(p, v);
            p.repair();
            r.setProfile(p, undo);
        },
        undo, route.node, nullptr);
}

HardwareProfileEditor::HardwareProfileEditor(SessionController& s, HardwareRouteNode r) : session(s), route(std::move(r))
{
    setTitle("Hardware settings");
    juce::StringArray methods;
    for (int i = 0; i < static_cast<int>(RetuneMethod::count); ++i)
        methods.add(HardwareProfile::methodName(static_cast<RetuneMethod>(i)));
    method = std::make_unique<NumberBox>(
        bind(ParameterSpec::choice("hardwareMethod", "Retuning", methods, static_cast<int>(RetuneMethod::perNote)),
             [](const auto& p) { return static_cast<double>(p.method); },
             [](auto& p, double v) { p.method = static_cast<RetuneMethod>(juce::jlimit(0, static_cast<int>(RetuneMethod::count) - 1, juce::roundToInt(v))); }));
    range = std::make_unique<NumberBox>(bind(
        ParameterSpec::integer("hardwareBendRange", "Synth's Bend Range", HardwareProfile::minBendRange, HardwareProfile::maxBendRange, 48),
        [](const auto& p) { return static_cast<double>(p.bendRange); }, [](auto& p, double v) { p.bendRange = juce::roundToInt(v); }));
    range->setTooltip("In semitones either way. It must be what the synth is set to, or every note is out of tune.");
    first = std::make_unique<NumberBox>(bind(ParameterSpec::integer("hardwareFirst", "First Channel", 1, 16, 2),
                                             [](const auto& p) { return static_cast<double>(p.firstChannel); },
                                             [](auto& p, double v) {
                                                 p.firstChannel = juce::roundToInt(v);
                                                 p.lastChannel = juce::jmax(p.firstChannel, p.lastChannel);
                                             }));
    last = std::make_unique<NumberBox>(bind(ParameterSpec::integer("hardwareLast", "Last Channel", 1, 16, 16),
                                            [](const auto& p) { return static_cast<double>(p.lastChannel); },
                                            [](auto& p, double v) {
                                                p.lastChannel = juce::roundToInt(v);
                                                p.firstChannel = juce::jmin(p.firstChannel, p.lastChannel);
                                            }));
    glide = std::make_unique<NumberBox>(bind(ParameterSpec::continuous("hardwareGlide", "Glide", 0.0f, static_cast<float>(HardwareProfile::maxGlideMs),
                                                                       0.0f, ParamUnit::Milliseconds)
                                                 .withCentre(300.0f),
                                             [](const auto& p) { return p.glideMs; }, [](auto& p, double v) { p.glideMs = v; }));
    mpe = std::make_unique<Toggle>(bind(ParameterSpec::toggle("hardwareMpe", "MPE", true), [](const auto& p) { return p.mpe ? 1.0 : 0.0; },
                                        [](auto& p, double v) { p.mpe = v > 0.5; }),
                                   Toggle::Role::accent, "MPE");
    setup = std::make_unique<Toggle>(bind(ParameterSpec::toggle("hardwareSetup", "Send Setup", true),
                                          [](const auto& p) { return p.sendsSetup ? 1.0 : 0.0; }, [](auto& p, double v) { p.sendsSetup = v > 0.5; }),
                                     Toggle::Role::accent, "Send Setup");
    setup->setTooltip("Tells the synth its bend range (and MPE zone) when it connects.");

    channel = makeHardwareChannelBox(session, route);
    library.setTitle("Hardware profile");
    library.onClick = [this] { libraryMenu().showMenuAsync(juce::PopupMenu::Options().withTargetComponent(library)); };
    resend.setTooltip("For a synth that was switched on after Lattice.");
    resend.onClick = [this] {
        if (auto* out = route.live())
            out->sendSetup();
    };
    saveName.setTitle("Profile name");
    saveName.setTextToShowWhenEmpty("Name to save as", juce::Colours::grey);
    saveName.onReturnKey = [this] { saveAs(saveName.getText()); };
    save.onClick = saveName.onReturnKey;

    rows = {{"Profile", &library},         {"Retuning", method.get()},   {"Channel", channel.get()}, {"", mpe.get()},     {"First channel", first.get()},
            {"Last channel", last.get()},  {"Bend range", range.get()},  {"Glide", glide.get()}, {"", setup.get()},
            {"", &resend},                 {"Save as", &saveName},       {"", &save}};
    for (auto& [label, control] : rows)
        addAndMakeVisible(*control);
    route.node.addListener(this);
    setSize(320, 450);
    refresh();
}

HardwareProfileEditor::~HardwareProfileEditor()
{
    route.node.removeListener(this);
}

void HardwareProfileEditor::refresh()
{
    const auto p = route.profile();
    library.setButtonText(p.name.isNotEmpty() ? p.name : juce::String("Choose..."));
    const bool perNote = p.method == RetuneMethod::perNote, mono = p.method == RetuneMethod::monoBend;
    channel->setEnabled(!perNote);
    mpe->setEnabled(perNote);
    first->setEnabled(perNote && !p.mpe);
    last->setEnabled(perNote);
    range->setEnabled(perNote || mono);
    setup->setEnabled(perNote || mono);
    glide->setEnabled(mono);
    resend.setEnabled(p.method != RetuneMethod::none);
    switch (p.method)
    {
    case RetuneMethod::perNote: hint = "Each note gets a channel and a bend of its own. The synth must be in MPE or multi-channel mode."; break;
    case RetuneMethod::mts: hint = "The synth is sent the whole tuning. It must support MIDI Tuning Standard."; break;
    case RetuneMethod::monoBend: hint = "One note at a time, bent into place: works with almost any synth."; break;
    case RetuneMethod::none:
    case RetuneMethod::count: hint = "The synth plays its own notes: only right for 12-TET, drums, or a synth with the tuning loaded."; break;
    }
    repaint();
}

void HardwareProfileEditor::load(const HardwareProfile& p)
{
    session.beginEdit("Hardware Profile " + p.name, route.node);
    route.setProfile(p, &session.undoManager());
}

juce::PopupMenu HardwareProfileEditor::libraryMenu()
{
    juce::PopupMenu menu;
    menu.setLookAndFeel(&getLookAndFeel());
    juce::Component::SafePointer<HardwareProfileEditor> safe(this);
    const auto saved = hardwareProfileLibrary().all();
    menu.addSectionHeader(saved.empty() ? "No saved profiles yet" : "Saved profiles");
    const auto current = route.profile();
    for (const auto& p : saved)
        menu.addItem(p.name + "  (" + p.description() + ")", true, p == current, [safe, p] {
            if (safe != nullptr)
                safe->load(p);
        });
    if (!saved.empty())
    {
        juce::PopupMenu removal;
        for (const auto& p : saved)
            removal.addItem(p.name, [name = p.name] { hardwareProfileLibrary().remove(name); });
        menu.addSeparator();
        menu.addSubMenu("Delete", removal);
    }
    return menu;
}

bool HardwareProfileEditor::saveAs(const juce::String& name)
{
    auto p = route.profile();
    p.name = name.trim();
    if (p.name.isEmpty())
        return false;
    if (!hardwareProfileLibrary().save(p))
    {
        hint = "The profile couldn't be saved.";
        repaint();
        return false;
    }
    load(p);
    saveName.clear();
    return true;
}

void HardwareProfileEditor::paint(juce::Graphics& g)
{
    const auto& t = themeOf(*this);
    g.fillAll(t.surface);
    g.setFont(t.font(t.fontNormal));
    for (const auto& [label, control] : rows)
    {
        g.setColour(control->isEnabled() ? t.text : t.textDim);
        g.drawText(label, control->getBounds().withX(juce::roundToInt(t.padding)).withRight(control->getX() - juce::roundToInt(t.spacing)),
                   juce::Justification::centredLeft, true);
    }
    g.setColour(t.textDim);
    g.setFont(t.font(t.fontSmall));
    g.drawFittedText(hint, getLocalBounds().reduced(juce::roundToInt(t.padding)).removeFromBottom(juce::roundToInt(t.fontSmall * 4.0f)),
                     juce::Justification::bottomLeft, 3);
}

void HardwareProfileEditor::resized()
{
    const auto& t = themeOf(*this);
    auto area = getLocalBounds().reduced(juce::roundToInt(t.padding));
    area.removeFromBottom(juce::roundToInt(t.fontSmall * 4.0f + t.spacing));
    const int step = area.getHeight() / static_cast<int>(rows.size());
    for (auto& [label, control] : rows)
        control->setBounds(area.removeFromTop(step).withTrimmedLeft(area.getWidth() * 2 / 5).withSizeKeepingCentre(area.getWidth() * 3 / 5, juce::jmin(step - 2, juce::roundToInt(t.controlHeight))));
}

// --- HardwareControls ---------------------------------------------------------------------------------------

HardwareControls::HardwareControls(SessionController& s, AudioEngine& e, HardwareRouteNode r, Layout l)
    : session(s), engine(e), route(std::move(r)), layout(l)
{
    setTitle("MIDI To");
    makePortBox();
    channel = makeHardwareChannelBox(session, route);
    addChildComponent(*channel);
    channel->setVisible(layout == Layout::twoRows);
    profile.setTitle("Hardware settings");
    profile.onClick = [this] {
        auto editor = std::make_unique<HardwareProfileEditor>(session, route);
        editor->setLookAndFeel(&getLookAndFeel());
        juce::CallOutBox::launchAsynchronously(std::move(editor), profile.getScreenBounds(), nullptr);
    };
    addAndMakeVisible(profile);
    engine.midiOutputs().addListener(this);
    route.node.addListener(this);
    refresh();
}

HardwareControls::~HardwareControls()
{
    route.node.removeListener(this);
    engine.midiOutputs().removeListener(this);
}

void HardwareControls::makePortBox()
{
    portNames = {""};
    juce::StringArray shown{"No MIDI Out"};
    for (const auto& info : engine.midiOutputs().available())
        if (!info.reserved)
        {
            portNames.add(info.name);
            shown.add(info.name);
        }
    if (const auto current = route.node[route.port].toString(); !portNames.contains(current))
    {
        portNames.add(current);
        shown.add(current + (engine.midiOutputs().isReserved(current) ? " (a control surface's)" : " (not connected)"));
    }
    auto* undo = &session.undoManager();
    port = std::make_unique<NumberBox>(std::make_unique<ValueBinding>(
        ParameterSpec::choice("midiOutput", "MIDI To", shown, 0).inGroup("I/O"),
        [n = route.node, id = route.port, names = portNames] { return static_cast<double>(juce::jmax(0, names.indexOf(n[id].toString()))); },
        [n = route.node, id = route.port, names = portNames, undo](double v) mutable {
            n.setProperty(id, names[juce::jlimit(0, names.size() - 1, juce::roundToInt(v))], undo);
        },
        undo, route.node, [n = route.node, id = route.port](const juce::ValueTree& tree, const juce::Identifier& p) { return tree == n && p == id; }));
    port->setTooltip(route.node.hasType(ids::track) ? "Where the track's MIDI goes when it has no instrument: a hardware synth."
                                                    : "The MIDI output the synth is on.");
    addAndMakeVisible(*port);
}

void HardwareControls::midiOutputsChanged()
{
    removeChildComponent(port.get());
    makePortBox();
    resized();
    refresh();
}

void HardwareControls::valueTreePropertyChanged(juce::ValueTree& tree, const juce::Identifier& property)
{
    if (tree == route.node && property == route.port && !portNames.contains(tree[property].toString()))
        midiOutputsChanged(); // undo brought back one that isn't here
    else if (tree == route.node || tree.hasType(HardwareProfile::nodeType))
        refresh();
}

void HardwareControls::refresh()
{
    auto* out = route.live();
    if (const int missed = out != nullptr ? out->takeUnreachable() : 0; missed > 0)
    {
        unreachable = missed;
        quietChecks = 0;
    }
    else if (++quietChecks > 20) // ten seconds without one
        unreachable = 0;
    const bool routed = route.node[route.port].toString().isNotEmpty();
    // Only notes that are sent can miss. A mixer has a strip for every track, and most send nowhere:
    // a timer each would be most of what an idle window costs.
    if (!routed)
        stopTimer();
    else if (!isTimerRunning())
        startTimer(500);
    const auto p = route.profile();
    channel->setEnabled(routed && p.method != RetuneMethod::perNote);
    profile.setEnabled(routed);
    const auto text = !routed ? juce::String("Retuning") : p.name.isNotEmpty() ? p.name : HardwareProfile::methodName(p.method);
    if (profile.getButtonText() != text)
        profile.setButtonText(text);
    const auto now = route.warning(session, unreachable);
    profile.setTooltip(now.isNotEmpty() ? now : p.description());
    if (now != warning)
    {
        warning = now;
        repaint();
    }
}

void HardwareControls::paintOverChildren(juce::Graphics& g)
{
    if (warning.isEmpty())
        return;
    const auto& t = themeOf(*this);
    g.setColour(t.solo);
    g.drawRoundedRectangle(profile.getBounds().toFloat().reduced(1.0f), t.radius, 2.0f);
}

void HardwareControls::resized()
{
    const auto& t = themeOf(*this);
    auto area = getLocalBounds();
    const int h = juce::roundToInt(t.controlHeight);
    if (layout == Layout::oneRow)
    {
        port->setBounds(area.removeFromLeft(area.getWidth() * 11 / 20).withTrimmedRight(1));
        profile.setBounds(area.withTrimmedLeft(1));
        return;
    }
    port->setBounds(area.removeFromTop(h));
    area.removeFromTop(juce::roundToInt(t.spacing));
    auto row = area.removeFromTop(h);
    channel->setBounds(row.removeFromLeft(row.getWidth() * 2 / 5).withTrimmedRight(1));
    profile.setBounds(row.withTrimmedLeft(1));
}

} // namespace lattice::ui
