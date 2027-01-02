#include "LoopView.h"
#include "AutomationLane.h"
#include "Arrangement.h"
#include "../Control/ControlSurfaces.h"
#include "../Devices/LoopEffects.h"
#include "../Devices/Sampler.h"

namespace lathe
{
using loops::State;

namespace
{
    constexpr int kBins = 180;                  // lines round a ring
    constexpr float kTwoPi = MathConstants<float>::twoPi;

    bool isRecordingState (State s)   { return s == State::recording || s == State::closing; }
    bool isGoing (State s)            { return s == State::playing || s == State::adding; }

    String barsText (int bars)        { return String (bars) + (bars == 1 ? " bar" : " bars"); }

    void styleVolume (Slider& v)
    {
        v.setSliderStyle (Slider::LinearHorizontal);
        v.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
        v.setRange (0.0, 1.0);
        v.setDoubleClickReturnValue (true, theme::dbToFaderPos (0.0f));
        v.setPopupDisplayEnabled (true, true, nullptr);
        v.setWantsKeyboardFocus (false);
        v.setScrollWheelEnabled (false);
        v.textFromValueFunction = [] (double x) { return theme::formatDb (theme::faderPosToDb ((float) x)) + " dB"; };
        v.setColour (Slider::trackColourId, theme::textDim);
        v.setTooltip ("Volume");
    }

    /** A loop's length in words: "2 bars of 8", "1.24 s". */
    String lengthText (const Clip& c, double sampleRate)
    {
        if (c.loop.isFree())
        {
            const double s = (double) c.loop.samples / jmax (1.0, sampleRate) * (c.loop.half ? 2.0 : 1.0);
            return String (s, s < 1.0 ? 2 : 1) + " s, free";
        }
        const double bars = c.loop.length / jmax (1, c.loop.beatsInBar);
        return (std::abs (bars - std::round (bars)) < 0.001 ? barsText (roundToInt (bars)) : String (bars, 2) + " bars")
             + " of " + String (c.loop.beatsInBar);
    }

    void line (Path& p, Point<float> centre, float angle, float from, float to)
    {
        const float s = std::sin (angle), c = -std::cos (angle);   // from the top, clockwise
        p.startNewSubPath (centre.x + s * from, centre.y + c * from);
        p.lineTo (centre.x + s * to, centre.y + c * to);
    }
}

//==============================================================================
/** The ring: what the loop sounds like, where it's up to, and the one button. */
class LoopView::RingFace : public Component, public SettableTooltipClient
{
public:
    RingFace (LoopView& v, std::shared_ptr<Track> t) : view (v), ctx (v.ctx), track (std::move (t))
    {
        setWantsKeyboardFocus (false);
        setTooltip ("Tap to record, tap to close the loop, tap again to add a layer. Hold to undo, double-tap to stop.");
    }

    std::function<void()> onMenu;

    const Clip* clip() const
    {
        return status.row >= 0 && status.row < (int) ctx.edit.scenes.size() ? ctx.edit.slotClip (*track, status.row) : nullptr;
    }
    const Clip* loop() const   { const auto* c = clip(); return c != nullptr && c->isLoop() ? c : nullptr; }

    /** The song changed: the waveform is read again. */
    void songChanged()   { stale = true; repaint(); }

    void tick (const Engine::LoopStatus& now)
    {
        const auto before = status;
        status = now;
        // What's being recorded isn't in the song yet, so it's drawn from what was heard.
        if (isRecordingState (now.state))
        {
            if (! isRecordingState (before.state))
                heard.clear();
            heard.push_back ({ now.beats, now.level });
        }
        else if (now.state == State::adding)
        {
            if (before.state != State::adding)
                heard.clear();
            heard.push_back ({ now.beats, now.level });
        }
        else if (! now.busy)
            heard.clear();
        if (heard.size() > 20000)   // a layer left adding: the last few minutes say what it looks like
            heard.erase (heard.begin(), heard.begin() + 10000);

        const bool moving = isGoing (now.state) || isRecordingState (now.state) || now.state == State::listening
                         || now.state == State::armed || now.state == State::starting;
        if (moving || now.state != before.state || now.layers != before.layers || now.undone != before.undone || loading || down != shownDown)
            repaint();
        shownDown = down;
    }

    void paint (Graphics& g) override
    {
        const auto centre = getLocalBounds().toFloat().getCentre();
        const float size = (float) jmin (getWidth(), getHeight()), outer = size * 0.5f - 2.0f;
        const float ticksAt = outer - 7.0f, band = outer * 0.115f, middle = ticksAt - 3.0f - band;
        const auto st = status.state;
        const bool recording = isRecordingState (st), going = isGoing (st);
        const auto* c = clip();
        const auto* l = loop();
        const auto& setup = track->loopSetup;
        const bool free = l != nullptr && ! recording ? l->loop.isFree() : setup.free;
        const int perBar = jmax (1, l != nullptr && ! recording ? l->loop.beatsInBar : setup.beatsInBar);
        const bool reverse = l != nullptr && l->loop.reverse;
        const double pass = status.length > 0.0 ? status.length : l != nullptr ? l->loop.length : 0.0;
        // Once round, in beats as recorded: half speed has twice as many of them go by.
        const double round = shownRound (pass, perBar, free, recording);
        const double ticks = l != nullptr && ! recording && ! free ? l->loop.length : round;
        const bool blink = Time::getMillisecondCounter() % 500 < 250;

        g.setColour (recording ? theme::record.interpolatedWith (theme::lane, 0.82f) : theme::lane);
        g.fillEllipse (Rectangle<float> (2.0f * (ticksAt - 1.0f), 2.0f * (ticksAt - 1.0f)).withCentre (centre));
        const bool pressed = down || keyDown;
        if (pressed || isMouseOver())
        {
            g.setColour (theme::text.withAlpha (pressed ? 0.10f : 0.035f));
            g.fillEllipse (Rectangle<float> (2.0f * (ticksAt - 1.0f), 2.0f * (ticksAt - 1.0f)).withCentre (centre));
        }

        // Bars are long ticks, beats short ones.
        if (free)
        {
            Path top;
            line (top, centre, 0.0f, ticksAt, outer);
            g.setColour (theme::text);
            g.strokePath (top, PathStrokeType (2.0f));
        }
        else
        {
            const int beats = (int) std::ceil (ticks - 0.001), bars = jmax (1, beats / perBar);
            const int every = bars > 64 ? 8 : bars > 32 ? 4 : 1;
            Path longs, shorts;
            for (int i = 0; i < beats; ++i)
            {
                const float a = (float) (i / jmax (0.01, ticks)) * kTwoPi;
                if (i % perBar == 0)
                {
                    if ((i / perBar) % every == 0)
                        line (longs, centre, a, ticksAt, outer);
                }
                else if (beats <= 64)
                    line (shorts, centre, a, ticksAt, ticksAt + 3.5f);
            }
            g.setColour (theme::textDim.withAlpha (0.7f));
            g.strokePath (shorts, PathStrokeType (1.0f));
            g.setColour (theme::text);
            g.strokePath (longs, PathStrokeType (beats > 128 ? 1.0f : 1.8f));
        }

        // The sound. What has gone by this time round is brighter.
        const double at = pass > 0.0 ? status.beats / pass : 0.0;
        const float where = (float) (reverse ? 1.0 - at : at);
        updateWaveform (l);
        if (l != nullptr && ! recording)
        {
            Path past, rest;
            for (int i = 0; i < kBins; ++i)
            {
                const float f = ((float) i + 0.5f) / (float) kBins;
                const float h = 0.8f + std::sqrt (jlimit (0.0f, 1.0f, bins[(size_t) i])) * band;
                line (going && (reverse ? f > where : f < where) ? past : rest, centre, f * kTwoPi, middle - h, middle + h);
            }
            const float width = jmax (0.8f, kTwoPi * middle / (float) kBins * 0.62f);
            g.setColour (track->colour.withAlpha (st == State::stopped ? 0.35f : 0.55f));
            g.strokePath (rest, PathStrokeType (width));
            g.setColour (track->colour);
            g.strokePath (past, PathStrokeType (width));
        }
        if (! heard.empty())
        {
            std::vector<float> live ((size_t) kBins, -1.0f);
            const bool first = recording || l == nullptr;
            const double length = first ? round : pass;
            for (auto& [beat, level] : heard)
                if (length > 0.0 && beat >= 0.0)
                {
                    auto f = std::fmod (beat, length) / length;
                    if (reverse && ! first)
                        f = 1.0 - f;
                    auto& v = live[(size_t) jlimit (0, kBins - 1, (int) (f * kBins))];
                    v = jmax (v, level);
                }
            // The screen is drawn 30 times a second: a short loop leaves gaps between, which take the one before.
            Path p;
            const int reach = length > 0.0 ? jlimit (1, kBins / 3, (int) std::ceil (kBins / (length * 60.0 / jmax (20.0, ctx.edit.tempoAt (ctx.engine.getHereBeats())) * 24.0))) : 1;
            for (int i = 0; i < kBins; ++i)
            {
                float v = live[(size_t) i];
                for (int back = 1; v < 0.0f && back <= reach && i - back >= 0; ++back)
                    v = live[(size_t) (i - back)];
                if (v < 0.0f)
                    continue;
                const float h = 0.8f + std::sqrt (jlimit (0.0f, 1.0f, v)) * band;
                line (p, centre, ((float) i + 0.5f) / (float) kBins * kTwoPi, middle - h, middle + h);
            }
            g.setColour (recording || st == State::adding ? theme::record : track->colour);
            g.strokePath (p, PathStrokeType (jmax (0.8f, kTwoPi * middle / (float) kBins * 0.62f)));
        }

        if (st == State::adding)
        {
            g.setColour (theme::record);
            g.drawEllipse (Rectangle<float> (2.0f, 2.0f).withCentre (centre).expanded (middle - band - 4.0f), 2.5f);
        }
        if (going || recording)
        {
            const double f = recording ? (round > 0.0 ? status.beats / round : 0.0) : (double) where;
            Path head;
            line (head, centre, (float) f * kTwoPi, middle - band - 2.0f, middle + band + 2.0f);
            g.setColour (theme::accent);
            g.strokePath (head, PathStrokeType (2.5f));
        }
        paintWords (g, centre, middle - band - 8.0f, c, l, free, perBar, blink);
    }

    void mouseDown (const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            if (onMenu) onMenu();
            return;
        }
        if (! hitRing (e.getPosition()))
            return;
        down = true;
        view.press (track->id);
        repaint();
    }
    void mouseUp (const MouseEvent&) override   { letGo(); }
    void mouseEnter (const MouseEvent&) override   { repaint(); }
    void mouseExit (const MouseEvent&) override    { repaint(); }
    void letGo()
    {
        if (! down)
            return;
        down = false;
        view.release (track->id);
        repaint();
    }
    /** Lit as if pressed, while its number key is down. */
    void setKeyDown (bool d)   { if (d != keyDown) { keyDown = d; repaint(); } }

private:
    bool hitRing (Point<int> p) const
    {
        return p.toFloat().getDistanceFrom (getLocalBounds().toFloat().getCentre()) <= (float) jmin (getWidth(), getHeight()) * 0.5f;
    }

    /** How long the circle stands for while it's being recorded: what was set, or the bars so far and the one being played. */
    double shownRound (double pass, int perBar, bool free, bool recording) const
    {
        const auto& s = track->loopSetup;
        if (! recording)
            return pass > 0.0 ? pass : (double) (jmax (1, s.bars) * perBar);
        if (pass > 0.0)
            return pass;
        if (free)
            return jmax (2.0, status.beats * 1.08);
        return (double) jmax (perBar, (int) std::ceil ((status.beats + 0.001) / perBar) * perBar);
    }

