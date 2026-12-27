#include "TempoLane.h"
#include "Arrangement.h"
#include "AutomationLane.h"

namespace lathe
{
namespace
{
    String bpmText (double bpm)   { return automation::formatValue (AutoKind::tempo, (float) bpm); }
    double tidy (double bpm, double step)   { return jlimit (kMinTempo, kMaxTempo, std::round (bpm / step) * step); }
}

TempoLaneView::TempoLaneView (ArrangementView& o, AppContext& c) : owner (o), ctx (c)
{
    setOpaque (true);
    setWantsKeyboardFocus (true);
    setMouseClickGrabsKeyboardFocus (true);
}

const AutoLane& TempoLaneView::shown() const
{
    return mode == Mode::points || mode == Mode::bend ? draft : ctx.edit.tempoLane;
}

void TempoLaneView::refresh()
{
    const int n = (int) ctx.edit.tempoLane.points.size();
    // Points that went (undone, another song) can't stay picked, or be typed into.
    selected.erase (selected.lower_bound (n), selected.end());
    if (editing >= n)
        closeEditor (false);
    if (hover >= n)
        hover = -1;
    if ((mode == Mode::points || mode == Mode::bend) && ctx.edit.tempoLane.points.size() != before.points.size())
        mode = Mode::none;   // the song changed in the middle of a drag: the drag is off
    repaint();
}

Range<double> TempoLaneView::bpmSpan() const
{
    if (! heldSpan.isEmpty())
        return heldSpan;
    double lo = ctx.edit.tempo, hi = ctx.edit.tempo;
    if (const auto& l = ctx.edit.tempoLane; l.hasContent())
    {
        lo = hi = l.points.front().value;
        for (auto& p : l.points)
        {
            lo = jmin (lo, (double) p.value);
            hi = jmax (hi, (double) p.value);
        }
    }
    const double room = jmax (10.0, (hi - lo) * 0.25);
    return { jmax (0.0, std::floor ((lo - room) / 5.0) * 5.0), std::ceil ((hi + room) / 5.0) * 5.0 };
}

float TempoLaneView::yFor (double bpm) const
{
    const auto span = bpmSpan();
    const float top = 5.0f, bottom = (float) getHeight() - 6.0f;
    return bottom - (float) ((bpm - span.getStart()) / span.getLength()) * (bottom - top);
}

double TempoLaneView::bpmAt (float y) const
{
    const auto span = bpmSpan();
    const float top = 5.0f, bottom = (float) getHeight() - 6.0f;
    return span.getStart() + (double) ((bottom - y) / (bottom - top)) * span.getLength();
}

int TempoLaneView::pointAt (Point<float> p) const
{
    const auto& pts = shown().points;
    int best = -1;
    float bestD = 7.0f;
    for (int i = 0; i < (int) pts.size(); ++i)
        if (const float d = p.getDistanceFrom ({ owner.beatToX (pts[(size_t) i].beat), yFor (pts[(size_t) i].value) }); d <= bestD)
        {
            best = i;
            bestD = d;
        }
    return best;
}

int TempoLaneView::segmentAt (double beat) const
{
    const auto& pts = shown().points;
    for (int i = (int) pts.size() - 2; i >= 0; --i)
        if (pts[(size_t) i].beat <= beat && pts[(size_t) i + 1].beat > beat)
            return i;
    return -1;
}

void TempoLaneView::apply (AutoLane next)
{
    auto& edit = ctx.edit;
    edit.commitUndoStep();
    edit.retime ([&] { edit.tempoLane = std::move (next); });
    edit.changed();
    edit.commitUndoStep();
    repaint();
}

//==============================================================================
void TempoLaneView::paint (Graphics& g)
{
    auto& edit = ctx.edit;
    const auto clip = g.getClipBounds();
    const float h = (float) getHeight();
    g.fillAll (theme::lane.darker (0.25f));

    const double step = owner.gridStep(), barLen = edit.beatsPerBar();
    if (edit.loopEnabled)
    {
        const float x1 = owner.beatToX (edit.loopStart), x2 = owner.beatToX (edit.loopEnd);
        g.setColour (theme::accent.withAlpha (0.05f));
        g.fillRect (Rectangle<float> (x1, 0.0f, x2 - x1, h));
    }
    const double last = owner.xToBeat ((float) clip.getRight());
    for (double b = std::floor (owner.xToBeat ((float) clip.getX()) / step) * step; b <= last; b += step)
    {
        const bool isBar = std::abs (std::remainder (b, barLen)) < 1.0e-6;
        const bool isBeat = std::abs (std::remainder (b, 1.0)) < 1.0e-6;
        g.setColour (isBar ? theme::gridBar.darker (0.2f) : isBeat ? theme::gridBeat : theme::gridFine);
        g.drawVerticalLine (roundToInt (owner.beatToX (b)), 0.0f, h);
    }
    g.setColour (theme::border);
    g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());

