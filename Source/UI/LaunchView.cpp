#include "LaunchView.h"
#include "Arrangement.h"
#include "ClipTempoPitch.h"
#include "../Devices/Sampler.h"
#include "../Devices/KeysSampler.h"
#include "../Model/MidiImport.h"
#include "../Control/ControlSurfaces.h"

namespace lathe
{
namespace
{
const LaunchQuantize kQuantizes[] = { LaunchQuantize::none, LaunchQuantize::sixteenth, LaunchQuantize::eighth, LaunchQuantize::quarter,
                                      LaunchQuantize::half, LaunchQuantize::bar, LaunchQuantize::bars2, LaunchQuantize::bars4, LaunchQuantize::bars8 };

/** "1 bar", and "None" with a capital, as a menu shows it. */
String quantizeText (LaunchQuantize q)   { return q == LaunchQuantize::none ? String ("None") : session::quantizeName (q); }

int quantizeId (LaunchQuantize q)          { return (int) q + 10; }
LaunchQuantize quantizeFromId (int id)     { return (LaunchQuantize) (id - 10); }

Path triangle (Rectangle<float> r)
{
    Path p;
    p.addTriangle (r.getX(), r.getY(), r.getX(), r.getBottom(), r.getRight(), r.getCentreY());
    return p;
}

/** On and off about twice a second, for what's waiting for its launch point. */
bool blinkOn()   { return (Time::getMillisecondCounter() / 220) % 2 == 0; }

Colour clipColour (const Track& t, const Clip& c)   { return c.launch.colour.isTransparent() ? t.colour : c.launch.colour; }

String plural (int n, const String& noun)   { return String (n) + " " + noun + (n == 1 ? "" : "s"); }

/** The longest a clip can be, in beats: an audio clip's file runs out. */
double longestClip (AppContext& ctx, const Clip& c)
{
    if (c.kind == ClipKind::audio)
        if (auto src = ctx.pool.get (c.file))
            return (double) (src->lengthInSamples - c.sourceOffset) / ctx.edit.slotSamplesPerBeat (c, src->sampleRate);
    return 1.0e9;
}

bool isAudioFile (const File& f)   { return f.hasFileExtension ("wav;aif;aiff;flac;mp3;ogg"); }
bool isMidiFile (const File& f)    { return f.hasFileExtension ("mid;midi"); }

const char* const kColourNames[] = { "Clay", "Ochre", "Moss", "Jade", "Steel", "Iris", "Rose", "Stone" };

/** Colours for a launch clip: item 100 + i is the palette's, 99 the track's own. */
PopupMenu colourMenu (Colour now)
{
    PopupMenu m;
    m.addItem (99, "The Track's Colour", true, now.isTransparent());
    m.addSeparator();
    auto& palette = getTrackPalette();
    for (int i = 0; i < palette.size(); ++i)
        m.addColouredItem (100 + i, kColourNames[i % 8], palette[i], true, now == palette[i]);
    return m;
}
} // namespace

//==============================================================================
/** A track's input row in the Launch view: the same picker, channel button and monitoring as the
    mixer's "In" row, so behaviour, undo and dimming match. */
class LaunchView::InputStrip : public Component
{
public:
    InputStrip (AppContext& c, std::shared_ptr<Track> t) : ctx (c), track (std::move (t))
    {
        if (! track->holdsClips())
            return;
        input.setWantsKeyboardFocus (false);
        input.setTooltip (track->isMidi()
                              ? "MIDI input: a device (or All of them), another MIDI track, or None. Play or record it while the track is armed."
                              : "Audio input: your interface, or another track (to record an instrument with its effects)");
        input.onChange = [this]
        {
            if (track->isMidi()) applyMidiInput (input, *track, ctx.engine.getMidiInputNames());
            else                 applyAudioInput (input, *track);
            ctx.edit.changed();
        };
        addAndMakeVisible (input);

        if (track->isMidi())
        {
            inputChannel.onPick = [this] (int ch)
            {
                track->midiInputChannel = ch;
                ctx.edit.changed();
            };
            addAndMakeVisible (inputChannel);
        }

        for (auto* b : { &monAuto, &monIn, &monOff })
        {
            b->setClickingTogglesState (false);
            b->setWantsKeyboardFocus (false);
            b->setColour (TextButton::buttonOnColourId, theme::accent);
            addAndMakeVisible (b);
        }
        monAuto.setTooltip ("Monitor: hear the input while the track is armed");
        monIn.setTooltip ("Monitor: always hear the input, armed or not");
        monOff.setTooltip ("Monitor: never hear the input (use the interface's direct monitoring)");
        monAuto.onClick = [this] { setMonitor (Monitor::automatic); };
        monIn.onClick   = [this] { setMonitor (Monitor::in); };
        monOff.onClick  = [this] { setMonitor (Monitor::off); };
        update();
    }

    const std::shared_ptr<Track>& getTrack() const noexcept   { return track; }

    /** Shows the track as it is; refills the input list only when its choices could have changed. */
    void update()
    {
        if (! track->holdsClips())
            return;
        const auto key = track->isMidi() ? midiInputKey (ctx.edit, *track, ctx.engine.getMidiInputNames())
                                         : audioInputKey (ctx.edit, *track, ctx.engine.getInputChannelNames().size());
        if (key != inputKey)
        {
            inputKey = key;
            if (track->isMidi()) fillMidiInputs (input, ctx.edit, *track, ctx.engine.getMidiInputNames());
            else                 fillAudioInputs (input, ctx.edit, *track, ctx.engine.getInputChannelNames().size());
        }
        if (track->isMidi())
        {
            inputChannel.show (*track);
            // Say what the channel is for, as it's how a multi-channel sequencer is split across tracks.
            inputChannel.setTooltip (inputChannel.getTooltip()
                                     + ". Which MIDI channel this track hears: pick one per track to split a multi-track sequencer.");
        }
        const int mon = track->monitor.load();
        monAuto.setToggleState (mon == (int) Monitor::automatic, dontSendNotification);
        monIn.setToggleState (mon == (int) Monitor::in, dontSendNotification);
        monOff.setToggleState (mon == (int) Monitor::off, dontSendNotification);
        setAlpha (ctx.isLocalOnly (track->id) ? 0.4f : 1.0f);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (3, 4);
        auto top = r.removeFromTop (20);
        if (track->isMidi())
        {
            inputChannel.setBounds (top.removeFromRight (30));
            top.removeFromRight (2);
        }
        input.setBounds (top);
        r.removeFromTop (2);
        auto m = r.removeFromTop (20);
        const int w = m.getWidth() / 3;
        monAuto.setBounds (m.removeFromLeft (w));
        monIn.setBounds (m.removeFromLeft (w));
        monOff.setBounds (m);
    }

private:
    void setMonitor (Monitor m)
    {
        track->monitor = (int) m;
        ctx.edit.touched();
        update();
    }