    void updateWaveform (const Clip* l)
    {
        if (! stale && ! loading)
            return;
        stale = loading = false;
        bins.assign ((size_t) kBins, 0.0f);
        if (l == nullptr)
            return;
        for (auto& layer : l->layers)
        {
            if (layer.muted || layer.undone)
                continue;
            auto source = ctx.pool.get (layer.file);
            if (source == nullptr || source->sampleRate <= 0.0)
                continue;
            auto& thumb = ctx.pool.getThumbnail (layer.file);
            loading = loading || ! thumb.isFullyLoaded();
            const double rate = source->sampleRate;
            loopview::addLayer (bins, *l, layer, rate, [&] (int64 from, int64 to)
            {
                float most = 0.0f;
                for (int ch = 0; ch < thumb.getNumChannels(); ++ch)
                {
                    float lo = 0.0f, hi = 0.0f;
                    thumb.getApproximateMinMax ((double) from / rate, (double) to / rate, ch, lo, hi);
                    most = jmax (most, -lo, hi);
                }
                return most;
            });
        }
    }

    void paintWords (Graphics& g, Point<float> centre, float radius, const Clip* c, const Clip* l, bool free, int perBar, bool blink)
    {
        const auto box = Rectangle<float> (radius * 1.9f, radius * 1.2f).withCentre (centre);
        const float big = jlimit (14.0f, 30.0f, radius * 0.52f), small = jlimit (9.5f, 12.0f, radius * 0.24f);
        auto upper = box.withBottom (centre.y + big * 0.25f), lower = box.withTop (centre.y + big * 0.3f).withHeight (small * 2.4f);
        const auto red = theme::record.brighter (0.35f);
        auto words = [&] (const String& top, const String& under, Colour topColour, Colour underColour, float size)
        {
            g.setColour (topColour);
            g.setFont (theme::font (size, true));
            g.drawText (top, upper, Justification::centredBottom, false);
            g.setColour (underColour);
            g.setFont (theme::font (small));
            g.drawFittedText (under, lower.toNearestInt(), Justification::centredTop, 2, 0.8f);
        };
        const auto st = status.state;
        if (st == State::empty || st == State::listening)
        {
            const float r = jmin (11.0f, radius * 0.24f);
            const auto dot = Rectangle<float> (r * 2.0f, r * 2.0f).withCentre (centre.translated (0.0f, -r * 0.8f));
            g.setColour (theme::record.withAlpha (st == State::empty ? 0.8f : blink ? 1.0f : 0.35f));
            if (st == State::empty) g.fillEllipse (dot);
            else                    g.drawEllipse (dot, 2.5f);
            g.setFont (theme::font (small));
            g.setColour (st == State::empty ? theme::textDim : red);
            g.drawFittedText (st == State::listening ? "Listening" : track->loopSetup.free ? "Free: tap or hold"
                                  : track->loopSetup.bars > 0 ? track->loopSetup.describe() : String ("Tap to record"),
                              lower.toNearestInt(), Justification::centredTop, 2, 0.8f);
            return;
        }
        if (st == State::armed || st == State::starting)
        {
            const double wait = st == State::armed ? -status.beats : 0.0;
            if (wait > 0.0)
                words (String ((int) std::ceil (wait - 0.001)), wait <= 1.0 ? "beat to go" : "beats to go", blink ? theme::text : theme::textDim, theme::textDim, big);
            else
                words (st == State::armed ? "Ready" : "Starting", st == State::armed ? "Records from the next start" : "On the next start point",
                       blink ? theme::text : theme::textDim, theme::textDim, big * 0.62f);
            return;
        }
        const String length = l != nullptr ? lengthText (*l, view.getRate()) : c != nullptr ? "An ordinary clip" : String();
        if (st == State::stopped)
        {
            words ("Stopped", length, theme::textDim, theme::textDim, big * 0.62f);
            return;
        }
        const bool recording = isRecordingState (st);
        // At half speed the count is the loop's own: it takes twice as long.
        const double beat = jmax (0.0, status.beats) / (l != nullptr && l->loop.half && ! recording ? 2.0 : 1.0);
        String count;
        if (free)
            count = String (jmax (0.0, status.beats) * 60.0 / jmax (1.0, ctx.edit.tempoAt (ctx.engine.getHereBeats())), 1);
        else
            count = String ((int) (beat / perBar) + 1) + "." + String ((int) std::fmod (beat, (double) perBar) + 1);
        words (count, st == State::closing ? "Closing" : recording ? "Recording" : st == State::adding ? "Adding a layer" : length,
               theme::text, recording || st == State::adding ? red : theme::textDim, big);
    }

    LoopView& view;
    AppContext& ctx;
    std::shared_ptr<Track> track;
    Engine::LoopStatus status;
    std::vector<float> bins = std::vector<float> ((size_t) kBins, 0.0f);
    std::vector<std::pair<double, float>> heard;   // beat, level: the recording going on
    bool stale = true, loading = false, down = false, shownDown = false, keyDown = false;
};

//==============================================================================
/** A loop's layers, oldest first. Click one to mute it. */
class LoopView::LayerChips : public Component, public SettableTooltipClient
{
public:
    LayerChips (LoopView& v, std::shared_ptr<Track> t) : view (v), track (std::move (t))
    {
        setTooltip ("The loop's layers: click one to mute it, right-click for its level or to remove it");
    }
    void show (int newRow)   { if (newRow != row) { row = newRow; } repaint(); }

    void paint (Graphics& g) override
    {
        auto* c = clip();
        g.setFont (theme::font (11.0f));
        if (c == nullptr)
        {
            g.setColour (theme::textDim.withAlpha (0.5f));
            g.drawText ("No layers yet", getLocalBounds(), Justification::centred, false);
            return;
        }
        const auto seen = heardLayers (*c);
        const auto first = firstShown (seen);
        for (size_t i = first; i < seen.size(); ++i)
        {
            const auto& l = c->layers[seen[i]];
            const auto r = chip ((int) (i - first)).toFloat().reduced (1.0f, 2.0f);
            g.setColour (l.muted ? theme::control.withAlpha (0.5f) : track->colour);
            g.fillRoundedRectangle (r, 3.0f);
            g.setColour (l.muted ? theme::textDim : theme::textOn (track->colour));
            g.drawText (String (i + 1), r, Justification::centred, false);
        }
    }

    void mouseDown (const MouseEvent& e) override
    {
        auto* c = clip();
        if (c == nullptr)
            return;
        const auto seen = heardLayers (*c);
        const auto first = firstShown (seen);
        size_t which = seen.size();
        for (size_t i = first; i < seen.size(); ++i)
            if (chip ((int) (i - first)).contains (e.getPosition()))
                which = i;
        if (which >= seen.size())
            return;
        const auto uid = c->layers[seen[which]].uid;
        if (e.mods.isPopupMenu())
            showMenu (uid, (int) which + 1, (int) seen.size());
        else
            change (uid, c->layers[seen[which]].muted ? "Unmuted a layer" : "Muted a layer", [] (LoopLayer& l) { l.muted = ! l.muted; });
    }

private:
    Clip* clip() const
    {
        auto* c = row >= 0 && row < (int) view.ctx.edit.scenes.size() ? view.ctx.edit.slotClip (*track, row) : nullptr;
        return c != nullptr && c->isLoop() ? c : nullptr;
    }
    static std::vector<size_t> heardLayers (const Clip& c)
    {
        std::vector<size_t> out;
        for (size_t i = 0; i < c.layers.size(); ++i)
            if (! c.layers[i].undone)
                out.push_back (i);
        return out;
    }
    static constexpr int kChip = 22;
    size_t firstShown (const std::vector<size_t>& seen) const
    {
        const auto fit = (size_t) jmax (1, getWidth() / kChip);
        return seen.size() > fit ? seen.size() - fit : 0;   // the newest are the ones you'd change
    }
    Rectangle<int> chip (int i) const   { return { i * kChip, 0, kChip, getHeight() }; }

    void change (int64 uid, const String& what, const std::function<void (LoopLayer&)>& fn)
    {
        view.step (what + " on \"" + track->name + "\"", [&]
        {
            if (auto* c = clip())
            {
                for (auto& l : c->layers)
                    if (l.uid == uid)
                        fn (l);
                view.ctx.edit.updateLoopClip (*c);
            }
        });
    }

    void showMenu (int64 uid, int number, int count)
    {
        PopupMenu m, levels;
        float now = 0.0f;
        if (auto* c = clip())
            for (auto& l : c->layers)
                if (l.uid == uid)
                    now = l.gainDb;
        for (int db : { 6, 3, 0, -3, -6, -9, -12, -18, -24 })
            levels.addItem (100 + db, (db > 0 ? "+" : "") + String (db) + " dB", true, std::abs (now - (float) db) < 0.05f);
        m.addSectionHeader ("Layer " + String (number));
        m.addSubMenu ("Level", levels);
        m.addItem (1, "Remove", count > 1);
        m.showMenuAsync (PopupMenu::Options(), [safe = SafePointer<LayerChips> (this), uid] (int r)
        {
            if (safe == nullptr || r == 0)
                return;
            if (r != 1)
            {
                safe->change (uid, "Set a layer's level", [r] (LoopLayer& l) { l.gainDb = (float) (r - 100); });
                return;
            }
            safe->view.step ("Removed a layer on \"" + safe->track->name + "\"", [&]
            {
                auto* c = safe->clip();
                if (c == nullptr || heardLayers (*c).size() < 2)
                    return;
                c->layers.erase (std::remove_if (c->layers.begin(), c->layers.end(), [uid] (const LoopLayer& l) { return l.uid == uid; }), c->layers.end());
                safe->view.ctx.edit.updateLoopClip (*c);
            });
        });
    }

    LoopView& view;
    std::shared_ptr<Track> track;
    int row = -1;
};

//==============================================================================
namespace
{
    struct LoopKnobInfo { const char* id; const char* name; const char* tip; control::Action action; };
    const LoopKnobInfo kLoopKnobs[4] = {
        { devices::loopfx::kFilter, "Filter", "Darker to the left, thinner to the right, off in the middle", control::Action::loopFilter },
        { devices::loopfx::kEcho, "Echo", "Echoes in time with the song", control::Action::loopEcho },
        { devices::loopfx::kSpace, "Space", "Puts the loop in a big room", control::Action::loopSpace },
        { devices::loopfx::kFade, "Fade", "How much quieter older layers get each time round while you add a new one", control::Action::loopFade } };

    String loopKnobText (int which, double v)
    {
        const auto percent = [] (double x) { return String (roundToInt (x * 100.0)); };
        if (which == 0)
            return std::abs (v - 0.5) < 0.01 ? String ("Filter off") : (v < 0.5 ? "Darker " : "Thinner ") + percent (std::abs (v - 0.5) * 2.0);
        if (which == 3)
            return v < 0.01 ? String ("Fade off") : "-" + percent (v * devices::loopfx::kMostFade) + "% each time round";
        return v < 0.005 ? String (kLoopKnobs[which].name) + " off" : percent (v) + "%";
    }
}

