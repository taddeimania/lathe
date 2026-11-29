#include "DrumGrid.h"
#include "../Devices/Sampler.h"
#include "../Assistant/Notation.h"

namespace lathe::drumgrid
{
namespace
{
    constexpr double eps = 1.0e-6;
    namespace smp = devices::sampler;
}

int numSteps (double clipLength, double step)
{
    if (! (step > 0.0) || ! (clipLength > 0.0))
        return 0;
    return jmax (1, (int) std::ceil (clipLength / step - 1.0e-4));
}

int stepOf (double beat, double step)
{
    return (int) std::floor (beat / step + eps);
}

std::vector<int> hitsIn (const Notes& notes, int pitch, int k, double step)
{
    std::vector<int> out;
    for (int i = 0; i < (int) notes.size(); ++i)
        if (notes[(size_t) i].pitch == pitch && stepOf (notes[(size_t) i].start, step) == k)
            out.push_back (i);
    return out;
}

bool onGrid (const Note& n, double step)
{
    const double k = std::round (n.start / step);
    return std::abs (n.start - k * step) < 1.0e-4 && n.length <= step + 1.0e-4;
}

static void removeIndices (Notes& notes, const std::vector<int>& indices)
{
    for (auto it = indices.rbegin(); it != indices.rend(); ++it)
        notes.erase (notes.begin() + *it);
}

static void addHit (Notes& notes, int pitch, int k, double step, float velocity)
{
    Note n;
    n.pitch = pitch;
    n.start = k * step;
    n.length = step;
    n.velocity = jlimit (1.0f / 127.0f, 1.0f, velocity);
    // In order of start, so the clip reads (and plays) the same as one written in order.
    // (Before the first note that starts later: a clip's notes aren't always in order.)
    auto at = std::find_if (notes.begin(), notes.end(), [&] (const Note& o) { return o.start > n.start + eps; });
    notes.insert (at, n);
}

bool toggle (Notes& notes, int pitch, int k, double step, float velocity)
{
    const auto hits = hitsIn (notes, pitch, k, step);
    if (! hits.empty())
    {
        removeIndices (notes, hits);
        return false;
    }
    addHit (notes, pitch, k, step, velocity);
    return true;
}

bool setHit (Notes& notes, int pitch, int k, double step, bool on, float velocity)
{
    const auto hits = hitsIn (notes, pitch, k, step);
    if (on == ! hits.empty())
        return false;
    if (on)
        addHit (notes, pitch, k, step, velocity);
    else
        removeIndices (notes, hits);
    return true;
}

bool setVelocity (Notes& notes, int pitch, int k, double step, float velocity)
{
    const auto hits = hitsIn (notes, pitch, k, step);
    for (int i : hits)
        notes[(size_t) i].velocity = jlimit (1.0f / 127.0f, 1.0f, velocity);
    return ! hits.empty();
}

bool setChance (Notes& notes, int pitch, int k, double step, float chance)
{
    const auto hits = hitsIn (notes, pitch, k, step);
    for (int i : hits)
        notes[(size_t) i].chance = jlimit (0.01f, 1.0f, chance);
    return ! hits.empty();
}

int setLaneChance (Notes& notes, int pitch, double clipLength, float chance)
{
    int n = 0;
    for (auto& note : notes)
        if (note.pitch == pitch && note.start < clipLength - eps)
        {
            note.chance = jlimit (0.01f, 1.0f, chance);
            ++n;
        }
    return n;
}

void applyLoop (Notes& notes, int pitch, double loopBeats, double clipLength)
{
    if (! (loopBeats > eps) || loopBeats >= clipLength - eps)
        return;
    Notes source;
    for (auto& n : notes)
        if (n.pitch == pitch && n.start >= -eps && n.start < loopBeats - eps)
            source.push_back (n);
    notes.erase (std::remove_if (notes.begin(), notes.end(),
                                 [&] (const Note& n) { return n.pitch == pitch && n.start >= loopBeats - eps && n.start < clipLength - eps; }),
                 notes.end());
    for (int m = 1; m * loopBeats < clipLength - eps; ++m)
        for (auto n : source)
        {
            n.start += m * loopBeats;
            if (n.start < clipLength - eps)
            {
                auto at = std::find_if (notes.begin(), notes.end(), [&] (const Note& o) { return o.start > n.start + eps; });
                notes.insert (at, n);
            }
        }
}

int sourceStep (const Clip& c, int pitch, int k, double step)
{
    auto it = c.laneLoops.find (pitch);
    if (it == c.laneLoops.end())
        return k;
    const double beat = k * step, loop = it->second;
    return stepOf (beat - std::floor (beat / loop + eps) * loop, step);
}

void keepLoop (Clip& c, int pitch)
{
    if (auto it = c.laneLoops.find (pitch); it != c.laneLoops.end())
        applyLoop (c.notes, pitch, it->second, c.length);
}

void setLoop (Clip& c, int pitch, double loopBeats)
{
    if (! (loopBeats > eps) || loopBeats >= c.length - eps)
    {
        c.laneLoops.erase (pitch);
        return;
    }
    c.laneLoops[pitch] = loopBeats;
    applyLoop (c.notes, pitch, loopBeats, c.length);
}

int randomize (Notes& notes, int pitch, const String& drum, double step, double clipLength, double beatsPerBar,
               Density density, Random& dice)
{
    notes.erase (std::remove_if (notes.begin(), notes.end(),
                                 [&] (const Note& n) { return n.pitch == pitch && n.start < clipLength - eps; }),
                 notes.end());

    // How often each kind of drum plays, at medium.
    const auto d = drum.toLowerCase();
    float busy = 0.3f;
    bool backbeat = false, downbeats = false;
    if (d == "hat" || d == "phat" || d == "ride" || d == "tamb")        busy = 0.65f;
    else if (d == "ohat")                                                 busy = 0.18f;
    else if (d == "kick")                                                 { busy = 0.35f; downbeats = true; }
    else if (d == "snare" || d == "clap")                                 { busy = 0.18f; backbeat = true; }
    else if (d == "rim" || d == "cowbell")                                busy = 0.2f;
    else if (d == "ltom" || d == "mtom" || d == "htom")                   busy = 0.12f;
    else if (d == "crash")                                                busy = 0.05f;
    busy *= density == Density::sparse ? 0.55f : density == Density::busy ? 1.6f : 1.0f;

    int added = 0;
    const int steps = numSteps (clipLength, step);
    for (int k = 0; k < steps; ++k)
    {
        const double beat = k * step;
        const double inBar = std::fmod (beat + eps, beatsPerBar) - eps;
        const bool onBar = std::abs (inBar) < 1.0e-4;
        const bool onBeat = std::abs (beat - std::round (beat)) < 1.0e-4;
        const bool onEighth = std::abs (beat * 2.0 - std::round (beat * 2.0)) < 1.0e-4;
        // Downbeats likelier than off-beats, off-beats than the steps between.
        float p = busy * (onBeat ? 1.4f : onEighth ? 1.0f : 0.55f);
        if (downbeats && onBar)
            p = jmax (p, 0.9f);
        if (backbeat)
        {
            const int beatInBar = (int) std::floor (inBar + eps);
            const bool isBackbeat = onBeat && beatInBar % 2 == 1;
            p = isBackbeat ? jmax (p, 0.85f) : p * 0.35f;
        }
        if (d == "crash")
            p = onBar && k == 0 ? 0.6f : p * 0.3f;
        if (dice.nextFloat() >= jlimit (0.0f, 0.97f, p))
            continue;
        // Louder on the beat, a bit softer and looser off it.
        const float base = onBeat ? 0.82f : onEighth ? 0.68f : 0.5f;
        const float velocity = jlimit (0.15f, 1.0f, base + (dice.nextFloat() - 0.5f) * 0.3f);
        addHit (notes, pitch, k, step, velocity);
        ++added;
    }
    return added;
}

//==============================================================================
std::vector<Lane> lanes (const Notes& notes, const std::array<String, 16>* sampleNames)
{
    std::vector<Lane> out;
    for (int i = 0; i < smp::kNumPads; ++i)
    {
        const auto& p = smp::pads()[(size_t) i];
        if (sampleNames == nullptr && String (p.drum).isEmpty())
            continue;   // Kick 2 and Snare 2 are the Drum Sampler's own
        Lane l;
        l.pitch = p.note;
        l.name = p.label;
        l.drum = p.drum;
        if (sampleNames != nullptr)
        {
            l.pad = i;
            l.sample = (*sampleNames)[(size_t) i];
            l.empty = l.sample.isEmpty();
        }
        out.push_back (l);
    }

    std::set<int> others;
    for (auto& n : notes)
        if (std::none_of (out.begin(), out.end(), [&] (const Lane& l) { return l.pitch == n.pitch; }))
            others.insert (n.pitch);
    for (int pitch : others)
    {
        Lane l;
        l.pitch = pitch;
        l.drum = notation::drumName (pitch);
        l.name = smp::noteName (pitch);
        l.extra = true;
        out.push_back (l);
    }
    return out;
}

int findLane (const std::vector<Lane>& list, const var& key)
{
    const auto text = key.toString().trim();
    if (text.isEmpty())
        return -1;
    auto byPitch = [&] (int pitch)
    {
        for (int i = 0; i < (int) list.size(); ++i)
            if (list[(size_t) i].pitch == pitch)
                return i;
        return -1;
    };
    if (key.isInt() || key.isInt64() || key.isDouble() || text.containsOnly ("0123456789"))
    {
        const int n = key.isString() ? text.getIntValue() : (int) key;
        // 1-16 is a pad on a Drum Sampler; any other number is a note.
        if (n >= 1 && n <= smp::kNumPads)
            for (int i = 0; i < (int) list.size(); ++i)
                if (list[(size_t) i].pad == n - 1)
                    return i;
        return byPitch (n);
    }
    for (int i = 0; i < (int) list.size(); ++i)
    {
        auto& l = list[(size_t) i];
        if (text.equalsIgnoreCase (l.name) || (l.sample.isNotEmpty() && text.equalsIgnoreCase (l.sample))
            || (l.drum.isNotEmpty() && text.equalsIgnoreCase (l.drum)))
            return i;
    }
    if (const int pitch = notation::drumPitch (text); pitch >= 0)
        return byPitch (pitch);
    if (const int pitch = notation::parsePitchName (text); pitch >= 0)
        return byPitch (pitch);
    return -1;
}

//==============================================================================
double stepFromName (const String& raw)
{
    const auto s = raw.trim().toLowerCase().removeCharacters (" ");
    if (s == "1/4")   return 1.0;
    if (s == "1/8")   return 0.5;
    if (s == "1/16")  return 0.25;
    if (s == "1/32")  return 0.125;
    if (s == "1/8t")  return 1.0 / 3.0;
    if (s == "1/16t") return 1.0 / 6.0;
    return 0.0;
}

String stepName (double step)
{
    for (auto* name : { "1/4", "1/8", "1/16", "1/32", "1/8T", "1/16T" })
        if (std::abs (stepFromName (name) - step) < 1.0e-9)
            return name;
    return String (step, 4) + " beats";
}

int velocityOf (juce_wchar c)
{
    if (c == '.' || c == '-') return 0;
    if (c == 'x') return 100;
    if (c == 'X') return 120;
    if (c == 'o') return 45;
    if (c >= '1' && c <= '9') return roundToInt (127.0 * (c - '0') / 9.0);
    return -1;
}

static juce_wchar charFor (int velocity)
{
    if (velocity == 100) return 'x';
    if (velocity == 120) return 'X';
    if (velocity == 45)  return 'o';
    return (juce_wchar) ('0' + jlimit (1, 9, roundToInt (velocity * 9.0 / 127.0)));
}

String laneText (const Notes& notes, int pitch, int steps, double step)
{
    std::vector<int> loudest ((size_t) jmax (0, steps), 0);
    for (auto& n : notes)
        if (n.pitch == pitch)
            if (const int k = stepOf (n.start, step); k >= 0 && k < steps)
                loudest[(size_t) k] = jmax (loudest[(size_t) k], jlimit (1, 127, roundToInt (n.velocity * 127.0f)));
    String out;
    for (int v : loudest)
        out << (v == 0 ? juce_wchar ('.') : charFor (v));
    return out;
}

String chanceText (const Notes& notes, int pitch, int steps, double step)
{
    std::vector<float> likeliest ((size_t) jmax (0, steps), -1.0f);
    for (auto& n : notes)
        if (n.pitch == pitch)
            if (const int k = stepOf (n.start, step); k >= 0 && k < steps)
                likeliest[(size_t) k] = jmax (likeliest[(size_t) k], n.chance);
    String out;
    for (float c : likeliest)
        out << (c < 0.0f ? juce_wchar ('.') : c >= 0.95f ? juce_wchar ('x') : (juce_wchar) ('0' + jlimit (1, 9, roundToInt (c * 10.0f))));
    return out;
}

Result writeChance (Notes& notes, int pitch, const String& text, double step, double clipLength)
{
    std::vector<float> chances;   // -1: leave it
    for (auto c : text)
    {
        if (c == ' ' || c == '|' || c == '\t')
            continue;
        if (c == '.' || c == '-')        chances.push_back (-1.0f);
        else if (c == 'x' || c == 'X')   chances.push_back (1.0f);
        else if (c >= '1' && c <= '9')   chances.push_back ((float) (c - '0') / 10.0f);
        else
            return Result::fail ("\"" + String::charToString (c) + "\" isn't a chance: use x (always), 1-9 (10% to 90%) or . (leave it).");
    }
    if (chances.empty())
        return Result::fail ("Give at least one step.");
    for (auto& n : notes)
        if (n.pitch == pitch && n.start < clipLength - eps)
            if (const float c = chances[(size_t) stepOf (n.start, step) % chances.size()]; c >= 0.0f)
                n.chance = c;
    return Result::ok();
}

Result writeLane (Notes& notes, int pitch, const String& text, double step, double clipLength)
{
    std::vector<int> velocities;
    for (auto c : text)
    {
        if (c == ' ' || c == '|' || c == '\t')
            continue;
        const int v = velocityOf (c);
        if (v < 0)
            return Result::fail ("\"" + String::charToString (c) + "\" isn't a step: use . (rest), x (hit), X (accent), o (ghost) or 1-9.");
        velocities.push_back (v);
    }
    if (velocities.empty())
        return Result::fail ("Give at least one step.");

    notes.erase (std::remove_if (notes.begin(), notes.end(),
                                 [&] (const Note& n) { return n.pitch == pitch && n.start < clipLength - eps; }),
                 notes.end());
    const int steps = numSteps (clipLength, step);
    for (int k = 0; k < steps; ++k)
        if (const int v = velocities[(size_t) k % velocities.size()]; v > 0)
            addHit (notes, pitch, k, step, (float) v / 127.0f);
    return Result::ok();
}
} // namespace lathe::drumgrid