    AppContext& ctx;
    std::shared_ptr<Track> track;
    ComboBox input;
    MidiInputChannelButton inputChannel;
    TextButton monAuto { "Auto" }, monIn { "In" }, monOff { "Off" };
    String inputKey;
};

//==============================================================================
LaunchView::LaunchView (AppContext& c) : ctx (c)
{
    setWantsKeyboardFocus (true);

    quantizeLabel.setText ("Clips launch on", dontSendNotification);
    quantizeLabel.setFont (theme::font (12.0f));
    quantizeLabel.setColour (Label::textColourId, theme::textDim);
    addAndMakeVisible (quantizeLabel);
    for (auto q : kQuantizes)
        quantizeBox.addItem (q == LaunchQuantize::none ? String ("None (right away)") : session::quantizeName (q), quantizeId (q));
    quantizeBox.setTooltip ("Launch quantize: a clip you launch waits for the next one of these, so it comes in on time. "
                            "A clip can have its own (in the Launch panel).");
    quantizeBox.setWantsKeyboardFocus (false);
    quantizeBox.onChange = [this]
    {
        const auto q = quantizeFromId (quantizeBox.getSelectedId());
        if (quantizeBox.getSelectedId() == 0 || q == ctx.edit.launchQuantize)
            return;
        ctx.edit.commitUndoStep();
        ctx.edit.launchQuantize = q;
        ctx.edit.changed();
    };
    addAndMakeVisible (quantizeBox);

    recordingLabel.setText (String (CharPointer_UTF8 ("\xe2\x97\x8f")) + " Recording what you launch onto the arrangement", dontSendNotification);
    recordingLabel.setFont (theme::font (12.0f));
    recordingLabel.setColour (Label::textColourId, theme::record);
    recordingLabel.setTooltip ("Record is on: the clips you launch go onto the arrangement when you stop recording.");
    addChildComponent (recordingLabel);

    addAudioButton.onClick = [this] { ctx.selectTrack (ctx.edit.addTrack (TrackKind::audio)->id); };
    addMidiButton.onClick = [this] { ctx.selectTrack (ctx.edit.addTrack (TrackKind::midi)->id); };
    addAudioButton.setTooltip ("Add an audio track  (Ctrl/Cmd+T)");
    addMidiButton.setTooltip ("Add a MIDI track  (Ctrl/Cmd+Shift+T)");
    for (auto* b : { &addAudioButton, &addMidiButton })
    {
        b->setWantsKeyboardFocus (false);
        addAndMakeVisible (b);
    }

    inputsShown = ctx.settings.getBoolValue ("launchInputs", true);
    styleToggle (inputsButton, "I/O", theme::accent,
                 "Show each track's input: the audio or MIDI input it records and plays, the MIDI channel it hears, and monitoring. "
                 "Give tracks one channel each to split a multi-track sequencer.");
    inputsButton.setWantsKeyboardFocus (false);
    inputsButton.setToggleState (inputsShown, dontSendNotification);
    inputsButton.onClick = [this] { setInputsShown (! inputsShown); };
    addAndMakeVisible (inputsButton);
    inputsHolder.setInterceptsMouseClicks (false, true);
    addChildComponent (inputsHolder);
    inputsHolder.setVisible (inputsShown);

    for (auto* b : { &hbar, &vbar })
    {
        b->addListener (this);
        b->setAutoHide (false);
        addAndMakeVisible (b);
    }
    refresh();
}

LaunchView::~LaunchView()
{
    hbar.removeListener (this);
    vbar.removeListener (this);
}

int LaunchView::numRows() const
{
    return ctx.edit.scenes.empty() ? Edit::kDefaultScenes : (int) ctx.edit.scenes.size();
}

Rectangle<int> LaunchView::gridArea() const
{
    return getLocalBounds().withTrimmedTop (kToolbar + kHeader).withTrimmedBottom (kFooter + kScroll + inputsHeight()).withTrimmedRight (kScenes + kScroll);
}

Rectangle<int> LaunchView::inputsArea() const
{
    const auto grid = gridArea();
    return { 0, grid.getBottom(), grid.getRight(), inputsHeight() };
}

void LaunchView::setInputsShown (bool on)
{
    if (on == inputsShown)
        return;
    inputsShown = on;
    ctx.settings.setValue ("launchInputs", on);
    inputsButton.setToggleState (on, dontSendNotification);
    inputsHolder.setVisible (on);
    resized();
    repaint();
}

void LaunchView::updateInputStrips()
{
    // One strip per track, in track order: rebuilt when the tracks change, else just brought up to date.
    bool same = inputStrips.size() == numTracks();
    for (int i = 0; same && i < numTracks(); ++i)
        same = inputStrips[i]->getTrack() == ctx.edit.tracks[(size_t) i];
    if (! same)
    {
        inputStrips.clear();
        for (auto& t : ctx.edit.tracks)
            inputsHolder.addAndMakeVisible (inputStrips.add (new InputStrip (ctx, t)));
    }
    else
        for (auto* s : inputStrips)
            s->update();
    layoutInputStrips();
}

void LaunchView::layoutInputStrips()
{
    inputsHolder.setBounds (inputsArea());
    for (int i = 0; i < inputStrips.size(); ++i)
        inputStrips[i]->setBounds (columnX (i), 0, kColumn, kInputs);
}

void LaunchView::refresh()
{
    // Slots of tracks and scenes that are gone aren't selected any more.
    auto gone = [this] (const Edit::SlotRef& s) { return s.row >= numRows() || ctx.edit.findTrack (s.trackId) == nullptr; };
    auto& sel = ctx.selection;
    for (auto it = sel.slots.begin(); it != sel.slots.end();)
        it = gone (*it) ? sel.slots.erase (it) : std::next (it);
    if (gone (sel.slot))
        sel.slot = sel.slots.empty() ? Edit::SlotRef() : *sel.slots.begin();
    if (selectedScene >= numRows())
        selectedScene = -1;

    quantizeBox.setSelectedId (quantizeId (ctx.edit.launchQuantize), dontSendNotification);
    shown.assign ((size_t) numTracks(), {});
    updateScrollBars();
    updateInputStrips();
    repaint();
}

void LaunchView::updateScrollBars()
{
    const auto grid = gridArea();
    const int wide = numTracks() * kColumn + 2 * 74, tall = (numRows() + 1) * kRow;
    scrollX = jlimit (0, jmax (0, wide - grid.getWidth()), scrollX);
    scrollY = jlimit (0, jmax (0, tall - grid.getHeight()), scrollY);
    hbar.setRangeLimits (0.0, jmax (wide, grid.getWidth()), dontSendNotification);
    hbar.setCurrentRange (scrollX, grid.getWidth(), dontSendNotification);
    vbar.setRangeLimits (0.0, jmax (tall, grid.getHeight()), dontSendNotification);
    vbar.setCurrentRange (scrollY, grid.getHeight(), dontSendNotification);

    // + Audio and + MIDI after the last column (they go under the scenes when it's scrolled past).
    int x = columnX (numTracks()) + 6;
    for (auto* b : { &addAudioButton, &addMidiButton })
    {
        b->setBounds (x, kToolbar + 12, 64, 22);
        b->setVisible (x + 64 <= grid.getRight());
        x += 68;
    }
    layoutInputStrips();
}

void LaunchView::scrollBarMoved (ScrollBar* bar, double start)
{
    (bar == &hbar ? scrollX : scrollY) = roundToInt (start);
    updateScrollBars();
    repaint();
}

void LaunchView::resized()
{
    auto bar = getLocalBounds().removeFromTop (kToolbar).reduced (8, 5);
    quantizeLabel.setBounds (bar.removeFromLeft (94));
    quantizeBox.setBounds (bar.removeFromLeft (136));
    bar.removeFromLeft (14);
    inputsButton.setBounds (bar.removeFromRight (40));
    recordingLabel.setBounds (bar.removeFromLeft (jmin (bar.getWidth(), 330)));

    const auto grid = gridArea();
    hbar.setBounds (grid.getX(), getHeight() - kScroll, grid.getWidth(), kScroll);
    vbar.setBounds (getWidth() - kScroll, grid.getY(), kScroll, grid.getHeight());
    updateScrollBars();
}

void LaunchView::tick()
{
    // Only the columns that are doing something, or just stopped.
    bool scenes = false;
    shown.resize ((size_t) numTracks());
    for (int t = 0; t < numTracks(); ++t)
    {
        const auto st = ctx.engine.getSessionStatus (ctx.edit.tracks[(size_t) t]->id);
        auto& was = shown[(size_t) t];
        const bool busy = st.playing >= 0 || st.queued >= 0 || st.stopQueued || st.recording >= 0;
        const bool changed = st.playing != was.playing || st.queued != was.queued || st.stopQueued != was.stopQueued
                          || st.recording != was.recording || st.overriding != was.overriding;
        was = st;
        if (busy || changed)
            repaint (columnX (t), kToolbar, kColumn, getHeight() - kToolbar);
        scenes = scenes || busy || changed;
    }
    recordingLabel.setVisible (ctx.engine.isRecordingLaunches());
    // The levels under each column.
    if (ctx.engine.isPlaying())
        repaint (0, getHeight() - kScroll - 8, gridArea().getWidth(), 8);
    if (scenes)
        repaint (getWidth() - kScenes - kScroll, kToolbar, kScenes, getHeight() - kToolbar);
}

//==============================================================================
Rectangle<int> LaunchView::footerButton (int track, Hit::Zone zone) const
{
    auto r = Rectangle<int> (columnX (track), getHeight() - kScroll - kFooter, kColumn, kFooter - 8).reduced (3, 2);
    auto top = r.removeFromTop (r.getHeight() / 2).withTrimmedBottom (1);
    if (zone == Hit::stop)
        return top;
    const int w = r.getWidth() / 3;
    r = r.withTrimmedTop (1);
    if (zone == Hit::arm)  return r.withWidth (w).withTrimmedRight (1);
    if (zone == Hit::solo) return r.withTrimmedLeft (w).withWidth (w).reduced (1, 0);
    return r.withTrimmedLeft (2 * w).withTrimmedLeft (1);
}

LaunchView::Hit LaunchView::hitTestAt (Point<int> p) const
{
    Hit h;
    const auto grid = gridArea();
    const int footerTop = getHeight() - kScroll - kFooter;
    if (p.y < kToolbar || p.y >= getHeight() - kScroll || p.x < 0)
        return h;
    const int row = (p.y - rowY (0) >= 0) ? (p.y - rowY (0)) / kRow : -1;
    const bool inRows = p.y >= grid.getY() && p.y < grid.getBottom();

    if (p.x >= grid.getRight())
    {
        if (p.x >= getWidth() - kScroll)
            return h;
        if (p.y >= footerTop)
            h.zone = Hit::stopAll;
        else if (inRows && row >= 0 && row < numRows())
        {
            h.row = row;
            h.zone = p.x < grid.getRight() + 6 + kLaunch ? Hit::sceneLaunch : Hit::scene;
        }
        else if (inRows && row == numRows())
            h.zone = Hit::addScene;
        return h;
    }

    const int track = (p.x + scrollX) / kColumn;
    if (track >= numTracks())
    {
        if (inRows && row >= 0 && row < numRows())
            h.row = row;   // a file dropped here gets a new track
        return h;
    }
    h.track = track;
    if (p.y < kToolbar + kHeader)
        h.zone = Hit::trackHeader;
    else if (p.y >= footerTop)
    {
        for (auto z : { Hit::stop, Hit::arm, Hit::solo, Hit::mute })
            if (footerButton (track, z).contains (p))
                h.zone = z;
    }
    else if (inRows && row >= 0 && row < numRows())
    {
        h.row = row;
        h.zone = p.x - columnX (track) < kLaunch ? Hit::launch : Hit::slot;
    }
    return h;
}

std::optional<control::LearnTarget> LaunchView::learnTargetAt (Point<int> p, Rectangle<int>& area)
{
    using control::Action;
    const auto h = hitTestAt (p);
    switch (h.zone)
    {
        case Hit::launch: case Hit::slot:
            area = cellBounds (h.track, h.row);
            return learn::slotTarget (ctx, h.track, h.row);
        case Hit::sceneLaunch: case Hit::scene:
            area = Rectangle<int> (gridArea().getRight() + 6, rowY (h.row), kScenes - 8, kRow);
            return learn::sceneTarget (ctx, h.row);
        case Hit::stop: case Hit::arm: case Hit::solo: case Hit::mute:
        {
            area = footerButton (h.track, h.zone);
            const auto a = h.zone == Hit::stop ? Action::stopTrack : h.zone == Hit::arm ? Action::arm : h.zone == Hit::solo ? Action::solo : Action::mute;
            return learn::trackTarget (ctx, *ctx.edit.tracks[(size_t) h.track], a);
        }
        case Hit::stopAll:
            area = Rectangle<int> (gridArea().getRight() + 6, getHeight() - kScroll - kFooter, kScenes - 8, kFooter - 8);
            return learn::simple (Action::stopAll, "stop every clip");
        default:
            return std::nullopt;
    }
}

//==============================================================================
void LaunchView::paintCell (Graphics& g, int track, int row, const Engine::SessionStatus& st)
{
    auto& t = *ctx.edit.tracks[(size_t) track];
    const auto* c = ctx.edit.slotClip (t, row);
    const auto r = cellBounds (track, row).toFloat().reduced (1.5f);
    const bool queued = st.queued == row, recording = st.recording == row, playing = st.playing == row && c != nullptr;
    const bool hot = hover.zone == Hit::launch && hover.track == track && hover.row == row;
    auto icon = r.withWidth ((float) kLaunch - 1.5f).withSizeKeepingCentre (11.0f, 11.0f);

    if (recording)
    {
        g.setColour (theme::record);
        g.fillRoundedRectangle (r, 3.0f);
        g.setColour (Colours::white);
        // Launch it again to stop: a square, as the take is running.
        g.fillRect (icon.reduced (1.0f));
        g.setFont (theme::font (11.5f, true));
        g.drawText ("Rec  " + String (st.beats / ctx.edit.beatsPerBar(), 1) + " bars", r.withTrimmedLeft ((float) kLaunch).reduced (2.0f, 0.0f).toNearestInt(),
                    Justification::centredLeft, true);
    }
    else if (c == nullptr)
    {
        g.setColour (track % 2 ? theme::laneAlt : theme::lane);
        g.fillRoundedRectangle (r, 3.0f);
        if (t.arm.load())
        {
            // Armed: launching an empty slot records into it.
            const bool lit = ! queued || blinkOn();
            g.setColour (theme::record.withAlpha (hot || (queued && lit) ? 1.0f : queued ? 0.2f : 0.65f));
            g.fillEllipse (icon.reduced (0.5f));
        }
        else
        {
            g.setColour (hot ? theme::textDim : theme::gridBar);
            g.drawRect (icon.reduced (1.5f), 1.0f);
        }
    }
    else
    {
        const auto colour = clipColour (t, *c);
        const auto ink = theme::textOn (colour);
        g.setColour (colour);
        g.fillRoundedRectangle (r, 3.0f);
        if (hot)
        {
            g.setColour (Colours::white.withAlpha (0.18f));
            g.fillRoundedRectangle (r, 3.0f);
        }

        if (playing)
        {
            // How far through its loop, as a ring round the triangle.
            const auto ring = icon.expanded (3.5f);
            const float through = (float) jlimit (0.0, 1.0, st.beats / jmax (0.01, c->length));
            g.setColour (ink.withAlpha (0.3f));
            g.drawEllipse (ring, 2.0f);
            Path arc;
            arc.addCentredArc (ring.getCentreX(), ring.getCentreY(), ring.getWidth() * 0.5f, ring.getHeight() * 0.5f, 0.0f,
                               0.0f, MathConstants<float>::twoPi * through, true);
            g.setColour (ink);
            g.strokePath (arc, PathStrokeType (2.0f));
            g.fillPath (triangle (icon.reduced (2.5f).translated (0.8f, 0.0f)));
        }
        else
        {
            g.setColour (ink.withAlpha (queued && ! blinkOn() ? 0.15f : 0.9f));
            g.fillPath (triangle (icon.reduced (1.0f).translated (0.5f, 0.0f)));
        }

        auto text = r.withTrimmedLeft ((float) kLaunch).withTrimmedRight (4.0f);
        // What happens after it: an arrow for follow actions, 1x for a clip that plays once.
        const auto mark = c->launch.hasFollow() ? String::fromUTF8 ("\xe2\x86\x92") : c->launch.loop ? String() : String ("1x");
        g.setColour (ink);
        if (mark.isNotEmpty())
        {
            g.setFont (theme::font (11.0f, true));
            g.drawText (mark, text.removeFromRight (14.0f), Justification::centredRight, false);
        }
        g.setFont (theme::font (12.0f, playing));
        const bool gone = c->kind == ClipKind::audio && ctx.missingFiles.count (c->file.getFullPathName()) > 0;
        g.drawText (gone ? "Missing: " + c->file.getFileName() : c->name, text, Justification::centredLeft, true);

        if (playing)
        {
            g.setColour (Colours::white.withAlpha (0.9f));
            g.drawRoundedRectangle (r, 3.0f, 1.5f);
        }
        else if (queued && blinkOn())
        {
            g.setColour (Colours::white.withAlpha (0.8f));
            g.drawRoundedRectangle (r, 3.0f, 1.5f);
        }
    }

    if (ctx.selection.slots.count ({ t.id, row }) > 0)
    {
        g.setColour (theme::accent);
        g.drawRoundedRectangle (r.expanded (0.5f), 3.0f, 2.0f);
    }
}

void LaunchView::paintScene (Graphics& g, int row)
{
    const auto r = Rectangle<int> (gridArea().getRight() + 6, rowY (row), kScenes - 8, kRow).toFloat().reduced (1.5f);
    const bool hot = hover.zone == Hit::sceneLaunch && hover.row == row;
    g.setColour (selectedScene == row ? theme::headerSel : theme::panelRaised);
    g.fillRoundedRectangle (r, 3.0f);

    // Waiting to launch: any track with this row queued. Playing: any track playing this row.
    bool queued = false, playing = false;
    for (auto& s : shown)
    {
        queued = queued || s.queued == row;
        playing = playing || s.playing == row;
    }
    auto icon = r.withWidth ((float) kLaunch).withSizeKeepingCentre (11.0f, 11.0f);
    g.setColour (playing || hot || (queued && blinkOn()) ? theme::accent : queued ? theme::control : theme::text);
    g.fillPath (triangle (icon));

    auto text = r.withTrimmedLeft ((float) kLaunch + 2.0f).withTrimmedRight (6.0f);
    const auto name = row < (int) ctx.edit.scenes.size() ? ctx.edit.scenes[(size_t) row].name : String();
    g.setColour (theme::textDim);
    g.setFont (theme::font (11.5f));
    g.drawText (String (row + 1), text.removeFromLeft (name.isEmpty() ? text.getWidth() : 20.0f), Justification::centredLeft, false);
    if (name.isNotEmpty())
    {
        g.setColour (theme::text);
        g.setFont (theme::font (12.5f, true));
        g.drawText (name, text, Justification::centredLeft, true);
    }
}

void LaunchView::paint (Graphics& g)
{
    auto& edit = ctx.edit;
    g.fillAll (theme::window);
    g.setColour (theme::panel);
    g.fillRect (getLocalBounds().removeFromTop (kToolbar));
    g.setColour (theme::border);
    g.drawHorizontalLine (kToolbar - 1, 0.0f, (float) getWidth());

    const auto grid = gridArea();
    const int footerTop = getHeight() - kScroll - kFooter;
    std::vector<Engine::SessionStatus> now;
    for (auto& t : edit.tracks)
        now.push_back (ctx.engine.getSessionStatus (t->id));

    {
        Graphics::ScopedSaveState s (g);
        g.reduceClipRegion (0, kToolbar, grid.getRight(), getHeight() - kToolbar - kScroll);

        for (int i = 0; i < numTracks(); ++i)
        {
            const int x = columnX (i);
            if (x + kColumn < 0 || x > grid.getRight())
                continue;
            auto& t = *edit.tracks[(size_t) i];
            const auto& st = now[(size_t) i];

            // the track's name, on its colour, under its group's
            auto head = Rectangle<int> (x, kToolbar, kColumn, kHeader);
            if (auto group = edit.findGroup (t.groupId))
            {
                auto tag = head.removeFromTop (12);
                g.setColour (group->colour);
                g.fillRect (tag.withTrimmedBottom (1));
                const bool first = i == 0 || edit.tracks[(size_t) i - 1]->groupId != t.groupId;
                if (first)
                {
                    g.setColour (theme::textOn (group->colour));
                    g.setFont (theme::font (10.0f, true));
                    g.drawText (group->name, tag.reduced (5, 0), Justification::centredLeft, true);
                }
            }
            else
                head.removeFromTop (12);
            const auto name = head.reduced (1, 1);
            g.setColour (t.colour);
            g.fillRect (name);
            g.setColour (theme::textOn (t.colour));
            g.setFont (theme::font (12.5f, true));
            g.drawText (t.name, name.reduced (6, 0), Justification::centredLeft, true);
            if (ctx.isSelected (t.id))
            {
                g.setColour (theme::accent);
                g.drawRect (name.expanded (1, 0), 2);
            }

            // stop, arm / solo / mute, level
            const auto stop = footerButton (i, Hit::stop);
            g.setColour (hover == Hit { Hit::stop, i, -1 } ? theme::controlHi : theme::panelRaised);
            g.fillRoundedRectangle (stop.toFloat(), 2.0f);
            g.setColour (st.stopQueued && blinkOn() ? theme::accent : st.playing >= 0 || st.recording >= 0 ? theme::text : theme::textDim);
            g.fillRect (stop.withSizeKeepingCentre (9, 9));
            auto toggle = [&] (Hit::Zone z, bool on, Colour onColour, const String& text)
            {
                const auto b = footerButton (i, z).toFloat();
                g.setColour (on ? onColour : hover == Hit { z, i, -1 } ? theme::controlHi : theme::control);
                g.fillRoundedRectangle (b, 2.0f);
                if (text.isEmpty())
                {
                    g.setColour (on ? theme::textDark : theme::record.withSaturation (0.45f));
                    g.fillEllipse (b.withSizeKeepingCentre (9.0f, 9.0f));
                }
                else
                {
                    g.setColour (on ? theme::textDark : theme::text);
                    g.setFont (theme::font (12.0f));
                    g.drawText (text, b, Justification::centred, false);
                }
            };
            toggle (Hit::arm, t.arm.load(), theme::record, {});
            toggle (Hit::solo, t.solo.load(), theme::solo, "S");
            toggle (Hit::mute, t.mute.load(), theme::mute, "M");

            auto level = Rectangle<float> ((float) x + 3.0f, (float) (getHeight() - kScroll - 7), (float) kColumn - 6.0f, 4.0f);
            g.setColour (theme::border);
            g.fillRect (level);
            const float peak = jmax (t.meterL.load(), t.meterR.load());
            const float pos = ctx.engine.isPlaying() && peak > 0.0f ? theme::dbToFaderPos (Decibels::gainToDecibels (peak)) : 0.0f;
            g.setColour (peak > 1.0f ? theme::meterHigh : pos > 0.65f ? theme::meterMid : theme::meterLow);
            g.fillRect (level.withWidth (level.getWidth() * jlimit (0.0f, 1.0f, pos)));

            if (ctx.isLocalOnly (t.id))
            {
                g.setColour (theme::window.withAlpha (0.62f));
                g.fillRect (x, footerTop, kColumn, kFooter);
                g.fillRect (x, kToolbar, kColumn, kHeader);
            }
        }

        g.reduceClipRegion (grid);
        for (int i = 0; i < numTracks(); ++i)
        {
            if (columnX (i) + kColumn < 0 || columnX (i) > grid.getRight())
                continue;
            for (int row = 0; row < numRows(); ++row)
                if (rowY (row) + kRow > grid.getY() && rowY (row) < grid.getBottom())
                    paintCell (g, i, row, now[(size_t) i]);
            if (ctx.isLocalOnly (edit.tracks[(size_t) i]->id))
            {
                g.setColour (theme::window.withAlpha (0.62f));
                g.fillRect (columnX (i), grid.getY(), kColumn, grid.getHeight());
            }
        }

        if (edit.tracks.empty())
        {
            g.setColour (theme::textDim);
            g.setFont (theme::font (14.0f));
            g.drawText ("Add a track with the buttons above, or drop audio files here.", grid.reduced (20, 0).withHeight (60), Justification::centredLeft);
        }

        // where a drag would land
        if (dropRow >= 0)
        {
            const auto colour = dropFits ? theme::accent : theme::record;
            auto outline = [&] (int track, int row)
            {
                const auto r = cellBounds (track, row).toFloat().reduced (1.5f);
                g.setColour (colour.withAlpha (0.25f));
                g.fillRoundedRectangle (r, 3.0f);
                g.setColour (colour);
                g.drawRoundedRectangle (r, 3.0f, 2.0f);
            };
            if (fileDrop || ctx.clipDrag == nullptr)
                outline (dropTrack >= 0 ? dropTrack : numTracks(), dropRow);
            else
                for (auto& item : ctx.clipDrag->items)
                    outline (dropTrack + item.trackOffset, dropRow + item.rowOffset);
        }

        // The session box: the tracks and scenes each control surface's pads show, one outline each.
        if (auto* surfaces = ctx.surfaces; surfaces != nullptr && numTracks() > 0)
        {
            const Colour boxColours[] = { Colour (0xffffb340), Colour (0xff4fd3ff), Colour (0xffd97cff) };
            int outlines = 0;
            for (int i = 0; i < surfaces->numDevices(); ++i)
            {
                const auto& d = surfaces->getDevice (i);
                if (! d.enabled)
                    continue;
                const int lastTrack = jmin (numTracks(), d.trackOffset + surfaces->boxColumns (i)) - 1;
                const int lastRow = d.rowOffset + surfaces->boxRows (i) - 1;
                if (lastTrack < d.trackOffset)
                    continue;
                const auto colour = boxColours[outlines++ % 3];
                const auto box = cellBounds (d.trackOffset, d.rowOffset).getUnion (cellBounds (lastTrack, lastRow)).toFloat().expanded (1.0f);
                g.setColour (colour);
                g.drawRoundedRectangle (box, 4.0f, 2.0f);
                g.setFont (theme::font (10.5f, true));
                const auto label = d.map->name;
                const int w = GlyphArrangement::getStringWidthInt (g.getCurrentFont(), label) + 10;
                const auto tag = Rectangle<float> (box.getX() + 6.0f, box.getBottom() - 15.0f, (float) w, 14.0f);
                g.fillRoundedRectangle (tag, 3.0f);
                g.setColour (theme::textOn (colour));
                g.drawText (label, tag, Justification::centred, false);
            }
        }
    }

    // the scenes
    g.setColour (theme::panel);
    g.fillRect (grid.getRight(), kToolbar, kScenes + kScroll, getHeight() - kToolbar);
    g.setColour (theme::border);
    g.drawVerticalLine (grid.getRight(), (float) kToolbar, (float) getHeight());
    g.setColour (theme::textDim);
    g.setFont (theme::font (12.0f, true));
    g.drawText ("Scenes", grid.getRight() + 10, kToolbar + 12, 100, kHeader - 12, Justification::centredLeft);
    {
        Graphics::ScopedSaveState s (g);
        g.reduceClipRegion (grid.getRight(), grid.getY(), kScenes, grid.getHeight());
        for (int row = 0; row < numRows(); ++row)
            if (rowY (row) + kRow > grid.getY() && rowY (row) < grid.getBottom())
                paintScene (g, row);
        const auto add = Rectangle<int> (grid.getRight() + 6, rowY (numRows()), kScenes - 8, kRow).reduced (2, 3);
        g.setColour (hover.zone == Hit::addScene ? theme::controlHi : theme::control);
        g.fillRoundedRectangle (add.toFloat(), 2.0f);
        g.setColour (theme::text);
        g.setFont (theme::font (12.0f));
        g.drawText ("+ Scene", add, Justification::centred);
    }
    const auto stopAll = Rectangle<int> (grid.getRight() + 6, footerTop, kScenes - 8, kFooter - 8).reduced (2, 2);
    g.setColour (hover.zone == Hit::stopAll ? theme::controlHi : theme::control);
    g.fillRoundedRectangle (stopAll.toFloat(), 2.0f);
    g.setColour (theme::text);
    g.fillRect (stopAll.withWidth (34).withSizeKeepingCentre (10, 10));
    g.setFont (theme::font (12.5f));
    g.drawText ("Stop All Clips", stopAll.withTrimmedLeft (34), Justification::centredLeft);

    // The input row: what each part of it is, beside the scenes.
    if (inputsShown)
    {
        const auto io = inputsArea();
        g.setColour (theme::border);
        g.drawHorizontalLine (io.getY(), 0.0f, (float) io.getRight());
        g.setColour (theme::textDim);
        g.setFont (theme::font (11.5f));
        auto labels = Rectangle<int> (grid.getRight() + 10, io.getY() + 4, kScenes - 16, 20);
        g.drawText ("Input", labels, Justification::centredLeft);
        g.drawText ("Monitor", labels.translated (0, 22), Justification::centredLeft);
    }
}

String LaunchView::getTooltip()
{
    const auto h = hitTestAt (getMouseXYRelative());
    const auto quantize = ctx.edit.launchQuantize == LaunchQuantize::none ? String ("right away") : "on the next " + session::quantizeName (ctx.edit.launchQuantize);
    if (h.track >= 0 && ctx.isLocalOnly (ctx.edit.tracks[(size_t) h.track]->id) && h.zone != Hit::launch)
        return "Not yours to push: change it if you like, but it stays on this computer.";
    switch (h.zone)
    {
        case Hit::launch:
        case Hit::slot:
        {
            auto& t = *ctx.edit.tracks[(size_t) h.track];
            if (const auto* c = ctx.edit.slotClip (t, h.row))
                return c->name + ". " + session::describeFollow (c->launch, c->length, ctx.edit.beatsPerBar());
            if (t.arm.load())
                return "Click the circle to record into this slot. Click it again to stop: the take loops from there.";
            return h.zone == Hit::launch ? "Stop this track's clip"
                 : t.isMidi() ? "Double-click for a new clip, or drop a clip or a MIDI file here"
                              : "Drop a clip or an audio file here, or arm the track to record into it";
        }
        case Hit::stop:        return "Stop this track's clip " + quantize;
        case Hit::arm:         return "Arm for recording: click the circle in an empty slot to record into it";
        case Hit::solo:        return "Solo";
        case Hit::mute:        return "Mute";
        case Hit::sceneLaunch: return "Launch every clip in this row. Tracks with an empty slot here stop.";
        case Hit::scene:       return "Double-click to name the scene. Right-click to insert, duplicate, move or delete it.";
        case Hit::stopAll:     return "Stop every clip " + quantize;
        case Hit::addScene:    return "Add a row to the grid";
        case Hit::trackHeader:
        case Hit::none:        break;
    }
    return {};
}

//==============================================================================
void LaunchView::prepare()
{
    if (ctx.edit.scenes.empty())
    {
        ctx.edit.ensureScenes();
        ctx.edit.needsRebuild = true;
    }
    if (ctx.edit.needsRebuild)   // a change made just now reaches the engine before the launch does
    {
        ctx.edit.needsRebuild = false;
        ctx.edit.needsAutomationUpdate = false;
        ctx.engine.rebuild();
    }
}

void LaunchView::launch (int track, int row)
{
    if (! isPositiveAndBelow (track, numTracks()))
        return;
    prepare();
    auto& t = *ctx.edit.tracks[(size_t) track];
    if (ctx.edit.slotClip (t, row) == nullptr && ! t.arm.load())
    {
        ctx.engine.stopTrackClips (t.id);   // an empty slot is a stop button; it never starts the song
        return;
    }
    ctx.engine.launchSlot (t.id, row);
}

void LaunchView::launchScene (int row)
{
    prepare();
    if (! isPositiveAndBelow (row, (int) ctx.edit.scenes.size()))
        return;
    selectedScene = row;
    ctx.engine.launchScene (row);
    repaint();
}

void LaunchView::launchSelected()
{
    const auto s = ctx.selection.slot;
    for (int t = 0; t < numTracks(); ++t)
        if (ctx.edit.tracks[(size_t) t]->id == s.trackId)
            launch (t, s.row);
}

void LaunchView::finished (const String& label, const String& status)
{
    if (label.isNotEmpty())
        ctx.edit.labelNextStep (label, false);
    ctx.edit.changed();
    if (status.isNotEmpty() && ctx.showStatus)
        ctx.showStatus (status);
}

void LaunchView::openClip (int track, int row)
{
    auto t = ctx.edit.tracks[(size_t) track];
    auto* c = ctx.edit.slotClip (*t, row);
    if (c == nullptr)
    {
        if (! t->isMidi())
        {
            ctx.showStatus ("Drop an audio file or a clip here, or arm the track and click the slot's circle to record.");
            return;
        }
        ctx.edit.commitUndoStep();
        const int id = ctx.edit.newSlotClip (*t, row);
        finished ({}, {});
        ctx.selectSlots ({ { t->id, row } }, { t->id, row });
        if (ctx.openClipEditor)
            ctx.openClipEditor (t->id, id);
        return;
    }
    if (c->kind == ClipKind::midi)
    {
        if (ctx.openClipEditor)
            ctx.openClipEditor (t->id, c->id);
    }
    else
        showClipTempoPitch (ctx, t->id, c->id, localAreaToGlobal (cellBounds (track, row)));
}

void LaunchView::renameClip (int trackId, int row)
{
    if (auto t = ctx.edit.findTrack (trackId))
        if (auto* c = ctx.edit.slotClip (*t, row))
            lathe::renameClip (ctx, trackId, c->id);
}

void LaunchView::renameScene (int row)
{
    if (ctx.edit.scenes.empty())
        ctx.edit.ensureScenes();
    if (! isPositiveAndBelow (row, (int) ctx.edit.scenes.size()))
        return;
    const auto uid = ctx.edit.scenes[(size_t) row].uid;
    askForText ("Rename scene " + String (row + 1), {}, ctx.edit.scenes[(size_t) row].name, [context = &ctx, uid] (const String& name)
    {
        const int at = context->edit.sceneIndex (uid);
        if (at < 0)
            return;
        context->edit.scenes[(size_t) at].name = name.trim();
        context->edit.changed();
    });
}

//==============================================================================
void LaunchView::mouseMove (const MouseEvent& e)
{
    const auto h = hitTestAt (e.getPosition());
    if (! (h == hover))
    {
        hover = h;
        repaint();
    }
}

void LaunchView::mouseExit (const MouseEvent&)
{
    hover = {};
    repaint();
}

void LaunchView::mouseDown (const MouseEvent& e)
{
    grabKeyboardFocus();
    narrowOnUp = dragging = false;
    pressed = hitTestAt (e.getPosition());
    const auto h = pressed;
    auto track = h.track >= 0 ? ctx.edit.tracks[(size_t) h.track] : nullptr;

    switch (h.zone)
    {
        case Hit::trackHeader:
            if (e.mods.isPopupMenu())
            {
                if (! ctx.isSelected (track->id))
                    ctx.selectTrack (track->id);
                showTrackMenu (ctx, *this, track, { columnX (h.track), kToolbar, kColumn, kHeader });
            }
            else if (e.mods.isShiftDown())     ctx.extendSelection (track->id, true);
            else if (e.mods.isCommandDown())   ctx.extendSelection (track->id, false);
            else                               ctx.selectTrack (track->id);
            break;

        case Hit::stop:   ctx.engine.stopTrackClips (track->id); break;
        case Hit::stopAll: ctx.engine.stopAllClips(); break;
        case Hit::arm:    track->arm = ! track->arm.load(); ctx.edit.touched(); break;
        case Hit::solo:   toggleSolo (ctx, track.get(), nullptr); break;
        case Hit::mute:   track->mute = ! track->mute.load(); ctx.edit.touched(); break;

        case Hit::addScene:
            ctx.edit.commitUndoStep();
            ctx.edit.ensureScenes();
            if (ctx.edit.addScene() < 0)
                ctx.showStatus ("A song can have at most " + String (Edit::kMaxScenes) + " scenes.");
            break;

        case Hit::sceneLaunch:
            if (e.mods.isPopupMenu()) showSceneMenu (h.row);
            else                      launchScene (h.row);
            break;
        case Hit::scene:
            selectedScene = h.row;
            ctx.selection.picked = AppContext::Selection::Picked::scene;
            if (e.mods.isPopupMenu())
                showSceneMenu (h.row);
            break;

        case Hit::launch:
        case Hit::slot:
        {
            const Edit::SlotRef ref { track->id, h.row };
            auto slots = ctx.selection.slots;
            const bool already = slots.count (ref) > 0;
            if (h.zone == Hit::launch && ! e.mods.isPopupMenu())
            {
                ctx.selectSlots ({ ref }, ref);
                launch (h.track, h.row);
            }
            else if (e.mods.isPopupMenu())
            {
                if (! already)
                    ctx.selectSlots ({ ref }, ref);
                showSlotMenu (h.track, h.row);
            }
            else if (e.mods.isCommandDown())
            {
                if (already) slots.erase (ref); else slots.insert (ref);
                ctx.selectSlots (slots, ref);
            }
            else if (e.mods.isShiftDown() && ctx.selection.slot.row >= 0)
            {
                // The block from the slot clicked last to this one.
                int from = h.track;
                for (int t = 0; t < numTracks(); ++t)
                    if (ctx.edit.tracks[(size_t) t]->id == ctx.selection.slot.trackId)
                        from = t;
                const auto anchor = ctx.selection.slot;
                slots.clear();
                for (int t = jmin (from, h.track); t <= jmax (from, h.track); ++t)
                    for (int row = jmin (anchor.row, h.row); row <= jmax (anchor.row, h.row); ++row)
                        slots.insert ({ ctx.edit.tracks[(size_t) t]->id, row });
                ctx.selectSlots (slots, anchor);
            }
            else if (already && slots.size() > 1)
            {
                narrowOnUp = true;   // it may be a drag of them all
                ctx.selection.slot = ref;
                ctx.selection.picked = AppContext::Selection::Picked::clip;
            }
            else
                ctx.selectSlots ({ ref }, ref);
            break;
        }
        case Hit::none:
            break;
    }
    repaint();
}

void LaunchView::mouseDrag (const MouseEvent& e)
{
    if (dragging || pressed.zone != Hit::slot || e.getDistanceFromDragStart() < 4 || e.mods.isPopupMenu())
        return;
    auto& t = *ctx.edit.tracks[(size_t) jmin (pressed.track, numTracks() - 1)];
    if (ctx.edit.slotClip (t, pressed.row) == nullptr || ctx.selection.slots.count ({ t.id, pressed.row }) == 0)
        return;
    auto* container = DragAndDropContainer::findParentDragContainerFor (this);
    if (container == nullptr)
        return;

    auto drag = std::make_shared<ClipDrag>();
    drag->fromSession = true;
    drag->slots = ctx.selection.slots;
    drag->items = ctx.edit.slotItems (drag->slots, drag->topTrack, drag->topRow);
    drag->grabTrack = pressed.track - drag->topTrack;
    drag->grabRow = pressed.row - drag->topRow;
    ctx.clipDrag = drag;
    dragging = true;
    narrowOnUp = false;

    const auto cell = cellBounds (pressed.track, pressed.row);
    const auto image = createComponentSnapshot (cell).convertedToFormat (Image::ARGB);
    const auto offset = cell.getPosition() - e.getMouseDownPosition();
    container->startDragging (ClipDrag::description, this, ScaledImage (image), false, &offset, &e.source);
}

void LaunchView::mouseUp (const MouseEvent&)
{
    if (narrowOnUp && ! dragging)
        ctx.selectSlots ({ ctx.selection.slot }, ctx.selection.slot);
    narrowOnUp = dragging = false;
    pressed = {};
    repaint();
}

void LaunchView::mouseDoubleClick (const MouseEvent& e)
{
    const auto h = hitTestAt (e.getPosition());
    if (h.zone == Hit::slot)
        openClip (h.track, h.row);
    else if (h.zone == Hit::scene)
        renameScene (h.row);
    else if (h.zone == Hit::trackHeader)
        renameTrack (ctx, ctx.edit.tracks[(size_t) h.track]);
}

void LaunchView::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    float dx = w.deltaX, dy = w.deltaY;
    if (e.mods.isShiftDown() && dx == 0.0f)
        std::swap (dx, dy);
    if (dy != 0.0f)
        vbar.setCurrentRangeStart (vbar.getCurrentRangeStart() - dy * 300.0);
    if (dx != 0.0f)
        hbar.setCurrentRangeStart (hbar.getCurrentRangeStart() - dx * 300.0);
}