class LoopView::RingCard : public Component, public LearnSource
{
public:
    RingCard (LoopView& v, std::shared_ptr<Track> t, int n) : track (std::move (t)), face (v, track), view (v), ctx (v.ctx), number (n), chips (v, track)
    {
        face.onMenu = [this] { showMenu(); };
        addAndMakeVisible (face);
        addAndMakeVisible (chips);

        bars.addItem ("Auto", 1);
        for (int b : LoopSetup::barChoices())
            bars.addItem (barsText (b), 100 + b);
        bars.addSeparator();
        bars.addItem ("Free", 2);
        bars.addItem ("Free, once per tap", 3);
        bars.setTooltip ("How long the next recording is. Auto closes it on a bar when you tap; a number of bars closes by itself; Free is off the grid and ends exactly where you tap.");
        bars.onChange = [this]
        {
            const int id = bars.getSelectedId();
            change ("length", [id] (LoopSetup& s)
            {
                s.free = id == 2 || id == 3;
                s.once = id == 3 || (s.once && ! s.free && id >= 100);
                s.bars = id >= 100 ? id - 100 : 0;
            });
            const auto& s = track->loopSetup;
            view.say (s.free ? "\"" + track->name + "\" is free: it starts and ends exactly when you tap, off the grid."
                      : s.bars > 0 ? "\"" + track->name + "\" closes by itself after " + s.describe() + "."
                                   : "\"" + track->name + "\" closes on a bar when you tap.");
        };
        for (int b = 1; b <= 32; ++b)
            beats.addItem (String (b) + (b == 1 ? " beat" : " beats"), b);
        beats.setTooltip ("How many beats are in this ring's bars, for its next recording");
        beats.onChange = [this]
        {
            const int n2 = beats.getSelectedId();
            change ("beats in a bar", [n2] (LoopSetup& s) { s.beatsInBar = n2; });
            view.say ("\"" + track->name + "\"'s bars are " + track->loopSetup.describe().fromLastOccurrenceOf ("of ", false, false) + " long."
                      + (face.loop() != nullptr ? " The loop keeps its length until you record it again." : ""));
        };
        for (auto* b : { &bars, &beats })
        {
            b->setWantsKeyboardFocus (false);
            addAndMakeVisible (b);
        }
        of.setText ("of", dontSendNotification);
        of.setFont (theme::font (12.0f));
        of.setColour (Label::textColourId, theme::textDim);
        of.setJustificationType (Justification::centred);
        addAndMakeVisible (of);

        using B = Engine::RingButton;
        auto button = [this] (TextButton& b, const String& text, const String& tip, B which)
        {
            styleToggle (b, text, theme::accent, tip);
            b.onClick = [this, which]
            {
                view.prepare();
                ctx.engine.pressRingButton (track->id, which);
            };
            addAndMakeVisible (b);
        };
        button (undo, "Undo", "Take off the newest layer", B::undo);
        button (redo, "Redo", "Bring the layer back", B::redo);
        button (half, String (CharPointer_UTF8 ("\xc2\xbd")), "Half speed: half as fast and an octave down", B::half);
        button (reverse, "Rev", "Play the loop backwards", B::reverse);
        styleToggle (stop, "Stop", theme::accent, "Stop the loop");
        stop.onClick = [this]
        {
            view.prepare();
            const bool stopped = status.state == State::stopped;
            ctx.engine.loopAction (track->id, stopped ? loops::Action::play : loops::Action::stop);
            if (stopped && ! ctx.engine.isPlaying())
                ctx.engine.play();
        };
        addAndMakeVisible (stop);

        for (int i = 0; i < 4; ++i)
        {
            auto& k = knobs[(size_t) i];
            const auto* id = kLoopKnobs[i].id;
            k.setRange (0.0, 1.0);
            k.middle = i == 0;
            k.setDoubleClickReturnValue (true, i == 0 ? 0.5 : 0.0);
            k.setTooltip (kLoopKnobs[i].tip);
            k.setColour (Slider::trackColourId, theme::accent);
            k.textFromValueFunction = [i] (double v) { return loopKnobText (i, v); };
            k.onDragStart = [this, i] { turning[(size_t) i] = Engine::loopKnobParameter (*track, kLoopKnobs[i].id); if (auto* p = turning[(size_t) i]) p->beginChangeGesture(); };
            k.onDragEnd = [this, i]
            {
                if (auto*& p = turning[(size_t) i]; p != nullptr && p == Engine::loopKnobParameter (*track, kLoopKnobs[i].id))
                    p->endChangeGesture();
                turning[(size_t) i] = nullptr;
            };
            k.onValueChange = [this, i, id]
            {
                const auto v = (float) knobs[(size_t) i].getValue();
                const bool dragging = knobs[(size_t) i].isMouseButtonDown();
                if (Engine::loopKnobParameter (*track, id) == nullptr)
                {
                    view.prepare();
                    ctx.engine.needLoopEffects (track);   // the first turn of any knob here
                    if (dragging)
                        knobs[(size_t) i].onDragStart();
                }
                ctx.engine.setLoopKnob (track, id, v, ! (dragging && turning[(size_t) i] != nullptr));
                if (i == 3)
                    view.say (v < 0.01f ? "Layers on \"" + track->name + "\" stay as loud as you played them."
                                        : "While you add a layer on \"" + track->name + "\", what's already there gets " + String (roundToInt (v * devices::loopfx::kMostFade * 100.0f))
                                              + "% quieter each time round.");
            };
            k.onMenu = [this, i] { showKnobMenu (i); };
            addAndMakeVisible (k);
            auto& n = knobNames[(size_t) i];
            n.setText (kLoopKnobs[i].name, dontSendNotification);
            n.setFont (theme::font (11.0f));
            n.setColour (Label::textColourId, theme::textDim);
            n.setJustificationType (Justification::centred);
            n.setBorderSize ({});
            n.setInterceptsMouseClicks (false, false);
            addAndMakeVisible (n);
        }

        styleVolume (volume);
        volume.onValueChange = [this]
        {
            autoui::takeOver (ctx, *track, AutoTarget::volume());
            track->volumeDb = theme::faderPosToDb ((float) volume.getValue());
            ctx.edit.adjusted();
        };
        addAndMakeVisible (volume);
        update();
    }

    const std::shared_ptr<Track> track;
    RingFace face;

    void update()
    {
        const auto& s = track->loopSetup;
        bars.setSelectedId (s.free ? (s.once ? 3 : 2) : s.bars > 0 ? 100 + s.bars : 1, dontSendNotification);
        beats.setSelectedId (s.beatsInBar, dontSendNotification);
        beats.setEnabled (! s.free);
        setAlpha (ctx.isLocalOnly (track->id) ? 0.4f : 1.0f);
        face.songChanged();
        showState();
        repaint();
    }

    void tick (const Engine::LoopStatus& now)
    {
        const auto before = status;
        status = now;
        face.tick (now);
        if (! volume.isMouseButtonDown())
            volume.setValue (theme::dbToFaderPos (track->volumeDb.load()), dontSendNotification);
        for (int i = 0; i < 4; ++i)
            if (auto& k = knobs[(size_t) i]; ! k.isMouseButtonDown())
                k.setValue (Engine::loopKnob (*track, kLoopKnobs[i].id), dontSendNotification);
        if (now.state != before.state || now.layers != before.layers || now.undone != before.undone || now.row != before.row || now.busy != before.busy)
        {
            showState();
            if (now.row != before.row)
                face.songChanged();
            if (told && now.state != before.state)
                tell (before.state);
        }
        told = true;
    }

    void setPlan (const looplayout::Plan& p)   { plan = p; resized(); }

    /** Something's being dragged over it. */
    void setDropping (bool d)   { if (dropping != d) { dropping = d; repaint(); } }
    /** It's being folded: how far that is, and how long it still takes. */
    void setFolding (const Engine::FoldStatus& s)
    {
        const bool in = s.going && std::find (s.tracks.begin(), s.tracks.end(), track->id) != s.tracks.end();
        const auto f = in ? (float) s.progress : -1.0f;
        const auto words = ! in ? String() : "Folding, " + String (jmax (1, roundToInt (std::ceil (s.secondsLeft)))) + " s";
        if (std::abs (f - folding) > 0.004f || words != foldWords)
        {
            folding = f;
            foldWords = words;
            repaint (0, 0, getWidth(), looplayout::header + 3);
        }
    }

    void paint (Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        g.setColour (theme::panel);
        g.fillRoundedRectangle (r, 3.0f);
        auto top = getLocalBounds().removeFromTop (looplayout::header);
        {
            Graphics::ScopedSaveState keep (g);
            g.reduceClipRegion (top);
            g.setColour (track->colour);
            g.fillRoundedRectangle (r, 3.0f);
        }
        g.setColour (theme::textOn (track->colour));
        g.setFont (theme::font (13.0f, true));
        auto text = top.reduced (8, 0);
        g.drawText (String (number), text.removeFromRight (16), Justification::centredRight, false);
        if (folding >= 0.0f)
        {
            g.setColour (theme::control);
            g.fillRect (0, looplayout::header, getWidth(), 3);
            g.setColour (theme::accent);
            g.fillRect (0.0f, (float) looplayout::header, (float) getWidth() * folding, 3.0f);
            g.setColour (theme::textOn (track->colour));
        }
        g.drawText (folding >= 0.0f ? foldWords : track->name, text, Justification::centredLeft, true);
        g.setColour (dropping || ctx.isSelected (track->id) ? theme::accent : theme::border);
        g.drawRoundedRectangle (r.reduced (dropping ? 1.0f : 0.5f), 3.0f, dropping ? 2.0f : 1.0f);
    }

    void resized() override
    {
        using namespace looplayout;
        auto r = getLocalBounds();
        r.removeFromTop (header);
        face.setBounds (r.removeFromTop (plan.ring).withSizeKeepingCentre (plan.ring, plan.ring).reduced (2));
        auto row = r.removeFromTop (menusRow).reduced (6, 3);
        const int side = (row.getWidth() - 18) / 2;
        bars.setBounds (row.removeFromLeft (side));
        of.setBounds (row.removeFromLeft (18));
        beats.setBounds (row);
        chips.setVisible (plan.layers);
        if (plan.layers)
            chips.setBounds (r.removeFromTop (layersRow).reduced (6, 0));
        row = r.removeFromTop (buttonsRow).reduced (6, 3);
        const int w = (row.getWidth() - 8) / 5;
        for (auto* b : { &undo, &redo, &half, &reverse })
        {
            b->setBounds (row.removeFromLeft (w));
            row.removeFromLeft (2);
        }
        stop.setBounds (row);
        for (int i = 0; i < 4; ++i)
        {
            knobs[(size_t) i].setVisible (plan.knobs);
            knobNames[(size_t) i].setVisible (plan.knobs);
        }
        if (plan.knobs)
        {
            row = r.removeFromTop (knobsRow).reduced (6, 0);
            const int each = row.getWidth() / 4;
            for (int i = 0; i < 4; ++i)
            {
                auto k = row.removeFromLeft (each);
                knobNames[(size_t) i].setBounds (k.removeFromBottom (14));
                knobs[(size_t) i].setBounds (k.withSizeKeepingCentre (jmin (32, each), 32));
            }
        }
        volume.setVisible (plan.volume);
        if (plan.volume)
            volume.setBounds (r.removeFromTop (volumeRow).reduced (8, 3));
    }

    void mouseDown (const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            showMenu();
        else
            ctx.selectTrack (track->id);   // its plug-ins show below
    }
    /** By its name: the loop, to another ring, the arrangement or the Launch view. */
    void mouseDrag (const MouseEvent& e) override
    {
        auto* container = DragAndDropContainer::findParentDragContainerFor (this);
        if (e.mods.isPopupMenu() || e.getMouseDownY() >= looplayout::header || e.getDistanceFromDragStart() < 5 || container == nullptr
            || container->isDragAndDropActive() || ! canCopy())
            return;
        auto drag = std::make_shared<ClipDrag>();
        drag->fromSession = drag->copies = true;
        drag->slots = { { track->id, status.row } };
        drag->items = ctx.edit.slotItems (drag->slots, drag->topTrack, drag->topRow);
        ctx.clipDrag = drag;
        const auto area = getLocalBounds().removeFromTop (looplayout::header);
        const auto offset = area.getPosition() - e.getMouseDownPosition();
        container->startDragging (ClipDrag::description, this, ScaledImage (createComponentSnapshot (area).convertedToFormat (Image::ARGB)), false, &offset, &e.source);
    }
    void mouseDoubleClick (const MouseEvent& e) override   { if (e.y < looplayout::header) renameTrack (ctx, track); }

