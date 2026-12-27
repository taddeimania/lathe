#include "TempoMap.h"

namespace lathe
{
TempoMap::TempoMap (double tempo, double sampleRate)
    : bpm (tempo), rate (sampleRate), spb (sampleRate * 60.0 / tempo)
{
}

TempoMap TempoMap::withSamplesPerBeat (double samplesPerBeat, double sampleRate)
{
    TempoMap m (sampleRate * 60.0 / jmax (1.0e-9, samplesPerBeat), sampleRate);
    m.spb = samplesPerBeat;
    return m;
}

TempoMap TempoMap::withLines (std::vector<Line> list, double sampleRate)
{
    if (list.empty())
        return TempoMap (120.0, sampleRate);
    list.front().beat = 0.0;
    list.back().to = list.back().from;

    auto v = std::make_shared<std::vector<Stretch>>();
    double position = 0.0;
    for (size_t i = 0; i < list.size(); ++i)
    {
        const auto& l = list[i];
        const bool last = i + 1 == list.size();
        const double end = last ? std::numeric_limits<double>::max() : list[i + 1].beat;
        if (end <= l.beat)
            continue;
        const double perBeat = last || std::abs (l.to - l.from) < 1.0e-9 ? 0.0 : (l.to - l.from) / (end - l.beat);
        // A steady stretch after another at the same tempo is the same stretch.
        if (! v->empty() && exactlyEqual (perBeat, 0.0) && exactlyEqual (v->back().perBeat, 0.0) && exactlyEqual (v->back().from, l.from))
            v->back().end = end;
        else
            v->push_back ({ l.beat, l.from, exactlyEqual (perBeat, 0.0) ? l.from : l.to, end, position, perBeat });
        if (! last)
            position = v->back().at (end, sampleRate);
    }
    if (v->size() == 1 && exactlyEqual (v->front().perBeat, 0.0))
        return TempoMap (v->front().from, sampleRate);
    TempoMap out (v->front().from, sampleRate);
    out.data = v;
    return out;
}

TempoMap TempoMap::atRate (double sampleRate) const
{
    if (exactlyEqual (sampleRate, rate))
        return *this;
    return isConstant() ? TempoMap (bpm, sampleRate) : withLines (lines(), sampleRate);
}

double TempoMap::Stretch::at (double b, double sampleRate) const noexcept
{
    const double x = b - beat;
    if (exactlyEqual (perBeat, 0.0) || x <= 0.0)
        return position + x * (sampleRate * 60.0 / from);
    return position + sampleRate * 60.0 / perBeat * std::log1p (perBeat * x / from);
}

double TempoMap::Stretch::tempoAt (double b) const noexcept
{
    return exactlyEqual (perBeat, 0.0) || b <= beat ? from : b >= end ? to : from + perBeat * (b - beat);
}

const TempoMap::Stretch& TempoMap::stretchAt (double beat) const noexcept
{
    auto it = std::upper_bound (data->begin(), data->end(), beat, [] (double b, const Stretch& s) { return b < s.beat; });
    return it == data->begin() ? *it : *(it - 1);
}

double TempoMap::bpmAt (double beat) const noexcept
{
    return isConstant() ? bpm : stretchAt (beat).tempoAt (beat);
}

double TempoMap::positionAt (double beat) const noexcept
{
    return isConstant() ? beat * spb : stretchAt (beat).at (beat, rate);
}

double TempoMap::beatAt (double samples) const noexcept
{
    if (isConstant())
        return samples / spb;
    auto it = std::upper_bound (data->begin(), data->end(), samples, [] (double p, const Stretch& s) { return p < s.position; });
    const auto& s = it == data->begin() ? *it : *(it - 1);
    const double d = samples - s.position;
    if (exactlyEqual (s.perBeat, 0.0) || d <= 0.0)
        return jmin (s.end, s.beat + d * s.from / (rate * 60.0));
    return jmin (s.end, s.beat + s.from / s.perBeat * std::expm1 (d * s.perBeat / (rate * 60.0)));
}

double TempoMap::samplesBetween (double a, double b) const noexcept
{
    return isConstant() ? (b - a) * spb : positionAt (b) - positionAt (a);
}

double TempoMap::beatsFor (double from, double samples) const noexcept
{
    return isConstant() ? samples / spb : beatAt (positionAt (from) + samples) - from;
}

Range<double> TempoMap::bpmRange (double a, double b) const noexcept
{
    if (isConstant())
        return { bpm, bpm };
    const auto* s = &stretchAt (a);
    double lo = s->tempoAt (a), hi = lo;
    for (const auto* last = data->data() + data->size(); s != last && (s->beat < b || s == &stretchAt (a)); ++s)
    {
        const double t0 = s->tempoAt (jmax (a, s->beat)), t1 = s->tempoAt (jmax (a, jmin (b, s->end)));
        lo = jmin (lo, t0, t1);
        hi = jmax (hi, t0, t1);
    }
    return { lo, hi };
}

bool TempoMap::isSteady (double a, double b) const noexcept
{
    if (isConstant())
        return true;
    // Steady stretches side by side at the same tempo are one stretch, so it has to be the only one.
    const auto& s = stretchAt (a);
    return b <= s.end && (exactlyEqual (s.perBeat, 0.0) || b <= a);
}

TempoMap TempoMap::part (double a, double b) const
{
    if (isConstant())
        return *this;
    std::vector<Line> out;
    for (const auto& s : *data)
    {
        if (s.end <= a || (s.beat >= b && ! out.empty()))
            continue;
        const double from = jmax (a, s.beat), to = jmax (from, jmin (b, s.end));
        out.push_back ({ from - a, s.tempoAt (from), s.tempoAt (to) });
    }
    out.push_back ({ b - a, out.back().to, out.back().to });
    return withLines (std::move (out), rate);
}

double TempoMap::averageBpm (double a, double b) const noexcept
{
    const double seconds = secondsBetween (a, b);
    return isConstant() || seconds <= 1.0e-9 ? bpmAt (a) : (b - a) * 60.0 / seconds;
}

std::vector<TempoMap::Line> TempoMap::lines() const
{
    if (isConstant())
        return { { 0.0, bpm, bpm } };
    std::vector<Line> out;
    for (auto& s : *data)
        out.push_back ({ s.beat, s.from, s.to });
    return out;
}

bool TempoMap::operator== (const TempoMap& o) const noexcept
{
    if (! exactlyEqual (rate, o.rate) || ! exactlyEqual (bpm, o.bpm) || isConstant() != o.isConstant())
        return false;
    if (isConstant())
        return exactlyEqual (spb, o.spb);
    if (data == o.data)
        return true;
    return std::equal (data->begin(), data->end(), o.data->begin(), o.data->end(), [] (const Stretch& a, const Stretch& b)
    {
        return exactlyEqual (a.beat, b.beat) && exactlyEqual (a.from, b.from) && exactlyEqual (a.to, b.to) && exactlyEqual (a.end, b.end);
    });
}
} // namespace lathe