bool LaunchView::keyPressed (const KeyPress& k)
{
    if (k == KeyPress::returnKey)
    {
        launchSelected();
        return true;
    }
    int dt = 0, dr = 0;
    if (k == KeyPress::leftKey)       dt = -1;
    else if (k == KeyPress::rightKey) dt = 1;
    else if (k == KeyPress::upKey)    dr = -1;
    else if (k == KeyPress::downKey)  dr = 1;
    else
        return false;
    if (numTracks() == 0)
        return true;
    int track = -1;
    for (int t = 0; t < numTracks(); ++t)
        if (ctx.edit.tracks[(size_t) t]->id == ctx.selection.slot.trackId)
            track = t;
    const bool none = track < 0 || ctx.selection.slot.row < 0;
    track = none ? 0 : jlimit (0, numTracks() - 1, track + dt);
    const int row = none ? 0 : jlimit (0, numRows() - 1, ctx.selection.slot.row + dr);
    reveal (ctx.edit.tracks[(size_t) track]->id, row);
    return true;
}

void LaunchView::reveal (int trackId, int row)
{
    const auto grid = gridArea();
    for (int t = 0; t < numTracks(); ++t)
        if (ctx.edit.tracks[(size_t) t]->id == trackId)
        {
            scrollX = jlimit (jmax (0, (t + 1) * kColumn - grid.getWidth()), jmax (t * kColumn, (t + 1) * kColumn - grid.getWidth()), scrollX);
            scrollY = jlimit (jmax (0, (row + 1) * kRow - grid.getHeight()), jmax (row * kRow, (row + 1) * kRow - grid.getHeight()), scrollY);
        }
    ctx.selectSlots ({ { trackId, row } }, { trackId, row });
    updateScrollBars();
    repaint();
}