    std::optional<control::LearnTarget> learnTargetAt (Point<int> p, Rectangle<int>& area) override
    {
        using control::Action;
        for (auto& [c, a] : { std::pair<Component*, Action> { &face, Action::loopRing }, { &undo, Action::loopUndo }, { &redo, Action::loopRedo },
                              { &half, Action::loopHalf }, { &reverse, Action::loopReverse }, { &stop, Action::loopStop } })
            if (c->getBounds().contains (p))
            {
                area = c->getBounds();
                return learn::ringTarget (ctx, *track, a);
            }
        if (volume.isVisible() && volume.getBounds().contains (p))
        {
            area = volume.getBounds();
            return learn::ringTarget (ctx, *track, Action::loopVolume);
        }
        for (int i = 0; i < 4; ++i)
            if (auto& k = knobs[(size_t) i]; k.isVisible() && k.getBounds().getUnion (knobNames[(size_t) i].getBounds()).contains (p))
            {
                area = k.getBounds();
                return learn::ringTarget (ctx, *track, kLoopKnobs[i].action);
            }
        return std::nullopt;
    }

private:
    void change (const String& what, const std::function<void (LoopSetup&)>& fn)
    {
        view.step ("Set the " + what + " of \"" + track->name + "\"", [&] { fn (track->loopSetup); });
    }

    /** Right-click a knob: its automation, and the controller's knob that turns it. */
    void showKnobMenu (int i)
    {
        ctx.selectTrack (track->id);
        enum { lane = 1, enable, clearLane, resetIt, openDevice, learnBase = 1000 };
        const auto slot = Engine::loopEffectsOf (*track);
        auto* p = Engine::loopKnobParameter (*track, kLoopKnobs[i].id);
        const auto target = p != nullptr ? Edit::parameterTarget (*slot, *p) : AutoTarget();
        const auto* l = p != nullptr ? Edit::findLane (*track, target) : nullptr;
        const auto ports = ctx.surfaces != nullptr ? ctx.surfaces->controllerPorts() : StringArray();
        PopupMenu m, which;
        m.addSectionHeader (String (kLoopKnobs[i].name) + ", " + track->name);
        for (int n = 0; n < ports.size(); ++n)
            which.addItem (learnBase + n, ports[n]);
        m.addSubMenu (ports.isEmpty() ? "Learn a Knob or Fader (none plugged in)" : "Learn a Knob or Fader", which, ! ports.isEmpty());
        m.addSeparator();
        m.addItem (lane, "Show Automation");
        m.addItem (enable, "Re-enable Automation", p != nullptr && ctx.edit.isOverridden (*track, target));
        m.addItem (clearLane, "Clear Automation", l != nullptr && l->hasContent());
        m.addSeparator();
        m.addItem (resetIt, i == 0 ? "Back to the Middle" : "Turn It Off");
        m.addItem (openDevice, "Open Loop Effects...");
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (&knobs[(size_t) i]), [safe = SafePointer<RingCard> (this), i, ports] (int r)
        {
            if (safe == nullptr || r == 0)
                return;
            auto& c = safe->ctx;
            auto& t = safe->track;
            if (r >= learnBase)
            {
                if (auto what = learn::ringTarget (c, *t, kLoopKnobs[i].action); what && c.learnFor && r - learnBase < ports.size())
                    c.learnFor (ports[r - learnBase], *what);
                return;
            }
            if (r == resetIt)
            {
                if (Engine::loopKnobParameter (*t, kLoopKnobs[i].id) != nullptr)
                    c.engine.setLoopKnob (t, kLoopKnobs[i].id, i == 0 ? 0.5f : 0.0f);
                return;
            }
            safe->view.prepare();
            const auto fx = c.engine.needLoopEffects (t);
            auto* param = Engine::loopKnobParameter (*t, kLoopKnobs[i].id);
            if (fx == nullptr || param == nullptr)
                return;
            const auto at = Edit::parameterTarget (*fx, *param);
            if (r == lane)
            {
                autoui::showLane (c, t, at);
                safe->view.say ("\"" + t->name + "\"'s " + kLoopKnobs[i].name + " has an automation lane in the Arrange view.");
            }
            else if (r == enable)
            {
                c.edit.reenableAutomation (t.get(), &at);
                c.edit.sendChangeMessage();
            }
            else if (r == clearLane)
                autoui::clearLane (c, t, at);
            else if (r == openDevice)
                openPluginEditor (c, fx, t->name);
        });
    }

    /** There's a clip that's all there, to copy somewhere. */
    bool canCopy() const
    {
        return status.row >= 0 && ctx.edit.slotClip (*track, status.row) != nullptr && ! status.busy && ! isRecordingState (status.state) && status.state != State::adding;
    }

    void showState()
    {
        const auto* l = face.loop();
        const bool recording = isRecordingState (status.state);
        const bool canTurn = l != nullptr && ! status.busy && ! recording && status.state != State::adding;
        undo.setEnabled (status.layers > 1 || status.state == State::adding);
        redo.setEnabled (status.undone > 0 && ! recording);
        half.setEnabled (canTurn);
        reverse.setEnabled (canTurn);
        half.setToggleState (l != nullptr && l->loop.half, dontSendNotification);
        reverse.setToggleState (l != nullptr && l->loop.reverse, dontSendNotification);
        stop.setButtonText (status.state == State::stopped ? "Play" : "Stop");
        stop.setTooltip (status.state == State::stopped ? "Play the loop" : "Stop the loop");
        stop.setEnabled (status.state != State::empty);
        chips.show (status.row);
    }

    /** The status line says what the next tap does. */
    void tell (State before)
    {
        const auto name = "\"" + track->name + "\"";
        const auto& s = track->loopSetup;
        switch (status.state)
        {
            case State::listening:  view.say (name + " is listening. It starts recording when you play."); break;
            case State::armed:      view.say (name + " records from the next start point. Tap to cancel."); break;
            case State::recording:
                view.say (s.free ? "Recording freely. Tap again to loop it exactly there, or keep holding and let go."
                          : s.bars > 0 ? "Recording. It closes by itself, or tap to close it sooner. Hold to cancel."
                                       : String ("Recording. Tap to close the loop on a bar. Hold to cancel."));
                break;
            case State::closing:    view.say (name + " closes at the end of this bar."); break;
            case State::starting:   view.say (name + " starts on the next start point."); break;
            case State::adding:     view.say ("Adding a layer on " + name + ". Tap to stop adding, hold to take it back."); break;
            case State::playing:
                view.say (before == State::adding ? name + " keeps the layer. Hold to undo it."
                                                  : name + " is looping. Tap to add a layer, double-tap to stop.");
                break;
            case State::stopped:
                if (before == State::empty)
                    break;   // (a clip put on it: that's been said)
                view.say (name + " stopped. Tap to play it again, or hold to clear it."); break;
            case State::empty:
                // (holding a stopped loop plays it first, then clears it)
                if (before == State::stopped || before == State::playing || before == State::starting || before == State::adding)
                    view.say (name + " is clear. Undo brings the loop back.");
                break;
        }
    }

    void showMenu()
    {
        ctx.selectTrack (track->id);
        enum { addLayer = 1, undoLayer, redoLayer, playStop, clear, halfSpeed, backwards, once, whenTapped, whenHeard, rename, options, split, toArrange, foldAll, foldStop,
               foldWith = 200, learnBase = 1000, inputs = 2000000 };
        const auto* l = face.loop();
        const auto st = status.state;
        const bool steady = l != nullptr && ! status.busy && ! isRecordingState (st) && st != State::adding;
        PopupMenu m;
        m.addSectionHeader (track->name + "  (key " + String (number) + ")");
        m.addItem (addLayer, st == State::adding ? "Stop Adding" : "Add a Layer", isGoing (st));
        m.addItem (undoLayer, "Undo Last Layer", status.layers > 1 || st == State::adding);
        m.addItem (redoLayer, "Bring Back Layer", status.undone > 0);
        m.addItem (playStop, st == State::stopped ? "Play" : "Stop", st != State::empty);
        m.addItem (clear, "Clear", st != State::empty);
        m.addSeparator();
        m.addItem (halfSpeed, "Half Speed", steady, l != nullptr && l->loop.half);
        m.addItem (backwards, "Reverse", steady, l != nullptr && l->loop.reverse);
        m.addItem (once, "Play Once per Tap", true, l != nullptr ? ! l->launch.loop : track->loopSetup.once);
        m.addSeparator();
        PopupMenu begins;
        begins.addItem (whenTapped, "When I Tap", true, ! track->loopSetup.onSound);
        begins.addItem (whenHeard, "When I Play", true, track->loopSetup.onSound);
        m.addSubMenu ("Recording Starts", begins);
        int heardLayers = 0;
        if (l != nullptr)
            for (auto& x : l->layers)
                heardLayers += x.undone ? 0 : 1;
        PopupMenu after;
        after.addItem (split, "Split Layers to Rings", steady && heardLayers > 1);
        PopupMenu fold;
        int others = 0;
        const auto rings = ctx.edit.rings();
        for (size_t i = 0; i < rings.size(); ++i)
            if (rings[i] != track && ctx.engine.getLoopStatus (rings[i]->id).state == State::playing)
            {
                fold.addItem (foldWith + (int) i, String ((int) i + 1) + "  " + rings[i]->name);
                ++others;
            }
        if (others > 1)
        {
            fold.addSeparator();
            fold.addItem (foldAll, "All That Are Playing");
        }
        if (ctx.engine.getFoldStatus().going)
            after.addItem (foldStop, "Cancel Folding");
        else
            after.addSubMenu ("Fold Into This Ring", fold, st == State::playing && others > 0);
        after.addItem (toArrange, "Copy to Arrangement at Start Marker", canCopy());
        auto from = std::make_shared<ComboBox>();
        fillAudioInputs (*from, ctx.edit, *track, ctx.engine.getInputChannelNames().size());
        PopupMenu sources;
        for (PopupMenu::MenuItemIterator it (*from->getRootMenu(), false); it.next();)
        {
            auto item = it.getItem();
            if (item.itemID > 0)
            {
                item.isTicked = item.itemID == from->getSelectedId();
                item.itemID += inputs;
            }
            sources.addItem (std::move (item));
        }
        m.addSubMenu ("Record From", sources);
        m.addSeparator();
        for (PopupMenu::MenuItemIterator it (after, false); it.next();)
            m.addItem (it.getItem());
        m.addSeparator();

        PopupMenu learnMenu;
        const auto ports = ctx.surfaces != nullptr ? ctx.surfaces->controllerPorts() : StringArray();
        using control::Action;
        static const std::pair<Action, const char*> what[] = { { Action::loopRing, "This Ring" }, { Action::loopUndo, "Undo" }, { Action::loopRedo, "Redo" },
                                                               { Action::loopStop, "Stop" }, { Action::loopHalf, "Half Speed" }, { Action::loopReverse, "Reverse" },
                                                               { Action::loopVolume, "Volume (a knob or fader)" }, { Action::loopFilter, "Filter (a knob or fader)" },
                                                               { Action::loopEcho, "Echo (a knob or fader)" }, { Action::loopSpace, "Space (a knob or fader)" },
                                                               { Action::loopFade, "Fade (a knob or fader)" } };
        for (int a = 0; a < numElementsInArray (what); ++a)
        {
            PopupMenu which;
            for (int p = 0; p < ports.size(); ++p)
                which.addItem (learnBase + a * 100 + p, ports[p]);
            learnMenu.addSubMenu (what[a].second, which);
        }
        m.addSubMenu (ports.isEmpty() ? "Learn a Pedal, Pad or Knob (none plugged in)" : "Learn a Pedal, Pad or Knob", learnMenu, ! ports.isEmpty());
        m.addSeparator();
        m.addItem (rename, "Rename...");
        m.addItem (options, "Track Options...");

        m.showMenuAsync (PopupMenu::Options(), [safe = SafePointer<RingCard> (this), from, ports, rings] (int r)
        {
            if (safe == nullptr || r == 0)
                return;
            auto& c = safe->ctx;
            auto& t = *safe->track;
            using A = loops::Action;
            using B = Engine::RingButton;
            if (r >= inputs)
            {
                from->setSelectedId (r - inputs, dontSendNotification);
                safe->view.step ("Changed what \"" + t.name + "\" records", [&] { applyAudioInput (*from, t); });
                return;
            }
            if (r >= learnBase)
            {
                const int p = (r - learnBase) % 100;
                if (auto target = learn::ringTarget (c, t, what[(r - learnBase) / 100].first); target && c.learnFor && p < ports.size())
                    c.learnFor (ports[p], *target);
                return;
            }
            safe->view.prepare();
            if (r == foldAll || r >= foldWith)
            {
                std::vector<int> ids;
                for (size_t i = 0; i < rings.size(); ++i)
                    if (r == foldAll ? rings[i].get() != &t && c.engine.getLoopStatus (rings[i]->id).state == State::playing : (int) i == r - foldWith)
                        ids.push_back (rings[i]->id);
                if (const auto why = c.engine.startFold (t.id, ids); why.isNotEmpty())
                    safe->view.say (why);
                return;
            }
            switch (r)
            {
                case split:
                {
                    const auto name = t.name;
                    auto& v = safe->view;
                    const auto why = c.engine.splitLoop (t.id, safe->status.row);   // (the cards change: nothing of this one's after it)
                    v.say (why.isNotEmpty() ? why : "Each layer of \"" + name + "\" has a ring of its own now, with its own level and effects.");
                    break;
                }
                case foldStop:   c.engine.cancelFold ("Folding was cancelled. Nothing was changed."); break;
                case toArrange:
                {
                    int topTrack = 0, topRow = 0;
                    const auto items = c.edit.slotItems ({ { t.id, safe->status.row } }, topTrack, topRow);
                    safe->view.step ("Copied \"" + t.name + "\" to the arrangement", [&] { c.edit.placeOnArrangement (items, topTrack, c.edit.insertMarker); });
                    safe->view.say ("Copied to the arrangement at the start marker. Tab shows it.");
                    break;
                }
                case addLayer:   c.engine.loopAction (t.id, A::layer); break;
                case undoLayer:  c.engine.pressRingButton (t.id, B::undo); break;
                case redoLayer:  c.engine.pressRingButton (t.id, B::redo); break;
                case playStop:   safe->stop.onClick(); break;
                case clear:      c.engine.loopAction (t.id, A::clear); break;
                case halfSpeed:  c.engine.pressRingButton (t.id, B::half); break;
                case backwards:  c.engine.pressRingButton (t.id, B::reverse); break;
                case once:
                {
                    const auto* now = safe->face.loop();
                    const bool on = ! (now != nullptr ? ! now->launch.loop : t.loopSetup.once);
                    const int row = safe->status.row;
                    safe->view.step ("Set \"" + t.name + (on ? "\" to play once per tap" : "\" to play round and round"), [&]
                    {
                        t.loopSetup.once = on;
                        if (now != nullptr)
                            if (auto* clip = c.edit.slotClip (t, row))
                                clip->launch.loop = ! on;
                    });
                    break;
                }
                case whenTapped: case whenHeard:
                    safe->change ("recording start", [r] (LoopSetup& s) { s.onSound = r == whenHeard; });
                    break;
                case rename:     renameTrack (c, safe->track); break;
                case options:    showTrackMenu (c, *safe, safe->track, safe->getLocalBounds().removeFromTop (looplayout::header)); break;
                default: break;
            }
        });
    }

    LoopView& view;
    AppContext& ctx;
    const int number;
    looplayout::Plan plan;
    Engine::LoopStatus status;
    bool told = false, dropping = false;
    float folding = -1.0f;   // how much is in, or -1
    String foldWords;
    ComboBox bars, beats;
    Label of;
    LayerChips chips;
    TextButton undo, redo, half, reverse, stop;
    /** One of the four knobs: right-click opens its menu. */
    struct LoopKnob : Knob
    {
        LoopKnob() : Knob (false) {}
        void mouseDown (const MouseEvent& e) override   { menu = e.mods.isPopupMenu(); if (! menu) Knob::mouseDown (e); else if (onMenu) onMenu(); }
        void mouseDrag (const MouseEvent& e) override   { if (! menu) Knob::mouseDrag (e); }
        void mouseUp (const MouseEvent& e) override     { if (! menu) Knob::mouseUp (e); menu = false; }
        void paint (Graphics& g) override
        {
            // Filter's off in the middle, and fills from there.
            getProperties().set ("fromMiddle", middle);
            Knob::paint (g);
        }
        std::function<void()> onMenu;
        bool middle = false, menu = false;
    };
    std::array<LoopKnob, 4> knobs;
    std::array<Label, 4> knobNames;
    std::array<AudioProcessorParameter*, 4> turning {};   // what's being dragged, so a lane lets go for the whole drag
    Slider volume;
};

