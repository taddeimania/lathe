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
        case AutoKind::tempo: return (float) kMinTempo;
        default:             return 0.0f;
    }
}

float maxValue (AutoKind k) noexcept
{
    switch (k)
    {
        case AutoKind::volume: case AutoKind::send: return 6.0f;
        case AutoKind::tempo: return (float) kMaxTempo;
        default: return 1.0f;
    }
}

float defaultValue (AutoKind k) noexcept
{
    return k == AutoKind::send ? kSilenceDb : k == AutoKind::tempo ? 120.0f : 0.0f;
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
    if (k == AutoKind::tempo)   // even in BPM
        return (float) ((v - kMinTempo) / (kMaxTempo - kMinTempo));
    return (k == AutoKind::volume || k == AutoKind::send) ? dbToFaderPos (v) : v;
}

float fromCurve (AutoKind k, float c) noexcept
{
    if (k == AutoKind::volume || k == AutoKind::send)
        return faderPosToDb (jlimit (0.0f, 1.0f, c));
    if (k == AutoKind::tempo)
        return clampValue (k, (float) (kMinTempo + (kMaxTempo - kMinTempo) * (double) c));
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
        case AutoKind::tempo:
            return String ((double) v, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + " BPM";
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

    if (k == AutoKind::tempo)
    {
        s = s.replace ("bpm", "").trim();
        if (! s.containsOnly (".0123456789") || ! s.containsAnyOf ("0123456789"))
            return false;
        out = clampValue (k, s.getFloatValue());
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
        case AutoKind::tempo:  return "Tempo";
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
        case AutoKind::tempo:  return "tempo";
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
    // "tempo" isn't one a track can have: see tempoLaneFromVar.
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

//==============================================================================
// Ranges
std::vector<AutoPoint> pointsOver (const AutoLane& lane, double from, double to)
{
    std::vector<AutoPoint> out;
    if (lane.points.empty() || to <= from)
        return out;

    // The segment's shape at a beat: the point before it's.
    auto shapeAt = [&] (double beat, AutoShape& shape, float& tension)
    {
        shape = AutoShape::linear;
        tension = 0.0f;
        for (auto& p : lane.points)
        {
            if (p.beat > beat)
                break;
            shape = p.shape;
            tension = p.tension;
        }
    };

    bool atFrom = false, atTo = false;
    for (auto& p : lane.points)
    {
        atFrom = atFrom || exactlyEqual (p.beat, from);
        atTo = atTo || exactlyEqual (p.beat, to);
    }
    if (! atFrom)
    {
        AutoPoint p { from, lane.valueAt (from), AutoShape::linear, 0.0f };
        shapeAt (from, p.shape, p.tension);
        out.push_back (p);
    }
    for (auto& p : lane.points)
        if (p.beat >= from && p.beat <= to)
            out.push_back (p);
    if (! atTo)
        out.push_back ({ to, lane.valueAt (to), AutoShape::linear, 0.0f });
    for (auto& p : out)
        p.beat -= from;
    return out;
}

namespace
{
    /** The part of a region from `at` on, its waveform staying where it was. */
    LfoRegion lfoFrom (const LfoRegion& r, double at, double beatsPerBar, const TempoMap& tempo)
    {
        auto right = r;
        if (at > r.start)
        {
            const double cycles = lfoCyclesAt (r, at, beatsPerBar, tempo) + r.phase;
            right.phase = (float) (cycles - std::floor (cycles));
            if (right.phase >= 1.0f)
                right.phase = 0.0f;
            right.start = at;
        }
        return right;
    }
}

std::vector<LfoRegion> lfosOver (const AutoLane& lane, double from, double to, double beatsPerBar, const TempoMap& tempo)
{
    std::vector<LfoRegion> out;
    for (auto& r : lane.lfos)
    {
        if (r.end <= from || r.start >= to)
            continue;
        auto part = lfoFrom (r, from, beatsPerBar, tempo);
        part.end = jmin (part.end, to);
        if (part.end - part.start < kLfoMinBeats - 1.0e-9)
            continue;
        part.start -= from;
        part.end -= from;
        out.push_back (part);
    }
    return out;
}

bool cutLfos (AutoLane& lane, double from, double to, double beatsPerBar, const TempoMap& tempo)
{
    bool changed = false;
    std::vector<LfoRegion> kept;
    for (auto& r : lane.lfos)
    {
        if (r.end <= from || r.start >= to)
        {
            kept.push_back (r);
            continue;
        }
        changed = true;
        if (r.start < from)
        {
            auto left = r;
            left.end = from;
            if (left.end - left.start >= kLfoMinBeats - 1.0e-9)
                kept.push_back (left);
        }
        if (r.end > to)
        {
            auto right = lfoFrom (r, to, beatsPerBar, tempo);
            if (right.end - right.start >= kLfoMinBeats - 1.0e-9)
                kept.push_back (right);
        }
    }
    if (changed)
    {
        lane.lfos = kept;
        sortLfos (lane);
    }
    return changed;
}

//==============================================================================
// LFO regions
String lfoShapeId (LfoShape s)
{
    switch (s)
    {
        case LfoShape::sine:         return "sine";
        case LfoShape::triangle:     return "triangle";
        case LfoShape::sawUp:        return "saw_up";
        case LfoShape::sawDown:      return "saw_down";
        case LfoShape::square:       return "square";
        case LfoShape::randomSteps:  return "random";
        case LfoShape::smoothRandom: return "smooth_random";
    }
    return "sine";
}

bool lfoShapeFromId (const String& text, LfoShape& out)
{
    const auto s = text.trim().toLowerCase().replaceCharacters (" -", "__");
    if (s == "sine" || s == "sin")                                        { out = LfoShape::sine; return true; }
    if (s == "triangle" || s == "tri")                                    { out = LfoShape::triangle; return true; }
    if (s == "saw_up" || s == "saw" || s == "ramp_up" || s == "sawup")    { out = LfoShape::sawUp; return true; }
    if (s == "saw_down" || s == "ramp_down" || s == "sawdown")            { out = LfoShape::sawDown; return true; }
    if (s == "square" || s == "pulse")                                    { out = LfoShape::square; return true; }
    if (s == "random" || s == "random_steps" || s == "s&h" || s == "sample_and_hold" || s == "s_h")
                                                                          { out = LfoShape::randomSteps; return true; }
    if (s == "smooth_random" || s == "smooth")                            { out = LfoShape::smoothRandom; return true; }
    return false;
}

String lfoShapeName (LfoShape s)
{
    switch (s)
    {
        case LfoShape::sine:         return "Sine";
        case LfoShape::triangle:     return "Triangle";
        case LfoShape::sawUp:        return "Saw Up";
        case LfoShape::sawDown:      return "Saw Down";
        case LfoShape::square:       return "Square";
        case LfoShape::randomSteps:  return "Random Steps";
        case LfoShape::smoothRandom: return "Smooth Random";
    }
    return "Sine";
}

String lfoDirectionId (LfoDirection d)
{
    return d == LfoDirection::above ? "above" : d == LfoDirection::below ? "below" : "around";
}

bool lfoDirectionFromId (const String& text, LfoDirection& out)
{
    const auto s = text.trim().toLowerCase();
    if (s == "around" || s == "both" || s == "centre" || s == "center") { out = LfoDirection::around; return true; }
    if (s == "above" || s == "up")                                      { out = LfoDirection::above; return true; }
    if (s == "below" || s == "down")                                    { out = LfoDirection::below; return true; }
    return false;
}

namespace
{
    const char* const kRateBases[] = { "1/32", "1/16", "1/8", "1/4", "1/2", "1bar", "2bar", "4bar", "8bar" };

    double baseBeats (const String& b, double beatsPerBar)
    {
        if (b == "1/32") return 0.125;
        if (b == "1/16") return 0.25;
        if (b == "1/8")  return 0.5;
        if (b == "1/4")  return 1.0;
        if (b == "1/2")  return 2.0;
        if (b.endsWith ("bar"))
        {
            const int n = b.upToFirstOccurrenceOf ("bar", false, false).getIntValue();
            if (n == 1 || n == 2 || n == 4 || n == 8)
                return n * beatsPerBar;
        }
        return 0.0;
    }

    /** Values -1..1 from the seed and the cycle's number: the same every time. */
    float lfoRandom (uint32 seed, int64 cycle) noexcept
    {
        uint64 z = (uint64) seed * 0x9E3779B97F4A7C15ull + (uint64) cycle * 0xD1B54A32D192ED03ull + 0x94D049BB133111EBull;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        z ^= z >> 31;
        return (float) ((double) (z >> 11) * (1.0 / 9007199254740992.0) * 2.0 - 1.0);
    }
}

const StringArray& lfoRateIds()
{
    static const StringArray ids = []
    {
        StringArray a;
        for (auto* b : kRateBases)
        {
            a.add (String (b) + "t");
            a.add (b);
            a.add (String (b) + "d");
        }
        return a;
    }();
    return ids;
}

double lfoRateBeats (const String& id, double beatsPerBar)
{
    if (! lfoRateIds().contains (id))
        return 0.0;
    const bool dotted = id.endsWith ("d") && ! id.endsWith ("bar");
    const bool triplet = id.endsWith ("t");
    const auto base = dotted || triplet ? id.dropLastCharacters (1) : id;
    const double b = baseBeats (base, beatsPerBar > 0.0 ? beatsPerBar : 4.0);
    return dotted ? b * 1.5 : triplet ? b * 2.0 / 3.0 : b;
}

String lfoRateName (const String& id)
{
    if (! lfoRateIds().contains (id))
        return id;
    const bool dotted = id.endsWith ("d") && ! id.endsWith ("bar");
    const bool triplet = id.endsWith ("t");
    auto base = dotted || triplet ? id.dropLastCharacters (1) : id;
    if (base.endsWith ("bar"))
    {
        const int n = base.getIntValue();
        base = String (n) + (n == 1 ? " bar" : " bars");
    }
    return base + (dotted ? " dotted" : triplet ? " triplet" : "");
}

bool parseLfoRate (const String& text, LfoRegion& r)
{
    auto s = text.trim().toLowerCase();
    if (s.endsWith ("hz"))
    {
        const auto num = s.dropLastCharacters (2).trim();
        if (! num.containsOnly (".0123456789") || ! num.containsAnyOf ("0123456789"))
            return false;
        r.synced = false;
        r.hz = jlimit (kLfoMinHz, kLfoMaxHz, num.getFloatValue());
        return true;
    }
    s = s.replace ("dotted", "d").replace ("dot", "d").replace ("triplets", "t").replace ("triplet", "t")
         .replace ("bars", "bar").replace ("measures", "bar").replace ("measure", "bar").removeCharacters (" .");
    if (s.endsWith ("bard"))   // "2 bars dotted" reads as "2bard": no dotted bars
        return false;
    if (lfoRateIds().contains (s))
    {
        r.synced = true;
        r.rate = s;
        return true;
    }
    return false;
}

String lfoRateText (const LfoRegion& r)
{
    if (r.synced)
        return lfoRateName (r.rate);
    return String (r.hz, r.hz < 1.0f ? 3 : 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + " Hz";
}

double lfoPeriodBeats (const LfoRegion& r, double beatsPerBar, double tempo)
{
    if (r.synced)
    {
        const double b = lfoRateBeats (r.rate, beatsPerBar);
        return b > 0.0 ? b : 0.5;
    }
    return jmax (1.0e-6, tempo) / (60.0 * (double) jlimit (kLfoMinHz, kLfoMaxHz, r.hz));
}

double lfoCyclesAt (const LfoRegion& r, double beat, double beatsPerBar, const TempoMap& tempo)
{
    if (r.synced || tempo.isConstant())
        return (beat - r.start) / lfoPeriodBeats (r, beatsPerBar, tempo.startBpm());
    return tempo.secondsBetween (r.start, beat) * (double) jlimit (kLfoMinHz, kLfoMaxHz, r.hz);
}

double lfoBeatAt (const LfoRegion& r, double cycles, double beatsPerBar, const TempoMap& tempo)
{
    if (r.synced || tempo.isConstant())
        return r.start + cycles * lfoPeriodBeats (r, beatsPerBar, tempo.startBpm());
    return r.start + tempo.beatsForSeconds (r.start, cycles / (double) jlimit (kLfoMinHz, kLfoMaxHz, r.hz));
}

float lfoWave (const LfoRegion& r, double cycles, double edge) noexcept
{
    const double whole = std::floor (cycles);
    const auto c = (int64) whole;
    const double p = cycles - whole;   // 0..1
    edge = jlimit (0.0, 0.25, edge);
    switch (r.shape)
    {
        case LfoShape::sine:
            return (float) std::sin (MathConstants<double>::twoPi * p);
        case LfoShape::triangle:
            return (float) (p < 0.25 ? 4.0 * p : p < 0.75 ? 2.0 - 4.0 * p : 4.0 * p - 4.0);
        case LfoShape::sawUp:
            if (edge > 0.0 && p < edge)
                return (float) (1.0 + ((2.0 * edge - 1.0) - 1.0) * (p / edge));
            return (float) (2.0 * p - 1.0);
        case LfoShape::sawDown:
            if (edge > 0.0 && p < edge)
                return (float) (-1.0 + ((1.0 - 2.0 * edge) + 1.0) * (p / edge));
            return (float) (1.0 - 2.0 * p);
        case LfoShape::square:
        {
            const double w = jlimit (0.05, 0.95, (double) r.width);
            const double e = jmin (edge, 0.5 * jmin (w, 1.0 - w));
            if (e > 0.0 && p < e)
                return (float) (-1.0 + 2.0 * p / e);
            if (p < w)
                return 1.0f;
            if (e > 0.0 && p < w + e)
                return (float) (1.0 - 2.0 * (p - w) / e);
            return -1.0f;
        }
        case LfoShape::randomSteps:
        {
            const float now = lfoRandom (r.seed, c);
            if (edge > 0.0 && p < edge)
            {
                const float was = lfoRandom (r.seed, c - 1);
                return was + (now - was) * (float) (p / edge);
            }
            return now;
        }
        case LfoShape::smoothRandom:
        {
            const float a = lfoRandom (r.seed, c), b = lfoRandom (r.seed, c + 1);
            return a + (b - a) * (float) (0.5 - 0.5 * std::cos (MathConstants<double>::pi * p));
        }
    }
    return 0.0f;
}

float curveMin (AutoKind k) noexcept   { return k == AutoKind::pan ? -1.0f : 0.0f; }
float curveMax (AutoKind) noexcept     { return 1.0f; }

int curveSteps (const AutoTarget& t) noexcept
{
    if (t.kind == AutoKind::mute)
        return 2;
    return t.kind == AutoKind::param && t.steps >= 2 ? t.steps : 0;
}

float lfoApply (const AutoTarget& t, const LfoRegion& r, float base, float wave, float amount) noexcept
{
    const float lo = curveMin (t.kind), hi = curveMax (t.kind), span = hi - lo;
    const float depth = jlimit (0.0f, 1.0f, r.depth) * span * amount;
    float offset = 0.0f;
    switch (r.direction)
    {
        case LfoDirection::around: offset = wave * depth * 0.5f; break;
        case LfoDirection::above:  offset = (wave + 1.0f) * 0.5f * depth; break;
        case LfoDirection::below:  offset = -(wave + 1.0f) * 0.5f * depth; break;
    }
    float y = jlimit (lo, hi, base + offset);
    if (const int n = curveSteps (t); n >= 2)
    {
        const float m = (float) (n - 1);
        y = lo + span * (float) roundToInt ((y - lo) / span * m) / m;
    }
    return y;
}

void sortLfos (AutoLane& lane)
{
    auto& v = lane.lfos;
    for (auto& r : v)
    {
        if (! std::isfinite (r.start)) r.start = 0.0;
        if (! std::isfinite (r.end)) r.end = r.start + kLfoMinBeats;
        if (r.end < r.start) std::swap (r.start, r.end);
        r.start = jmax (0.0, r.start);
        r.end = jmax (r.start + kLfoMinBeats, r.end);
        r.depth = std::isfinite (r.depth) ? jlimit (0.0f, 1.0f, r.depth) : 0.5f;
        r.phase = std::isfinite (r.phase) ? r.phase - std::floor (r.phase) : 0.0f;
        if (r.phase >= 1.0f) r.phase = 0.0f;
        r.width = std::isfinite (r.width) ? jlimit (0.05f, 0.95f, r.width) : 0.5f;
        r.hz = std::isfinite (r.hz) ? jlimit (kLfoMinHz, kLfoMaxHz, r.hz) : 1.0f;
        if (! lfoRateIds().contains (r.rate)) r.rate = "1/8";
    }
    std::stable_sort (v.begin(), v.end(), [] (const LfoRegion& a, const LfoRegion& b) { return a.start < b.start; });
    std::vector<LfoRegion> out;
    for (auto& r : v)
    {
        auto q = r;
        if (! out.empty() && q.start < out.back().end)
            q.start = out.back().end;
        if (q.end - q.start >= kLfoMinBeats - 1.0e-9)
            out.push_back (q);
    }
    v = out;
}

LfoRegion defaultLfo (const AutoTarget& target, double start, double end)
{
    LfoRegion r;
    r.start = start;
    r.end = end;
    r.depth = isDiscrete (target) ? 1.0f : 0.3f;
    if (target.kind == AutoKind::mute)
    {
        r.shape = LfoShape::square;
        r.direction = LfoDirection::above;
    }
    rerollLfo (r);
    return r;
}

int addLfo (AutoLane& lane, LfoRegion r, double beatsPerBar, const TempoMap& tempo)
{
    if (r.end < r.start)
        std::swap (r.start, r.end);
    r.start = jmax (0.0, r.start);
    if (r.end - r.start < kLfoMinBeats - 1.0e-9)
        return -1;
    const double from = r.start, to = r.end;
    std::vector<LfoRegion> kept;
    for (auto& q : lane.lfos)
    {
        if (q.end <= from || q.start >= to)
        {
            kept.push_back (q);
            continue;
        }
        if (q.start < from)
        {
            auto left = q;
            left.end = from;
            if (left.end - left.start >= kLfoMinBeats - 1.0e-9)
                kept.push_back (left);
        }
        if (q.end > to)
        {
            // The part after the new one keeps its waveform where it was.
            auto right = q;
            const double cycles = lfoCyclesAt (q, to, beatsPerBar, tempo) + q.phase;
            right.phase = (float) (cycles - std::floor (cycles));
            right.start = to;
            if (right.end - right.start >= kLfoMinBeats - 1.0e-9)
                kept.push_back (right);
        }
    }
    kept.push_back (r);
    lane.lfos = kept;
    sortLfos (lane);
    for (int i = 0; i < (int) lane.lfos.size(); ++i)
        if (exactlyEqual (lane.lfos[(size_t) i].start, from))
            return i;
    return -1;
}

void setLfoSpan (AutoLane& lane, int index, double start, double end)
{
    auto& v = lane.lfos;
    if (index < 0 || index >= (int) v.size())
        return;
    if (end < start)
        std::swap (start, end);
    const double lo = index > 0 ? v[(size_t) index - 1].end : 0.0;
    const double hi = index + 1 < (int) v.size() ? v[(size_t) index + 1].start : 1.0e12;
    start = jlimit (lo, hi, start);
    end = jlimit (lo, hi, end);
    if (end - start < kLfoMinBeats)
    {
        end = jmin (hi, start + kLfoMinBeats);
        start = jmax (lo, end - kLfoMinBeats);
    }
    v[(size_t) index].start = start;
    v[(size_t) index].end = end;
    sortLfos (lane);
}

void removeLfo (AutoLane& lane, int index)
{
    if (index >= 0 && index < (int) lane.lfos.size())
        lane.lfos.erase (lane.lfos.begin() + index);
}

void flattenLfo (AutoLane& lane, int index, double beatsPerBar, const TempoMap& tempo)
{
    if (index < 0 || index >= (int) lane.lfos.size())
        return;
    const auto r = lane.lfos[(size_t) index];
    const auto kind = lane.target.kind;
    // What plays at a beat with this region over the line (left: just before it, at a jump).
    auto played = [&] (double beat, bool left)
    {
        const float line = lane.valueAt (beat);
        double cycles = lfoCyclesAt (r, beat, beatsPerBar, tempo) + r.phase;
        if (left)
            cycles -= 1.0e-9;
        return fromCurve (kind, lfoApply (lane.target, r, toCurve (kind, line), lfoWave (r, cycles, 0.0)));
    };

    std::vector<AutoPoint> list;
    if (isDiscrete (lane.target))
    {
        // Step points where the value changes, found to a tiny fraction of a beat.
        double step = lfoPeriodBeats (r, beatsPerBar, tempo.bpmRange (r.start, r.end).getStart()) / 64.0;
        step = jmax (step, (r.end - r.start) / 20000.0);
        float was = played (r.start, false);
        list.push_back ({ r.start, was, AutoShape::step, 0.0f });
        for (double b = r.start; b < r.end;)
        {
            const double next = jmin (r.end, b + step);
            const float v = next < r.end ? played (next, false) : played (r.end, true);
            if (! exactlyEqual (v, was))
            {
                double a = b, z = next;
                for (int k = 0; k < 40 && z - a > 1.0e-7; ++k)
                {
                    const double m = 0.5 * (a + z);
                    if (exactlyEqual (played (m, false), was)) a = m; else z = m;
                }
                if (z < r.end)
                    list.push_back ({ z, v, AutoShape::step, 0.0f });
                was = v;
            }
            b = next;
        }
    }
    else
    {
        // Points through each cycle, a jump at each of the shape's own jumps, and one at each
        // of the line's points (so riding a bend or a corner stays close).
        int perCycle = 24;
        if (r.shape == LfoShape::triangle || r.shape == LfoShape::sawUp || r.shape == LfoShape::sawDown || r.shape == LfoShape::square)
            perCycle = 16;
        if (r.shape == LfoShape::randomSteps)
            perCycle = 8;
        const double c0 = r.phase, c1 = r.phase + lfoCyclesAt (r, r.end, beatsPerBar, tempo);
        while ((c1 - c0) * perCycle > 6000.0 && perCycle > 4)
            perCycle /= 2;
        struct Mark { double cycles; bool jump; };
        std::vector<Mark> marks;
        for (double k = std::floor (c0 * perCycle) + 1.0; k / perCycle < c1; k += 1.0)
            marks.push_back ({ k / perCycle, false });
        const bool jumpsAtStart = r.shape == LfoShape::sawUp || r.shape == LfoShape::sawDown || r.shape == LfoShape::square
                                  || r.shape == LfoShape::randomSteps;
        if (jumpsAtStart)
            for (double k = std::floor (c0) + 1.0; k < c1; k += 1.0)
                marks.push_back ({ k, true });
        if (r.shape == LfoShape::square)
        {
            const double w = jlimit (0.05, 0.95, (double) r.width);
            for (double k = std::floor (c0); k + w < c1; k += 1.0)
                if (k + w > c0)
                    marks.push_back ({ k + w, true });
        }
        for (auto& p : lane.points)
            if (p.beat > r.start && p.beat < r.end)
                marks.push_back ({ lfoCyclesAt (r, p.beat, beatsPerBar, tempo) + r.phase, false });
        std::stable_sort (marks.begin(), marks.end(), [] (const Mark& a, const Mark& b) { return a.cycles < b.cycles; });
        // A plain mark on a jump would sit on the wrong side of it: the jump has both sides.
        std::vector<double> jumps;
        for (auto& m : marks)
            if (m.jump)
                jumps.push_back (m.cycles);
        marks.erase (std::remove_if (marks.begin(), marks.end(), [&] (const Mark& m)
        {
            if (m.jump)
                return false;
            auto it = std::lower_bound (jumps.begin(), jumps.end(), m.cycles - 1.0e-9);
            return it != jumps.end() && *it <= m.cycles + 1.0e-9;
        }), marks.end());

        list.push_back ({ r.start, played (r.start, false), AutoShape::linear, 0.0f });
        double lastBeat = r.start;
        for (auto& m : marks)
        {
            const double beat = lfoBeatAt (r, m.cycles - r.phase, beatsPerBar, tempo);
            if (beat <= r.start || beat >= r.end)
                continue;
            if (m.jump)
            {
                list.push_back ({ beat, played (beat, true), AutoShape::linear, 0.0f });
                list.push_back ({ beat, played (beat, false), AutoShape::linear, 0.0f });
            }
            else if (beat - lastBeat > 1.0e-6)
                list.push_back ({ beat, played (beat, false), AutoShape::linear, 0.0f });
            lastBeat = beat;
        }
        list.push_back ({ r.end, played (r.end, true), AutoShape::linear, 0.0f });
    }
    // Back to the line at the end (the region's value stops there).
    list.push_back ({ r.end, lane.valueAt (r.end), isDiscrete (lane.target) ? AutoShape::step : AutoShape::linear, 0.0f });

    // A bend that runs across either edge would change shape once a point splits it: follow
    // the rest of it with points too, out to the bend's own ends.
    double from = r.start, to = r.end;
    if (! isDiscrete (lane.target))
    {
        const auto& pts = lane.points;
        auto bendAround = [&] (double beat) -> int
        {
            for (int i = (int) pts.size() - 2; i >= 0; --i)
                if (pts[(size_t) i].beat < beat && pts[(size_t) i + 1].beat > beat)
                    return pts[(size_t) i].shape == AutoShape::curve ? i : -1;
            return -1;
        };
        auto follow = [&] (double a, double b, bool withA)
        {
            constexpr int n = 48;
            for (int k = withA ? 0 : 1; k < n; ++k)
            {
                const double beat = a + (b - a) * k / n;
                list.push_back ({ beat, lane.valueAt (beat), AutoShape::linear, 0.0f });
            }
        };
        if (const int i = bendAround (r.start); i >= 0)
        {
            from = pts[(size_t) i].beat;
            follow (from, r.start, true);
        }
        if (const int i = bendAround (r.end); i >= 0)
        {
            to = pts[(size_t) i + 1].beat;   // that point stays; the bend up to it becomes points
            follow (r.end, to, false);
        }
        std::stable_sort (list.begin(), list.end(), [] (const AutoPoint& a, const AutoPoint& b) { return a.beat < b.beat; });
    }
    removeLfo (lane, index);
    replaceRange (lane, list, from, to);
}

void rerollLfo (LfoRegion& r)
{
    const auto old = r.seed;
    do
        r.seed = (uint32) Random::getSystemRandom().nextInt();
    while (r.seed == old);
}

namespace
{
    const std::set<String>& knownLfoKeys()
    {
        static const std::set<String> keys { "start", "end", "shape", "rate", "hz", "depth", "phase", "width", "direction", "seed" };
        return keys;
    }
}

var lfoToVar (const LfoRegion& r)
{
    DynamicObject::Ptr o = new DynamicObject();
    if (auto* x = r.extras.getDynamicObject())
        for (auto& p : x->getProperties())
            if (knownLfoKeys().count (p.name.toString()) == 0)
                o->setProperty (p.name, p.value);
    o->setProperty ("start", r.start);
    o->setProperty ("end", r.end);
    o->setProperty ("shape", lfoShapeId (r.shape));
    if (r.synced)
        o->setProperty ("rate", r.rate);
    else
        o->setProperty ("hz", r.hz);
    o->setProperty ("depth", r.depth);
    if (! exactlyEqual (r.phase, 0.0f))
        o->setProperty ("phase", r.phase);
    if (r.shape == LfoShape::square || ! exactlyEqual (r.width, 0.5f))
        o->setProperty ("width", r.width);
    o->setProperty ("direction", lfoDirectionId (r.direction));
    o->setProperty ("seed", (int64) r.seed);
    return var (o.get());
}

LfoRegion lfoFromVar (const var& v)
{
    LfoRegion r;
    r.start = (double) v.getProperty ("start", 0.0);
    r.end = (double) v.getProperty ("end", r.start + 4.0);
    lfoShapeFromId (v.getProperty ("shape", "sine").toString(), r.shape);
    if (v.hasProperty ("hz"))
    {
        r.synced = false;
        r.hz = (float) (double) v["hz"];
    }
    else
    {
        r.synced = true;
        r.rate = v.getProperty ("rate", "1/8").toString();
    }
    r.depth = (float) (double) v.getProperty ("depth", 0.5);
    r.phase = (float) (double) v.getProperty ("phase", 0.0);
    r.width = (float) (double) v.getProperty ("width", 0.5);
    lfoDirectionFromId (v.getProperty ("direction", "around").toString(), r.direction);
    r.seed = (uint32) (int64) v.getProperty ("seed", 1);
    DynamicObject::Ptr extra = new DynamicObject();
    if (auto* o = v.getDynamicObject())
        for (auto& p : o->getProperties())
            if (knownLfoKeys().count (p.name.toString()) == 0)
                extra->setProperty (p.name, p.value);
    if (! extra->getProperties().isEmpty())
        r.extras = var (extra.get());
    return r;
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
    if (auto* x = lane.extras.getDynamicObject())
        for (auto& p : x->getProperties())
            o->setProperty (p.name, p.value);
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
        // A tempo is written as it was typed (87.31, not the float's 87.30999756).
        Array<var> a { p.beat, lane.target.kind == AutoKind::tempo ? std::round ((double) p.value * 10000.0) / 10000.0 : (double) p.value };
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
    if (! lane.lfos.empty())
    {
        Array<var> regions;
        for (auto& r : lane.lfos)
            regions.add (lfoToVar (r));
        o->setProperty ("lfo", regions);
    }
    return var (o.get());
}

static AutoLane laneFromVar (const var& v, bool songTempo)
{
    AutoLane lane;
    const auto target = v["target"];
    lane.target.kind = songTempo ? AutoKind::tempo : kindFromId (target["kind"].toString());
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
    if (auto* regions = v["lfo"].getArray())
        for (auto& rv : *regions)
            if (rv.isObject())
                lane.lfos.push_back (lfoFromVar (rv));
    sortLfos (lane);
    // Keys a newer Lathe added are written back as they were.
    static const std::set<String> known { "target", "on", "shown", "height", "points", "lfo" };
    DynamicObject::Ptr extra = new DynamicObject();
    if (auto* o = v.getDynamicObject())
        for (auto& p : o->getProperties())
            if (known.count (p.name.toString()) == 0)
                extra->setProperty (p.name, p.value);
    if (! extra->getProperties().isEmpty())
        lane.extras = var (extra.get());
    return lane;
}

AutoLane fromVar (const var& v)   { return laneFromVar (v, false); }

AutoLane tempoLaneFromVar (const var& v)
{
    auto lane = laneFromVar (v, true);
    lane.lfos.clear();   // an LFO in Hz would depend on the tempo it makes
    return lane;
}

TempoMap tempoMap (const AutoLane& lane, double songTempo, double sampleRate)
{
    if (! lane.on || lane.points.empty())
        return TempoMap (songTempo, sampleRate);
    // Points hold floats: 87.31 has to come out as the tempo someone typed, not 87.30999756.
    auto bpmOf = [] (float v) { return std::round (jlimit (kMinTempo, kMaxTempo, (double) v) * 10000.0) / 10000.0; };
    const auto& pts = lane.points;
    std::vector<TempoMap::Line> lines;
    if (pts.front().beat > 0.0)
        lines.push_back ({ 0.0, bpmOf (pts.front().value), bpmOf (pts.front().value) });
    for (size_t i = 0; i < pts.size(); ++i)
    {
        const auto& p = pts[i];
        const double a = bpmOf (p.value);
        if (i + 1 == pts.size() || p.shape == AutoShape::step)
        {
            lines.push_back ({ p.beat, a, a });
            continue;
        }
        const double b = bpmOf (pts[i + 1].value), span = pts[i + 1].beat - p.beat;
        // A bend is cut into short lines.
        const int pieces = p.shape == AutoShape::curve && ! exactlyEqual (a, b) && span > 0.0 ? 64 : 1;
        double from = a;
        for (int k = 0; k < pieces; ++k)
        {
            const double t = (double) (k + 1) / pieces;
            const double to = k + 1 == pieces ? b : a + (b - a) * (double) shapeAt (p.shape, p.tension, (float) t);
            lines.push_back ({ p.beat + span * k / pieces, from, to });
            from = to;
        }
    }
    return TempoMap::withLines (std::move (lines), sampleRate);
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

float AutoLane::playedAt (double beat, double beatsPerBar, const TempoMap& tempo) const
{
    const float line = valueAt (beat);
    const int i = isKnown() ? lfoAt (beat) : -1;
    if (i < 0)
        return line;
    const auto& r = lfos[(size_t) i];
    const auto k = target.kind;
    const double cycles = automation::lfoCyclesAt (r, beat, beatsPerBar, tempo) + r.phase;
    return automation::fromCurve (k, automation::lfoApply (target, r, automation::toCurve (k, line), automation::lfoWave (r, cycles, 0.0)));
}

int AutoLane::lfoAt (double beat) const noexcept
{
    auto it = std::upper_bound (lfos.begin(), lfos.end(), beat, [] (double b, const LfoRegion& r) { return b < r.start; });
    if (it == lfos.begin())
        return -1;
    --it;
    return beat < it->end ? (int) (it - lfos.begin()) : -1;
}

bool LfoRegion::operator== (const LfoRegion& o) const
{
    return exactlyEqual (start, o.start) && exactlyEqual (end, o.end) && shape == o.shape && synced == o.synced
        && (synced ? rate == o.rate : exactlyEqual (hz, o.hz)) && exactlyEqual (depth, o.depth) && exactlyEqual (phase, o.phase)
        && exactlyEqual (width, o.width) && direction == o.direction && seed == o.seed
        && JSON::toString (extras, true) == JSON::toString (o.extras, true);
}

bool AutoLane::sameContent (const AutoLane& o) const
{
    if (target != o.target || on != o.on)
        return false;
    if (! isKnown())
        return JSON::toString (raw, true) == JSON::toString (o.raw, true);
    return points == o.points && lfos == o.lfos;
}

//==============================================================================
AutoCurve AutoCurve::compile (const AutoLane& lane, double samplesPerBeat, double declick, double beatsPerBar, double sampleRate)
{
    return compile (lane, TempoMap::withSamplesPerBeat (samplesPerBeat, sampleRate), declick, beatsPerBar);
}

namespace
{
    /** A lane's points on the curve's scale. Over a gradual change of tempo a line that's straight
        in beats isn't straight in samples, so there it's cut into pieces short enough to be. */
    struct CurvePoint { double beat; float y; AutoShape shape; float tension; };
    std::vector<CurvePoint> curvePoints (const AutoLane& lane, const TempoMap& map)
    {
        const auto k = lane.target.kind;
        const bool discrete = automation::isDiscrete (lane.target);
        const auto& pts = lane.points;
        std::vector<CurvePoint> out;
        for (size_t i = 0; i < pts.size(); ++i)
        {
            const auto& p = pts[i];
            const float y = automation::toCurve (k, p.value);
            const auto shape = discrete ? AutoShape::step : p.shape;
            out.push_back ({ p.beat, y, shape, p.tension });
            if (shape == AutoShape::step || i + 1 == pts.size() || map.isSteady (p.beat, pts[i + 1].beat))
                continue;
            const double end = pts[i + 1].beat;
            const float y1 = automation::toCurve (k, pts[i + 1].value);
            if (exactlyEqual (y, y1) || end <= p.beat)
                continue;
            out.back().shape = AutoShape::linear;
            auto add = [&] (double beat)
            {
                if (beat <= out.back().beat + 1.0e-6 || beat >= end - 1.0e-6)
                    return;
                const float t = (float) ((beat - p.beat) / (end - p.beat));
                out.push_back ({ beat, y + (y1 - y) * automation::shapeAt (shape, p.tension, t), AutoShape::linear, 0.0f });
            };
            const auto lines = map.lines();
            for (size_t l = 0; l < lines.size(); ++l)
            {
                const double a = jmax (p.beat, lines[l].beat);
                const double b = jmin (end, l + 1 < lines.size() ? lines[l + 1].beat : end);
                if (b <= a)
                    continue;
                // Enough pieces that each strays by less than a ten-thousandth of the way.
                int pieces = 1;
                if (! exactlyEqual (lines[l].from, lines[l].to))
                    pieces = (int) std::ceil (std::sqrt (1250.0 * std::abs (std::log (map.bpmAt (b) / map.bpmAt (a))))) + 1;
                if (shape == AutoShape::curve)
                    pieces = jmax (pieces, (int) std::ceil (128.0 * (b - a) / (end - p.beat)));
                for (int n = 0; n < pieces; ++n)
                    add (a + (b - a) * n / pieces);
            }
        }
        return out;
    }
}

AutoCurve AutoCurve::compile (const AutoLane& lane, const TempoMap& map, double declick, double beatsPerBar)
{
    AutoCurve c;
    c.kind = lane.target.kind;
    c.target = lane.target;
    c.declick = declick;
    const auto k = lane.target.kind;
    const auto pts = curvePoints (lane, map);

    for (size_t i = 0; i < pts.size(); ++i)
    {
        const auto& p = pts[i];
        const double x = map.positionAt (p.beat);
        const float y = p.y;
        const auto shape = p.shape;

        if (c.nodes.empty())
        {
            c.nodes.push_back ({ x, y, shape, p.tension });
            continue;
        }

        auto& prev = c.nodes.back();
        const double nextX = i + 1 < pts.size() ? map.positionAt (pts[i + 1].beat) : 1.0e300;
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

    if (lane.isKnown() && ! lane.lfos.empty())
    {
        if (c.nodes.empty())   // regions over no line: around the control's resting value
            c.nodes.push_back ({ 0.0, automation::toCurve (k, automation::defaultValue (k)), AutoShape::linear, 0.0f });
        c.map = map;
        for (auto& r : lane.lfos)
        {
            const double x0 = map.positionAt (r.start), x1 = map.positionAt (r.end);
            if (map.isConstant())
            {
                const double spb = map.startSamplesPerBeat(), tempo = map.getSampleRate() * 60.0 / jmax (1.0e-9, spb);
                c.lfos.push_back ({ x0, x1, jmax (1.0, automation::lfoPeriodBeats (r, beatsPerBar, tempo) * spb), r });
                continue;
            }
            const double tempo = map.averageBpm (r.start, r.end);
            const double beats = automation::lfoPeriodBeats (r, beatsPerBar, tempo);
            Lfo l { x0, x1, jmax (1.0, beats * 60.0 / tempo * map.getSampleRate()), r };
            if (r.synced && ! map.isSteady (r.start, r.end))
            {
                l.periodBeats = beats;
                l.startBeat = r.start;
            }
            c.lfos.push_back (l);
        }
    }
    return c;
}

double AutoCurve::lfoCycles (const Lfo& l, double x) const noexcept
{
    return l.periodBeats > 0.0 ? (map.beatAt (x) - l.startBeat) / l.periodBeats : (x - l.x0) / l.period;
}

const AutoCurve::Lfo* AutoCurve::lfoNear (double x) const noexcept
{
    if (lfos.empty())
        return nullptr;
    const double tail = automation::curveSteps (target) >= 2 ? declick : 0.0;
    auto it = std::upper_bound (lfos.begin(), lfos.end(), x, [] (double v, const Lfo& l) { return v < l.x0; });
    if (it == lfos.begin())
        return nullptr;
    --it;
    return x < it->x1 + tail ? &*it : nullptr;
}

float AutoCurve::lfoValue (const Lfo& l, double x, float line) const noexcept
{
    const double cycles = lfoCycles (l, x) + l.region.phase;
    if (declick <= 0.0)
        return automation::lfoApply (target, l.region, line, automation::lfoWave (l.region, cycles, 0.0));
    // Jumps in the shape take the declick, and the LFO fades in and out over it at the edges.
    const float amount = (float) jlimit (0.0, 1.0, jmin ((x - l.x0) / declick, (l.x1 - x) / declick));
    return automation::lfoApply (target, l.region, line, automation::lfoWave (l.region, cycles, declick / l.period), amount);
}

float AutoCurve::snappedAt (double x) const noexcept
{
    const float line = lineAt (x);
    auto it = std::upper_bound (lfos.begin(), lfos.end(), x, [] (double v, const Lfo& l) { return v < l.x0; });
    if (it == lfos.begin())
        return line;
    --it;
    if (x >= it->x1)
        return line;
    const double cycles = lfoCycles (*it, x) + it->region.phase;
    return automation::lfoApply (target, it->region, line, automation::lfoWave (it->region, cycles, 0.0));
}

float AutoCurve::valueAt (double x) const noexcept
{
    if (nodes.empty())
        return 0.0f;
    const float line = lineAt (x);
    if (lfos.empty())
        return line;
    return withLfo (x, line);
}

float AutoCurve::withLfo (double x, float line) const noexcept
{
    const auto* l = lfoNear (x);
    if (l == nullptr)
        return line;
    if (automation::curveSteps (target) >= 2 && declick > 0.0)
    {
        // A switch (mute) steps: the stepped value, averaged over the declick before here, so a
        // step ramps over it as a drawn step does.
        const float now = snappedAt (x);
        if (exactlyEqual (snappedAt (x - declick), now) && exactlyEqual (snappedAt (x - declick * 0.5), now))
            return now;
        float sum = 0.0f;
        for (int k = 0; k < 16; ++k)
            sum += snappedAt (x - declick * (double) k / 15.0);
        return sum / 16.0f;
    }
    if (x >= l->x1)
        return line;
    return lfoValue (*l, x, line);
}

float AutoCurve::lineAt (double x) const noexcept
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
    if (! lfos.empty() && touchesLfo (x0, len))
        for (int n = 0; n < len; ++n)
            out[n] = withLfo (x0 + n, out[n]);
}

bool AutoCurve::touchesLfo (double x0, int len) const noexcept
{
    const double tail = automation::curveSteps (target) >= 2 ? declick : 0.0;
    const double x1 = x0 + len;
    for (auto& l : lfos)
        if (l.x0 < x1 && l.x1 + tail > x0)
            return true;
    return false;
}

bool AutoCurve::isFlat (double x0, int len) const noexcept
{
    if (! lfos.empty() && touchesLfo (x0, len))
        return false;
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