//==============================================================================
int LaunchView::numSelectedClips() const
{
    int n = 0;
    for (auto& s : ctx.selection.slots)
        if (auto t = ctx.edit.findTrack (s.trackId))
            n += ctx.edit.slotClip (*t, s.row) != nullptr ? 1 : 0;
    return n;
}

bool LaunchView::deleteSelected()
{
    const int n = numSelectedClips();
    if (n == 0)
        return false;
    ctx.edit.commitUndoStep();
    for (auto& s : ctx.selection.slots)
        if (auto t = ctx.edit.findTrack (s.trackId))
            ctx.edit.clearSlot (*t, s.row);
    finished ("Deleted " + (n == 1 ? String ("a launch clip") : plural (n, "launch clip")), {});
    return true;
}

bool LaunchView::copySelected()
{
    int track = 0, row = 0;
    auto items = ctx.edit.slotItems (ctx.selection.slots, track, row);
    if (items.empty())
        return false;
    ctx.clipboard = std::move (items);
    ctx.rangeClipboard = {};
    ctx.showStatus ("Copied " + plural ((int) ctx.clipboard.size(), "clip") + ". Click a slot and paste, or paste on the arrangement.");
    return true;
}

bool LaunchView::cutSelected()   { return copySelected() && deleteSelected(); }