//==============================================================================
/** What the rings record: its track, its input, how loud it is, and whether you hear it. */
class LoopView::InputColumn : public Component
{
public:
    explicit InputColumn (LoopView& v) : view (v), ctx (v.ctx)
    {
        for (auto* l : { &inputLabel, &levelLabel, &recordLabel, &hint })
        {
            l->setFont (theme::font (11.5f));
            l->setColour (Label::textColourId, theme::textDim);
            l->setBorderSize ({ 0, 0, 0, 0 });
            addAndMakeVisible (l);
        }
        inputLabel.setText ("Its input", dontSendNotification);
        recordLabel.setText ("The loops record", dontSendNotification);
        hint.setJustificationType (Justification::topLeft);
        hint.setMinimumHorizontalScale (1.0f);

        for (auto* b : { &input, &records })
        {
            b->setWantsKeyboardFocus (false);
            addAndMakeVisible (b);
        }
        input.onChange = [this]
        {
            if (auto t = source)
                view.step ("Changed the input of \"" + t->name + "\"", [&]
                {
                    if (t->isMidi()) applyMidiInput (input, *t, ctx.engine.getMidiInputNames());
                    else             applyAudioInput (input, *t);
                });
        };
        records.setTooltip ("What every ring records: a track, with its plug-ins, or an input of your interface. One ring can have its own: right-click it.");
        records.onChange = [this]
        {
            view.changeAll ("Changed what the loops record", [this] (Track& t) { applyAudioInput (records, t); });
        };
        styleToggle (hear, "Hear", theme::accent, "Hear the input while you play. With a microphone, use headphones, or the loops get recorded again through it.");
        hear.onClick = [this]
        {
            if (auto t = source)
            {
                autoui::takeOver (ctx, *t, AutoTarget::mute());
                t->mute = ! t->mute.load();
                ctx.edit.touched();
                update();
                view.say (t->mute.load() ? "You don't hear the input now. The loops still record it." : "You hear the input while you play.");
            }
        };
        addAndMakeVisible (hear);
        styleVolume (volume);
        volume.setTooltip ("How loud you hear the input. The loops record it the same whatever this is.");
        volume.onValueChange = [this]
        {
            if (auto t = source)
            {
                autoui::takeOver (ctx, *t, AutoTarget::volume());
                t->volumeDb = theme::faderPosToDb ((float) volume.getValue());
                ctx.edit.adjusted();
            }
        };
        addAndMakeVisible (volume);
    }

    void update()
    {
        const auto rings = ctx.edit.rings();
        source = ctx.edit.loopSource();
        onSound = ! rings.empty() && rings.front()->loopSetup.onSound;
        mark = rings.empty() ? -30.0f : rings.front()->loopSetup.sensitivityDb;
        const int numInputs = ctx.engine.getInputChannelNames().size();
        for (auto* c : std::initializer_list<Component*> { &inputLabel, &input, &hear, &volume })
            c->setVisible (source != nullptr);
        if (source != nullptr)
        {
            const auto key = String (source->id) + "|" + (source->isMidi() ? midiInputKey (ctx.edit, *source, ctx.engine.getMidiInputNames())
                                                                            : audioInputKey (ctx.edit, *source, numInputs));
            if (key != inputKey)
            {
                inputKey = key;
                if (source->isMidi()) fillMidiInputs (input, ctx.edit, *source, ctx.engine.getMidiInputNames());
                else                  fillAudioInputs (input, ctx.edit, *source, numInputs);
            }
            input.setTooltip (source->isMidi() ? "The keyboard or pads that play it" : "What's plugged into your interface");
            hear.setToggleState (! source->mute.load(), dontSendNotification);
            volume.setValue (theme::dbToFaderPos (source->volumeDb.load()), dontSendNotification);
        }
        if (! rings.empty())
        {
            const auto key = audioInputKey (ctx.edit, *rings.front(), numInputs);
            if (key != recordsKey)
            {
                recordsKey = key;
                fillAudioInputs (records, ctx.edit, *rings.front(), numInputs);
            }
        }
        hint.setText (onSound ? "Recording starts when it's louder than the mark. Drag it." : String(), dontSendNotification);
        levelLabel.setText (onSound ? "Level, and how loud starts it" : "Level", dontSendNotification);
        repaint();
    }

    void tick (float level)
    {
        // Another program can't change these, but the mixer and a controller can.
        if (source != nullptr)
        {
            if (! volume.isMouseButtonDown())
                volume.setValue (theme::dbToFaderPos (source->volumeDb.load()), dontSendNotification);
            hear.setToggleState (! source->mute.load(), dontSendNotification);
        }
        const float now = jmax (level, shown * 0.86f);
        if (std::abs (now - shown) > 0.0005f)
        {
            shown = now;
            repaint (meterArea().expanded (4));
        }
    }

    void paint (Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        g.setColour (theme::panel);
        g.fillRoundedRectangle (r, 3.0f);
        auto top = getLocalBounds().removeFromTop (looplayout::header);
        {
            Graphics::ScopedSaveState keep (g);
            g.reduceClipRegion (top);
            g.setColour (source != nullptr ? source->colour : theme::header);
            g.fillRoundedRectangle (r, 3.0f);
        }
        g.setColour (source != nullptr ? theme::textOn (source->colour) : theme::text);
        g.setFont (theme::font (13.0f, true));
        g.drawText (source != nullptr ? source->name : String ("Input"), top.reduced (8, 0), Justification::centredLeft, true);

        const auto m = meterArea().toFloat();
        g.setColour (theme::border);
        g.fillRoundedRectangle (m, 2.0f);
        const float at = theme::dbToFaderPos (Decibels::gainToDecibels (shown, -100.0f));
        if (at > 0.0f)
        {
            const bool enough = ! onSound || Decibels::gainToDecibels (shown, -100.0f) >= mark;
            g.setColour (shown >= 0.999f ? theme::meterHigh : enough ? theme::meterLow : theme::textDim);
            g.fillRoundedRectangle (m.withWidth (m.getWidth() * jmin (1.0f, at)), 2.0f);
        }
        if (onSound)
        {
            g.setColour (theme::accent);
            g.fillRect (Rectangle<float> (2.0f, m.getHeight() + 6.0f).withCentre ({ m.getX() + m.getWidth() * theme::dbToFaderPos (mark), m.getCentreY() }));
        }
        g.setColour (source != nullptr && ctx.isSelected (source->id) ? theme::accent : theme::border);
        g.drawRoundedRectangle (r.reduced (0.5f), 3.0f, 1.0f);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        r.removeFromTop (looplayout::header + 6);
        r.reduce (8, 0);
        recordLabel.setBounds (r.removeFromTop (16));
        records.setBounds (r.removeFromTop (22));
        r.removeFromTop (8);
        levelLabel.setBounds (r.removeFromTop (16));
        meterTop = r.removeFromTop (14).getY() + 2;
        r.removeFromTop (6);
        if (source != nullptr)
        {
            inputLabel.setBounds (r.removeFromTop (16));
            input.setBounds (r.removeFromTop (22));
            r.removeFromTop (8);
            auto row = r.removeFromTop (22);
            hear.setBounds (row.removeFromLeft (48));
            row.removeFromLeft (8);
            volume.setBounds (row);
            r.removeFromTop (6);
        }
        hint.setBounds (r.removeFromTop (jmin (48, r.getHeight())));
    }

