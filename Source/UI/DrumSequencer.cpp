#include "DrumSequencer.h"
#include "../Model/NoteEdit.h"
#include "../Devices/Sampler.h"

namespace lathe
{
namespace
{
    namespace smp = devices::sampler;

    // The step menu's ids.
    enum StepId { quarter = 1, eighth, sixteenth, thirtySecond, eighthTriplet, sixteenthTriplet };
    double stepFor (int id)
    {
        switch (id)
        {
            case quarter:          return 1.0;
            case eighth:           return 0.5;
            case thirtySecond:     return 0.125;
            case eighthTriplet:    return 1.0 / 3.0;
            case sixteenthTriplet: return 1.0 / 6.0;
            default:               return 0.25;
        }
    }

    constexpr float kNewVelocity = 100.0f / 127.0f;   // a new hit: "x" in the notation
    String plural (int n, const String& thing)   { return String (n) + " " + thing + (n == 1 ? "" : "s"); }
}

DrumSequencer::DrumSequencer (AppContext& c) : ctx (c)
{
    setWantsKeyboardFocus (true);

    title.setFont (theme::font (12.5f, true));
    addAndMakeVisible (title);
    info.setFont (theme::font (11.5f));
    info.setColour (Label::textColourId, theme::textDim);
    addAndMakeVisible (info);

    viewBox.addItem ("Piano Roll", (int) NoteView::pianoRoll);
    viewBox.addItem ("Drum Sequencer", (int) NoteView::drums);
    viewBox.setSelectedId ((int) NoteView::drums, dontSendNotification);
    viewBox.setTooltip ("Edit this track's clips in the piano roll or the Drum Sequencer (remembered for the track)");
    viewBox.onChange = [this]
    {
        if (viewBox.getSelectedId() == (int) NoteView::pianoRoll && onViewChange)
        {
            viewBox.setSelectedId ((int) NoteView::drums, dontSendNotification);
            onViewChange (NoteView::pianoRoll);
        }
    };
    viewBox.setWantsKeyboardFocus (false);
    addAndMakeVisible (viewBox);

    stepBox.addItem ("1/4", quarter);
    stepBox.addItem ("1/8", eighth);
    stepBox.addItem ("1/16", sixteenth);
    stepBox.addItem ("1/32", thirtySecond);
    stepBox.addItem ("1/8 triplet", eighthTriplet);
    stepBox.addItem ("1/16 triplet", sixteenthTriplet);
    stepBox.setSelectedId (ctx.settings.getIntValue ("drumSequencerStep", sixteenth), dontSendNotification);
    if (stepBox.getSelectedId() == 0)
        stepBox.setSelectedId (sixteenth, dontSendNotification);
    stepBox.setTooltip ("How long a step is");
    stepBox.onChange = [this]
    {
        ctx.settings.setValue ("drumSequencerStep", stepBox.getSelectedId());
        layoutGrid();
        refresh();
    };
    stepBox.setWantsKeyboardFocus (false);
    addAndMakeVisible (stepBox);

    hearButton.setClickingTogglesState (true);
    hearButton.setColour (TextButton::buttonOnColourId, theme::accent);
    hearButton.setColour (TextButton::textColourOnId, theme::textDark);
    hearButton.setToggleState (ctx.settings.getBoolValue ("pianoRollHearNotes", true), dontSendNotification);
    hearButton.setTooltip ("Play a hit as you add it (clicking a row's name always plays it)");
    hearButton.onClick = [this] { ctx.settings.setValue ("pianoRollHearNotes", hearButton.getToggleState()); };
    closeButton.onClick = [this] { if (onClose) onClose(); };
    for (auto* b : { &hearButton, &closeButton })
    {
        b->setWantsKeyboardFocus (false);
        addAndMakeVisible (b);
    }

    hbar.addListener (this);
    vbar.addListener (this);
    hbar.setAutoHide (false);
    vbar.setAutoHide (false);
    addAndMakeVisible (hbar);
    addAndMakeVisible (vbar);
}

DrumSequencer::~DrumSequencer()
{
    stopAudition();
    hbar.removeListener (this);
    vbar.removeListener (this);
}

Clip* DrumSequencer::getClip()
{
    if (auto t = ctx.edit.findTrack (trackId))
        return t->findAnyClip (clipId);
    return nullptr;
}

std::shared_ptr<Track> DrumSequencer::getTrack() const   { return ctx.edit.findTrack (trackId); }

std::shared_ptr<PluginSlot> DrumSequencer::drumSamplerSlot() const
{
    if (auto t = getTrack())
        if (auto* slot = t->drumSamplerSlot())
            for (auto& p : t->plugins)
                if (p.get() == slot)
                    return p;
    return {};
}

devices::DrumSampler* DrumSequencer::drumSampler() const
{
    auto slot = drumSamplerSlot();
    return slot != nullptr ? dynamic_cast<devices::DrumSampler*> (slot->instance.get()) : nullptr;
}

double DrumSequencer::stepBeats() const   { return stepFor (stepBox.getSelectedId()); }

void DrumSequencer::setClip (int newTrackId, int newClipId)
{
    if (newTrackId != trackId)
    {
        releaseLanes();
        stopAudition();
        focusedLane = 0;
        scrollY = 0;
    }
    const bool changedClip = newTrackId != trackId || newClipId != clipId;
    trackId = newTrackId;
    clipId = newClipId;
    if (changedClip)
    {
        rangeFrom = rangeTo = 0.0;
        scrollX = 0;
        laneSignature = {};
    }
    rebuildLanes();
    layoutGrid();
    refresh();
}

void DrumSequencer::releaseLanes()
{
    // Every track's (the assistant can mute lanes on a track that isn't open here).
    bool any = false;
    for (auto& t : ctx.edit.tracks)
        if (! t->mutedPitches.empty() || ! t->soloPitches.empty())
        {
            t->mutedPitches.clear();
            t->soloPitches.clear();
            any = true;
        }
    if (any)
    {
        ctx.edit.needsRebuild = true;
        ctx.edit.sendChangeMessage();
    }
}

void DrumSequencer::rebuildLanes()
{
    auto* c = getClip();
    std::array<String, 16> names;
    auto* d = drumSampler();
    if (d != nullptr)
        for (int i = 0; i < smp::kNumPads; ++i)
        {
            if (auto s = d->sampleOn (i))
                names[(size_t) i] = s->name;
            else if (d->fileOn (i) != File())
                names[(size_t) i] = d->fileOn (i).getFileNameWithoutExtension() + " (missing)";
        }
    const int focusedPitch = isPositiveAndBelow (focusedLane, (int) lanes.size()) ? lanes[(size_t) focusedLane].pitch : -1;
    lanes = drumgrid::lanes (c != nullptr ? c->notes : std::vector<Note>(), d != nullptr ? &names : nullptr);
    focusedLane = 0;
    for (int i = 0; i < (int) lanes.size(); ++i)
        if (lanes[(size_t) i].pitch == focusedPitch)
            focusedLane = i;
}

void DrumSequencer::layoutGrid()
{
    // Rows fill the height when they fit; cells fill the width (the whole clip in view) unless
    // they'd get too narrow to click, then it scrolls.
    const auto rows = rowsArea();
    const int n = jmax (1, (int) lanes.size());
    rowH = jlimit (16, 30, rows.getHeight() / n);
    const int steps = jmax (1, numSteps());
    cellW = jlimit (12.0f, 44.0f, (float) gridArea().getWidth() / (float) steps);
}

void DrumSequencer::focusPitch (int pitch)
{
    for (int i = 0; i < (int) lanes.size(); ++i)
        if (lanes[(size_t) i].pitch == pitch)
        {
            focusedLane = i;
            const auto rows = rowsArea();
            if (rowY (i) < rows.getY() || rowY (i) + rowH > rows.getBottom())
                scrollY = jmax (0, i * rowH - rows.getHeight() / 2);
            refresh();
            return;
        }
}

void DrumSequencer::refresh()
{
    auto* c = getClip();
    auto t = getTrack();
    title.setText (c != nullptr && t != nullptr ? t->name + "  /  " + c->name : String ("No clip"), dontSendNotification);

    // The lanes follow the samples and the pitches in the clip (an undo, a new kit); the cells
    // fit again when there are other lanes or steps.
    rebuildLanes();
    String now;
    for (auto& l : lanes)
        now << l.pitch << l.sample << ";";
    now << numSteps() << ";" << getHeight() << ";" << getWidth();
    if (now != laneSignature)
    {
        laneSignature = now;
        layoutGrid();
    }

    const auto grid = gridArea();
    const float total = (float) numSteps() * cellW;
    scrollX = jlimit (0, jmax (0, roundToInt (total - (float) grid.getWidth())), scrollX);
    hbar.setRangeLimits (0.0, jmax ((double) total, (double) grid.getWidth()), dontSendNotification);
    hbar.setCurrentRange (scrollX, grid.getWidth(), dontSendNotification);
    const auto rows = rowsArea();
    const int height = (int) lanes.size() * rowH;
    scrollY = jlimit (0, jmax (0, height - rows.getHeight()), scrollY);
    vbar.setRangeLimits (0.0, jmax (height, rows.getHeight()), dontSendNotification);
    vbar.setCurrentRange (scrollY, rows.getHeight(), dontSendNotification);
    repaint();
}

void DrumSequencer::tick()
{
    auto* c = getClip();
    if (c == nullptr)
        return;
    const auto at = playBeatIn (ctx, trackId, *c);
    const float x = at.has_value() ? beatToX (*at) : -100.0f;
    if (std::abs (x - lastPlayheadX) >= 0.5f)
    {
        // The step under the playhead is lit too, so repaint its column as well as the line.
        const int w = roundToInt (cellW) + 6;
        repaint (roundToInt (lastPlayheadX) - w, toolbarHeight, 2 * w, getHeight());
        repaint (roundToInt (x) - w, toolbarHeight, 2 * w, getHeight());
        lastPlayheadX = x;
    }
}

void DrumSequencer::scrollBarMoved (ScrollBar* bar, double start)
{
    if (bar == &hbar) scrollX = jmax (0, (int) start);
    else              scrollY = jmax (0, (int) start);
    repaint();
}

//==============================================================================
Rectangle<int> DrumSequencer::rulerArea() const
{
    return getLocalBounds().withTrimmedTop (toolbarHeight).withHeight (rulerHeight).withTrimmedLeft (headerWidth).withTrimmedRight (10);
}

Rectangle<int> DrumSequencer::rowsArea() const
{
    return getLocalBounds().withTrimmedTop (toolbarHeight + rulerHeight).withTrimmedRight (10)
                           .withTrimmedBottom (10 + velocityHeight);
}

Rectangle<int> DrumSequencer::gridArea() const   { return rowsArea().withTrimmedLeft (headerWidth); }

Rectangle<int> DrumSequencer::velocityArea() const
{
    auto g = gridArea();
    return { g.getX(), g.getBottom(), g.getWidth(), velocityHeight };
}

int DrumSequencer::numSteps() const
{
    auto* c = const_cast<DrumSequencer*> (this)->getClip();
    return c != nullptr ? drumgrid::numSteps (c->length, stepBeats()) : 0;
}

float DrumSequencer::stepToX (int k) const       { return (float) gridArea().getX() + (float) k * cellW - (float) scrollX; }
float DrumSequencer::beatToX (double beat) const { return (float) gridArea().getX() + (float) (beat / stepBeats()) * cellW - (float) scrollX; }
int DrumSequencer::xToStep (float x) const       { return (int) std::floor ((x - (float) gridArea().getX() + (float) scrollX) / cellW); }
int DrumSequencer::rowY (int lane) const         { return rowsArea().getY() + lane * rowH - scrollY; }

int DrumSequencer::yToLane (int y) const
{
    const auto rows = rowsArea();
    if (y < rows.getY() || y >= rows.getBottom())
        return -1;
    const int i = (y - rows.getY() + scrollY) / rowH;
    return i < (int) lanes.size() ? i : -1;
}

Rectangle<int> DrumSequencer::muteBox (int lane) const
{
    const int h = jmin (16, rowH - 4);
    return { 6, rowY (lane) + (rowH - h) / 2, 18, h };
}

Rectangle<int> DrumSequencer::soloBox (int lane) const   { return muteBox (lane).translated (20, 0); }
Rectangle<int> DrumSequencer::diceBox (int lane) const   { return muteBox (lane).translated (40, 0); }

Rectangle<int> DrumSequencer::lengthBox (int lane) const
{
    const int h = jmin (16, rowH - 4);
    const int right = isPositiveAndBelow (lane, (int) lanes.size()) && lanes[(size_t) lane].pad >= 0 ? headerWidth - 46 : headerWidth - 6;
    return { right - 28, rowY (lane) + (rowH - h) / 2, 28, h };
}

int DrumSequencer::loopSteps (int pitch) const
{
    auto* c = const_cast<DrumSequencer*> (this)->getClip();
    if (c == nullptr)
        return 0;
    auto it = c->laneLoops.find (pitch);
    return it == c->laneLoops.end() ? 0 : jmax (1, roundToInt (it->second / stepBeats()));
}

Rectangle<int> DrumSequencer::laneTab (bool chance) const
{
    auto vel = velocityArea();
    return { chance ? 72 : 8, vel.getY() + 6, 62, 18 };
}

Rectangle<int> DrumSequencer::padBox (int lane) const
{
    if (! isPositiveAndBelow (lane, (int) lanes.size()) || lanes[(size_t) lane].pad < 0)
        return {};
    const int h = jmin (16, rowH - 4);
    return { headerWidth - 42, rowY (lane) + (rowH - h) / 2, 36, h };
}

float DrumSequencer::velocityAtY (int y) const
{
    auto vel = velocityArea();
    return jlimit (1.0f / 127.0f, 1.0f, (float) (vel.getBottom() - 3 - y) / (float) (vel.getHeight() - 8));
}

String DrumSequencer::positionName (int step) const
{
    auto* c = const_cast<DrumSequencer*> (this)->getClip();
    const double beat = (c != nullptr ? c->start : 0.0) + step * stepBeats();
    const double perBar = ctx.edit.beatsPerBar();
    const double barIndex = std::floor (beat / perBar + 1.0e-9);
    const double within = beat - barIndex * perBar;
    const double beatIndex = std::floor (within + 1.0e-9);
    const int sixteenth = (int) std::floor ((within - beatIndex) * 4.0 + 1.0e-6) + 1;
    return String ((int) barIndex + 1) + "." + String ((int) beatIndex + 1) + "." + String (sixteenth);
}

void DrumSequencer::showInfo (const String& s)
{
    if (info.getText() != s)
        info.setText (s, dontSendNotification);
}

//==============================================================================
void DrumSequencer::paint (Graphics& g)
{
    g.fillAll (theme::panel);
    g.setColour (theme::border);
    g.drawHorizontalLine (toolbarHeight - 1, 0.0f, (float) getWidth());

    auto* c = getClip();
    auto t = getTrack();
    const auto rows = rowsArea();
    const auto grid = gridArea();
    if (c == nullptr || t == nullptr)
    {
        g.setColour (theme::textDim);
        g.setFont (theme::font (13.0f));
        g.drawText ("Double-click a MIDI clip to edit its notes.", grid, Justification::centred);
        return;
    }

    const auto colour = t->colour;
    const double step = stepBeats();
    const int steps = numSteps();
    const double perBar = ctx.edit.beatsPerBar();
    const bool sampler = drumSampler() != nullptr;
    const float endX = beatToX (c->length);
    const auto playingAt = playBeatIn (ctx, trackId, *c);
    const bool playing = playingAt.has_value();
    const double playBeat = playingAt.value_or (0.0);
    const int playStep = playing && playBeat >= 0.0 && playBeat < c->length ? drumgrid::stepOf (playBeat, step) : -1;

    // ruler: bars and beats
    {
        auto ruler = rulerArea();
        g.setColour (theme::header);
        g.fillRect (ruler);
        g.setColour (theme::border);
        g.drawHorizontalLine (ruler.getBottom() - 1, (float) ruler.getX(), (float) ruler.getRight());
        g.setColour (theme::textDim);
        g.setFont (theme::font (11.0f));
        g.drawText (sampler ? "Drum Sampler pads" : "Drums", 8, ruler.getY(), headerWidth - 12, ruler.getHeight(),
                    Justification::centredLeft);

        Graphics::ScopedSaveState s (g);
        g.reduceClipRegion (ruler);
        g.setFont (theme::font (10.5f));
        const double from = c->start, to = c->start + c->length;
        for (long long b = (long long) std::floor (from / perBar); b * perBar < to + 1.0e-9; ++b)
        {
            const float x = beatToX (b * perBar - c->start);
            g.setColour (theme::textDim);
            g.drawVerticalLine (roundToInt (x), (float) ruler.getY() + 3.0f, (float) ruler.getBottom());
            g.drawText (String (b + 1), roundToInt (x) + 3, ruler.getY(), 40, ruler.getHeight(), Justification::centredLeft);
            for (int beat = 1; beat < (int) std::ceil (perBar); ++beat)
            {
                g.setColour (theme::gridBar);
                g.drawVerticalLine (roundToInt (beatToX (b * perBar + beat - c->start)), (float) ruler.getBottom() - 4.0f, (float) ruler.getBottom());
            }
        }
        g.setColour (Colours::black.withAlpha (0.35f));
        g.fillRect (Rectangle<float> (endX, (float) ruler.getY(), (float) ruler.getRight() - endX, (float) ruler.getHeight()));
    }

    // rows: the name on the left, the steps across
    {
        Graphics::ScopedSaveState s (g);
        g.reduceClipRegion (rows);
        for (int i = 0; i < (int) lanes.size(); ++i)
        {
            const int y = rowY (i);
            if (y > rows.getBottom() || y + rowH < rows.getY())
                continue;
            const auto& lane = lanes[(size_t) i];
            const bool muted = t->mutedPitches.count (lane.pitch) > 0;
            const bool soloed = t->soloPitches.count (lane.pitch) > 0;
            const bool silent = ! t->pitchPlays (lane.pitch);
            const bool dim = lane.empty || silent;
            auto header = Rectangle<int> (0, y, headerWidth, rowH);

            // the name
            g.setColour (i == focusedLane ? theme::headerSel : i == dropLane ? theme::controlHi : theme::header);
            g.fillRect (header.withTrimmedBottom (1));
            if (i == focusedLane || i == dropLane)
            {
                g.setColour (theme::accent);
                g.fillRect (header.withWidth (3).withTrimmedBottom (1));
            }
            auto drawToggle = [&] (Rectangle<int> r, const String& letter, bool on, Colour onColour)
            {
                g.setColour (on ? onColour : theme::control);
                g.fillRoundedRectangle (r.toFloat(), 3.0f);
                g.setColour (on ? theme::textDark : theme::textDim);
                g.setFont (theme::font (10.5f, true));
                g.drawText (letter, r, Justification::centred, false);
            };
            drawToggle (muteBox (i), "M", muted, theme::mute);
            drawToggle (soloBox (i), "S", soloed, theme::solo);
            {
                // the dice: five pips
                auto d = diceBox (i).toFloat();
                g.setColour (theme::control);
                g.fillRoundedRectangle (d, 3.0f);
                g.setColour (theme::text.withAlpha (0.85f));
                const float r = jmax (1.2f, d.getHeight() * 0.09f);
                const auto in = d.reduced (d.getWidth() * 0.27f, d.getHeight() * 0.27f);
                for (auto pip : { in.getTopLeft(), in.getTopRight(), in.getCentre(), in.getBottomLeft(), in.getBottomRight() })
                    g.fillEllipse (pip.x - r, pip.y - r, 2.0f * r, 2.0f * r);
            }

            auto text = header.withTrimmedLeft (nameLeft).withTrimmedRight ((lane.pad >= 0 ? 48 : 6) + 32);
            {
                // the row's length: its own (lit) or the clip's
                const int own = loopSteps (lane.pitch);
                auto lb = lengthBox (i).toFloat();
                g.setColour (own > 0 ? theme::solo.withAlpha (0.85f) : theme::control.withAlpha (0.45f));
                g.fillRoundedRectangle (lb, 3.0f);
                g.setColour (own > 0 ? theme::textDark : theme::textDim.withAlpha (0.6f));
                g.setFont (theme::font (10.5f, own > 0));
                g.drawText (String (own > 0 ? own : steps), lb, Justification::centred, false);
            }
            const String main = lane.pad >= 0 && lane.sample.isNotEmpty() ? lane.sample : lane.name;
            const String sub = lane.pad >= 0 ? (lane.sample.isNotEmpty() ? lane.name + "  " : String()) + smp::noteName (lane.pitch)
                             : lane.extra ? String (lane.pitch) : smp::noteName (lane.pitch);
            g.setFont (theme::font (jmin (12.5f, rowH - 6.0f), ! lane.empty));
            g.setColour (dim ? theme::textDim.withAlpha (lane.empty ? 0.7f : 0.9f) : theme::text);
            const int mainW = jmin (text.getWidth(), GlyphArrangement::getStringWidthInt (g.getCurrentFont(), main) + 4);
            g.drawText (main, text.withWidth (mainW), Justification::centredLeft, true);
            g.setFont (theme::font (10.5f));
            g.setColour (theme::textDim.withAlpha (0.8f));
            g.drawText (sub, text.withTrimmedLeft (mainW + 4), Justification::centredLeft, true);
            if (lane.pad >= 0)
            {
                auto pb = padBox (i);
                g.setColour (theme::control);
                g.fillRoundedRectangle (pb.toFloat(), 3.0f);
                g.setColour (theme::text);
                g.setFont (theme::font (10.5f));
                g.drawText ("Pad " + String (lane.pad + 1), pb, Justification::centred, false);
            }

            // the steps
            Graphics::ScopedSaveState cells (g);
            g.reduceClipRegion (grid.getX(), y, grid.getWidth(), rowH);
            g.setColour (theme::lane);
            g.fillRect (grid.getX(), y, grid.getWidth(), rowH);
            for (int k = 0; k < steps; ++k)
            {
                const float x = stepToX (k);
                if (x + cellW < (float) grid.getX() || x > (float) grid.getRight())
                    continue;
                // Beats alternate shades; the first step of a bar gets a line.
                const double beat = k * step;
                const bool oddBeat = ((int) std::floor ((c->start + beat) + 1.0e-6)) % 2 == 1;
                auto cell = Rectangle<float> (x + 1.0f, (float) y + 1.5f, cellW - 2.0f, (float) rowH - 3.0f);
                g.setColour ((oddBeat ? theme::laneAlt.brighter (0.2f) : theme::laneAlt.brighter (0.04f))
                                 .withMultipliedAlpha (dim ? 0.6f : 1.0f));
                g.fillRoundedRectangle (cell, 2.5f);
                if (k == playStep)
                {
                    g.setColour (theme::accent.withAlpha (0.18f));
                    g.fillRoundedRectangle (cell, 2.5f);
                }
                if (std::abs (std::remainder (c->start + beat, perBar)) < 1.0e-6)
                {
                    g.setColour (theme::gridBar.brighter (0.2f));
                    g.drawVerticalLine (roundToInt (x), (float) y, (float) (y + rowH));
                }
            }

            // the hits: the step lit in the track's colour, as full as it's loud; notes off the
            // grid or longer than a step also show where they really are
            for (auto& n : c->notes)
            {
                if (n.pitch != lane.pitch || n.start >= c->length)
                    continue;
                const int k = drumgrid::stepOf (n.start, step);
                const float x = stepToX (k);
                if (x + cellW < (float) grid.getX() || x > (float) grid.getRight())
                    continue;
                auto cell = Rectangle<float> (x + 1.0f, (float) y + 1.5f, cellW - 2.0f, (float) rowH - 3.0f);
                // A hit that plays by chance is paler, with a dashed edge and its chance written in.
                const bool maybe = n.chance < 1.0f;
                auto hit = colour.withMultipliedAlpha ((silent ? 0.45f : 1.0f) * (maybe ? 0.55f + 0.45f * n.chance : 1.0f));
                g.setColour (hit.withMultipliedAlpha (0.45f));
                g.fillRoundedRectangle (cell, 2.5f);
                g.setColour (hit.withMultipliedBrightness (k == playStep ? 1.35f : 1.1f));
                g.fillRoundedRectangle (cell.withTop (cell.getBottom() - cell.getHeight() * jlimit (0.15f, 1.0f, n.velocity)), 2.5f);
                if (maybe)
                {
                    Path edge;
                    edge.addRoundedRectangle (cell.reduced (0.75f), 2.5f);
                    const float dashes[] { 2.5f, 2.0f };
                    PathStrokeType (1.2f).createDashedStroke (edge, edge, dashes, 2);
                    g.setColour (theme::text.withAlpha (0.8f));
                    g.fillPath (edge);
                    if (cellW >= 26.0f && rowH >= 16)
                    {
                        g.setFont (theme::font (9.5f, true));
                        g.setColour (theme::text);
                        g.drawText (String (roundToInt (n.chance * 100.0f)) + "%", cell.toNearestInt().reduced (2, 0),
                                    Justification::centredTop, false);
                    }
                }
                if (! drumgrid::onGrid (n, step))
                {
                    const float nx = beatToX (n.start), nx2 = jmin (endX, beatToX (n.start + n.length));
                    g.setColour (theme::text.withAlpha (0.85f));
                    g.fillRect (Rectangle<float> (nx - 0.75f, (float) y + 2.0f, 1.5f, (float) rowH - 4.0f));
                    if (nx2 > x + cellW)
                        g.fillRect (Rectangle<float> (nx, (float) y + (float) rowH * 0.5f - 0.75f, nx2 - nx, 1.5f));
                }
            }
            // A row with its own length: the repeats are shaded, each new pass marked.
            if (const int own = loopSteps (lane.pitch); own > 0)
            {
                const float from = stepToX (own);
                g.setColour (Colours::black.withAlpha (0.28f));
                g.fillRect (Rectangle<float> (from, (float) y, jmax (0.0f, endX - from), (float) rowH));
                for (int k = own; k < steps; k += own)
                {
                    g.setColour (k == own ? theme::solo : theme::solo.withAlpha (0.45f));
                    g.fillRect (Rectangle<float> (stepToX (k) - 1.0f, (float) y + 1.0f, 2.0f, (float) rowH - 2.0f));
                }
            }
            if (lane.empty)
            {
                g.setColour (theme::panel.withAlpha (0.35f));
                g.fillRect (grid.getX(), y, grid.getWidth(), rowH);
            }
        }
    }

    // outside the clip, and the playhead
    {
        Graphics::ScopedSaveState s (g);
        g.reduceClipRegion (grid);
        g.setColour (Colours::black.withAlpha (0.35f));
        g.fillRect (Rectangle<float> (endX, (float) grid.getY(), (float) grid.getRight() - endX, (float) grid.getHeight()));
        if (playing)
        {
            g.setColour (theme::accent);
            g.fillRect (Rectangle<float> (beatToX (playBeat) - 0.5f, (float) grid.getY(), 1.5f, (float) grid.getHeight()));
        }
    }
    if ((int) lanes.size() * rowH < rows.getHeight())
    {
        g.setColour (theme::panel);
        g.fillRect (rows.withTrimmedTop ((int) lanes.size() * rowH - scrollY));
    }

    // velocity: the focused lane's hits
    auto vel = velocityArea();
    g.setColour (theme::lane);
    g.fillRect (vel.withLeft (0));
    g.setColour (theme::border);
    g.drawHorizontalLine (vel.getY(), 0.0f, (float) vel.getRight());
    if (isPositiveAndBelow (focusedLane, (int) lanes.size()))
    {
        const auto& lane = lanes[(size_t) focusedLane];
        // Velocity / Chance: what the lane sets
        for (bool chance : { false, true })
        {
            const auto tab = laneTab (chance).toFloat();
            const bool on = chance == chanceLane;
            g.setColour (on ? theme::accent : theme::control);
            g.fillRoundedRectangle (tab, 3.0f);
            g.setColour (on ? theme::textDark : theme::textDim);
            g.setFont (theme::font (11.0f, on));
            g.drawText (chance ? "Chance" : "Velocity", tab, Justification::centred, false);
        }
        g.setColour (theme::textDim);
        g.setFont (theme::font (11.0f));
        g.drawFittedText (lane.pad >= 0 && lane.sample.isNotEmpty() ? lane.sample : lane.name,
                          Rectangle<int> (8, vel.getY() + 28, headerWidth - 14, 22), Justification::topLeft, 1);
        Graphics::ScopedSaveState s (g);
        g.reduceClipRegion (vel);
        g.setColour (theme::gridFine);
        g.drawHorizontalLine (vel.getBottom() - 3 - (vel.getHeight() - 8) / 2, (float) vel.getX(), (float) vel.getRight());
        for (auto& n : c->notes)
        {
            if (n.pitch != lane.pitch || n.start >= c->length)
                continue;
            const float x = beatToX (n.start) + jmin (cellW * 0.5f, 8.0f);
            const float h = (float) (vel.getHeight() - 8) * (chanceLane ? n.chance : n.velocity);
            g.setColour (chanceLane ? theme::solo : colour);
            g.fillRect (Rectangle<float> (x - 1.0f, (float) vel.getBottom() - 3.0f - h, 2.0f, h));
            g.fillEllipse (x - 3.0f, (float) vel.getBottom() - 3.0f - h - 3.0f, 6.0f, 6.0f);
        }
    }

    paintRange (g);
}

void DrumSequencer::resized()
{
    auto top = getLocalBounds().removeFromTop (toolbarHeight).reduced (8, 3);
    closeButton.setBounds (top.removeFromRight (56));
    top.removeFromRight (8);
    hearButton.setBounds (top.removeFromRight (84));
    top.removeFromRight (6);
    stepBox.setBounds (top.removeFromRight (104));
    top.removeFromRight (6);
    viewBox.setBounds (top.removeFromRight (140));
    top.removeFromRight (8);
    title.setBounds (top.removeFromLeft (jmin (240, top.getWidth() / 2)));
    info.setBounds (top);

    auto rows = rowsArea();
    hbar.setBounds (gridArea().getX(), getHeight() - 10, gridArea().getWidth(), 10);
    vbar.setBounds (getWidth() - 10, rows.getY(), 10, rows.getHeight());
    layoutGrid();
    refresh();
}

//==============================================================================
void DrumSequencer::mouseMove (const MouseEvent& e)
{
    auto* c = getClip();
    if (c == nullptr)
        return;
    const auto p = e.getPosition();
    const int lane = yToLane (p.y);
    auto cursor = MouseCursor::NormalCursor;
    if (lane >= 0 && p.x < headerWidth)
    {
        const auto& l = lanes[(size_t) lane];
        if (muteBox (lane).contains (p))
            showInfo ("Mute " + l.name + " while you edit");
        else if (soloBox (lane).contains (p))
            showInfo ("Solo " + l.name + " while you edit");
        else if (padBox (lane).contains (p))
            showInfo ("Open pad " + String (l.pad + 1) + " (" + l.name + ") on the Drum Sampler");
        else if (lengthBox (lane).contains (p))
            showInfo (loopSteps (l.pitch) > 0 ? l.name + " repeats every " + String (loopSteps (l.pitch)) + " steps. Click to change it."
                                              : "Give " + l.name + " a length of its own (polyrhythms): its first steps repeat through the clip");
        else if (diceBox (lane).contains (p))
            showInfo ("Roll a new " + l.name + " part (right-click for sparse or busy). Cmd/Ctrl+Z takes it back.");
        else
            showInfo (l.pad >= 0 ? "Click to hear " + l.name + ". Double-click to open its pad; drop a sample here to load it. Right-click for more."
                                 : "Click to hear " + l.name + " (" + smp::noteName (l.pitch) + "). Right-click for more.");
        cursor = MouseCursor::PointingHandCursor;
    }
    else if (lane >= 0 && gridArea().contains (p))
    {
        const int k = xToStep ((float) p.x);
        if (k >= 0 && k < numSteps())
        {
            const auto hits = drumgrid::hitsIn (c->notes, lanes[(size_t) lane].pitch, k, stepBeats());
            String text = lanes[(size_t) lane].name + "    " + positionName (k);
            if (! hits.empty())
            {
                const auto& n = c->notes[(size_t) hits.front()];
                text << "    velocity " << jlimit (1, 127, roundToInt (n.velocity * 127.0f));
                if (n.chance < 1.0f)
                    text << "    chance " << roundToInt (n.chance * 100.0f) << "%";
                if (! drumgrid::onGrid (n, stepBeats()))
                    text << "  (off the grid: click to remove)";
            }
            showInfo (text);
        }
    }
    else if (laneTab (false).contains (p) || laneTab (true).contains (p))
        showInfo (laneTab (true).contains (p) ? "Chance: how likely each hit is to play, each time round" : "Velocity: how hard each hit plays");
    else if (velocityArea().contains (p))
        showInfo ("Drag up and down (or across) to set the " + String (chanceLane ? "chance" : "velocity") + " of " + (isPositiveAndBelow (focusedLane, (int) lanes.size())
                                                                             ? lanes[(size_t) focusedLane].name : String ("the lane")) + "'s hits");
    setMouseCursor (cursor);
}

void DrumSequencer::mouseExit (const MouseEvent&)
{
    if (mode == Mode::none)
        showInfo ({});
}

void DrumSequencer::beginDragEdit()
{
    if (dragChanged)
        return;
    auto* c = getClip();
    dragChanged = true;
    // Record the state from before the drag for undo.
    auto now = c->notes;
    c->notes = dragOriginal;
    ctx.edit.beginClipEdit();
    c->notes = now;
}

void DrumSequencer::mouseDown (const MouseEvent& e)
{
    grabKeyboardFocus();
    auto* c = getClip();
    if (c == nullptr)
        return;
    const auto p = e.getPosition();
    dragOriginal = c->notes;
    dragChanged = false;
    mode = Mode::none;
    const int lane = yToLane (p.y);
    if (hasRange() && ! rulerArea().contains (p))
        clearRange();

    if (lane >= 0 && p.x < headerWidth)
    {
        focusedLane = lane;
        if (e.mods.isPopupMenu())
        {
            repaint();
            showLaneMenu (lane);
            return;
        }
        if (muteBox (lane).contains (p))      toggleMute (lane, false);
        else if (soloBox (lane).contains (p)) toggleMute (lane, true);
        else if (padBox (lane).contains (p))  showPadOnSampler (lane);
        else if (diceBox (lane).contains (p)) roll (lane, drumgrid::Density::medium);
        else if (lengthBox (lane).contains (p)) showLengthMenu (lane);
        else
        {
            mode = Mode::audition;
            audition (lane);
        }
        repaint();
        return;
    }

    if (lane >= 0 && gridArea().contains (p))
    {
        const int k = xToStep ((float) p.x);
        if (k < 0 || k >= numSteps())
            return;
        focusedLane = lane;
        const int pitch = lanes[(size_t) lane].pitch;
        if (e.mods.isPopupMenu())
        {
            repaint();
            showLaneMenu (lane);
            return;
        }
        // Click a step to add or take out a hit; drag on to do the same along and across rows.
        // (On a row with its own length, a click past its first pass edits the step it repeats.)
        const int src = drumgrid::sourceStep (*c, pitch, k, stepBeats());
        paintOn = drumgrid::hitsIn (c->notes, pitch, src, stepBeats()).empty();
        paintLane = lane;
        lastPaintStep = k;
        mode = Mode::paint;
        drumgrid::setHit (c->notes, pitch, src, stepBeats(), paintOn, kNewVelocity);
        drumgrid::keepLoop (*c, pitch);
        beginDragEdit();
        if (paintOn)
            blip (pitch, kNewVelocity);
        showInfo ((paintOn ? "Added " : "Removed ") + lanes[(size_t) lane].name + " at " + positionName (k));
        repaint();
        return;
    }

    if (laneTab (false).contains (p) || laneTab (true).contains (p))
    {
        chanceLane = laneTab (true).contains (p);
        repaint();
        return;
    }

    if (velocityArea().contains (p) && p.x >= gridArea().getX() && isPositiveAndBelow (focusedLane, (int) lanes.size()))
    {
        mode = Mode::velocity;
        lastPaintStep = -1;
        mouseDrag (e);
        return;
    }

    if (rulerArea().contains (p))
    {
        // A click moves the start marker; a drag along the ruler selects a range of steps, and
        // Shift extends the one there is.
        const double beat = rulerBeat ((float) p.x);
        if (e.mods.isShiftDown() && hasRange())
        {
            rangeAnchor = std::abs (beat - rangeFrom) < std::abs (beat - rangeTo) ? rangeTo : rangeFrom;
            mode = Mode::range;
            mouseDrag (e);
            return;
        }
        rangeAnchor = beat;
        if (hasRange())
            clearRange();
        // The start marker is in the song; a launch clip isn't.
        mode = getTrack() != nullptr && getTrack()->isSlotClip (clipId) ? Mode::rulerPress : Mode::ruler;
        mouseDrag (e);
        return;
    }
}

void DrumSequencer::mouseDrag (const MouseEvent& e)
{
    auto* c = getClip();
    if (c == nullptr)
        return;
    lastDrag = std::make_unique<MouseEvent> (e);
    if (autoScrollSpeed().isOrigin())
        stopTimer();
    else if (! isTimerRunning())
        startTimerHz (60);
    const auto p = e.getPosition();
    const double step = stepBeats();
    if ((mode == Mode::ruler || mode == Mode::rulerPress) && e.getDistanceFromDragStart() >= 4)
        mode = Mode::range;

    if (mode == Mode::paint)
    {
        const int k = jlimit (0, numSteps() - 1, xToStep ((float) p.x));
        const int lane = jlimit (0, (int) lanes.size() - 1, (p.y - rowsArea().getY() + scrollY) / jmax (1, rowH));
        // Every step between the last and this one, so a quick drag doesn't skip any.
        const int from = lane == paintLane ? lastPaintStep : k;
        bool any = false;
        const int pitch = lanes[(size_t) lane].pitch;
        for (int s = jmin (from, k); s <= jmax (from, k); ++s)
            any = drumgrid::setHit (c->notes, pitch, drumgrid::sourceStep (*c, pitch, s, step), step, paintOn, kNewVelocity) || any;
        if (any)
        {
            drumgrid::keepLoop (*c, pitch);
            beginDragEdit();
            if (paintOn)
                blip (lanes[(size_t) lane].pitch, kNewVelocity);
            repaint();
        }
        paintLane = lane;
        lastPaintStep = k;
        showInfo ((paintOn ? "Adding " : "Removing ") + lanes[(size_t) lane].name + " at " + positionName (k));
    }
    else if (mode == Mode::velocity)
    {
        const int pitch = lanes[(size_t) focusedLane].pitch;
        const int k = jlimit (0, jmax (0, numSteps() - 1), xToStep ((float) p.x));
        const float raw = velocityAtY (p.y);
        // Chance in steps of 5%, from 5% to always.
        const float v = chanceLane ? jlimit (0.05f, 1.0f, std::round (raw * 20.0f) / 20.0f) : raw;
        const int from = lastPaintStep < 0 ? k : lastPaintStep;
        bool any = false;
        for (int s = jmin (from, k); s <= jmax (from, k); ++s)
        {
            const int src = drumgrid::sourceStep (*c, pitch, s, step);
            any = (chanceLane ? drumgrid::setChance (c->notes, pitch, src, step, v) : drumgrid::setVelocity (c->notes, pitch, src, step, v)) || any;
        }
        lastPaintStep = k;
        if (any)
        {
            drumgrid::keepLoop (*c, pitch);
            beginDragEdit();
            repaint();
        }
        showInfo (lanes[(size_t) focusedLane].name + " at " + positionName (k)
                  + (chanceLane ? ": chance " + String (roundToInt (v * 100.0f)) + "%" : ": velocity " + String (roundToInt (v * 127.0f))));
    }
    else if (mode == Mode::range)
    {
        const double beat = rulerBeat ((float) p.x);
        rangeFrom = jmin (rangeAnchor, beat);
        rangeTo = jmax (rangeAnchor, beat);
        if (hasRange())
            showInfo ("Range " + positionName (roundToInt (rangeFrom / step)) + " to " + positionName (roundToInt (rangeTo / step))
                      + ": cut, copy, paste or delete it (Cmd/Ctrl+X, C, V, Delete)");
        repaint();
    }
    else if (mode == Mode::ruler)
    {
        // The start marker, on a step.
        const int k = jmax (0, xToStep ((float) p.x + cellW * 0.5f));
        ctx.edit.insertMarker = c->start + k * step;
        ctx.engine.seekTo (ctx.edit.insertMarker);
        ctx.edit.sendChangeMessage();
        showInfo ("Start marker at " + positionName (k));
    }
}

void DrumSequencer::mouseUp (const MouseEvent&)
{
    stopTimer();
    lastDrag.reset();
    if (mode == Mode::audition)
        stopAudition();
    if (dragChanged)
    {
        ctx.edit.changed();
        rebuildLanes();
    }
    mode = Mode::none;
    dragChanged = false;
    paintLane = -1;
    lastPaintStep = -1;
    repaint();
}

Point<int> DrumSequencer::autoScrollSpeed() const
{
    if (lastDrag == nullptr)
        return {};
    // Painting hits scrolls both ways; velocity, chance and the ruler only along time.
    const bool across = mode == Mode::paint || mode == Mode::velocity || mode == Mode::ruler || mode == Mode::range;
    const bool upDown = mode == Mode::paint;
    constexpr int edge = 16;
    auto speed = [] (int past) { return past <= 0 ? 0 : jmin (48, 2 + past / 2); };
    const auto grid = gridArea();
    const auto rows = rowsArea();
    const auto p = lastDrag->getPosition();
    Point<int> v;
    if (across)
        v.x = speed (p.x - (grid.getRight() - edge)) - speed (grid.getX() + edge - p.x);
    if (upDown)
        v.y = speed (p.y - (rows.getBottom() - edge)) - speed (rows.getY() + edge - p.y);
    return v;
}

void DrumSequencer::timerCallback()
{
    const auto v = autoScrollSpeed();
    if (getClip() == nullptr || lastDrag == nullptr || mode == Mode::none || v.isOrigin())
    {
        stopTimer();
        return;
    }
    const int maxX = jmax (0, roundToInt ((float) numSteps() * cellW - (float) gridArea().getWidth()));
    const int maxY = jmax (0, (int) lanes.size() * rowH - rowsArea().getHeight());
    const int x = jlimit (0, maxX, scrollX + v.x), y = jlimit (0, maxY, scrollY + v.y);
    if (x == scrollX && y == scrollY)
        return;
    scrollX = x;
    scrollY = y;
    hbar.setCurrentRange (scrollX, gridArea().getWidth(), dontSendNotification);
    vbar.setCurrentRange (scrollY, rowsArea().getHeight(), dontSendNotification);
    repaint();
    const auto e = *lastDrag;   // the drag goes on over what scrolled into view
    mouseDrag (e);
}

void DrumSequencer::mouseDoubleClick (const MouseEvent& e)
{
    const auto p = e.getPosition();
    const int lane = yToLane (p.y);
    if (lane >= 0 && p.x >= nameLeft && p.x < headerWidth && ! padBox (lane).contains (p) && lanes[(size_t) lane].pad >= 0)
        showPadOnSampler (lane);
}

void DrumSequencer::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    if (e.mods.isCommandDown() || e.mods.isCtrlDown())
    {
        // Wider or narrower steps, keeping the step under the mouse where it is.
        const float anchor = ((float) e.x - (float) gridArea().getX() + (float) scrollX) / cellW;
        cellW = jlimit (8.0f, 64.0f, cellW * (w.deltaY > 0 ? 1.15f : 1.0f / 1.15f));
        scrollX = jmax (0, roundToInt (anchor * cellW - ((float) e.x - (float) gridArea().getX())));
        refresh();
        return;
    }
    float dx = w.deltaX, dy = w.deltaY;
    if (e.mods.isShiftDown() && dx == 0.0f)
        std::swap (dx, dy);
    if (dx != 0.0f) hbar.setCurrentRangeStart (hbar.getCurrentRangeStart() - dx * 200.0);
    if (dy != 0.0f) vbar.setCurrentRangeStart (vbar.getCurrentRangeStart() - dy * 200.0);
}

