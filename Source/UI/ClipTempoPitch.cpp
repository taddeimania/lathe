#include "ClipTempoPitch.h"
#include "Theme.h"
#include "../Engine/Engine.h"
#include "../Engine/Stretch.h"

namespace lathe
{
namespace
{
Clip* findClip (AppContext& ctx, int trackId, int clipId)
{
    auto t = ctx.edit.findTrack (trackId);
    return t != nullptr ? t->findAnyClip (clipId) : nullptr;
}

String bpmText (double bpm)
{
    return String (bpm, std::abs (bpm - std::round (bpm)) < 0.005 ? 0 : 2);
}

String signedText (int v)
{
    return (v > 0 ? "+" : "") + String (v);
}

/** Detects the clip's tempo (a short wait: it reads the audio). 0 if it can't tell. */
double detect (AppContext& ctx, const Clip& c)
{
    MouseCursor::showWaitCursor();
    const double bpm = stretch::detectClipTempo (ctx.edit, c, ctx.pool.formats);
    MouseCursor::hideWaitCursor();
    return bpm;
}

//==============================================================================
class TempoPitchPanel : public Component, private ChangeListener, private Timer
{
public:
    TempoPitchPanel (AppContext& c, int trackIdIn, int clipIdIn) : ctx (c), trackId (trackIdIn), clipId (clipIdIn)
    {
        auto label = [this] (Label& l, const String& text)
        {
            l.setText (text, dontSendNotification);
            l.setFont (theme::font (12.0f));
            l.setColour (Label::textColourId, theme::textDim);
            addAndMakeVisible (l);
        };
        title.setFont (theme::font (14.0f, true));
        title.setColour (Label::textColourId, theme::text);
        addAndMakeVisible (title);
        label (tempoLabel, "Tempo");
        label (pitchLabel, "Pitch");
        label (centsLabel, "Fine");
        label (keyLabel, "Key");
        for (auto* l : { &followInfo, &soundsIn, &renderInfo })
        {
            l->setFont (theme::font (11.5f));
            l->setColour (Label::textColourId, theme::textDim);
            addAndMakeVisible (*l);
        }

        bpm.setRange (Clip::kMinSourceBpm, Clip::kMaxSourceBpm, 0.01);
        bpm.setSliderStyle (Slider::IncDecButtons);
        bpm.setIncDecButtonsMode (Slider::incDecButtonsDraggable_Vertical);
        bpm.setTextBoxStyle (Slider::TextBoxLeft, false, 70, 22);
        bpm.setTextValueSuffix (" BPM");
        bpm.setTooltip ("The tempo the audio was played at. Type it, drag the arrows, or use Detect.");
        bpm.onValueChange = [this] { if (! updating) apply ([v = bpm.getValue()] (Edit& e, Clip& cl) { e.setClipTempo (cl, v, cl.warp); }); };
        addAndMakeVisible (bpm);

        detectButton.setTooltip ("Listen for the clip's tempo");
        detectButton.onClick = [this]
        {
            if (auto* cl = clip())
            {
                const double found = detect (ctx, *cl);
                if (found <= 0.0)
                {
                    renderInfo.setText ("Couldn't hear a steady beat: type the tempo in.", dontSendNotification);
                    return;
                }
                apply ([found] (Edit& e, Clip& c2) { e.setClipTempo (c2, found, c2.warp); });
            }
        };
        doubleButton.setTooltip ("Twice as fast (detection can hear half the tempo)");
        halfButton.setTooltip ("Half as fast (detection can hear double the tempo)");
        doubleButton.onClick = [this] { apply ([] (Edit& e, Clip& cl) { if (cl.sourceBpm > 0.0) e.setClipTempo (cl, cl.sourceBpm * 2.0, cl.warp); }); };
        halfButton.onClick = [this] { apply ([] (Edit& e, Clip& cl) { if (cl.sourceBpm > 0.0) e.setClipTempo (cl, cl.sourceBpm * 0.5, cl.warp); }); };
        for (auto* b : { &detectButton, &doubleButton, &halfButton, &matchKeyButton, &resetButton })
            addAndMakeVisible (b);

        follow.setButtonText ("Follow song tempo");
        follow.setTooltip ("Stretch the clip to the song's tempo, keeping its pitch: its beats stay on the song's at any tempo");
        follow.onClick = [this]
        {
            const bool on = follow.getToggleState();
            if (auto* cl = clip(); cl != nullptr && on && cl->sourceBpm <= 0.0)
            {
                const double found = detect (ctx, *cl);
                if (found <= 0.0)
                {
                    renderInfo.setText ("Set the clip's tempo first (Detect couldn't hear one).", dontSendNotification);
                    refresh();
                    return;
                }
                apply ([found] (Edit& e, Clip& c2) { e.setClipTempo (c2, found, true); });
                return;
            }
            apply ([on] (Edit& e, Clip& cl) { e.setClipTempo (cl, cl.sourceBpm, on); });
        };
        addAndMakeVisible (follow);

        auto slider = [this] (Slider& s, double lo, double hi, const String& suffix, const String& tip)
        {
            s.setSliderStyle (Slider::LinearHorizontal);
            s.setRange (lo, hi, 1.0);
            s.setTextBoxStyle (Slider::TextBoxRight, false, 64, 20);
            s.setTextValueSuffix (suffix);
            s.setDoubleClickReturnValue (true, 0.0);
            s.setChangeNotificationOnlyOnRelease (true);   // one render (and one undo step) per move
            s.setTooltip (tip);
            addAndMakeVisible (s);
        };
        slider (semis, -Clip::kMaxPitchSemitones, Clip::kMaxPitchSemitones, " st", "Pitch in semitones, keeping the tempo (double-click: 0)");
        slider (cents, -100.0, 100.0, " c", "Fine pitch in cents (double-click: 0)");
        semis.onValueChange = [this] { if (! updating) apply ([v = roundToInt (semis.getValue())] (Edit&, Clip& cl) { cl.pitchSemitones = v; }); };
        cents.onValueChange = [this] { if (! updating) apply ([v = roundToInt (cents.getValue())] (Edit&, Clip& cl) { cl.pitchCents = v; }); };

        root.addItem ("Key not set", 1);
        for (int r = 0; r < 12; ++r)
            root.addItem (keys::noteName (r, false), 100 + r);
        for (size_t s = 0; s < keys::allScales().size(); ++s)
            scale.addItem (keys::scaleName (keys::allScales()[s]), 200 + (int) s);
        root.setTooltip ("The key the audio was played in, before any pitch shift");
        auto keyChanged = [this]
        {
            if (updating)
                return;
            const int r = root.getSelectedId() >= 100 ? root.getSelectedId() - 100 : -1;
            const auto sc = keys::allScales()[(size_t) jmax (0, scale.getSelectedId() - 200)];
            apply ([r, sc] (Edit&, Clip& cl) { cl.keyRoot = r; cl.keyScale = sc; });
        };
        root.onChange = keyChanged;
        scale.onChange = keyChanged;
        addAndMakeVisible (root);
        addAndMakeVisible (scale);

        matchKeyButton.setTooltip ("Move the pitch so the clip's key lands on the song's key here, by the smaller move");
        matchKeyButton.onClick = [this] { matchSongKey (ctx, trackId, clipId); };
        resetButton.setTooltip ("Back to the clip as recorded: its own speed, no pitch change (the tempo and key you set are kept)");
        resetButton.onClick = [this] { apply ([] (Edit& e, Clip& cl) { e.setClipTempo (cl, cl.sourceBpm, false); cl.pitchSemitones = cl.pitchCents = 0; }); };

        ctx.edit.addChangeListener (this);
        ctx.pool.getStretches().addChangeListener (this);
        refresh();
        setSize (380, 252);
        startTimer (250);
    }