    const auto& l = shown();
    const bool playing = l.isActive();
    const auto colour = playing ? theme::accent : theme::textDim;

    if (! l.hasContent())
    {
        const float y = yFor (edit.tempo);
        g.setColour (theme::textDim.withAlpha (0.6f));
        const float dash[] = { 4.0f, 4.0f };
        g.drawDashedLine (Line<float> ((float) clip.getX(), y, (float) clip.getRight(), y), dash, 2, 1.2f);
        g.setFont (theme::font (11.0f));
        g.drawText ("Click to change the tempo from a bar on", getLocalBounds().reduced (8, 3), Justification::topLeft, true);
    }
    else
    {
        Path curve;
        const int x0 = jmax (0, clip.getX() - 2), x1 = jmin (getWidth(), clip.getRight() + 2);
        for (int x = x0; x <= x1; ++x)
        {
            const float y = yFor (l.valueAt (jmax (0.0, owner.xToBeat ((float) x))));
            if (x == x0) curve.startNewSubPath ((float) x, y); else curve.lineTo ((float) x, y);
        }
        Path fill (curve);
        fill.lineTo ((float) x1, h);
        fill.lineTo ((float) x0, h);
        fill.closeSubPath();
        g.setColour (colour.withAlpha (playing ? 0.12f : 0.06f));
        g.fillPath (fill);
        g.setColour (colour);
        g.strokePath (curve, PathStrokeType (playing ? 1.6f : 1.2f));

        // Each point, and its BPM where there's room before the next.
        const auto font = theme::font (10.5f);
        for (int i = 0; i < (int) l.points.size(); ++i)
        {
            const auto& p = l.points[(size_t) i];
            const float x = owner.beatToX (p.beat), y = yFor (p.value);
            if (x > (float) clip.getRight() + 8.0f || x < (float) clip.getX() - 90.0f)
                continue;
            const auto r = Rectangle<float> (7.0f, 7.0f).withCentre ({ x, y });
            const bool sel = selected.count (i) > 0;
            g.setColour (sel ? Colours::white : colour);
            g.fillEllipse (r);
            g.setColour (theme::lane.darker (0.4f));
            g.drawEllipse (r, 1.0f);
            if (i == hover && ! sel)
            {
                g.setColour (Colours::white.withAlpha (0.5f));
                g.drawEllipse (r.expanded (2.0f), 1.0f);
            }
            const bool active = i == grabbed || (i == hover && grabbed < 0);
            const auto text = active ? autoui::barText (edit, p.beat) + "  " + bpmText (p.value)
                                     : bpmText (p.value).upToFirstOccurrenceOf (" ", false, false);
            const float w = (float) GlyphArrangement::getStringWidthInt (font, text) + 8.0f;
            const float next = i + 1 < (int) l.points.size() ? owner.beatToX (l.points[(size_t) i + 1].beat) : 1.0e9f;
            if (! active && x + 5.0f + w > next)
                continue;
            float ty = y - 15.0f;
            if (ty < 1.0f)
                ty = y + 3.0f;
            float tx = x + 5.0f;
            if (active && tx + w > (float) getWidth())
                tx = x - 5.0f - w;
            const Rectangle<float> box (tx, ty, w, 13.0f);
            g.setColour (theme::window.withAlpha (active ? 0.92f : 0.55f));
            g.fillRoundedRectangle (box, 3.0f);
            g.setColour (active || sel ? theme::text : theme::text.withAlpha (0.75f));
            g.setFont (font);
            g.drawText (text, box, Justification::centred);
        }
    }