bool DrumSequencer::keyPressed (const KeyPress& k)
{
    if (k == KeyPress::escapeKey)
    {
        if (hasRange())
            clearRange();
        else if (onClose)
            onClose();
        return true;
    }
    if (rangeKey (k))
        return true;
    if (k.getKeyCode() == KeyPress::deleteKey || k.getKeyCode() == KeyPress::backspaceKey)
    {
        // Not passed on: the arrangement would delete the whole clip.
        ctx.showStatus ("No steps selected. Drag along the ruler to select some, then press Delete.");
        return true;
    }
    if (k.getKeyCode() == KeyPress::upKey || k.getKeyCode() == KeyPress::downKey)
    {
        if (lanes.empty())
            return false;
        focusPitch (lanes[(size_t) jlimit (0, (int) lanes.size() - 1, focusedLane + (k.getKeyCode() == KeyPress::upKey ? -1 : 1))].pitch);
        audition (focusedLane);
        Timer::callAfterDelay (200, [safe = Component::SafePointer<DrumSequencer> (this)]
        {
            if (safe != nullptr && safe->mode == Mode::none)
                safe->stopAudition();
        });
        return true;
    }
    return false;
}

//==============================================================================
double DrumSequencer::rulerBeat (float x) const
{
    auto* c = const_cast<DrumSequencer*> (this)->getClip();
    const double step = stepBeats();
    const int k = jlimit (0, jmax (0, numSteps()), xToStep (x + cellW * 0.5f));
    return c != nullptr ? jmin (c->length, k * step) : k * step;
}