    ~TempoPitchPanel() override
    {
        ctx.edit.removeChangeListener (this);
        ctx.pool.getStretches().removeChangeListener (this);
    }

    void paint (Graphics& g) override
    {
        g.fillAll (theme::panel);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12, 10);
        title.setBounds (r.removeFromTop (22));
        r.removeFromTop (6);
        constexpr int labelW = 52, rowH = 24, gap = 6;

        auto row = r.removeFromTop (rowH);
        tempoLabel.setBounds (row.removeFromLeft (labelW));
        bpm.setBounds (row.removeFromLeft (140));
        row.removeFromLeft (6);
        detectButton.setBounds (row.removeFromLeft (60));
        row.removeFromLeft (4);
        doubleButton.setBounds (row.removeFromLeft (34));
        row.removeFromLeft (4);
        halfButton.setBounds (row.removeFromLeft (34));
        r.removeFromTop (2);
        row = r.removeFromTop (rowH);
        row.removeFromLeft (labelW);
        follow.setBounds (row.removeFromLeft (150));
        followInfo.setBounds (row);
        r.removeFromTop (gap);

        row = r.removeFromTop (rowH);
        pitchLabel.setBounds (row.removeFromLeft (labelW));
        semis.setBounds (row);
        row = r.removeFromTop (rowH);
        centsLabel.setBounds (row.removeFromLeft (labelW));
        cents.setBounds (row);
        r.removeFromTop (gap);