    void mouseDown (const MouseEvent& e) override
    {
        dragging = onSound && meterArea().expanded (4, 6).contains (e.getPosition());
        if (dragging)
        {
            ctx.edit.commitUndoStep();
            mouseDrag (e);
        }
        else if (source != nullptr && e.mods.isPopupMenu())
            showTrackMenu (ctx, *this, source, getLocalBounds().removeFromTop (looplayout::header));
        else if (source != nullptr)
            ctx.selectTrack (source->id);
    }
    void mouseDrag (const MouseEvent& e) override
    {
        if (! dragging)
            return;
        const auto m = meterArea();
        mark = jlimit (-60.0f, 0.0f, std::round (theme::faderPosToDb (jlimit (0.0f, 1.0f, (float) (e.x - m.getX()) / (float) m.getWidth()))));
        for (auto& t : ctx.edit.rings())
            t->loopSetup.sensitivityDb = mark;
        view.say ("Recording starts when the input is louder than " + String (roundToInt (mark)) + " dB.");
        repaint();
    }
    void mouseUp (const MouseEvent&) override
    {
        if (! dragging)
            return;
        dragging = false;
        ctx.edit.labelNextStep ("Set how loud starts a loop's recording", false);
        ctx.edit.changed();
        ctx.edit.commitUndoStep();
    }

private:
    Rectangle<int> meterArea() const   { return { 8, meterTop, getWidth() - 16, 9 }; }

    LoopView& view;
    AppContext& ctx;
    std::shared_ptr<Track> source;
    Label inputLabel, levelLabel, recordLabel, hint;
    ComboBox input, records;
    TextButton hear;
    Slider volume;
    String inputKey, recordsKey;
    float shown = 0.0f, mark = -30.0f;
    int meterTop = 0;
    bool onSound = false, dragging = false;
};

//==============================================================================
/** Every loop along 16 bars of time, a block for each time round, and when they all start together again. */
class LoopView::Strip : public Component
{
public:
    explicit Strip (LoopView& v) : ctx (v.ctx) { setInterceptsMouseClicks (false, false); }

    struct Row { std::shared_ptr<Track> track; Engine::LoopStatus status; };
    void show (std::vector<Row> r)
    {
        rows = std::move (r);
        now = ctx.engine.getPlayheadBeats();
        // When each came in: nothing is drawn before that.
        for (auto& row : rows)
        {
            const double began = now - row.status.beats;
            if (! isGoing (row.status.state))
                since.erase (row.track->id);
            else if (auto it = since.find (row.track->id); it == since.end() || began < it->second - 0.01)   // (or the song went back)
                since[row.track->id] = began;
        }
        const bool moving = ctx.engine.isPlaying();
        if (moving || wasMoving)
            repaint();
        wasMoving = moving;
    }

    void paint (Graphics& g) override
    {
        const auto r = getLocalBounds();
        g.setColour (theme::panel);
        g.fillRoundedRectangle (r.toFloat(), 3.0f);
        const int names = looplayout::inputWidth;
        const double bar = jmax (0.25, ctx.edit.beatsPerBar()), span = 16.0 * bar;
        const bool playing = ctx.engine.isPlaying();
        const double from = playing ? std::floor (jmax (0.0, now) / span) * span : 0.0;
        const auto lanes = r.withTrimmedLeft (names).withTrimmedRight (8).toFloat();
        auto x = [&] (double beat) { return lanes.getX() + (float) ((beat - from) / span) * lanes.getWidth(); };
        g.setFont (theme::font (11.0f));
        for (int i = 0; i <= 16; ++i)
        {
            g.setColour (theme::gridBar);
            g.fillRect (x (from + i * bar), 4.0f, 1.0f, lanes.getHeight() - 8.0f);
            if (i < 16 && i % 2 == 0)
            {
                g.setColour (theme::textDim);
                g.drawText (String (roundToInt (from / bar) + i + 1), Rectangle<float> (x (from + i * bar) + 4.0f, 2.0f, 40.0f, 14.0f), Justification::centredLeft, false);
            }
        }

        std::vector<loopview::Going> going;
        for (size_t i = 0; i < rows.size(); ++i)
        {
            const auto& [t, st] = rows[i];
            const float y = (float) (looplayout::stripHeader + (int) i * looplayout::stripRow);
            const auto* c = st.row >= 0 && st.row < (int) ctx.edit.scenes.size() ? ctx.edit.slotClip (*t, st.row) : nullptr;
            const bool isLoop = c != nullptr && c->isLoop();
            if (isLoop && isGoing (st.state) && st.length > 0.0 && playing)
            {
                if (! c->loop.isFree())
                    going.push_back ({ st.length, st.beats });
                g.setColour (t->colour);
                const double began = now - st.beats;
                const auto came = since.find (t->id);
                const double first = came != since.end() ? came->second - 0.01 : from;
                if (x (from + st.length) - x (from) < 5.0f)   // too short to tell one from the next
                {
                    g.setOpacity (0.5f);
                    const float left = jmax (x (first), lanes.getX());
                    g.fillRect (Rectangle<float> (left, y + 5.0f, jmax (0.0f, lanes.getRight() - left), 5.0f));
                }
                else
                    for (double k = std::ceil ((from - began) / st.length) - 1.0; began + k * st.length < from + span; ++k)
                    {
                        const double a = began + k * st.length;
                        if (a < first)
                            continue;
                        const float left = jmax (x (a), lanes.getX()), right = jmin (x (a + st.length), lanes.getRight());
                        if (right - left < 1.0f)
                            continue;
                        g.setOpacity (k == 0.0 ? 0.95f : std::fmod (std::abs (k), 2.0) == 1.0 ? 0.36f : 0.5f);
                        g.fillRect (Rectangle<float> (left + 1.0f, y + 1.0f, jmax (1.0f, right - left - 2.0f), (float) looplayout::stripRow - 3.0f));
                    }
            }
            g.setColour (isLoop ? theme::text : theme::textDim.withAlpha (0.7f));
            auto label = Rectangle<float> (10.0f, y, (float) names - 16.0f, (float) looplayout::stripRow);
            if (isLoop && st.length > 0.0)
            {
                const auto text = c->loop.isFree() ? "free" : String (st.length, std::abs (st.length - std::round (st.length)) < 0.01 ? 0 : 1) + " beats";
                g.drawText (text, label.removeFromRight (62.0f), Justification::centredRight, false);
            }
            g.drawText (t->name, label, Justification::centredLeft, true);
        }

        const auto meet = loopview::togetherIn (going);
        if (meet && now + *meet < from + span)
        {
            g.setColour (theme::text);
            g.fillRect (x (now + *meet) - 1.0f, 16.0f, 2.0f, lanes.getHeight() - 20.0f);
        }
        if (playing)
        {
            g.setColour (theme::accent);
            g.fillRect (x (jmax (0.0, now)), 4.0f, 2.0f, lanes.getHeight() - 8.0f);
        }
        if (meet)
        {
            const int bars = jmax (1, (int) std::ceil (*meet / bar - 0.01));
            g.setFont (theme::font (11.0f, true));
            const String s = "All together again in " + barsText (bars);
            const auto box = Rectangle<float> (lanes.getRight() - 210.0f, 2.0f, 210.0f, 15.0f);
            g.setColour (theme::panel);
            g.fillRect (box);
            g.setColour (theme::text);
            g.drawText (s, box, Justification::centredRight, false);
        }
    }

private:
    AppContext& ctx;
    std::vector<Row> rows;
    std::map<int, double> since;
    double now = 0.0;
    bool wasMoving = false;
};

//==============================================================================
/** With no rings yet: what this is, and one button that makes it ready. */
class LoopView::SetUpCard : public Component
{
public:
    explicit SetUpCard (LoopView& v) : ctx (v.ctx)
    {
        title.setText ("Loop what you play", dontSendNotification);
        title.setFont (theme::font (17.0f, true));
        title.setJustificationType (Justification::centred);
        text.setText ("Tap a ring to record, tap to close the loop, tap again to add a layer. Every ring can have its own length.\n"
                      "What will you play?", dontSendNotification);
        text.setFont (theme::font (13.0f));
        text.setColour (Label::textColourId, theme::textDim);
        text.setJustificationType (Justification::centred);
        text.setMinimumHorizontalScale (1.0f);
        what.setWantsKeyboardFocus (false);
        what.onChange = [this] { chosen = true; };
        go.setButtonText ("Set Up " + String (loopview::kUsualRings) + " Rings");
        go.setColour (TextButton::buttonColourId, theme::accent);
        go.setColour (TextButton::textColourOffId, theme::textDark);
        go.setWantsKeyboardFocus (false);
        go.onClick = [this, &v]
        {
            const int id = what.getSelectedId();
            v.setUp (id >= tracks ? id - tracks : -1, id >= pairs && id < tracks ? id - pairs : jmax (0, id - monos), id >= pairs && id < tracks);
        };
        for (auto* c : std::initializer_list<Component*> { &title, &text, &what, &go })
            addAndMakeVisible (c);
    }

    void update()
    {
        const auto names = ctx.engine.getInputChannelNames();
        String key = names.joinIntoString ("|");
        if (! chosen)
            key << "|" << ctx.selection.trackId;
        for (auto& t : ctx.edit.tracks)
            if (t->holdsClips())
                key << "|" << t->id << t->name;
        if (key == shown)
            return;
        shown = key;
        const int was = chosen ? what.getSelectedId() : 0;
        what.clear (dontSendNotification);
        what.addSectionHeading ("An input of your interface");
        for (int i = 0; i < jmax (1, names.size()); ++i)
            what.addItem ("In " + String (i + 1) + (isPositiveAndBelow (i, names.size()) && names[i].isNotEmpty() && names[i] != String (i + 1) ? "  " + names[i] : String()), monos + i);
        for (int i = 0; i + 1 < names.size(); i += 2)
            what.addItem ("In " + String (i + 1) + "/" + String (i + 2) + "  (stereo)", pairs + i);
        bool any = false;
        for (auto& t : ctx.edit.tracks)
            if (t->holdsClips())
            {
                if (! any)
                    what.addSectionHeading ("A track (an instrument, say)");
                any = true;
                what.addItem (t->name, tracks + t->id);
            }
        // The instrument that's selected is the likely one.
        const auto sel = ctx.edit.findTrack (ctx.selection.trackId);
        what.setSelectedId (was != 0 && what.indexOfItemId (was) >= 0 ? was : sel != nullptr && sel->isMidi() && ! sel->isBus() ? tracks + sel->id : (int) monos,
                            dontSendNotification);
    }

    void resized() override
    {
        auto r = getLocalBounds().withSizeKeepingCentre (jmin (440, getWidth() - 20), jmin (176, getHeight()));
        title.setBounds (r.removeFromTop (30));
        text.setBounds (r.removeFromTop (62));
        r.removeFromTop (6);
        what.setBounds (r.removeFromTop (24).withSizeKeepingCentre (jmin (260, r.getWidth()), 24));
        r.removeFromTop (12);
        go.setBounds (r.removeFromTop (28).withSizeKeepingCentre (150, 28));
    }

private:
    enum { monos = 1, pairs = 1000, tracks = 10000 };
    AppContext& ctx;
    Label title, text;
    ComboBox what;
    TextButton go;
    String shown;
    bool chosen = false;
};

//==============================================================================
/** The song's scenes, in the toolbar: click one to go to it. The ones that don't fit are behind the last button. */
class LoopView::SceneBar : public Component, public SettableTooltipClient
{
public:
    explicit SceneBar (LoopView& v) : view (v), ctx (v.ctx) {}