void LaunchView::paste()
{
    if (ctx.clipboard.empty())
        return;
    int track = -1;
    for (int t = 0; t < numTracks(); ++t)
        if (ctx.edit.tracks[(size_t) t]->id == ctx.selection.slot.trackId)
            track = t;
    const int row = ctx.selection.slot.row;
    if (track < 0 || row < 0)
    {
        ctx.showStatus ("Click the slot to paste into first.");
        return;
    }
    if (! ctx.edit.fitsInSlots (ctx.clipboard, track, row))
    {
        ctx.showStatus ("That doesn't fit there: audio clips go on audio tracks, and MIDI clips on MIDI tracks.");
        return;
    }
    ctx.edit.commitUndoStep();
    const auto placed = ctx.edit.placeInSlots (ctx.clipboard, track, row);
    finished ("Pasted " + (placed.size() == 1 ? String ("a launch clip") : plural ((int) placed.size(), "launch clip")), {});
    ctx.selectSlots (placed, { ctx.selection.slot.trackId, row });
}

void LaunchView::duplicateSelected()
{
    if (numSelectedClips() == 0)
        return;
    ctx.edit.commitUndoStep();
    const auto placed = ctx.edit.duplicateSlots (ctx.selection.slots);
    if (placed.empty())
        return;
    finished ("Duplicated " + (placed.size() == 1 ? String ("a launch clip") : plural ((int) placed.size(), "launch clip")), {});
    ctx.selectSlots (placed, *placed.begin());
}