    if (! marquee.isEmpty())
    {
        g.setColour (theme::accent.withAlpha (0.10f));
        g.fillRect (marquee);
        g.setColour (theme::accent.withAlpha (0.7f));
        g.drawRect (marquee, 1.0f);
    }

    g.setColour (theme::text.withAlpha (0.35f));
    g.drawVerticalLine (roundToInt (owner.beatToX (edit.insertMarker)), 0.0f, h);
    if (ctx.engine.isPlaying())
    {
        const bool rec = ctx.engine.isRecording();
        const float w = rec ? 2.0f : 1.5f;
        g.setColour (rec ? theme::record : theme::accent);
        g.fillRect (Rectangle<float> (owner.beatToX (owner.drawnPlayheadBeats()) - w * 0.5f, 0.0f, w, h));
    }
}

void TempoLaneView::resized()   { closeEditor (false); }

String TempoLaneView::getTooltip()
{
    if (hover >= 0 || mode != Mode::none)
        return {};
    return "The song's tempo. Click to change it from there on; drag a point to move it, double-click it to take it out. "
           "Right-click for a gradual change, or to type the BPM.";
}

//==============================================================================
void TempoLaneView::mouseMove (const MouseEvent& e)
{
    if (const int h = pointAt (e.position); h != hover)
    {
        hover = h;
        repaint();
    }
    setMouseCursor (hover >= 0 ? MouseCursor::DraggingHandCursor
                               : e.mods.isAltDown() ? MouseCursor::UpDownResizeCursor : MouseCursor::NormalCursor);
}

void TempoLaneView::mouseExit (const MouseEvent&)
{
    if (hover >= 0)
    {
        hover = -1;
        repaint();
    }
}

void TempoLaneView::mouseDown (const MouseEvent& e)
{
    closeEditor (true);
    grabKeyboardFocus();
    downAt = e.position;
    mode = Mode::none;
    if (e.mods.isPopupMenu())
    {
        showMenu (e);
        return;
    }
    const int hit = pointAt (e.position);
    if (hit >= 0)
    {
        if (e.mods.isShiftDown())
        {
            if (! selected.erase (hit))
                selected.insert (hit);
        }
        else if (selected.count (hit) == 0)
            selected = { hit };
        repaint();
        if (selected.count (hit) == 0)
            return;
        heldSpan = bpmSpan();
        before = draft = ctx.edit.tempoLane;
        dragging = selected;
        grabbed = hit;
        mode = Mode::points;
        return;
    }
    if (e.mods.isAltDown())
        if (const int seg = segmentAt (owner.xToBeat (e.position.x)); seg >= 0)
        {
            heldSpan = bpmSpan();
            before = draft = ctx.edit.tempoLane;
            grabbed = seg;
            mode = Mode::bend;
            return;
        }
    mode = Mode::pending;
    if (! e.mods.isShiftDown())
        selected.clear();
    repaint();
}