    void update()
    {
        rows.clear();
        for (int i = 0; i < (int) ctx.edit.scenes.size(); ++i)
            if (std::any_of (ctx.edit.tracks.begin(), ctx.edit.tracks.end(), [&] (auto& t) { return ctx.edit.slotClip (*t, i) != nullptr; }))
                rows.push_back (i);
        repaint();
    }

    /** The scene every ring that's going plays, or -1. */
    void tick()
    {
        int now = -1;
        for (auto& ref : ctx.engine.playingClips())
        {
            if (now >= 0 && ref.row != now) { now = -1; break; }
            now = ref.row;
        }
        if (now != playing)
        {
            playing = now;
            repaint();
        }
    }

    void paint (Graphics& g) override
    {
        g.setFont (theme::font (12.0f));
        const auto chips = layout();
        for (auto& [r, row] : chips)
        {
            const bool on = row >= 0 && row == playing;
            g.setColour (on ? theme::accent : row >= 0 && row == over ? theme::control.brighter (0.15f) : theme::control);
            g.fillRoundedRectangle (r.toFloat(), 3.0f);
            g.setColour (on ? theme::textDark : theme::text);
            g.drawText (row >= 0 ? ctx.edit.sceneName (row) : String ("..."), r.reduced (row >= 0 ? 6 : 0, 0), Justification::centred, true);
        }
    }

    void mouseMove (const MouseEvent& e) override   { setOver (rowAt (e.getPosition())); }
    void mouseExit (const MouseEvent&) override     { setOver (-2); }
    void mouseDown (const MouseEvent& e) override
    {
        const int row = rowAt (e.getPosition());
        if (row == -1)
            showAll();
        else if (row >= 0 && e.mods.isPopupMenu())
            showMenu (row);
        else if (row >= 0)
            launch (row);
    }

private:
    /** Each chip and its scene; -1 is the button with the rest behind it. */
    std::vector<std::pair<Rectangle<int>, int>> layout() const
    {
        std::vector<std::pair<Rectangle<int>, int>> out;
        constexpr int more = 24, space = 4;
        int x = 0;
        for (size_t i = 0; i < rows.size(); ++i)
        {
            const int w = jlimit (44, 110, roundToInt (GlyphArrangement::getStringWidth (theme::font (12.0f), ctx.edit.sceneName (rows[i]))) + 16);
            if (x + w > getWidth() - (i + 1 < rows.size() ? more + space : 0))
            {
                if (getWidth() - x >= more)
                    out.push_back ({ { x, 0, more, getHeight() }, -1 });
                break;
            }
            out.push_back ({ { x, 0, w, getHeight() }, rows[i] });
            x += w + space;
        }
        return out;
    }
    int rowAt (Point<int> p) const
    {
        for (auto& [r, row] : layout())
            if (r.contains (p))
                return row;
        return -2;
    }
    void setOver (int row)
    {
        if (row == over)
            return;
        over = row;
        setTooltip (row >= 0 ? "Play " + ctx.edit.sceneName (row) + " from the next start point. Right-click to rename, replace or remove it."
                             : row == -1 ? String ("The rest of the scenes") : String());
        repaint();
    }
    void launch (int row)
    {
        view.prepare();
        ctx.engine.launchScene (row);
        view.say (ctx.edit.sceneName (row) + (ctx.engine.isPlaying() ? " comes in on the next start point." : " plays."));
    }
    void showAll()
    {
        PopupMenu m;
        for (int row : rows)
            m.addItem (row + 1, ctx.edit.sceneName (row), true, row == playing);
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (this), [safe = SafePointer<SceneBar> (this)] (int r)
        {
            if (safe != nullptr && r > 0 && r <= (int) safe->ctx.edit.scenes.size())
                safe->launch (r - 1);
        });
    }
    void showMenu (int row)
    {
        PopupMenu m;
        const auto going = ctx.engine.playingClips();
        m.addSectionHeader (ctx.edit.sceneName (row));
        m.addItem (1, "Play");
        m.addItem (2, "Rename...");
        m.addItem (3, "Replace with What's Playing", ! going.empty() && ! ctx.engine.isLoopGoingIn()
                                                         && std::none_of (going.begin(), going.end(), [row] (auto& r) { return r.row == row; }));
        m.addSeparator();
        m.addItem (4, "Remove Scene");
        m.showMenuAsync (PopupMenu::Options(), [safe = SafePointer<SceneBar> (this), uid = ctx.edit.scenes[(size_t) row].uid] (int r)
        {
            if (safe == nullptr || r == 0)
                return;
            auto& edit = safe->ctx.edit;
            const int at = edit.sceneIndex (uid);
            if (at < 0)
                return;
            const auto name = edit.sceneName (at);
            if (r == 1)
                safe->launch (at);
            else if (r == 2)
                askForText ("Rename scene", {}, edit.scenes[(size_t) at].name, [context = &safe->ctx, uid] (const String& s)
                {
                    if (const int i = context->edit.sceneIndex (uid); i >= 0)
                    {
                        context->edit.scenes[(size_t) i].name = s.trim();
                        context->edit.changed();
                    }
                }, true);
            else if (r == 3)
            {
                bool done = false;
                safe->view.step ("Replaced " + name + " with what's playing", [&] { done = edit.keepOverScene (at, safe->ctx.engine.playingClips()); });
                safe->view.say (done ? name + " is what's playing now. Undo brings back what it was." : String ("Nothing's playing."));
            }
            else
            {
                safe->view.step ("Removed " + name, [&] { edit.removeScene (at); });
                safe->view.say ("Removed " + name + ". Undo brings it back.");
            }
        });
    }

    LoopView& view;
    AppContext& ctx;
    std::vector<int> rows;      // scenes with something in them
    int playing = -1, over = -2;
};

//==============================================================================
LoopView::LoopView (AppContext& c) : ctx (c)
{
    auto label = [this] (Label& l, const String& t)
    {
        l.setText (t, dontSendNotification);
        l.setFont (theme::font (12.5f));
        l.setColour (Label::textColourId, theme::textDim);
        l.setJustificationType (Justification::centredRight);
        addAndMakeVisible (l);
    };
    label (startLabel, "Loops start on");
    label (beginsLabel, "Recording starts");
    label (afterLabel, "After recording");
    label (note, {});
    note.setJustificationType (Justification::centredLeft);

    for (auto q : { LaunchQuantize::quarter, LaunchQuantize::bar, LaunchQuantize::bars2, LaunchQuantize::bars4, LaunchQuantize::none })
        startBox.addItem (q == LaunchQuantize::quarter ? "1 beat" : q == LaunchQuantize::none ? "None" : session::quantizeName (q), 10 + (int) q);
    startBox.setTooltip ("Where loops start, and where a recording begins after you tap");
    startBox.onChange = [this]
    {
        const auto q = (LaunchQuantize) (startBox.getSelectedId() - 10);
        step ("Loops start on " + startBox.getText(), [this, q] { ctx.edit.loopsStartOn = q; });
    };
    beginsBox.addItem ("When I tap", 1);
    beginsBox.addItem ("When I play", 2);
    beginsBox.setTooltip ("When I play: tap a ring, and it waits until it hears you");
    beginsBox.onChange = [this]
    {
        const bool on = beginsBox.getSelectedId() == 2;
        changeAll (on ? "Recording starts when you play" : "Recording starts when you tap", [on] (Track& t) { t.loopSetup.onSound = on; });
    };
    afterBox.addItem ("Play", 1);
    afterBox.addItem ("Add a layer", 2);
    afterBox.setTooltip ("What a loop does when it closes: play, or go straight on adding a layer");
    afterBox.onChange = [this]
    {
        const bool on = afterBox.getSelectedId() == 2;
        step (on ? "After recording, add a layer" : "After recording, play", [this, on] { ctx.edit.loopsThenAdd = on; });
    };
    for (auto* b : { &startBox, &beginsBox, &afterBox })
    {
        b->setWantsKeyboardFocus (false);
        addAndMakeVisible (b);
    }
    addButton.setWantsKeyboardFocus (false);
    addButton.setTooltip ("Add a ring (up to " + String (loopview::kMaxRings) + ")");
    addButton.onClick = [this] { addRing(); };
    addAndMakeVisible (addButton);

    keepButton.setWantsKeyboardFocus (false);
    keepButton.setTooltip ("Keep what's playing as a scene: a row of the Launch view. Carry on, change things, and keep another.");
    keepButton.onClick = [this]
    {
        prepare();
        ctx.engine.keepScene();
    };
    addAndMakeVisible (keepButton);
    styleToggle (printButton, "Print", theme::record, "Record every ring as you hear it, effects included, onto tracks in the arrangement  (R)");
    printButton.onClick = [this]
    {
        prepare();
        ctx.engine.toggleRecord();
    };
    addAndMakeVisible (printButton);
    sceneBar = std::make_unique<SceneBar> (*this);
    addAndMakeVisible (*sceneBar);

    holder.setInterceptsMouseClicks (false, true);
    addAndMakeVisible (holder);
    input = std::make_unique<InputColumn> (*this);
    addAndMakeVisible (*input);
    strip = std::make_unique<Strip> (*this);
    addAndMakeVisible (*strip);
    setUpCard = std::make_unique<SetUpCard> (*this);
    addAndMakeVisible (*setUpCard);
    for (auto* b : { &hbar, &vbar })
    {
        b->setAutoHide (false);
        b->addListener (this);
        addChildComponent (b);
    }
}

LoopView::~LoopView() = default;

double LoopView::getRate() const
{
    if (auto* d = ctx.engine.deviceManager.getCurrentAudioDevice())
        return d->getCurrentSampleRate();
    return ctx.edit.sampleRate;
}

void LoopView::refresh()
{
    const auto rings = ctx.edit.rings();
    String key;
    for (auto& t : rings)
        key << String::toHexString ((pointer_sized_int) t.get()) << ",";
    if (key != shownRings)
    {
        shownRings = key;
        // The cards that stay keep what they're drawing (a recording, while another ring is added).
        int same = 0;
        while (same < cards.size() && same < (int) rings.size() && cards[same]->track == rings[(size_t) same])
            ++same;
        if (same < cards.size())
        {
            letGo();   // the ones being held may be about to go
            cards.removeRange (same, cards.size() - same);
        }
        for (int i = same; i < (int) rings.size(); ++i)
        {
            cards.add (new RingCard (*this, rings[(size_t) i], i + 1));
            holder.addAndMakeVisible (cards.getLast());
        }
    }
    for (auto* c : cards)
        c->update();
    const bool any = ! rings.empty();
    for (auto* c : std::initializer_list<Component*> { &startLabel, &startBox, &beginsLabel, &beginsBox, &afterLabel, &afterBox, &addButton, &holder, input.get(), strip.get(),
                                                           &keepButton, &printButton, sceneBar.get() })
        c->setVisible (any);
    setUpCard->setVisible (! any);
    addButton.setEnabled ((int) rings.size() < loopview::kMaxRings);
    startBox.setSelectedId (10 + (int) ctx.edit.loopsStartOn, dontSendNotification);
    afterBox.setSelectedId (ctx.edit.loopsThenAdd ? 2 : 1, dontSendNotification);
    if (any)
        beginsBox.setSelectedId (rings.front()->loopSetup.onSound ? 2 : 1, dontSendNotification);
    note.setText (any && ctx.edit.hasTempoLane() ? "The tempo changes in this song, so only Free loops can be recorded." : "", dontSendNotification);
    sceneBar->update();
    input->update();
    setUpCard->update();
    std::vector<Strip::Row> rows;
    for (auto* c : cards)
        rows.push_back ({ c->track, ctx.engine.getLoopStatus (c->track->id) });
    strip->show (std::move (rows));
    strip->repaint();
    resized();
}