void DrumSequencer::clearRange()
{
    rangeFrom = rangeTo = 0.0;
    repaint();
}

void DrumSequencer::paintRange (Graphics& g)
{
    if (! hasRange() || getClip() == nullptr)
        return;
    const float x1 = beatToX (rangeFrom), x2 = beatToX (rangeTo);
    auto band = [&] (Rectangle<int> area, float alpha)
    {
        Graphics::ScopedSaveState s (g);
        g.reduceClipRegion (area);
        const Rectangle<float> r (x1, (float) area.getY(), jmax (1.0f, x2 - x1), (float) area.getHeight());
        g.setColour (theme::accent.withAlpha (alpha));
        g.fillRect (r);
        g.setColour (theme::accent.withAlpha (0.9f));
        g.fillRect (r.withWidth (1.5f));
        g.fillRect (r.withX (r.getRight() - 1.5f).withWidth (1.5f));
    };
    band (rulerArea(), 0.45f);
    band (gridArea(), 0.14f);
}

bool DrumSequencer::rangeKey (const KeyPress& k)
{
    auto* c = getClip();
    if (c == nullptr)
        return false;
    const auto mods = k.getModifiers();
    auto letter = [&] (juce_wchar ch)
    {
        const auto code = k.getKeyCode();
        return CharacterFunctions::toLowerCase (k.getTextCharacter()) == ch
            || (code > 0 && code < 256 && CharacterFunctions::toLowerCase ((juce_wchar) code) == ch);
    };
    const bool cmd = mods.isCommandDown() && ! mods.isAltDown();
    const bool del = (k.getKeyCode() == KeyPress::deleteKey || k.getKeyCode() == KeyPress::backspaceKey) && ! mods.isAnyModifierKeyDown();
    const bool paste = cmd && letter ('v') && ! ctx.noteRangeClipboard.empty();
    if (! paste && (! hasRange() || ! (del || (cmd && (letter ('c') || letter ('x') || letter ('d') || letter ('e'))))))
        return false;

    const double step = stepBeats();
    const auto words = [&] { return positionName (roundToInt (rangeFrom / step)) + " to " + positionName (roundToInt (rangeTo / step)); };
    auto edit = [&] (const String& said, const std::function<void (Clip&)>& fn)
    {
        ctx.edit.beginClipEdit();
        fn (*c);
        ctx.edit.changed();
        rebuildLanes();
        if (said.isNotEmpty())
            ctx.showStatus (said);
        repaint();
    };
    const double from = rangeFrom, to = rangeTo;

    if (paste)
    {
        // At the range's start, else the start marker, else the clip's start.
        double at = hasRange() ? from : ctx.edit.insertMarker - c->start;
        if (getTrack() != nullptr && getTrack()->isSlotClip (clipId) && ! hasRange())
            at = 0.0;
        if (at < 0.0 || at >= c->length)
            at = 0.0;
        at = std::round (at / step) * step;
        const auto block = ctx.noteRangeClipboard;
        edit ("Pasted a range at " + positionName (roundToInt (at / step)) + ".",
              [&] (Clip& clip) { noteedit::pasteRange (clip.notes, block.notes, block.length, at, clip.length); });
        rangeFrom = rangeTo = 0.0;
        return true;
    }
    if (cmd && (letter ('c') || letter ('x')))
    {
        ctx.noteRangeClipboard = { noteedit::copyRange (c->notes, from, to), to - from };
        if (letter ('c'))
        {
            ctx.showStatus ("Copied " + words() + ". Select a range or move the start marker, then paste.");
            return true;
        }
        edit ("Cut " + words() + ".", [&] (Clip& clip) { noteedit::eraseRange (clip.notes, from, to); });
        return true;
    }
    if (cmd && letter ('d'))
    {
        if (to >= c->length - 1.0e-9)
        {
            ctx.showStatus ("No room after the range before the clip's end.");
            return true;
        }
        const auto block = noteedit::copyRange (c->notes, from, to);
        edit ({}, [&] (Clip& clip) { noteedit::pasteRange (clip.notes, block, to - from, to, clip.length); });
        rangeFrom = to;
        rangeTo = jmin (c->length, to + (to - from));
        repaint();
        return true;
    }
    if (cmd && letter ('e'))
    {
        edit ("Split the hits across the range's edges.", [&] (Clip& clip) { noteedit::splitAt (clip.notes, from); noteedit::splitAt (clip.notes, to); });
        return true;
    }
    edit ("Deleted " + words() + ".", [&] (Clip& clip) { noteedit::eraseRange (clip.notes, from, to); });
    return true;
}