void LaunchView::selectAll()
{
    std::set<Edit::SlotRef> all;
    for (auto& t : ctx.edit.tracks)
        for (int row = 0; row < (int) ctx.edit.scenes.size(); ++row)
            if (ctx.edit.slotClip (*t, row) != nullptr)
                all.insert ({ t->id, row });
    if (! all.empty())
        ctx.selectSlots (all, *all.begin());
    repaint();
}

//==============================================================================
void LaunchView::showSlotMenu (int track, int row)
{
    auto t = ctx.edit.tracks[(size_t) track];
    const auto* c = ctx.edit.slotClip (*t, row);
    const int n = numSelectedClips();
    const String clips = n > 1 ? " " + String (n) + " Clips" : String();
    PopupMenu m;
    if (c != nullptr)
    {
        m.addItem (1, "Launch");
        if (c->kind == ClipKind::midi)
            m.addItem (2, "Edit Notes...");
        m.addItem (3, "Rename...", n <= 1);
        m.addSubMenu ("Colour", colourMenu (c->launch.colour));
        if (c->kind == ClipKind::audio)
        {
            PopupMenu gain;
            for (int db : { 6, 3, 0, -3, -6, -12 })
                gain.addItem (200 + db, theme::formatDb ((float) db) + " dB", true, std::abs (c->gainDb - (float) db) < 0.01f);
            m.addSubMenu ("Clip Gain", gain);
            m.addItem (20, "Tempo and Pitch...");
            m.addItem (21, "Follow Song Tempo", true, c->isWarped());
            const auto move = ctx.edit.semitonesToSongKey (*t, *c);
            m.addItem (22, "Match Song Key", move.has_value());
            m.addItem (23, "Show File");
        }
        m.addSeparator();
        m.addItem (4, "Copy" + clips);
        m.addItem (5, "Cut" + clips);
        m.addItem (6, "Paste Here", canPaste());
        m.addItem (7, "Duplicate" + clips);
        m.addSeparator();
        m.addItem (8, "Copy to Arrangement at Start Marker");
        if (c->kind == ClipKind::audio && ! t->looper)
            addRingsMenu (m, ctx, kPutOnRing);
        m.addSeparator();
        m.addItem (9, "Delete" + clips);
    }
    else
    {
        if (t->isMidi())
            m.addItem (2, "New Clip");
        if (t->arm.load())
            m.addItem (1, "Record into This Slot");
        m.addItem (6, "Paste Here", canPaste());
        m.addItem (10, "Stop This Track's Clip");
    }

    const auto area = localAreaToGlobal (cellBounds (track, row));
    const int trackId = t->id;
    m.showMenuAsync (PopupMenu::Options(), [safe = Component::SafePointer<LaunchView> (this), trackId, row, area] (int r)
    {
        if (safe == nullptr || r == 0)
            return;
        auto& self = *safe;
        auto& context = self.ctx;
        int at = -1;
        for (int i = 0; i < self.numTracks(); ++i)
            if (context.edit.tracks[(size_t) i]->id == trackId)
                at = i;
        if (at < 0)
            return;
        auto onTrack = context.edit.tracks[(size_t) at];
        auto* clip = context.edit.slotClip (*onTrack, row);
        const int clipId = clip != nullptr ? clip->id : -1;

        if (r >= kPutOnRing)
        {
            if (clip != nullptr)
                putOnRing (context, r - kPutOnRing, *clip, false);
        }
        else if (r == 1)  self.launch (at, row);
        else if (r == 2)  self.openClip (at, row);
        else if (r == 3)  self.renameClip (trackId, row);
        else if (r == 4)  self.copySelected();
        else if (r == 5)  self.cutSelected();
        else if (r == 6)
        {
            context.selectSlots ({ { trackId, row } }, { trackId, row });
            self.paste();
        }
        else if (r == 7)  self.duplicateSelected();
        else if (r == 8)
        {
            int topTrack = 0, topRow = 0;
            const auto items = context.edit.slotItems (context.selection.slots, topTrack, topRow);
            context.edit.commitUndoStep();
            const auto placed = context.edit.placeOnArrangement (items, topTrack, context.edit.insertMarker);
            if (! placed.empty())
                self.finished ("Copied " + (placed.size() == 1 ? String ("a launch clip") : plural ((int) placed.size(), "launch clip")) + " to the arrangement",
                               "Copied to the arrangement at the start marker. Tab shows it.");
        }
        else if (r == 9)  self.deleteSelected();
        else if (r == 10) context.engine.stopTrackClips (trackId);
        else if (clip == nullptr)
            return;
        else if (r == 20) showClipTempoPitch (context, trackId, clipId, area);
        else if (r == 21) toggleFollowSongTempo (context, trackId, clipId);
        else if (r == 22) matchSongKey (context, trackId, clipId);
        else if (r == 23) clip->file.revealToUser();
        else
        {
            // Colour and gain: every selected clip.
            context.edit.commitUndoStep();
            for (auto& s : context.selection.slots)
                if (auto other = context.edit.findTrack (s.trackId))
                    if (auto* oc = context.edit.slotClip (*other, s.row))
                    {
                        if (r >= 180)                      { if (oc->kind == ClipKind::audio) oc->gainDb = (float) (r - 200); }
                        else if (r == 99)                  oc->launch.colour = Colour();
                        else if (r >= 100 && r < 100 + getTrackPalette().size()) oc->launch.colour = getTrackPalette()[r - 100];
                    }
            self.finished ({}, {});
        }
    });
}

void LaunchView::showSceneMenu (int row)
{
    selectedScene = row;
    PopupMenu m;
    m.addItem (1, "Launch Scene");
    m.addItem (2, "Rename...");
    m.addSeparator();
    m.addItem (3, "Insert Scene Above");
    m.addItem (4, "Insert Scene Below");
    m.addItem (5, "Duplicate Scene");
    m.addSeparator();
    m.addItem (6, "Move Up", row > 0);
    m.addItem (7, "Move Down", row + 1 < numRows());
    m.addSeparator();
    m.addItem (8, "Delete Scene");
    m.showMenuAsync (PopupMenu::Options(), [safe = Component::SafePointer<LaunchView> (this), row] (int r)
    {
        if (safe == nullptr || r == 0)
            return;
        auto& self = *safe;
        auto& edit = self.ctx.edit;
        if (r == 1) { self.launchScene (row); return; }
        if (r == 2) { self.renameScene (row); return; }
        edit.commitUndoStep();
        edit.ensureScenes();
        if (! isPositiveAndBelow (row, (int) edit.scenes.size()))
            return;
        int now = row;
        if (r == 3 || r == 4) now = edit.addScene (r == 3 ? row : row + 1);
        else if (r == 5)      now = edit.duplicateScene (row);
        else if (r == 6)      { edit.moveScene (row, row - 1); now = row - 1; }
        else if (r == 7)      { edit.moveScene (row, row + 1); now = row + 1; }
        else if (r == 8)
        {
            const auto name = edit.sceneName (row);
            edit.removeScene (row);
            now = -1;
            self.ctx.showStatus ("Deleted " + name + ". Undo (Cmd/Ctrl+Z) brings it back.");
        }
        if (now < 0 && r != 8)
            self.ctx.showStatus ("A song can have at most " + String (Edit::kMaxScenes) + " scenes.");
        self.selectedScene = now;
        self.repaint();
    });
}

//==============================================================================
bool LaunchView::isInterestedInDragSource (const SourceDetails& d)
{
    return ctx.clipDrag != nullptr && d.description.toString() == ClipDrag::description;
}

void LaunchView::itemDragMove (const SourceDetails& d)
{
    const auto h = hitTestAt (d.localPosition);
    const auto& drag = *ctx.clipDrag;
    dropTrack = h.track >= 0 ? h.track - drag.grabTrack : -1;
    dropRow = h.row >= 0 && h.track >= 0 ? h.row - drag.grabRow : -1;
    fileDrop = false;
    dropFits = dropRow >= 0 && ctx.edit.fitsInSlots (drag.items, dropTrack, dropRow);
    repaint();
}