        row = r.removeFromTop (rowH);
        keyLabel.setBounds (row.removeFromLeft (labelW));
        root.setBounds (row.removeFromLeft (104));
        row.removeFromLeft (4);
        scale.setBounds (row.removeFromLeft (150));
        r.removeFromTop (2);
        row = r.removeFromTop (rowH);
        row.removeFromLeft (labelW);
        matchKeyButton.setBounds (row.removeFromLeft (180));
        row.removeFromLeft (8);
        soundsIn.setBounds (row);
        r.removeFromTop (gap);

        row = r.removeFromTop (rowH);
        resetButton.setBounds (row.removeFromLeft (64));
        row.removeFromLeft (8);
        renderInfo.setBounds (row);
    }

private:
    Clip* clip()   { return findClip (ctx, trackId, clipId); }

    void apply (const std::function<void (Edit&, Clip&)>& change)
    {
        auto* c = clip();
        if (c == nullptr)
            return;
        ctx.edit.beginClipEdit();
        change (ctx.edit, *c);
        ctx.edit.changed();
        refresh();
    }

    void refresh()
    {
        auto t = ctx.edit.findTrack (trackId);
        auto* c = clip();
        if (t == nullptr || c == nullptr)
        {
            if (auto* box = findParentComponentOfClass<CallOutBox>())
                box->dismiss();
            return;
        }
        const ScopedValueSetter<bool> busy (updating, true);
        title.setText ("Tempo and Pitch: " + c->name, dontSendNotification);

        bpm.setValue (c->sourceBpm > 0.0 ? c->sourceBpm : ctx.edit.tempoAt (c->start), dontSendNotification);
        bpm.setTextValueSuffix (c->sourceBpm > 0.0 ? " BPM" : " BPM?");
        doubleButton.setEnabled (c->sourceBpm > 0.0 && c->sourceBpm * 2.0 <= Clip::kMaxSourceBpm);
        halfButton.setEnabled (c->sourceBpm > 0.0 && c->sourceBpm * 0.5 >= Clip::kMinSourceBpm);
        follow.setToggleState (c->isWarped(), dontSendNotification);
        if (c->isWarped())
        {
            const auto song = songTempo (*c);
            const auto slow = String (100.0 / c->stretchRatio (song.getStart()), 1), fast = String (100.0 / c->stretchRatio (song.getEnd()), 1);
            followInfo.setText ("song " + bpmText (song.getStart()) + (song.isEmpty() ? String() : "-" + bpmText (song.getEnd()))
                                    + ": plays at " + slow + (slow == fast ? String() : "-" + fast) + "%",
                                dontSendNotification);
        }
        else
            followInfo.setText (c->sourceBpm > 0.0 ? "plays at its own speed" : "tempo not set", dontSendNotification);

        semis.setValue (c->pitchSemitones, dontSendNotification);
        cents.setValue (c->pitchCents, dontSendNotification);

        root.setSelectedId (c->hasKey() ? 100 + c->keyRoot : 1, dontSendNotification);
        const auto& all = keys::allScales();
        const auto at = std::find (all.begin(), all.end(), c->keyScale);
        scale.setSelectedId (200 + (int) (at - all.begin()), dontSendNotification);
        scale.setEnabled (c->hasKey());

        const auto move = ctx.edit.semitonesToSongKey (*t, *c);
        const auto songKeys = ctx.edit.keysFor (t.get());
        const auto* songKey = keys::at (songKeys, c->start + 1.0e-9);
        if (songKey == nullptr && ! songKeys.empty())
            songKey = &songKeys.front();
        matchKeyButton.setEnabled (move.has_value());
        matchKeyButton.setButtonText (move.has_value() && songKey != nullptr
                                          ? "Match Song Key (" + keys::keyName (*songKey) + ": " + signedText (*move) + ")"
                                          : String ("Match Song Key"));
        if (c->hasKey())
        {
            const int sounding = (((c->keyRoot + c->pitchSemitones) % 12) + 12) % 12;
            soundsIn.setText ("sounds in " + keys::keyName (sounding, c->keyScale), dontSendNotification);
        }
        else
            soundsIn.setText (songKey == nullptr ? "the song has no key" : String(), dontSendNotification);

        const auto state = stretch::renderState (ctx.edit, *c, ctx.pool.getStretches());
        renderInfo.setText (state.startsWith ("rendering") ? "Stretching... " + state.fromFirstOccurrenceOf (" ", false, false)
                            : state.startsWith ("failed") ? "Couldn't stretch: " + state.fromFirstOccurrenceOf (": ", false, false)
                            : String(), dontSendNotification);
    }

    void changeListenerCallback (ChangeBroadcaster*) override   { refresh(); }
    void timerCallback() override
    {
        if (auto* c = clip(); c != nullptr && (c->isWarped() || c->needsStretch (ctx.edit.tempo)))
            refresh();
    }