//==============================================================================
void DrumSequencer::audition (int lane)
{
    if (! isPositiveAndBelow (lane, (int) lanes.size()) || trackId < 0)
        return;
    stopAudition();
    auditionPitch = lanes[(size_t) lane].pitch;
    auditionTrack = trackId;
    ctx.engine.previewNote (auditionTrack, auditionPitch, 0.8f);
}

void DrumSequencer::stopAudition()
{
    if (auditionPitch >= 0 && auditionTrack >= 0)
        ctx.engine.previewNote (auditionTrack, auditionPitch, 0.0f);
    auditionPitch = -1;
    auditionTrack = -1;
}

void DrumSequencer::blip (int pitch, float velocity)
{
    if (! hearButton.getToggleState() || trackId < 0)
        return;
    const int track = trackId;
    ctx.engine.previewNote (track, pitch, velocity);
    Timer::callAfterDelay (150, [safe = Component::SafePointer<DrumSequencer> (this), track, pitch]
    {
        if (safe != nullptr)
            safe->ctx.engine.previewNote (track, pitch, 0.0f);
    });
}

void DrumSequencer::showPadOnSampler (int lane)
{
    auto slot = drumSamplerSlot();
    auto* d = drumSampler();
    auto t = getTrack();
    if (slot == nullptr || d == nullptr || t == nullptr || ! isPositiveAndBelow (lane, (int) lanes.size()) || lanes[(size_t) lane].pad < 0)
        return;
    d->padToShow = lanes[(size_t) lane].pad;
    openPluginEditor (ctx, slot, t->name);
}