void LoopView::tick()
{
    numberKeysChanged();
    float level = 0.0f;
    std::vector<Strip::Row> rows;
    const auto folding = ctx.engine.getFoldStatus();
    for (auto* c : cards)
    {
        const auto st = ctx.engine.getLoopStatus (c->track->id, true);
        level = jmax (level, st.level);
        c->tick (st);
        c->setFolding (folding);
        rows.push_back ({ c->track, st });
    }
    if (input->isVisible())
        input->tick (level);
    if (strip->isVisible())
        strip->show (std::move (rows));
    if (setUpCard->isVisible())
        setUpCard->update();   // an interface plugged in meanwhile
    sceneBar->tick();
    printButton.setToggleState (ctx.engine.isPrinting(), dontSendNotification);
}

//==============================================================================
//==============================================================================
int LoopView::ringAt (Point<int> p) const
{
    if (holder.isVisible() && holder.getBounds().contains (p))
        for (int i = 0; i < cards.size(); ++i)
            if (cards[i]->getBounds().contains (p - holder.getPosition()))
                return i;
    return -1;
}

void LoopView::dropOver (int ring)
{
    dropRing = ring;
    for (int i = 0; i < cards.size(); ++i)
        cards[i]->setDropping (i == ring);
}

bool LoopView::isInterestedInDragSource (const SourceDetails& d)
{
    return ctx.clipDrag != nullptr && d.description.toString() == ClipDrag::description;
}

void LoopView::itemDropped (const SourceDetails& d)
{
    const int ring = ringAt (d.localPosition);
    dropOver (-1);
    const auto drag = ctx.clipDrag;
    ctx.clipDrag = nullptr;
    if (drag == nullptr || drag->items.empty())
        return;
    if (ring < 0)
    {
        say (cards.isEmpty() ? "Set up the rings first, then drop it on one." : "Drop it on a ring.");
        return;
    }
    // Several go on the rings from there on.
    std::vector<int> ids;
    for (int i = ring; i < cards.size(); ++i)
        ids.push_back (cards[i]->track->id);
    if (drag->copies && drag->slots.count ({ ids.front(), drag->topRow }) > 0)
        return;   // put back where it was
    for (size_t i = 0; i < drag->items.size() && i < ids.size(); ++i)
        if (! putOnRing (ctx, ids[i], drag->items[i].clip, ! drag->fromSession))
            return;
    if (drag->items.size() > ids.size())
        say ("There were only rings for " + String ((int) ids.size()) + " of them.");
}

bool LoopView::isInterestedInFileDrag (const StringArray& files)
{
    return std::any_of (files.begin(), files.end(), [] (const String& f) { return devices::sampler::isAudioFile (File (f)); });
}

void LoopView::filesDropped (const StringArray& files, int x, int y)
{
    const int ring = ringAt ({ x, y });
    dropOver (-1);
    if (ring < 0)
    {
        say (cards.isEmpty() ? "Set up the rings first, then drop the file on one." : "Drop the file on a ring.");
        return;
    }
    Array<File> audio;
    std::vector<int> ids;
    for (auto& f : files)
        if (devices::sampler::isAudioFile (File (f)) && ring + audio.size() < cards.size())
        {
            ids.push_back (cards[ring + audio.size()]->track->id);
            audio.add (File (f));
        }
    copyAudioIntoProject (ctx, audio, [safe = SafePointer<LoopView> (this), audio, ids] (std::vector<File> imported, StringArray errors, bool cancelled)
    {
        if (safe == nullptr)
            return;
        auto& context = safe->ctx;
        if (cancelled)
        {
            for (auto& f : imported)
                f.deleteFile();
            safe->say ("Import cancelled. Nothing was added.");
            return;
        }
        for (int i = 0; i < audio.size(); ++i)
        {
            const auto file = i < (int) imported.size() ? imported[(size_t) i] : File();
            auto src = file.existsAsFile() ? context.pool.get (file) : nullptr;
            if (src == nullptr)
            {
                safe->say (errors[i].isNotEmpty() ? errors[i] : "Couldn't import " + audio[i].getFileName());
                return;
            }
            Clip c;
            c.kind = ClipKind::audio;
            c.name = audio[i].getFileNameWithoutExtension();
            c.file = file;
            c.length = (double) src->lengthInSamples / context.edit.slotSamplesPerBeat (c, src->sampleRate);
            if (! putOnRing (context, ids[(size_t) i], c, false))
                return;
        }
    });
}

//==============================================================================
void LoopView::prepare()
{
    if (ctx.edit.scenes.empty())
    {
        ctx.edit.ensureScenes();
        ctx.edit.needsRebuild = true;
    }
    if (ctx.edit.needsRebuild)   // a change made just now reaches the engine before the press does
    {
        ctx.edit.needsRebuild = false;
        ctx.edit.needsAutomationUpdate = false;
        ctx.engine.rebuild();
    }
}

void LoopView::press (int trackId)
{
    prepare();
    ctx.engine.loopPress (trackId);
}

void LoopView::release (int trackId)   { ctx.engine.loopRelease (trackId); }

bool LoopView::numberKeyPressed (const KeyPress& k)
{
    const auto mods = k.getModifiers();
    if (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown() || mods.isShiftDown())
        return false;
    int number = 0;
    const int code = k.getKeyCode();
    static const int pad[] = { KeyPress::numberPad1, KeyPress::numberPad2, KeyPress::numberPad3, KeyPress::numberPad4,
                               KeyPress::numberPad5, KeyPress::numberPad6, KeyPress::numberPad7, KeyPress::numberPad8 };
    for (int i = 0; i < loopview::kMaxRings; ++i)
        if (code == '1' + i || code == pad[i])
            number = i + 1;
    if (number == 0 || number > cards.size())
        return false;
    for (auto& h : held)
        if (h.key.getKeyCode() == code)
            return true;   // the key repeating
    auto* card = cards[number - 1];
    held.push_back ({ k, card->track->id });
    card->face.setKeyDown (true);
    press (card->track->id);
    return true;
}

void LoopView::numberKeysChanged()
{
    for (size_t i = held.size(); i-- > 0;)
        if (! KeyPress::isKeyCurrentlyDown (held[i].key.getKeyCode()))
        {
            const int id = held[i].trackId;
            held.erase (held.begin() + (std::ptrdiff_t) i);
            release (id);
            for (auto* c : cards)
                if (c->track->id == id)
                    c->face.setKeyDown (false);
        }
}

void LoopView::letGo()
{
    for (auto& h : held)
        release (h.trackId);
    held.clear();
    for (auto* c : cards)
    {
        c->face.letGo();
        c->face.setKeyDown (false);
    }
}

//==============================================================================
void LoopView::step (const String& label, const std::function<void()>& change)
{
    ctx.edit.commitUndoStep();
    change();
    ctx.edit.labelNextStep (label, false);
    ctx.edit.changed();
    ctx.edit.commitUndoStep();
}

void LoopView::changeAll (const String& label, const std::function<void (Track&)>& change)
{
    step (label, [&] { for (auto& t : ctx.edit.rings()) change (*t); });
}

void LoopView::setUp (int sourceTrackId, int channel, bool stereo)
{
    std::shared_ptr<Track> source;
    step ("Set up the looper", [&] { source = ctx.edit.setUpLooper (loopview::kUsualRings, sourceTrackId, channel, stereo); });
    if (source != nullptr)
        ctx.selectTrack (source->id);   // its plug-ins show below: an amp for the guitar goes there
    say ("Ready. Tap a ring, or press 1 to " + String ((int) ctx.edit.rings().size()) + ", to record.");
}

void LoopView::addRing()
{
    std::shared_ptr<Track> t;
    step ("Added a ring", [&] { t = ctx.edit.addRing(); });
    if (t != nullptr)
        ctx.selectTrack (t->id);
}

//==============================================================================
void LoopView::paint (Graphics& g)
{
    g.fillAll (theme::window);
    g.setColour (theme::border);
    g.fillRect (0, looplayout::toolbar - 1, getWidth(), 1);
}

void LoopView::resized()
{
    using namespace looplayout;
    auto r = getLocalBounds();
    auto bar = r.removeFromTop (toolbar).reduced (6, 5);
    addButton.setBounds (bar.removeFromRight (64));
    bar.removeFromRight (8);
    // On a narrow window the words in front of the menus go; what they say is in the menus' tips.
    const bool words = getWidth() >= 1180;
    for (auto [l, b, lw, bw] : { std::tuple<Label*, ComboBox*, int, int> { &startLabel, &startBox, 92, 76 }, { &beginsLabel, &beginsBox, 104, 100 }, { &afterLabel, &afterBox, 98, 100 } })
    {
        l->setBounds (words ? bar.removeFromLeft (lw) : Rectangle<int>());
        bar.removeFromLeft (4);
        b->setBounds (bar.removeFromLeft (bw));
        bar.removeFromLeft (4);
    }
    printButton.setBounds (bar.removeFromRight (54));
    bar.removeFromRight (4);
    keepButton.setBounds (bar.removeFromRight (106));
    bar.removeFromRight (8);
    bar.removeFromLeft (6);
    if (note.getText().isNotEmpty())
        note.setBounds (bar.removeFromLeft (jmax (0, bar.getWidth() - 28)));
    else
        note.setBounds ({});
    sceneBar->setBounds (bar);
    setUpCard->setBounds (r);

    const auto p = plan (getWidth(), getHeight(), cards.size());
    r.reduce (margin, margin);
    if (strip->isVisible() && p.strip)
    {
        strip->setBounds (r.removeFromBottom (stripHeight (cards.size())));
        r.removeFromBottom (gap);
    }
    else
        strip->setBounds ({});
    hbar.setVisible (p.scrollsSideways && ! cards.isEmpty());
    if (hbar.isVisible())
        hbar.setBounds (r.removeFromBottom (scrollBar).withTrimmedLeft (inputWidth + gap));
    vbar.setVisible (p.scrollsDown && ! cards.isEmpty());
    if (vbar.isVisible())
        vbar.setBounds (r.removeFromRight (scrollBar));
    const int height = jmin (p.cardHeight, r.getHeight());
    input->setBounds (r.removeFromLeft (inputWidth).withHeight (jmax (height, jmin (r.getHeight(), 236))));
    r.removeFromLeft (gap);
    holder.setBounds (r.withHeight (jmax (1, height)));
    hbar.setRangeLimits (0.0, jmax (1, p.contentWidth), dontSendNotification);
    hbar.setCurrentRange (hbar.getCurrentRangeStart(), jmax (1, holder.getWidth()), dontSendNotification);
    vbar.setRangeLimits (0.0, jmax (1, p.cardHeight), dontSendNotification);
    vbar.setCurrentRange (vbar.getCurrentRangeStart(), jmax (1, holder.getHeight()), dontSendNotification);
    const int x = p.scrollsSideways ? roundToInt (hbar.getCurrentRangeStart()) : 0, y = p.scrollsDown ? roundToInt (vbar.getCurrentRangeStart()) : 0;
    for (int i = 0; i < cards.size(); ++i)
    {
        cards[i]->setBounds (i * (p.cardWidth + gap) - x, -y, p.cardWidth, p.cardHeight);
        cards[i]->setPlan (p);
    }
}

void LoopView::scrollBarMoved (ScrollBar*, double)   { resized(); }

void LoopView::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    const bool sideways = std::abs (w.deltaX) > std::abs (w.deltaY) || e.mods.isShiftDown();
    if (hbar.isVisible() && (sideways || ! vbar.isVisible()))
        hbar.setCurrentRangeStart (hbar.getCurrentRangeStart() - (std::abs (w.deltaX) > std::abs (w.deltaY) ? w.deltaX : w.deltaY) * 400.0, sendNotificationSync);
    else if (vbar.isVisible())
        vbar.setCurrentRangeStart (vbar.getCurrentRangeStart() - w.deltaY * 300.0, sendNotificationSync);
}
} // namespace lathe