void LaunchView::itemDragExit (const SourceDetails&)
{
    dropTrack = dropRow = -1;
    repaint();
}

void LaunchView::itemDropped (const SourceDetails& d)
{
    itemDragMove (d);
    const auto drag = ctx.clipDrag;
    ctx.clipDrag = nullptr;
    const int track = dropTrack, row = dropRow;
    const bool fits = dropFits;
    dropTrack = dropRow = -1;
    repaint();
    if (row < 0 && ! fits)
        return;
    if (! fits)
    {
        ctx.showStatus ("That doesn't fit there: audio clips go on audio tracks, and MIDI clips on MIDI tracks.");
        return;
    }

    // Between slots it moves (Alt copies); from the arrangement it's always a copy.
    const bool move = drag->fromSession && ! drag->copies && ! ModifierKeys::currentModifiers.isAltDown();
    if (drag->fromSession && track == drag->topTrack && row == drag->topRow)
        return;
    ctx.edit.commitUndoStep();
    const auto placed = move ? ctx.edit.moveSlots (drag->slots, track - drag->topTrack, row - drag->topRow)
                             : ctx.edit.placeInSlots (drag->items, track, row);
    if (placed.empty())
        return;
    const auto what = placed.size() == 1 ? String ("a launch clip") : plural ((int) placed.size(), "launch clip");
    finished (! drag->fromSession ? "Copied " + (placed.size() == 1 ? String ("a clip") : plural ((int) placed.size(), "clip")) + " to the Launch view"
                                  : (move ? "Moved " : "Copied ") + what, {});
    ctx.selectSlots (placed, { ctx.edit.tracks[(size_t) (track + drag->grabTrack)]->id, row + drag->grabRow });
}

//==============================================================================
bool LaunchView::isInterestedInFileDrag (const StringArray& files)
{
    for (auto& f : files)
        if (isAudioFile (File (f)) || isMidiFile (File (f)))
            return true;
    return false;
}

void LaunchView::fileDragMove (const StringArray& files, int x, int y)
{
    const auto h = hitTestAt ({ x, y });
    fileDrop = true;
    dropTrack = h.track;
    dropRow = h.zone == Hit::none || h.zone == Hit::slot || h.zone == Hit::launch ? h.row : -1;
    dropFits = dropRow >= 0;
    if (h.track >= 0 && dropFits)
    {
        auto& t = *ctx.edit.tracks[(size_t) h.track];
        bool sampler = false;   // takes audio files, on a MIDI track
        for (auto& slot : t.plugins)
            sampler = sampler || dynamic_cast<devices::DrumSampler*> (slot->instance.get()) != nullptr
                              || dynamic_cast<devices::KeysSampler*> (slot->instance.get()) != nullptr;
        for (auto& f : files)
            dropFits = dropFits && (isMidiFile (File (f)) ? t.isMidi() : ! t.isMidi() || sampler);
    }
    repaint();
}

void LaunchView::fileDragExit (const StringArray&)
{
    dropTrack = dropRow = -1;
    fileDrop = false;
    repaint();
}

void LaunchView::filesDropped (const StringArray& files, int x, int y)
{
    fileDragMove (files, x, y);
    const int track = dropTrack, row = jmax (0, dropRow);
    fileDragExit (files);
    Array<File> list;
    for (auto& f : files)
        if (isAudioFile (File (f)) || isMidiFile (File (f)))
            list.add (File (f));
    importFilesAt (list, track, row);
}

void LaunchView::importFilesAt (const Array<File>& files, int track, int row)
{
    // Down the column from the slot they were dropped on, or onto a new track of the right kind.
    Array<File> audio, midi;
    for (auto& f : files)
        (isMidiFile (f) ? midi : audio).add (f);
    auto target = isPositiveAndBelow (track, numTracks()) ? ctx.edit.tracks[(size_t) track] : nullptr;
    // A sample dropped on a sampler's track is for the sampler, as on the arrangement.
    if (target != nullptr && target->isMidi() && ! audio.isEmpty())
        for (auto& slot : target->plugins)
        {
            if (auto* drums = dynamic_cast<devices::DrumSampler*> (slot->instance.get()))
                ctx.showStatus (devices::dropOntoDrumSampler (*drums, audio));
            else if (auto* keys = dynamic_cast<devices::KeysSampler*> (slot->instance.get()))
                ctx.showStatus (devices::dropOntoKeysSampler (*keys, audio));
            else
                continue;
            audio.clear();
            break;
        }
    if (target != nullptr && ((! audio.isEmpty() && ! target->isAudio()) || (! midi.isEmpty() && ! target->isMidi())))
    {
        ctx.showStatus (target->isAudio() ? "MIDI files go on a MIDI track, or on the empty space after the last track for a new one."
                                          : "Audio files go on an audio track, or on the empty space after the last track for a new one.");
        return;
    }

    if (! midi.isEmpty())
    {
        std::vector<Clip> clips;
        String problem;
        for (auto& f : midi)
        {
            const auto contents = midiimport::read (f);
            if (contents.error.isNotEmpty())
            {
                problem = f.getFileName() + ": " + contents.error;
                continue;
            }
            const auto part = midiimport::merged (contents.parts, f.getFileNameWithoutExtension());
            Clip c;
            c.kind = ClipKind::midi;
            c.name = f.getFileNameWithoutExtension();
            c.notes = part.notes;
            c.events = part.events;
            const double bar = ctx.edit.beatsPerBar();
            c.length = jmax (1.0, std::ceil (part.end / bar - 1.0e-6)) * bar;
            clips.push_back (c);
        }
        if (clips.empty())
        {
            ctx.showStatus (problem.isNotEmpty() ? problem : String ("Nothing to import."));
            return;
        }
        ctx.edit.commitUndoStep();
        auto onto = target != nullptr ? target : ctx.edit.addTrack (TrackKind::midi, clips.front().name);
        std::vector<Edit::SessionItem> items;
        for (auto& c : clips)
            items.push_back ({ c, 0, (int) items.size(), TrackKind::midi });
        int index = 0;
        for (int i = 0; i < numTracks(); ++i)
            if (ctx.edit.tracks[(size_t) i] == onto)
                index = i;
        const auto placed = ctx.edit.placeInSlots (items, index, row);
        finished ("Imported " + plural ((int) clips.size(), "MIDI file") + " into the Launch view",
                  "Imported " + plural ((int) clips.size(), "MIDI clip")
                  + (target == nullptr ? " on a new track: add an instrument to hear it." : String (".")) + (problem.isNotEmpty() ? " (" + problem + ")" : String()));
        if (! placed.empty())
            ctx.selectSlots (placed, *placed.begin());
    }

    if (audio.isEmpty())
        return;
    const int targetId = target != nullptr ? target->id : -1;
    copyAudioIntoProject (ctx, audio, [safe = Component::SafePointer<LaunchView> (this), audio, targetId, row] (std::vector<File> imported, StringArray errors, bool cancelled)
    {
        if (safe == nullptr)
            return;
        auto& context = safe->ctx;
        if (cancelled)
        {
            for (auto& f : imported)
                f.deleteFile();
            context.showStatus ("Import cancelled. Nothing was added.");
            return;
        }
        std::vector<Edit::SessionItem> items;
        String problem;
        for (int i = 0; i < audio.size(); ++i)
        {
            const auto file = i < (int) imported.size() ? imported[(size_t) i] : File();
            auto src = file.existsAsFile() ? context.pool.get (file) : nullptr;
            if (src == nullptr)
            {
                if (problem.isEmpty())
                    problem = errors[i].isNotEmpty() ? errors[i] : "Couldn't import " + audio[i].getFileName();
                continue;
            }
            Clip c;
            c.kind = ClipKind::audio;
            c.name = audio[i].getFileNameWithoutExtension();
            c.file = file;
            c.length = (double) src->lengthInSamples / context.edit.slotSamplesPerBeat (c, src->sampleRate);
            // A loop cut to the beat but a few samples out still has to loop in time.
            const double whole = std::round (c.length);
            if (whole >= 1.0 && std::abs (c.length - whole) < 0.005 * whole && std::abs (c.length - whole) < 0.05)
                c.length = whole;
            items.push_back ({ c, 0, (int) items.size(), TrackKind::audio });
        }
        if (items.empty())
        {
            context.showStatus (problem);
            return;
        }
        context.edit.commitUndoStep();
        auto onto = context.edit.findTrack (targetId);
        if (onto == nullptr)
        {
            onto = context.edit.addTrack (TrackKind::audio, items.front().clip.name);
            onto->input.channel = -1;
        }
        int index = 0;
        for (int i = 0; i < safe->numTracks(); ++i)
            if (context.edit.tracks[(size_t) i] == onto)
                index = i;
        const auto placed = context.edit.placeInSlots (items, index, row);
        safe->finished ("Imported " + plural ((int) items.size(), "file") + " into the Launch view",
                        "Imported " + plural ((int) items.size(), "file") + " into the project's Audio folder." + (problem.isNotEmpty() ? " (" + problem + ")" : String()));
        if (! placed.empty())
            context.selectSlots (placed, *placed.begin());
    });
}

//==============================================================================
// The Launch panel
//==============================================================================
namespace
{
const FollowAction kActions[] = { FollowAction::none, FollowAction::next, FollowAction::previous, FollowAction::first, FollowAction::last,
                                  FollowAction::again, FollowAction::stop, FollowAction::clip };

String actionText (FollowAction a, bool other)
{
    switch (a)
    {
        case FollowAction::none:     return other ? "Nothing else" : "Keep playing";
        case FollowAction::next:     return "Next clip";
        case FollowAction::previous: return "Previous clip";
        case FollowAction::first:    return "First clip";
        case FollowAction::last:     return "Last clip";
        case FollowAction::again:    return "Play again";
        case FollowAction::stop:     return "Stop";
        case FollowAction::clip:     return "Clip in row";
    }
    return {};
}
} // namespace