void DrumSequencer::toggleMute (int lane, bool solo)
{
    auto t = getTrack();
    if (t == nullptr || ! isPositiveAndBelow (lane, (int) lanes.size()))
        return;
    auto& set = solo ? t->soloPitches : t->mutedPitches;
    const int pitch = lanes[(size_t) lane].pitch;
    if (! set.erase (pitch))
        set.insert (pitch);
    // The engine leaves those notes out when it rebuilds; it's not a change to the song.
    ctx.edit.needsRebuild = true;
    ctx.edit.sendChangeMessage();
    repaint();
}

void DrumSequencer::loadSample (int lane, const File& file)
{
    auto* d = drumSampler();
    if (d == nullptr || ! isPositiveAndBelow (lane, (int) lanes.size()) || lanes[(size_t) lane].pad < 0)
    {
        ctx.showStatus ("Samples go on a Drum Sampler's pads: add one to this track (its instrument) to drop samples on the rows.");
        return;
    }
    const int pad = lanes[(size_t) lane].pad;
    if (auto why = d->loadPad (pad, file); why.isNotEmpty())
    {
        ctx.showStatus (why);
        return;
    }
    d->edited ("Drum Sampler: " + file.getFileName() + " on " + lanes[(size_t) lane].name);
    ctx.showStatus (file.getFileName() + " is on " + lanes[(size_t) lane].name + " (" + smp::noteName (lanes[(size_t) lane].pitch) + ").");
    rebuildLanes();
    layoutGrid();
    refresh();
}

