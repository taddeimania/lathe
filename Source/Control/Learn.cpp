#include "Learn.h"

namespace lathe::control
{
std::optional<Heard> hear (const MidiMessage& m)
{
    Heard h;
    if (m.isNoteOn())
    {
        h.message = Control::Message::note;
        h.number = m.getNoteNumber();
        h.value = m.getVelocity();
    }
    else if (m.isController())
    {
        h.message = Control::Message::cc;
        h.number = m.getControllerNumber();
        h.value = m.getControllerValue();
    }
    else
        return std::nullopt;
    h.channel = m.getChannel();
    return h;
}

bool looksEndless (const std::vector<int>& values)
{
    // An endless knob sends steps, not places: the same few values near 0 (up) or 128 (down),
    // again and again. A fader moving sends a run of different values.
    if (values.size() < 3)
        return false;
    auto small = [] (int v) { return (v >= 1 && v <= 15) || (v >= 113 && v <= 127); };
    const size_t from = values.size() > 6 ? values.size() - 6 : 0;
    std::set<int> distinct;
    for (size_t i = from; i < values.size(); ++i)
    {
        if (! small (values[i]))
            return false;
        distinct.insert (values[i]);
    }
    return distinct.size() <= 2;
}

std::pair<int, int> learnPosition (const Control& c)
{
    const auto& a = c.action;
    int track = -1, row = -1;
    if (usesTrack (a.action))
        track = a.track.kind == TrackTarget::Kind::boxTrack ? a.track.number : a.track.kind == TrackTarget::Kind::column ? 1 : -1;
    if (usesRow (a.action))
        row = a.row > 0 ? a.row : 1;
    return { track, row };
}

namespace
{
    /** Do two actions differ only in where they point? */
    bool sameKind (const ActionSpec& a, const ActionSpec& b)
    {
        if (a.action != b.action || a.send != b.send || a.knob != b.knob || a.group != b.group || a.value != b.value
            || a.columns != b.columns || a.rows != b.rows)
            return false;
        auto byPosition = [] (const TrackTarget& t) { return t.kind == TrackTarget::Kind::boxTrack || t.kind == TrackTarget::Kind::column; };
        return ! usesTrack (a.action) || (byPosition (a.track) && byPosition (b.track));
    }

    /** n / d when it divides exactly. */
    std::optional<int> exact (int n, int d)
    {
        if (d == 0 || n % d != 0)
            return std::nullopt;
        return n / d;
    }
}

std::optional<Control> fillGrid (const Control& prev, const Control& added, const Map& without)
{
    if (added.isGrid() || prev.kind != Control::Kind::button || added.kind != Control::Kind::button
        || prev.message != added.message || prev.channel != added.channel || prev.hasShift || prev.modeGroup.isNotEmpty()
        || ! sameKind (prev.action, added.action) || ! (usesTrack (added.action.action) || usesRow (added.action.action)))
        return std::nullopt;

    // Places in the box (1-based): a grid's first pad, and the new pad.
    auto [c0, r0] = learnPosition (prev);
    auto [c, r] = learnPosition (added);
    if (c0 < 0) c0 = c = 1;   // a row only (scene buttons): one column
    if (r0 < 0) r0 = r = 1;   // a track only (stop buttons, mutes): one row
    const int cols0 = prev.columns, rows0 = prev.rows;
    if (c >= c0 && c < c0 + cols0 && r >= r0 && r < r0 + rows0)
        return std::nullopt;   // it's a pad of that grid already

    const int dc = c - c0, dr = r - r0, dn = added.number - prev.number;
    const int cmin = jmin (c0, c), cmax = jmax (c0 + cols0 - 1, c), rmin = jmin (r0, r), rmax = jmax (r0 + rows0 - 1, r);
    const int cols = cmax - cmin + 1, rows = rmax - rmin + 1;

    // The steps: what the grid already says, and what the new pad's number says.
    std::optional<int> cs = cols0 > 1 ? std::optional<int> (prev.columnStep) : std::nullopt;
    std::optional<int> rs = rows0 > 1 ? std::optional<int> (prev.rowStep) : std::nullopt;
    if (cs && rs)
    {
        if (dc * *cs + dr * *rs != dn)
            return std::nullopt;
    }
    else if (cs)
    {
        if (dr == 0) { if (dc * *cs != dn) return std::nullopt; rs = 1; }
        else if (! (rs = exact (dn - dc * *cs, dr))) return std::nullopt;
    }
    else if (rs)
    {
        if (dc == 0) { if (dr * *rs != dn) return std::nullopt; cs = 1; }
        else if (! (cs = exact (dn - dr * *rs, dc))) return std::nullopt;
    }
    else if (dr == 0)
    {
        cs = exact (dn, dc);
        rs = 1;
    }
    else if (dc == 0)
    {
        rs = exact (dn, dr);
        cs = 1;
    }
    else
    {
        // Two corners: the common layouts are rows of pads numbered across (step 1 along a row,
        // like the APCs and Launchpads, either way up), or columns numbered down.
        for (int s : { 1, -1 })
            if (! cs)
                if (auto other = exact (dn - dc * s, dr); other && std::abs (*other) >= cols)
                {
                    cs = s;
                    rs = other;
                }
        for (int s : { 1, -1 })
            if (! cs)
                if (auto other = exact (dn - dr * s, dc); other && std::abs (*other) >= rows)
                {
                    rs = s;
                    cs = other;
                }
    }
    if (! cs || ! rs || (cols > 1 && *cs == 0) || (rows > 1 && *rs == 0))
        return std::nullopt;

    Control grid = prev;
    grid.columns = cols;
    grid.rows = rows;
    grid.columnStep = cols > 1 ? *cs : 1;
    grid.rowStep = rows > 1 ? *rs : 1;
    grid.number = prev.number + (cmin - c0) * *cs + (rmin - r0) * *rs;
    if (usesTrack (grid.action.action))
        grid.action.track = { TrackTarget::Kind::boxTrack, cmin };
    if (usesRow (grid.action.action))
        grid.action.row = rmin;
    if (grid.label.isEmpty() || ! prev.isGrid())
        grid.label = grid.action.action == Action::launchSlot ? "Pads" : grid.action.action == Action::launchScene ? "Scene buttons"
                   : String (actionName (grid.action.action)).replaceCharacter ('_', ' ').substring (0, 1).toUpperCase()
                         + String (actionName (grid.action.action)).replaceCharacter ('_', ' ').substring (1) + " buttons";
    String why;
    if (! fitsInMap (grid, without, -1, why))
        return std::nullopt;
    return grid;
}
} // namespace lathe::control