LaunchPanel::LaunchPanel (AppContext& c) : ctx (c)
{
    title.setFont (theme::font (13.0f, true));
    addAndMakeVisible (title);
    for (auto [label, text] : { std::pair<Label*, const char*> { &launchLabel, "Launch on" }, { &lengthLabel, "Length" }, { &thenLabel, "Then" },
                                { &orLabel, "Or" }, { &chanceLabel, "Chance" }, { &afterLabel, "After" } })
    {
        label->setText (text, dontSendNotification);
        label->setFont (theme::font (12.0f));
        label->setColour (Label::textColourId, theme::textDim);
        label->setBorderSize ({ 0, 0, 0, 0 });
        addAndMakeVisible (label);
    }
    sentence.setFont (theme::font (12.5f));
    sentence.setColour (Label::textColourId, theme::text);
    sentence.setJustificationType (Justification::topLeft);
    sentence.setBorderSize ({ 0, 0, 0, 0 });
    sentence.setMinimumHorizontalScale (1.0f);
    addAndMakeVisible (sentence);

    for (auto* b : { &quantize, &thenBox, &orBox, &after })
    {
        b->setWantsKeyboardFocus (false);
        addAndMakeVisible (b);
    }
    quantize.setTooltip ("When this clip comes in once you launch it: on the song's setting, or its own");
    quantize.onChange = [this]
    {
        if (const int id = quantize.getSelectedId(); id > 0)
            change ([id] (Clip& cl) { cl.launch.quantize = quantizeFromId (id); });
    };
    for (auto a : kActions)
    {
        thenBox.addItem (actionText (a, false), (int) a + 1);
        orBox.addItem (actionText (a, true), (int) a + 1);
    }
    thenBox.setTooltip ("What plays after this clip, on the same track");
    orBox.setTooltip ("What happens the rest of the time, when the chance doesn't go to Then");
    after.setTooltip ("How long the clip plays before that happens");
    thenBox.onChange = [this] { change ([this] (Clip& cl) { cl.launch.actionA = (FollowAction) (thenBox.getSelectedId() - 1); }); };
    orBox.onChange = [this]
    {
        change ([this] (Clip& cl)
        {
            const bool had = cl.launch.actionB != FollowAction::none;
            cl.launch.actionB = (FollowAction) (orBox.getSelectedId() - 1);
            if (cl.launch.actionB == FollowAction::none)          cl.launch.chanceA = 100;
            else if (! had && cl.launch.chanceA >= 100)           cl.launch.chanceA = 50;
        });
    };
    after.onChange = [this]
    {
        const int id = after.getSelectedId();
        if (id == 1)
            change ([] (Clip& cl) { cl.launch.followAfter = 0.0; });
        else if (id >= 10)
            change ([id] (Clip& cl) { cl.launch.followAfter = (id - 10) / 1000.0; });
    };

    length.suffix = " bars";
    chance.suffix = "%";
    length.setTooltip ("How long the clip is, so how long its loop is. Drag, or double-click to type");
    chance.setTooltip ("How often Then happens. The rest of the time, Or does");
    length.onChange = [this] (double bars)
    {
        change ([this, bars] (Clip& cl) { cl.length = jmin (bars * ctx.edit.beatsPerBar(), longestClip (ctx, cl)); });
    };
    chance.onChange = [this] (double v)   { change ([v] (Clip& cl) { cl.launch.chanceA = roundToInt (v); }); };
    thenRow.onChange = [this] (double v)  { change ([v] (Clip& cl) { cl.launch.targetA = roundToInt (v); }); };
    orRow.onChange = [this] (double v)    { change ([v] (Clip& cl) { cl.launch.targetB = roundToInt (v); }); };
    for (auto* n : { &length, &chance, &thenRow, &orRow })
        addAndMakeVisible (n);

    styleToggle (loop, "Loop", theme::accent, "On: the clip goes round until something stops it. Off: it plays once");
    loop.onClick = [this]
    {
        if (auto* cl = clip())
            change ([on = ! cl->launch.loop] (Clip& each) { each.launch.loop = on; });
    };
    addAndMakeVisible (loop);
    colour.setTooltip ("The clip's colour in the grid");
    colour.setWantsKeyboardFocus (false);
    colour.onClick = [this] { showColourMenu(); };
    addAndMakeVisible (colour);
}

Clip* LaunchPanel::clip() const
{
    auto t = ctx.edit.findTrack (ctx.selection.slot.trackId);
    if (t == nullptr || ctx.selection.slots.count (ctx.selection.slot) == 0)
        return nullptr;
    return ctx.edit.slotClip (*t, ctx.selection.slot.row);
}

void LaunchPanel::change (const std::function<void (Clip&)>& f)
{
    for (auto& s : ctx.selection.slots)
        if (auto t = ctx.edit.findTrack (s.trackId))
            if (auto* c = ctx.edit.slotClip (*t, s.row))
                f (*c);
    ctx.edit.changed();
    refresh();
}

void LaunchPanel::showColourMenu()
{
    auto* c = clip();
    if (c == nullptr)
        return;
    colourMenu (c->launch.colour).showMenuAsync (PopupMenu::Options().withTargetComponent (&colour),
                                                 [safe = Component::SafePointer<LaunchPanel> (this)] (int r)
    {
        if (safe != nullptr && r > 0)
            safe->change ([r] (Clip& cl) { cl.launch.colour = r == 99 ? Colour() : getTrackPalette()[r - 100]; });
    });
}

void LaunchPanel::refresh()
{
    const auto* c = clip();
    for (auto* child : getChildren())
        child->setVisible (c != nullptr);
    if (c == nullptr)
    {
        repaint();   // the panel stays, with a hint, so the editor beside it doesn't move
        return;
    }
    const auto& l = c->launch;
    const double bar = ctx.edit.beatsPerBar();
    int others = -1;
    for (auto& s : ctx.selection.slots)
        if (auto t = ctx.edit.findTrack (s.trackId))
            others += ctx.edit.slotClip (*t, s.row) != nullptr ? 1 : 0;
    title.setText (c->name + (others > 0 ? "  and " + String (others) + " more" : String()), dontSendNotification);

    quantize.clear (dontSendNotification);
    quantize.addItem ("Song (" + quantizeText (ctx.edit.launchQuantize) + ")", quantizeId (LaunchQuantize::song));
    for (auto q : kQuantizes)
        quantize.addItem (quantizeText (q), quantizeId (q));
    quantize.setSelectedId (quantizeId (l.quantize), dontSendNotification);

    after.clear (dontSendNotification);
    after.addItem ("The clip's length", 1);
    auto idOf = [] (double beats) { return 10 + roundToInt (beats * 1000.0); };
    std::set<int> ids;
    auto add = [&] (double beats, const String& text)
    {
        if (ids.insert (idOf (beats)).second)
            after.addItem (text, idOf (beats));
    };
    add (1.0, "1 beat");
    add (2.0, "2 beats");
    for (int bars : { 1, 2, 4, 8, 16, 32 })
        add (bars * bar, plural (bars, "bar"));
    if (l.followAfter > 0.0)
        add (l.followAfter, String (l.followAfter, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + " beats");
    after.setSelectedId (l.followAfter > 0.0 ? idOf (l.followAfter) : 1, dontSendNotification);

    thenBox.setSelectedId ((int) l.actionA + 1, dontSendNotification);
    orBox.setSelectedId ((int) l.actionB + 1, dontSendNotification);
    thenRow.setValue (l.targetA, false);
    orRow.setValue (l.targetB, false);
    thenRow.setVisible (l.actionA == FollowAction::clip);
    orRow.setVisible (l.actionB == FollowAction::clip);
    chance.setValue (l.chanceA, false);
    const bool either = l.actionB != FollowAction::none;
    chance.setEnabled (either);
    chance.setAlpha (either ? 1.0f : 0.4f);
    after.setEnabled (l.hasFollow());
    length.setValue (c->length / bar, false);
    loop.setToggleState (l.loop, dontSendNotification);
    if (auto t = ctx.edit.findTrack (ctx.selection.slot.trackId))
    {
        colour.setColour (TextButton::buttonColourId, clipColour (*t, *c));
        colour.setColour (TextButton::textColourOffId, theme::textOn (clipColour (*t, *c)));
    }
    sentence.setText (session::describeFollow (l, c->length, bar), dontSendNotification);
    repaint();
}

void LaunchPanel::paint (Graphics& g)
{
    g.fillAll (theme::panel);
    g.setColour (theme::border);
    g.drawVerticalLine (getWidth() - 1, 0.0f, (float) getHeight());
    if (clip() == nullptr)
    {
        g.setColour (theme::textDim);
        g.setFont (theme::font (12.5f));
        g.drawFittedText ("Click a clip in the grid to choose when it comes in and what plays after it.",
                          getLocalBounds().reduced (12, 10).withHeight (40), Justification::topLeft, 3, 1.0f);
    }
}

void LaunchPanel::resized()
{
    auto r = getLocalBounds().reduced (10, 5);
    title.setBounds (r.removeFromTop (20).expanded (4, 0));
    auto row = [&r] { r.removeFromTop (3); return r.removeFromTop (22); };
    constexpr int label = 60;

    auto a = row();
    launchLabel.setBounds (a.removeFromLeft (label));
    loop.setBounds (a.removeFromRight (56));
    a.removeFromRight (6);
    quantize.setBounds (a);

    a = row();
    lengthLabel.setBounds (a.removeFromLeft (label));
    colour.setBounds (a.removeFromRight (56));
    a.removeFromRight (6);
    length.setBounds (a);

    a = row();
    thenLabel.setBounds (a.removeFromLeft (label));
    thenRow.setBounds (a.removeFromRight (56));
    a.removeFromRight (6);
    thenBox.setBounds (a);

    a = row();
    orLabel.setBounds (a.removeFromLeft (label));
    orRow.setBounds (a.removeFromRight (56));
    a.removeFromRight (6);
    orBox.setBounds (a);

    a = row();
    afterLabel.setBounds (a.removeFromLeft (label));
    chance.setBounds (a.removeFromRight (56));
    chanceLabel.setBounds (a.removeFromRight (50).withTrimmedLeft (6));
    after.setBounds (a);

    r.removeFromTop (5);
    sentence.setBounds (r.removeFromTop (34));
}
} // namespace lathe