void TempoLaneView::mouseDrag (const MouseEvent& e)
{
    if (mode == Mode::pending && e.getDistanceFromDragStart() > 3)
        mode = Mode::marquee;
    if (mode == Mode::marquee)
    {
        marquee = Rectangle<float> (downAt, e.position).getIntersection (getLocalBounds().toFloat());
        selected.clear();
        const auto& pts = shown().points;
        for (int i = 0; i < (int) pts.size(); ++i)
            if (marquee.contains (owner.beatToX (pts[(size_t) i].beat), yFor (pts[(size_t) i].value)))
                selected.insert (i);
        repaint();
        return;
    }
    if ((mode != Mode::points && mode != Mode::bend) || ! e.mouseWasDraggedSinceMouseDown())
        return;

    draft = before;
    const auto& from = before.points[(size_t) grabbed];
    if (mode == Mode::bend)
    {
        const auto& to = before.points[(size_t) grabbed + 1];
        const float dir = to.value >= from.value ? 1.0f : -1.0f;
        const float start = from.shape == AutoShape::curve ? from.tension : 0.0f;
        const float t = jlimit (-1.0f, 1.0f, start - dir * (float) e.getDistanceFromDragStartY() / 60.0f);
        auto& p = draft.points[(size_t) grabbed];
        p.shape = std::abs (t) < 0.02f ? AutoShape::linear : AutoShape::curve;
        p.tension = std::abs (t) < 0.02f ? 0.0f : t;
        repaint();
        return;
    }

    // Time lands on the grid and the tempo on a whole BPM (Cmd: anywhere, and to a tenth).
    const bool free = e.mods.isCommandDown();
    double beats = owner.snap (from.beat + owner.xToBeat (e.position.x) - owner.xToBeat (downAt.x), free) - from.beat;
    double bpm = std::abs (e.position.y - downAt.y) < 1.0f ? (double) from.value
                                                           : tidy (from.value + bpmAt (e.position.y) - bpmAt (downAt.y), free ? 0.1 : 1.0);
    if (e.mods.isShiftDown())
    {
        if (std::abs (e.position.x - downAt.x) > std::abs (e.position.y - downAt.y)) bpm = from.value;
        else beats = 0.0;
    }
    automation::movePoints (draft, dragging, beats, 0.0f);
    for (int i : dragging)
        draft.points[(size_t) i].value = (float) tidy (before.points[(size_t) i].value + bpm - from.value, 0.01);
    repaint();
}

void TempoLaneView::mouseUp (const MouseEvent& e)
{
    const auto was = mode;
    auto next = draft;
    mode = Mode::none;
    grabbed = -1;
    heldSpan = {};
    marquee = {};
    if ((was == Mode::points || was == Mode::bend) && e.mouseWasDraggedSinceMouseDown())
        apply (std::move (next));
    else if (was == Mode::pending && ! e.mods.isPopupMenu())
    {
        // A click on empty space: the tempo changes there. The first one keeps the song's tempo
        // up to it.
        const double beat = jmax (0.0, owner.snap (owner.xToBeat (e.position.x), e.mods.isCommandDown()));
        next = ctx.edit.tempoLane;
        const double bpm = tidy (bpmAt (e.position.y), e.mods.isCommandDown() ? 0.1 : 1.0);
        if (! next.hasContent() && beat > 0.0)
            automation::addPoint (next, { 0.0, (float) ctx.edit.tempo, AutoShape::step, 0.0f });
        // On a gradual change it's a corner in it; anywhere else, a new tempo from there on.
        const int seg = segmentAt (beat);
        const bool gradual = seg >= 0 && next.points[(size_t) seg].shape != AutoShape::step;
        const int i = automation::addPoint (next, { beat, (float) bpm, gradual ? AutoShape::linear : AutoShape::step, 0.0f });
        next.on = next.shown = true;
        selected = { i };
        apply (std::move (next));
    }
    repaint();
}

void TempoLaneView::mouseDoubleClick (const MouseEvent& e)
{
    if (const int hit = pointAt (e.position); hit >= 0)
    {
        auto next = ctx.edit.tempoLane;
        automation::removePoints (next, { hit });
        selected.clear();
        hover = -1;
        apply (std::move (next));
    }
}

void TempoLaneView::deleteSelected()
{
    if (selected.empty())
        return;
    auto next = ctx.edit.tempoLane;
    automation::removePoints (next, selected);
    selected.clear();
    hover = -1;
    apply (std::move (next));
}