void DrumSequencer::showLaneMenu (int lane)
{
    auto* c = getClip();
    auto t = getTrack();
    if (c == nullptr || t == nullptr || ! isPositiveAndBelow (lane, (int) lanes.size()))
        return;
    const auto l = lanes[(size_t) lane];
    int hits = 0;
    for (auto& n : c->notes)
        hits += n.pitch == l.pitch && n.start < c->length ? 1 : 0;

    PopupMenu m;
    m.addSectionHeader (l.pad >= 0 ? "Pad " + String (l.pad + 1) + ": " + l.name + " (" + smp::noteName (l.pitch) + ")"
                                   : l.name + " (" + smp::noteName (l.pitch) + ")");
    m.addItem (1, "Hear It");
    m.addItem (2, "Mute While Editing", true, t->mutedPitches.count (l.pitch) > 0);
    m.addItem (3, "Solo While Editing", true, t->soloPitches.count (l.pitch) > 0);
    m.addSeparator();
    m.addItem (4, "Fill Every Beat", true);
    m.addItem (5, "Clear Lane (" + plural (hits, "hit") + ")", hits > 0);
    PopupMenu dice, chance;
    dice.addItem (20, "Sparse");
    dice.addItem (21, "Medium");
    dice.addItem (22, "Busy");
    m.addSubMenu ("Roll the Dice", dice);
    for (int pc : { 100, 75, 50, 25, 10 })
        chance.addItem (30 + pc, pc == 100 ? String ("Always (100%)") : String (pc) + "%", hits > 0);
    m.addSubMenu ("Chance of Every Hit", chance, hits > 0);
    if (l.pad >= 0)
    {
        m.addSeparator();
        m.addItem (10, "Show Pad on the Drum Sampler");
        m.addItem (11, l.empty ? "Load Sample..." : "Replace Sample...");
    }

    m.showMenuAsync (PopupMenu::Options().withMousePosition(), [safe = Component::SafePointer<DrumSequencer> (this), lane, l] (int r)
    {
        if (safe == nullptr || r == 0)
            return;
        auto& self = *safe;
        auto* clip = self.getClip();
        if (clip == nullptr)
            return;
        const double step = self.stepBeats();
        auto edit = [&] (const String& status, const std::function<void (Clip&)>& fn)
        {
            self.ctx.edit.beginClipEdit();
            fn (*clip);
            self.ctx.edit.changed();
            self.ctx.showStatus (status);
            self.refresh();
        };
        switch (r)
        {
            case 1:
                self.audition (lane);
                Timer::callAfterDelay (300, [safe] { if (safe != nullptr) safe->stopAudition(); });
                break;
            case 2: self.toggleMute (lane, false); break;
            case 3: self.toggleMute (lane, true); break;
            case 4:
                edit ("Put " + l.name + " on every beat.", [&] (Clip& cl)
                {
                    const int every = jmax (1, roundToInt (1.0 / step));
                    for (int k = 0; k < drumgrid::numSteps (cl.length, step); k += every)
                        drumgrid::setHit (cl.notes, l.pitch, k, step, true, kNewVelocity);
                    drumgrid::keepLoop (cl, l.pitch);
                });
                break;
            case 5:
                edit ("Cleared " + l.name + ".", [&] (Clip& cl)
                {
                    cl.notes.erase (std::remove_if (cl.notes.begin(), cl.notes.end(),
                                                    [&] (const Note& n) { return n.pitch == l.pitch && n.start < cl.length; }),
                                    cl.notes.end());
                });
                break;
            case 10: self.showPadOnSampler (lane); break;
            case 20: self.roll (lane, drumgrid::Density::sparse); break;
            case 21: self.roll (lane, drumgrid::Density::medium); break;
            case 22: self.roll (lane, drumgrid::Density::busy); break;
            case 11:
            {
                auto chooser = std::make_shared<FileChooser> ("Choose a sample for " + l.name, File(), "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");
                chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                                      [safe, lane, chooser] (const FileChooser& fc)
                {
                    if (safe != nullptr && fc.getResult() != File())
                        safe->loadSample (lane, fc.getResult());
                });
                break;
            }
            default:
                if (r >= 30 && r <= 130)
                    self.setLaneChance (lane, (float) (r - 30) / 100.0f);
                break;
        }
    });
}