    /** The song's tempo under the clip: its lowest and highest. A launch clip can play anywhere:
        it goes by the song's single tempo. */
    Range<double> songTempo (const Clip& c) const
    {
        const auto t = ctx.edit.findTrack (trackId);
        return t != nullptr && t->isSlotClip (c.id) ? Range<double> (ctx.edit.tempo, ctx.edit.tempo) : ctx.edit.tempoMap().bpmRange (c.start, c.end());
    }

    AppContext& ctx;
    const int trackId, clipId;
    bool updating = false;

    Label title, tempoLabel, pitchLabel, centsLabel, keyLabel, followInfo, soundsIn, renderInfo;
    Slider bpm, semis, cents;
    TextButton detectButton { "Detect" }, doubleButton { "x2" }, halfButton { "/2" },
               matchKeyButton { "Match Song Key" }, resetButton { "Reset" };
    ToggleButton follow;
    ComboBox root, scale;
};
} // namespace

/** A loop follows the song's tempo by itself, each layer from its own recording. */
static bool isLoopHere (AppContext& ctx, const Clip& c)
{
    if (c.isLoop() && ctx.showStatus)
        ctx.showStatus ("\"" + c.name + "\" is a loop: it follows the song's tempo by itself, and its tempo and pitch can't be set here.");
    return c.isLoop();
}

void showClipTempoPitch (AppContext& ctx, int trackId, int clipId, Rectangle<int> screenArea)
{
    if (auto* c = findClip (ctx, trackId, clipId); c == nullptr || isLoopHere (ctx, *c))
        return;
    CallOutBox::launchAsynchronously (std::make_unique<TempoPitchPanel> (ctx, trackId, clipId), screenArea, nullptr);
}

bool toggleFollowSongTempo (AppContext& ctx, int trackId, int clipId)
{
    auto* c = findClip (ctx, trackId, clipId);
    if (c == nullptr || c->kind != ClipKind::audio || isLoopHere (ctx, *c))
        return false;
    double bpm = c->sourceBpm;
    const bool on = ! c->isWarped();
    if (on && bpm <= 0.0)
    {
        bpm = detect (ctx, *c);
        if (bpm <= 0.0)
        {
            if (ctx.showStatus)
                ctx.showStatus ("Couldn't hear a steady beat in \"" + c->name + "\": set its tempo in Tempo and Pitch.");
            return false;
        }
    }
    ctx.edit.beginClipEdit();
    ctx.edit.setClipTempo (*c, bpm, on);
    ctx.edit.labelNextStep ((on ? "\"" + c->name + "\" follows the song's tempo (from " + bpmText (bpm) + " BPM)"
                                : "\"" + c->name + "\" plays at its own speed"), false);
    ctx.edit.changed();
    return true;
}

bool matchSongKey (AppContext& ctx, int trackId, int clipId)
{
    auto t = ctx.edit.findTrack (trackId);
    auto* c = t != nullptr ? t->findAnyClip (clipId) : nullptr;
    if (c == nullptr || isLoopHere (ctx, *c))
        return false;
    const auto move = ctx.edit.semitonesToSongKey (*t, *c);
    if (! move.has_value())
    {
        if (ctx.showStatus)
            ctx.showStatus (c->hasKey() ? "The song has no key here: add one on the key lane first."
                                        : "Set \"" + c->name + "\"'s key in Tempo and Pitch first.");
        return false;
    }
    ctx.edit.beginClipEdit();
    c->pitchSemitones = *move;
    ctx.edit.labelNextStep ("Matched \"" + c->name + "\" to the song's key (" + signedText (*move) + " semitones)", false);
    ctx.edit.changed();
    return true;
}

String tempoPitchBadge (const Edit& edit, const Clip& c)
{
    if (c.kind != ClipKind::audio || c.isLoop())
        return {};
    StringArray parts;
    if (c.isWarped())
    {
        const auto song = edit.hasTempoLane() ? edit.tempoMap().bpmRange (c.start, c.end()) : Range<double> (edit.tempo, edit.tempo);
        parts.add (bpmText (c.sourceBpm) + " > " + bpmText (song.getStart()) + (song.isEmpty() ? String() : "-" + bpmText (song.getEnd())));
    }
    if (c.pitchSemitones != 0 || c.pitchCents != 0)
        parts.add (c.pitchCents == 0 ? signedText (c.pitchSemitones) + " st"
                                     : (c.pitchShift() > 0.0 ? "+" : "") + String (c.pitchShift(), 2) + " st");
    return parts.joinIntoString ("  ");
}
} // namespace lathe