bool TempoLaneView::keyPressed (const KeyPress& k)
{
    if ((k == KeyPress::deleteKey || k == KeyPress::backspaceKey) && ! selected.empty() && mode == Mode::none)
    {
        deleteSelected();
        return true;
    }
    if (k == KeyPress ('a', ModifierKeys::commandModifier, 0))
    {
        for (int i = 0; i < (int) ctx.edit.tempoLane.points.size(); ++i)
            selected.insert (i);
        repaint();
        return true;
    }
    if (k == KeyPress::escapeKey && (mode != Mode::none || ! selected.empty()))
    {
        mode = Mode::none;   // lets go of a drag without changing the song
        grabbed = -1;
        heldSpan = {};
        marquee = {};
        selected.clear();
        repaint();
        return true;
    }
    return false;
}

void TempoLaneView::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    if (auto* p = getParentComponent())
        p->mouseWheelMove (e.getEventRelativeTo (p), w);
}

//==============================================================================
void TempoLaneView::editValue (int index)
{
    const auto& pts = ctx.edit.tempoLane.points;
    if (index < 0 || index >= (int) pts.size())
        return;
    closeEditor (false);
    editing = index;
    selected = { index };
    editor = std::make_unique<TextEditor>();
    editor->setFont (theme::font (12.0f));
    editor->setInputRestrictions (6, "0123456789.");
    editor->setText (bpmText (pts[(size_t) index].value).upToFirstOccurrenceOf (" ", false, false), false);
    editor->setBounds (jlimit (0, jmax (0, getWidth() - 60), roundToInt (owner.beatToX (pts[(size_t) index].beat)) + 6),
                       (getHeight() - 20) / 2, 60, 20);
    // (Closing deletes the editor, which is what's calling.)
    auto close = [safe = Component::SafePointer<TempoLaneView> (this)] (bool keep)
    {
        MessageManager::callAsync ([safe, keep] { if (safe != nullptr) safe->closeEditor (keep); });
    };
    editor->onReturnKey = [close] { close (true); };
    editor->onFocusLost = [close] { close (true); };
    editor->onEscapeKey = [close] { close (false); };
    addAndMakeVisible (*editor);
    editor->selectAll();
    editor->grabKeyboardFocus();
    repaint();
}

void TempoLaneView::closeEditor (bool keep)
{
    if (editor == nullptr)
        return;
    const auto text = editor->getText();
    const int i = std::exchange (editing, -1);
    editor->onFocusLost = nullptr;
    editor.reset();
    float v = 0.0f;
    auto next = ctx.edit.tempoLane;
    if (keep && i >= 0 && i < (int) next.points.size() && automation::parseValue (AutoKind::tempo, text, v)
        && ! exactlyEqual (v, next.points[(size_t) i].value))
    {
        next.points[(size_t) i].value = v;
        apply (std::move (next));
    }
    repaint();
}

