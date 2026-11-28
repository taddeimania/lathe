#include "Automation.h"

namespace lathe
{
namespace automation
{
float minValue (AutoKind k) noexcept
{
    switch (k)
    {
        case AutoKind::volume: case AutoKind::send: return kSilenceDb;
        case AutoKind::pan:  return -1.0f;
        default:             return 0.0f;
    }
}

float maxValue (AutoKind k) noexcept
{
    switch (k)
    {
        case AutoKind::volume: case AutoKind::send: return 6.0f;
        default: return 1.0f;
    }
}

float defaultValue (AutoKind k) noexcept
{
    return k == AutoKind::send ? kSilenceDb : 0.0f;
}

float clampValue (AutoKind k, float v) noexcept
{
    if (! std::isfinite (v))
        v = v < 0.0f ? minValue (k) : maxValue (k);
    v = jlimit (minValue (k), maxValue (k), v);
    if (k == AutoKind::mute)
        v = v >= 0.5f ? 1.0f : 0.0f;
    return v;
}

float toCurve (AutoKind k, float v) noexcept
{
    v = clampValue (k, v);
    return (k == AutoKind::volume || k == AutoKind::send) ? dbToFaderPos (v) : v;
}

float fromCurve (AutoKind k, float c) noexcept
{
    if (k == AutoKind::volume || k == AutoKind::send)
        return faderPosToDb (jlimit (0.0f, 1.0f, c));
    return clampValue (k, c);
}

float clampValue (const AutoTarget& t, float v) noexcept
{
    v = clampValue (t.kind, v);
    if (t.kind == AutoKind::param && t.steps >= 2)
    {
        const float n = (float) (t.steps - 1);
        v = (float) roundToInt (v * n) / n;
    }
    return v;
}

bool isDiscrete (AutoKind k) noexcept   { return k == AutoKind::mute; }
bool isDiscrete (const AutoTarget& t) noexcept   { return t.kind == AutoKind::mute || (t.kind == AutoKind::param && t.steps >= 2); }

String formatValue (AutoKind k, float v)
{
    switch (k)
    {
        case AutoKind::volume:
        case AutoKind::send:
            return v <= kSilenceDb ? String ("-inf dB") : (v > 0.05f ? "+" : "") + String (v, 1) + " dB";
        case AutoKind::pan:
        {
            const int pc = roundToInt (std::abs (v) * 100.0f);
            return pc == 0 ? String ("C") : String (pc) + "% " + (v < 0.0f ? "L" : "R");
        }
        case AutoKind::mute:
            return v >= 0.5f ? "muted" : "on";
        case AutoKind::param:
            return String (roundToInt (v * 1000.0f) / 10.0f, 1) + "%";
        default:
            return String (v, 3);
    }
}

bool parseValue (AutoKind k, const String& text, float& out)
{
    auto s = text.trim().toLowerCase();
    if (s.isEmpty())
        return false;

    if (k == AutoKind::mute)
    {
        if (s == "muted" || s == "mute" || s == "off" || s == "1" || s == "true" || s == "yes")  { out = 1.0f; return true; }
        if (s == "on" || s == "unmuted" || s == "0" || s == "false" || s == "no" || s == "unmute") { out = 0.0f; return true; }
        return false;
    }

    if (k == AutoKind::param)
    {
        // The normalised value: "0.25", or "25%". (Values in the plug-in's own units are read
        // by the assistant, which can ask the plug-in.)
        const bool pc = s.endsWith ("%");
        s = s.removeCharacters ("% ");
        if (! s.containsOnly ("-+.0123456789") || ! s.containsAnyOf ("0123456789"))
            return false;
        out = jlimit (0.0f, 1.0f, pc ? s.getFloatValue() / 100.0f : s.getFloatValue());
        return true;
    }

    if (k == AutoKind::pan)
    {
        if (s == "c" || s == "center" || s == "centre" || s == "middle")
        {
            out = 0.0f;
            return true;
        }
        s = s.removeCharacters ("% ");
        float sign = 1.0f;
        String num = s;
        if (s.endsWith ("l") || s.startsWith ("l"))      { sign = -1.0f; num = s.removeCharacters ("left"); }
        else if (s.endsWith ("r") || s.startsWith ("r")) { num = s.removeCharacters ("right"); }
        else
        {
            // a plain number: -1..1, or -100..100
            if (! num.containsOnly ("-+.0123456789") || ! num.containsAnyOf ("0123456789"))
                return false;
            float v = num.getFloatValue();
            if (std::abs (v) > 1.0f)
                v /= 100.0f;
            out = jlimit (-1.0f, 1.0f, v);
            return true;
        }
        if (num.isEmpty())
        {
            out = sign;   // "L", "left", "R", "right": all the way
            return true;
        }
        if (! num.containsOnly (".0123456789") || ! num.containsAnyOf ("0123456789"))
            return false;
        out = jlimit (-1.0f, 1.0f, sign * num.getFloatValue() / 100.0f);
        return true;
    }

    // dB
    s = s.replace ("db", "").trim();
    if (s == "-inf" || s == "inf" || s == "-infinity" || s == "off" || s == "silent" || s == "silence")
    {
        out = kSilenceDb;
        return true;
    }
    if (! s.containsOnly ("-+.0123456789") || ! s.containsAnyOf ("0123456789"))
        return false;
    out = clampValue (k, s.getFloatValue());
    return true;
}

String kindName (AutoKind k)
{
    switch (k)
    {
        case AutoKind::volume: return "Volume";
        case AutoKind::pan:    return "Pan";
        case AutoKind::mute:   return "Mute";
        case AutoKind::send:   return "Send";
        case AutoKind::param:  return "Parameter";
        default:               return "Unknown";
    }
}

String kindId (AutoKind k)
{
    switch (k)
    {
        case AutoKind::volume: return "volume";
        case AutoKind::pan:    return "pan";
        case AutoKind::mute:   return "mute";
        case AutoKind::send:   return "send";
        case AutoKind::param:  return "param";
        default:               return "unknown";
    }
}

AutoKind kindFromId (const String& s) noexcept
{
    if (s == "volume") return AutoKind::volume;
    if (s == "pan")    return AutoKind::pan;
    if (s == "mute")   return AutoKind::mute;
    if (s == "send")   return AutoKind::send;
    if (s == "param")  return AutoKind::param;
    return AutoKind::unknown;
}

float shapeAt (AutoShape shape, float tension, float t) noexcept
{
    t = jlimit (0.0f, 1.0f, t);
    switch (shape)
    {
        case AutoShape::step:   return 0.0f;
        case AutoShape::linear: return t;
        case AutoShape::curve:
        {
            const float k = jlimit (-1.0f, 1.0f, tension);
            const float e = 1.0f + 4.0f * std::abs (k);
            return k >= 0.0f ? 1.0f - std::pow (1.0f - t, e) : std::pow (t, e);
        }
    }
    return t;
}

void sort (AutoLane& lane)
{
    std::stable_sort (lane.points.begin(), lane.points.end(),
                      [] (const AutoPoint& a, const AutoPoint& b) { return a.beat < b.beat; });
    for (auto& p : lane.points)
    {
        p.beat = jmax (0.0, p.beat);
        p.value = clampValue (lane.target, p.value);
        p.tension = jlimit (-1.0f, 1.0f, p.tension);
        if (isDiscrete (lane.target))
            p.shape = AutoShape::step;
    }
}

int addPoint (AutoLane& lane, AutoPoint p)
{
    p.beat = jmax (0.0, p.beat);
    p.value = clampValue (lane.target, p.value);
    if (isDiscrete (lane.target))
        p.shape = AutoShape::step;
    auto it = std::upper_bound (lane.points.begin(), lane.points.end(), p.beat,
                                [] (double b, const AutoPoint& q) { return b < q.beat; });
    const auto at = (int) (it - lane.points.begin());
    lane.points.insert (it, p);
    return at;
}

void removePoints (AutoLane& lane, const std::set<int>& indices)
{
    for (auto it = indices.rbegin(); it != indices.rend(); ++it)
        if (*it >= 0 && *it < (int) lane.points.size())
            lane.points.erase (lane.points.begin() + *it);
}

std::set<int> movePoints (AutoLane& lane, const std::set<int>& indices, double beats, float curveDelta)
{
    auto& pts = lane.points;
    const int n = (int) pts.size();
    std::set<int> chosen;
    for (int i : indices)
        if (i >= 0 && i < n)
            chosen.insert (i);
    if (chosen.empty())
        return chosen;

    // Keep the order: don't pass the nearest unchosen point on either side, nor beat 0.
    double lo = -1.0e12, hi = 1.0e12;
    for (int i : chosen)
    {
        lo = jmax (lo, -pts[(size_t) i].beat);
        for (int j = i - 1; j >= 0; --j)
            if (chosen.count (j) == 0) { lo = jmax (lo, pts[(size_t) j].beat - pts[(size_t) i].beat); break; }
        for (int j = i + 1; j < n; ++j)
            if (chosen.count (j) == 0) { hi = jmin (hi, pts[(size_t) j].beat - pts[(size_t) i].beat); break; }
    }
    const double d = lo <= hi ? jlimit (lo, hi, beats) : 0.0;
    const auto kind = lane.target.kind;
    for (int i : chosen)
    {
        auto& p = pts[(size_t) i];
        p.beat = jmax (0.0, p.beat + d);
        if (! exactlyEqual (curveDelta, 0.0f))
            p.value = clampValue (lane.target, fromCurve (kind, toCurve (kind, p.value) + curveDelta));
    }
    return chosen;
}

namespace
{
    /** The value just before a beat: what the lane plays as it arrives there. */
    float valueBefore (const AutoLane& lane, double beat)
    {
        const auto& pts = lane.points;
        auto it = std::lower_bound (pts.begin(), pts.end(), beat, [] (const AutoPoint& p, double b) { return p.beat < b; });
        if (it == pts.begin())
            return pts.empty() ? defaultValue (lane.target.kind) : pts.front().value;
        if (it == pts.end())
            return pts.back().value;
        const auto& a = *(it - 1);
        const auto& b = *it;
        const auto k = lane.target.kind;
        if (a.shape == AutoShape::step || isDiscrete (lane.target))
            return a.value;
        const double span = b.beat - a.beat;
        const float t = span > 0.0 ? (float) ((beat - a.beat) / span) : 1.0f;
        const float ca = toCurve (k, a.value), cb = toCurve (k, b.value);
        return fromCurve (k, ca + (cb - ca) * shapeAt (a.shape, a.tension, t));
    }
}

void replaceRange (AutoLane& lane, std::vector<AutoPoint> list, double from, double to)
{
    from = jmax (0.0, from);
    const bool toEnd = to < 0.0;
    if (! toEnd && to < from)
        std::swap (from, to);

    const bool hadPoints = ! lane.points.empty();
    const float atFrom = valueBefore (lane, from);
    const float atTo = toEnd ? 0.0f : lane.valueAt (to);
    bool pointAtTo = false;
    for (auto& p : lane.points)
        if (! toEnd && exactlyEqual (p.beat, to))
            pointAtTo = true;

    std::vector<AutoPoint> before, after;
    for (auto& p : lane.points)
    {
        if (p.beat < from)
            before.push_back (p);
        else if (! toEnd && p.beat >= to)
            after.push_back (p);
    }

    std::vector<AutoPoint> inside;
    for (auto& p : list)
        if (p.beat >= from && (toEnd || p.beat <= to))
            inside.push_back (p);
    std::stable_sort (inside.begin(), inside.end(), [] (const AutoPoint& a, const AutoPoint& b) { return a.beat < b.beat; });

    lane.points = before;
    // What was playing up to `from` stays as it was...
    if (hadPoints && (inside.empty() || inside.front().beat > from || ! exactlyEqual (inside.front().value, atFrom)))
        lane.points.push_back ({ from, atFrom, AutoShape::linear, 0.0f });
    for (auto& p : inside)
        lane.points.push_back (p);
    // ...and what was playing from `to` carries on (unless a new point sits right at `to`:
    // then that one carries on).
    if (hadPoints && ! toEnd && ! pointAtTo && (inside.empty() || ! exactlyEqual (inside.back().beat, to)))
        lane.points.push_back ({ to, atTo, AutoShape::linear, 0.0f });
    for (auto& p : after)
        lane.points.push_back (p);

    // A step into the range ends at `from`: the point before it keeps its own shape.
    sort (lane);
}

void clearRange (AutoLane& lane, double from, double to)
{
    replaceRange (lane, {}, from, to);
}

void ramp (AutoLane& lane, double from, double to, float start, float end, AutoShape shape, float tension)
{
    if (to < from)
    {
        std::swap (from, to);
        std::swap (start, end);
    }
    from = jmax (0.0, from);
    to = jmax (from, to);
    // Before the ramp the lane plays as it did; from its end it heads for the next point.
    const bool hadBefore = ! lane.points.empty() && lane.points.front().beat < from;
    const float atFrom = valueBefore (lane, from);
    std::vector<AutoPoint> kept;
    for (auto& p : lane.points)
        if (p.beat < from || p.beat > to)
            kept.push_back (p);
    lane.points = kept;
    if (hadBefore && ! exactlyEqual (atFrom, start))
        lane.points.push_back ({ from, atFrom, AutoShape::linear, 0.0f });
    lane.points.push_back ({ from, start, shape, tension });
    lane.points.push_back ({ to, end, AutoShape::linear, 0.0f });
    sort (lane);
}

std::set<int> pointsIn (const AutoLane& lane, double from, double to)
{
    if (to < from)
        std::swap (from, to);
    std::set<int> out;
    for (int i = 0; i < (int) lane.points.size(); ++i)
        if (lane.points[(size_t) i].beat >= from && lane.points[(size_t) i].beat <= to)
            out.insert (i);
    return out;
}

var toVar (const AutoLane& lane)
{
    if (! lane.isKnown())
    {
        // Written back as it was read, with the view state this Lathe can change.
        auto copy = JSON::parse (JSON::toString (lane.raw, true));
        if (auto* o = copy.getDynamicObject())
        {
            o->setProperty ("shown", lane.shown);
            o->setProperty ("height", lane.height);
        }
        return copy;
    }

    DynamicObject::Ptr o = new DynamicObject();
    DynamicObject::Ptr t = new DynamicObject();
    t->setProperty ("kind", kindId (lane.target.kind));
    if (lane.target.kind == AutoKind::send)
        t->setProperty ("bus", lane.target.bus);
    if (lane.target.kind == AutoKind::param)
    {
        t->setProperty ("plugin", lane.target.plugin);
        t->setProperty ("param", lane.target.param);
        if (lane.target.name.isNotEmpty())
            t->setProperty ("name", lane.target.name);
        if (lane.target.steps >= 2)
            t->setProperty ("steps", lane.target.steps);
    }
    o->setProperty ("target", var (t.get()));
    o->setProperty ("on", lane.on);
    o->setProperty ("shown", lane.shown);
    o->setProperty ("height", lane.height);

    Array<var> pts;
    for (auto& p : lane.points)
    {
        Array<var> a { p.beat, p.value };
        if (p.shape == AutoShape::step && ! isDiscrete (lane.target))
            a.add ("step");
        else if (p.shape == AutoShape::curve)
        {
            a.add ("curve");
            a.add (p.tension);
        }
        pts.add (var (a));
    }
    o->setProperty ("points", pts);
    return var (o.get());
}

AutoLane fromVar (const var& v)
{
    AutoLane lane;
    const auto target = v["target"];
    lane.target.kind = kindFromId (target["kind"].toString());
    lane.target.bus = target["bus"].toString();
    if (lane.target.kind == AutoKind::param)
    {
        lane.target.plugin = target["plugin"].toString();
        lane.target.param = target["param"].toString();
        lane.target.name = target["name"].toString();
        lane.target.steps = jlimit (0, 1 << 20, (int) target["steps"]);
        if (lane.target.steps < 2)
            lane.target.steps = 0;
    }
    lane.shown = v.hasProperty ("shown") ? (bool) v["shown"] : true;
    lane.height = v.hasProperty ("height") ? jlimit (28.0f, 240.0f, (float) (double) v["height"]) : 52.0f;
    if (lane.target.kind == AutoKind::unknown || (lane.target.kind == AutoKind::send && lane.target.bus.isEmpty())
        || (lane.target.kind == AutoKind::param && (lane.target.plugin.isEmpty() || lane.target.param.isEmpty())))
    {
        lane.target.kind = AutoKind::unknown;
        lane.raw = JSON::parse (JSON::toString (v, true));
        lane.on = v.hasProperty ("on") ? (bool) v["on"] : true;
        return lane;
    }

    lane.on = v.hasProperty ("on") ? (bool) v["on"] : true;
    if (auto* pts = v["points"].getArray())
    {
        for (auto& pv : *pts)
        {
            auto* a = pv.getArray();
            if (a == nullptr || a->size() < 2)
                continue;
            AutoPoint p;
            p.beat = (double) (*a)[0];
            p.value = (float) (double) (*a)[1];
            if (! std::isfinite (p.beat) || ! std::isfinite (p.value))
                continue;
            if (a->size() >= 3)
            {
                const auto s = (*a)[2].toString();
                p.shape = s == "step" ? AutoShape::step : s == "curve" ? AutoShape::curve : AutoShape::linear;
                if (a->size() >= 4)
                    p.tension = (float) (double) (*a)[3];
            }
            lane.points.push_back (p);
        }
    }
    sort (lane);
    return lane;
}
} // namespace automation

//==============================================================================
float AutoLane::valueAt (double beat) const
{
    const auto k = target.kind;
    if (points.empty())
        return automation::defaultValue (k);
    auto it = std::upper_bound (points.begin(), points.end(), beat, [] (double b, const AutoPoint& p) { return b < p.beat; });
    if (it == points.begin())
        return points.front().value;
    if (it == points.end())
        return points.back().value;
    const auto& a = *(it - 1);
    const auto& b = *it;
    if (a.shape == AutoShape::step || automation::isDiscrete (target))
        return a.value;
    const double span = b.beat - a.beat;
    const float t = span > 0.0 ? (float) ((beat - a.beat) / span) : 1.0f;
    const float ca = automation::toCurve (k, a.value), cb = automation::toCurve (k, b.value);
    return automation::fromCurve (k, ca + (cb - ca) * automation::shapeAt (a.shape, a.tension, t));
}

bool AutoLane::sameContent (const AutoLane& o) const
{
    if (target != o.target || on != o.on)
        return false;
    if (! isKnown())
        return JSON::toString (raw, true) == JSON::toString (o.raw, true);
    return points == o.points;
}

//==============================================================================
AutoCurve AutoCurve::compile (const AutoLane& lane, double samplesPerBeat, double declick)
{
    AutoCurve c;
    c.kind = lane.target.kind;
    const auto k = lane.target.kind;
    const bool discrete = automation::isDiscrete (lane.target);
    const auto& pts = lane.points;

    for (size_t i = 0; i < pts.size(); ++i)
    {
        const auto& p = pts[i];
        const double x = p.beat * samplesPerBeat;
        const float y = automation::toCurve (k, p.value);
        const auto shape = discrete ? AutoShape::step : p.shape;

        if (c.nodes.empty())
        {
            c.nodes.push_back ({ x, y, shape, p.tension });
            continue;
        }

        auto& prev = c.nodes.back();
        const double nextX = i + 1 < pts.size() ? pts[i + 1].beat * samplesPerBeat : 1.0e300;
        if (prev.shape == AutoShape::step || x - prev.x < declick)
        {
            // A step (or a jump): hold until here, then ramp over the declick.
            double start = jmax (x, prev.x);
            if (prev.shape == AutoShape::step)
            {
                const float held = prev.y;
                prev.shape = AutoShape::linear;
                if (start > prev.x)
                    c.nodes.push_back ({ start, held, AutoShape::linear, 0.0f });
            }
            double end = start + declick;
            end = jmin (end, jmax (start, nextX));
            if (end <= c.nodes.back().x)
            {
                // No room (declick 0, or the next point is right here): an instant change.
                c.nodes.push_back ({ c.nodes.back().x, y, shape, p.tension });
            }
            else
                c.nodes.push_back ({ end, y, shape, p.tension });
        }
        else
            c.nodes.push_back ({ x, y, shape, p.tension });
    }
    // The last node's shape doesn't matter (nothing comes after); make it plain.
    if (! c.nodes.empty())
        c.nodes.back().shape = AutoShape::linear;
    return c;
}

float AutoCurve::valueAt (double x) const noexcept
{
    if (nodes.empty())
        return 0.0f;
    auto it = std::upper_bound (nodes.begin(), nodes.end(), x, [] (double v, const Node& n) { return v < n.x; });
    if (it == nodes.begin())
        return nodes.front().y;
    if (it == nodes.end())
        return nodes.back().y;
    const auto& a = *(it - 1);
    const auto& b = *it;
    if (a.shape == AutoShape::step)
        return a.y;
    const double span = b.x - a.x;
    const float t = span > 0.0 ? (float) ((x - a.x) / span) : 1.0f;
    return a.y + (b.y - a.y) * automation::shapeAt (a.shape, a.tension, t);
}

void AutoCurve::fill (double x0, int len, float* out) const noexcept
{
    if (nodes.empty())
    {
        FloatVectorOperations::clear (out, len);
        return;
    }
    // The node at or before x0, then walk forward.
    auto it = std::upper_bound (nodes.begin(), nodes.end(), x0, [] (double v, const Node& n) { return v < n.x; });
    size_t i = (size_t) (it - nodes.begin());   // nodes[i] is the first node after x0
    const size_t count = nodes.size();
    for (int n = 0; n < len; ++n)
    {
        const double x = x0 + n;
        while (i < count && nodes[i].x <= x)
            ++i;
        if (i == 0)
            out[n] = nodes.front().y;
        else if (i == count)
            out[n] = nodes.back().y;
        else
        {
            const auto& a = nodes[i - 1];
            const auto& b = nodes[i];
            if (a.shape == AutoShape::step)
                out[n] = a.y;
            else
            {
                const double span = b.x - a.x;
                const float t = span > 0.0 ? (float) ((x - a.x) / span) : 1.0f;
                out[n] = a.y + (b.y - a.y) * automation::shapeAt (a.shape, a.tension, t);
            }
        }
    }
}

bool AutoCurve::isFlat (double x0, int len) const noexcept
{
    const size_t count = nodes.size();
    if (count < 2)
        return true;
    const double x1 = x0 + len - 1;
    // The last node at or before x0 (or the first), up to the first node after x1.
    auto it = std::upper_bound (nodes.begin(), nodes.end(), x0, [] (double v, const Node& n) { return v < n.x; });
    size_t from = it == nodes.begin() ? 0 : (size_t) (it - nodes.begin()) - 1;
    if (from == count - 1)
        return true;
    const float y = nodes[from].y;
    for (size_t j = from + 1; j < count; ++j)
    {
        if (! exactlyEqual (nodes[j].y, y))
            return false;
        if (nodes[j].x > x1)
            break;
    }
    return true;
}
} // namespace lathe