void DrumSequencer::roll (int lane, drumgrid::Density density)
{
    auto* c = getClip();
    if (c == nullptr || ! isPositiveAndBelow (lane, (int) lanes.size()))
        return;
    const auto l = lanes[(size_t) lane];
    focusedLane = lane;
    int hits = 0;
    ctx.edit.beginClipEdit();
    drumgrid::randomize (c->notes, l.pitch, l.drum, stepBeats(), c->length, ctx.edit.beatsPerBar(), density, Random::getSystemRandom());
    drumgrid::keepLoop (*c, l.pitch);
    for (auto& n : c->notes)
        hits += n.pitch == l.pitch && n.start < c->length ? 1 : 0;
    ctx.edit.changed();
    ctx.showStatus ("Rolled a new " + l.name + " part: " + plural (hits, "hit") + ". Roll again, or Cmd/Ctrl+Z to take it back.");
    refresh();
}

void DrumSequencer::showLengthMenu (int lane)
{
    auto* c = getClip();
    if (c == nullptr || ! isPositiveAndBelow (lane, (int) lanes.size()))
        return;
    const auto l = lanes[(size_t) lane];
    const int own = loopSteps (l.pitch), steps = numSteps();
    PopupMenu m, more;
    m.addSectionHeader (l.name + ": steps before it repeats");
    m.addItem (1000, "Whole Clip (" + String (steps) + ")", true, own == 0);
    m.addSeparator();
    for (int n = 1; n < jmin (steps, 33); ++n)
        (n <= 16 ? m : more).addItem (n, String (n), true, own == n);
    if (more.getNumItems() > 0)
        m.addSubMenu ("17 to 32", more);
    m.showMenuAsync (PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (lengthBox (lane))),
                     [safe = Component::SafePointer<DrumSequencer> (this), l] (int r)
    {
        if (safe == nullptr || r == 0)
            return;
        auto* clip = safe->getClip();
        if (clip == nullptr)
            return;
        safe->ctx.edit.beginClipEdit();
        drumgrid::setLoop (*clip, l.pitch, r == 1000 ? 0.0 : r * safe->stepBeats());
        safe->ctx.edit.changed();
        safe->ctx.showStatus (r == 1000 ? l.name + " runs the whole clip again."
                                        : l.name + " now repeats every " + String (r) + (r == 1 ? " step" : " steps")
                                              + ": its first " + String (r) + " steps play over and over. Edit them; the repeats follow.");
        safe->refresh();
    });
}