void TempoLaneView::showMenu (const MouseEvent& e)
{
    const auto& l = ctx.edit.tempoLane;
    const int hit = pointAt (e.position);
    if (hit >= 0 && selected.count (hit) == 0)
        selected = { hit };
    repaint();
    const int seg = hit >= 0 ? hit : segmentAt (owner.xToBeat (e.position.x));

    PopupMenu m;
    if (seg >= 0 && seg + 1 < (int) l.points.size())
    {
        const auto shape = l.points[(size_t) seg].shape;
        m.addSectionHeader ("To the next point");
        m.addItem (1, "Straight", true, shape == AutoShape::linear);
        m.addItem (2, "Curve", true, shape == AutoShape::curve);
        m.addItem (3, "Step", true, shape == AutoShape::step);
        m.addSeparator();
    }
    m.addItem (9, "Type the BPM...", hit >= 0);
    m.addItem (4, selected.size() > 1 ? "Delete " + String ((int) selected.size()) + " Points" : String ("Delete Point"), ! selected.empty());
    m.addItem (5, "Select All Points", l.hasContent());
    m.addSeparator();
    if (l.hasContent())
        m.addItem (6, l.on ? "Turn Lane Off" : "Turn Lane On");
    m.addItem (8, "Clear Lane", l.hasContent());
    m.addItem (7, "Hide Lane");
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (this).withMousePosition(),
                     [safe = Component::SafePointer<TempoLaneView> (this), seg, hit] (int r)
                     {
                         if (safe == nullptr || r == 0)
                             return;
                         auto& self = *safe;
                         auto next = self.ctx.edit.tempoLane;
                         if (r >= 1 && r <= 3 && seg >= 0 && seg < (int) next.points.size())
                         {
                             auto& p = next.points[(size_t) seg];
                             p.shape = r == 1 ? AutoShape::linear : r == 2 ? AutoShape::curve : AutoShape::step;
                             p.tension = r != 2 ? 0.0f : exactlyEqual (p.tension, 0.0f) ? 0.5f : p.tension;
                             self.apply (std::move (next));
                         }
                         else if (r == 4)
                             self.deleteSelected();
                         else if (r == 5)
                         {
                             for (int i = 0; i < (int) next.points.size(); ++i)
                                 self.selected.insert (i);
                             self.repaint();
                         }
                         else if (r == 6)
                         {
                             next.on = ! next.on;
                             self.apply (std::move (next));
                         }
                         else if (r == 7)
                             self.owner.setTempoLaneShown (false);
                         else if (r == 8)
                         {
                             next.points.clear();
                             next.on = true;
                             self.selected.clear();
                             self.apply (std::move (next));
                         }
                         else if (r == 9)
                             self.editValue (hit);
                     });
}

//==============================================================================
TempoLaneHeader::TempoLaneHeader (AppContext& c) : ctx (c)
{
    on.setWantsKeyboardFocus (false);
    on.setColour (TextButton::buttonOnColourId, theme::accent.withMultipliedSaturation (0.8f));
    on.setTooltip ("Turn the tempo changes off to play the song at its single tempo (their points stay)");
    on.onClick = [this]
    {
        auto& edit = ctx.edit;
        if (! edit.tempoLane.hasContent())
            return;
        edit.commitUndoStep();
        edit.retime ([&] { edit.tempoLane.on = ! edit.tempoLane.on; });
        edit.changed();
        edit.commitUndoStep();
    };
    addAndMakeVisible (on);
    hide.setWantsKeyboardFocus (false);
    hide.setTooltip ("Hide the Tempo lane (its points stay). View > Tempo Lane shows it again.");
    hide.onClick = [this] { if (onHide) onHide(); };
    addAndMakeVisible (hide);
    tick();
}

void TempoLaneHeader::tick()
{
    const auto& l = ctx.edit.tempoLane;
    on.setEnabled (l.hasContent());
    on.setToggleState (l.isActive(), dontSendNotification);
    auto v = bpmText (ctx.edit.tempoAt (ctx.engine.getHereBeats()));
    if (l.hasContent() && ! l.on)
        v << "  (off)";
    if (v != valueText)
    {
        valueText = v;
        repaint();
    }
}

void TempoLaneHeader::paint (Graphics& g)
{
    g.fillAll (theme::window);
    g.setColour (theme::border);
    g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());
    g.drawVerticalLine (getWidth() - 1, 0.0f, (float) getHeight());
    g.setColour (theme::textDim);
    g.setFont (theme::font (11.5f));
    g.drawText ("Tempo", 10, 5, 100, 20, Justification::centredLeft);
    g.setFont (theme::font (11.0f));
    g.drawText (valueText, 10, getHeight() - 22, getWidth() - 20, 15, Justification::centredLeft, true);
}

void TempoLaneHeader::resized()
{
    auto row = getLocalBounds().withTrimmedRight (10).withTrimmedTop (5).removeFromTop (20);
    hide.setBounds (row.removeFromRight (20));
    row.removeFromRight (3);
    on.setBounds (row.removeFromRight (30));
}
} // namespace lathe