void DrumSequencer::setLaneChance (int lane, float chance)
{
    auto* c = getClip();
    if (c == nullptr || ! isPositiveAndBelow (lane, (int) lanes.size()))
        return;
    const auto l = lanes[(size_t) lane];
    ctx.edit.beginClipEdit();
    const int n = drumgrid::setLaneChance (c->notes, l.pitch, c->length, chance);
    ctx.edit.changed();
    ctx.showStatus (l.name + ": " + plural (n, "hit") + " now play " + (chance >= 1.0f ? String ("every time") : String (roundToInt (chance * 100.0f)) + "% of the time") + ".");
    refresh();
}

//==============================================================================
bool DrumSequencer::isInterestedInFileDrag (const StringArray& files)
{
    for (auto& f : files)
        if (smp::isAudioFile (File (f)))
            return true;
    return false;
}

void DrumSequencer::fileDragMove (const StringArray&, int x, int y)
{
    const int lane = yToLane (y);
    const int now = lane >= 0 && lanes[(size_t) lane].pad >= 0 && x >= 0 ? lane : -1;
    if (now != dropLane)
    {
        dropLane = now;
        showInfo (now >= 0 ? "Drop to put it on " + lanes[(size_t) now].name + " (pad " + String (lanes[(size_t) now].pad + 1) + ")"
                           : drumSampler() != nullptr ? String ("Drop on a row to put the sample on that pad")
                                                      : String ("Samples go on a Drum Sampler's pads: add one to this track first"));
        repaint();
    }
}

void DrumSequencer::fileDragExit (const StringArray&)
{
    dropLane = -1;
    repaint();
}

void DrumSequencer::filesDropped (const StringArray& files, int x, int y)
{
    fileDragMove (files, x, y);
    const int lane = dropLane;
    dropLane = -1;
    for (auto& f : files)
        if (smp::isAudioFile (File (f)))
        {
            if (lane < 0 && drumSampler() != nullptr)
                ctx.showStatus ("Drop the sample on a row: it goes on that row's pad.");
            else
                loadSample (lane, File (f));
            break;   // one row, one sample
        }
    repaint();
}
} // namespace lathe
