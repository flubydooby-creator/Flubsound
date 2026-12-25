#include "BrainActivity.h"

#include <algorithm>
#include <cmath>

namespace flub::app::ui::vis::brain
{
namespace
{
/** A mix of parts: x-weighted colour. */
struct Mix
{
    float x = 0.0f, wr = 0.0f, wg = 0.0f, wb = 0.0f, w = 0.0f;
    void add (float value, float r, float g, float b) noexcept
    {
        if (value <= 0.0f)
            return;
        x = std::max (x, value);
        wr += value * r;
        wg += value * g;
        wb += value * b;
        w += value;
    }
    void colour (float& r, float& g, float& b) const noexcept
    {
        if (w <= 0.0f)
        {
            r = g = b = 0.0f;
            return;
        }
        r = wr / w;
        g = wg / w;
        b = wb / w;
    }
};

using Part = HopFrame::Part;

/** a x pa + b x pb: the activity of two ears seen from one side (x and colour). */
Part blend (const Part& pa, float a, const Part& pb, float b) noexcept
{
    Part p;
    const float xa = pa.x * a, xb = pb.x * b;
    p.x = xa + xb;
    const float w = xa + xb;
    if (w > 0.0f)
    {
        p.r = (xa * pa.r + xb * pb.r) / w;
        p.g = (xa * pa.g + xb * pb.g) / w;
        p.b = (xa * pa.b + xb * pb.b) / w;
    }
    return p;
}

/** The LSO's view of a part: its own ear's activity less kLsoInhibition x the other ear's (never below 0), its colour. */
Part inhibited (const Part& own, const Part& other) noexcept
{
    Part p = own;
    p.x = std::max (0.0f, own.x - kLsoInhibition * other.x);
    return p;
}

/** A sound excites the cochlea around its place, not only at it: each band's activity spread to its neighbours, little towards
    lower pitches (kSpreadDown of activity a band), more towards higher ones and the more so the louder it is (the upward spread
    of excitation, Zwicker and Fastl). So a soft note lights one or two fibres and a loud one a few of their neighbours too. */
void spreadExcitation (const std::array<float, kBands>& in, std::array<float, kBands>& out) noexcept
{
    float running = 0.0f;
    for (size_t b = 0; b < static_cast<size_t> (kBands); ++b)
    {
        running = std::max (in[b], running - (BrainActivity::kSpreadUp - BrainActivity::kSpreadUpByLevel * running));
        out[b] = std::max (running, 0.0f);
    }
    running = 0.0f;
    for (size_t b = static_cast<size_t> (kBands); b-- > 0;)
    {
        running = std::max (in[b], running - BrainActivity::kSpreadDown);
        out[b] = std::max (out[b], running);
    }
}

float decayFactor (double dt, float seconds) noexcept
{
    return static_cast<float> (std::exp (-std::max (0.0, dt) / seconds));
}

/** Held activity that has decayed out of sight is 0 (no denormals; a faded brain is exactly dark). */
constexpr float kGone = 1.0e-4f;
inline void decay (float& x, float factor) noexcept
{
    x *= factor;
    if (x < kGone)
        x = 0.0f;
}

/** Normalised colour (max channel 1). */
void normalise (float& r, float& g, float& b) noexcept
{
    const float m = std::max ({ r, g, b });
    if (m > 1.0e-6f)
    {
        r /= m;
        g /= m;
        b /= m;
    }
}
} // namespace

BrainActivity::BrainActivity (const BrainAnatomy& a) : anatomy (a)
{
    history.resize (static_cast<size_t> (kHistory));
    int divided = 0, lines = 0;
    for (const auto& t : anatomy.getTracts())
    {
        int& next = t.rows > 1 ? divided : lines;
        firstLevel.push_back (next);
        next += (t.segments + 1) * t.rows;
    }
    wireHeld.resize (static_cast<size_t> (divided));
    wireLevels.resize (static_cast<size_t> (divided));
    lineHeld.resize (static_cast<size_t> (lines));
    lineGlow.resize (static_cast<size_t> (lines));
    eventAccum.resize (static_cast<size_t> (lines));
    for (size_t i = 0; i < brightnessTable.size(); ++i)
        brightnessTable[i] = brightness (static_cast<float> (i) / kBrightnessSteps);
    for (int side = kLeft; side <= kRight; ++side)
    {
        const char* suffix = side == kLeft ? "-L" : "-R";
        auto& e = event[static_cast<size_t> (side)];
        const auto find = [this, suffix] (const char* base)
        {
            char name[48] = {};
            size_t i = 0;
            for (; base[i] != '\0' && i < 40; ++i)
                name[i] = base[i];
            name[i] = suffix[0];
            name[i + 1] = suffix[1];
            return anatomy.findTract (name);
        };
        e.pons = find ("pons-cerebellum");
        e.cerebellumThalamus = find ("cerebellum-thalamus");
        e.thalamusPremotor = find ("thalamus-premotor");
        e.dorsal = find ("dorsal");
        e.premotorSma = find ("premotor-sma");
        e.smaPutamen = find ("sma-putamen");
        e.ventral = find ("ventral");
        e.heschlAccumbens = find ("heschl-accumbens");
        e.vtaAccumbens = find ("vta-accumbens");
        e.vtaCaudate = find ("vta-caudate");
    }
    reset();
}

void BrainActivity::reset() noexcept
{
    oldest = count = 0;
    lastPulseSlot = -1.0;
    std::fill (wireHeld.begin(), wireHeld.end(), 0.0f);
    std::fill (wireLevels.begin(), wireLevels.end(), 0.0f);
    std::fill (lineHeld.begin(), lineHeld.end(), Held {});
    std::fill (lineGlow.begin(), lineGlow.end(), Glow {});
    std::fill (eventAccum.begin(), eventAccum.end(), std::array<float, 4> {});
    nodeHeld.fill (Held {});
    nodeGlow.fill (Glow {});
    for (auto& side : hgHeld)
        side.fill (0.0f);
    for (auto& side : cochHeld)
        side.fill (0.0f);
    for (auto& map : relayHeld)
        for (auto& side : map)
            side.fill (0.0f);
    earHeld.fill (0.0f);
    for (auto& w : waves)
        w.active = false;
    nextWave = 0;
    now = previous = 0.0;
    started = false;
    dark = true;
    beats = chords = surprises = anticipations = drops = 0;
    lastBeat = lastDrop = lastAnticipation = lastSurprise = -1.0e9;
}

float BrainActivity::brightness (float x) noexcept
{
    if (x <= 0.0f)
        return 0.0f;
    return std::pow (std::min (x, 1.3f), 1.2f);
}

float BrainActivity::heschlPeak (int side) const noexcept
{
    float best = 0.0f;
    for (const float v : hgHeld[static_cast<size_t> (side)])
        best = std::max (best, v);
    return brightness (best);
}

BrainActivity::Glow BrainActivity::segment (int tract, int j) const noexcept
{
    const auto& t = anatomy.getTracts()[static_cast<size_t> (tract)];
    if (t.rows == 1)
        return glows (tract)[j];
    int best = 0;
    for (int r = 1; r < t.rows; ++r)
        if (wire (tract, r, j) > wire (tract, best, j))
            best = r;
    const auto rgb = frequencyRgb (BrainAnatomy::rowHz (t, best));
    return { wire (tract, best, j), rgb[0], rgb[1], rgb[2] };
}

int BrainActivity::getActiveWaves() const noexcept
{
    int n = 0;
    for (const auto& w : waves)
        n += w.active ? 1 : 0;
    return n;
}

// =============================================================================
// Input
// =============================================================================
void BrainActivity::addHop (const HopFrame& f) noexcept
{
    if (count > 0 && f.time < record (count - 1).time)
        return; // out of order: ignore
    Record* r = nullptr;
    if (count < kHistory)
    {
        r = &history[static_cast<size_t> ((oldest + count) % kHistory)];
        ++count;
    }
    else
    {
        r = &history[static_cast<size_t> (oldest)];
        oldest = (oldest + 1) % kHistory;
    }
    r->time = f.time;
    const double slot = std::floor (f.time / kPulseSeconds);
    const bool pulse = slot != lastPulseSlot;
    lastPulseSlot = slot;

    const auto drive = [pulse] (const Part& onT, const Part& onP, const Part& lev, float wT, float wP, Drive& d)
    {
        Mix tract, region;
        tract.add (onT.x * wT, onT.r, onT.g, onT.b);
        tract.add (onP.x * wP, onP.r, onP.g, onP.b);
        tract.add ((pulse ? kPulse : kFloor) * lev.x * wT, lev.r, lev.g, lev.b);
        region.add (onT.x * wT, onT.r, onT.g, onT.b);
        region.add (onP.x * wP, onP.r, onP.g, onP.b);
        region.add (kSteady * lev.x * wT, lev.r, lev.g, lev.b);
        d.line = tract.x;
        d.region = region.x;
        tract.colour (d.r, d.g, d.b);
        if (tract.w <= 0.0f)
            region.colour (d.r, d.g, d.b);
    };
    using C = HopFrame::Class;
    using G = HopFrame::Group;
    auto spread = f.band; // [ear][class][band], what the fibres at each place answer to
    for (size_t e = 0; e < 2; ++e)
        for (size_t k = 0; k < static_cast<size_t> (C::kClasses); ++k)
            spreadExcitation (f.band[e][k], spread[e][k]);
    for (int side = kLeft; side <= kRight; ++side)
    {
        const int other = 1 - side;
        const auto& me = f.ear[static_cast<size_t> (side)];
        const auto& op = f.ear[static_cast<size_t> (other)];
        const auto channel = [r, side] (Channel c) -> Drive& { return r->channel[static_cast<size_t> (channelIndex (c, side))]; };
        const auto low = static_cast<size_t> (G::Low), high = static_cast<size_t> (G::High), all = static_cast<size_t> (G::All);
        drive (me[C::OnsetTonal][all], me[C::OnsetPercussive][all], me[C::Level][all], 1.0f, 1.0f, channel (Channel::Ear));
        // The superior olive: the MSO hears both ears alike (low bands), the LSO its own ear less the other one (high bands).
        drive (blend (me[C::OnsetTonal][low], kMsoEachEar, op[C::OnsetTonal][low], kMsoEachEar),
               blend (me[C::OnsetPercussive][low], kMsoEachEar, op[C::OnsetPercussive][low], kMsoEachEar),
               blend (me[C::Level][low], kMsoEachEar, op[C::Level][low], kMsoEachEar), 1.0f, 1.0f, channel (Channel::OliveLow));
        drive (inhibited (me[C::OnsetTonal][high], op[C::OnsetTonal][high]), inhibited (me[C::OnsetPercussive][high], op[C::OnsetPercussive][high]),
               inhibited (me[C::Level][high], op[C::Level][high]), 1.0f, 1.0f, channel (Channel::OliveHigh));
        // From the lateral lemniscus up: 35 % this side's ear, 65 % the other ear.
        drive (blend (me[C::OnsetTonal][all], kIpsilateral, op[C::OnsetTonal][all], kContralateral),
               blend (me[C::OnsetPercussive][all], kIpsilateral, op[C::OnsetPercussive][all], kContralateral),
               blend (me[C::Level][all], kIpsilateral, op[C::Level][all], kContralateral), 1.0f, 1.0f, channel (Channel::Ascend));
        // The radiation to the cortex: percussive onsets weigh more on the left, tonal sound on the right.
        const float wT = side == kRight ? kTonalRight : kOtherSide;
        const float wP = side == kLeft ? kPercussiveLeft : kOtherSide;
        // Per band: the cochlea (one ear), Heschl's gyrus (this side above the olive) and what runs along each fibre of the
        // tracts (an onset fully, sustained sound at the pulse's or the floor's share).
        const float hold = pulse ? kPulse : kFloor;
        const auto along = [r, side] (Channel c) -> std::array<float, kBands>& { return r->wire[static_cast<size_t> (channelIndex (c, side))]; };
        auto& ear = along (Channel::Ear);
        auto& ascend = along (Channel::Ascend);
        auto& oliveLow = along (Channel::OliveLow);
        auto& oliveHigh = along (Channel::OliveHigh);
        auto& radiation = along (Channel::Radiation);
        const auto& bm = f.band[static_cast<size_t> (side)];
        const auto& bo = f.band[static_cast<size_t> (other)];
        for (size_t b = 0; b < static_cast<size_t> (kBands); ++b)
        {
            r->coch[static_cast<size_t> (side)][b] = std::max ({ bm[C::OnsetTonal][b], bm[C::OnsetPercussive][b], kSteady * bm[C::Level][b] });
            const float onT = kIpsilateral * bm[C::OnsetTonal][b] + kContralateral * bo[C::OnsetTonal][b];
            const float onP = kIpsilateral * bm[C::OnsetPercussive][b] + kContralateral * bo[C::OnsetPercussive][b];
            const float lev = kIpsilateral * bm[C::Level][b] + kContralateral * bo[C::Level][b];
            r->hg[static_cast<size_t> (side)][b] = std::max ({ onT * wT, onP * wP, kSteady * lev * wT });
            r->up[static_cast<size_t> (side)][b] = std::max ({ onT, onP, kSteady * lev });
            const auto ears = [&spread, side, other, b, hold] (auto&& mix, float tonal, float percussive)
            {
                const auto& own = spread[static_cast<size_t> (side)];
                const auto& opposite = spread[static_cast<size_t> (other)];
                return std::max ({ tonal * mix (own[C::OnsetTonal][b], opposite[C::OnsetTonal][b]), percussive * mix (own[C::OnsetPercussive][b], opposite[C::OnsetPercussive][b]),
                                   hold * tonal * mix (own[C::Level][b], opposite[C::Level][b]) });
            };
            const auto crossed = [] (float own, float opposite) { return kIpsilateral * own + kContralateral * opposite; };
            ear[b] = ears ([] (float own, float) { return own; }, 1.0f, 1.0f);
            ascend[b] = ears (crossed, 1.0f, 1.0f);
            radiation[b] = ears (crossed, wT, wP);
            const bool isLow = b < static_cast<size_t> (kLowBands);
            oliveLow[b] = isLow ? ears ([] (float own, float opposite) { return kMsoEachEar * (own + opposite); }, 1.0f, 1.0f) : 0.0f;
            oliveHigh[b] = isLow ? 0.0f : ears ([] (float own, float opposite) { return std::max (0.0f, own - kLsoInhibition * opposite); }, 1.0f, 1.0f);
        }
    }
}

void BrainActivity::addWave (int tract, double start, float duration, float amplitude, const std::array<float, 3>& rgb) noexcept
{
    if (tract < 0 || amplitude < 0.02f)
        return;
    // A free slot, else the oldest (the ring order).
    int slot = -1;
    for (int k = 0; k < kMaxWaves; ++k)
    {
        const int i = (nextWave + k) % kMaxWaves;
        if (! waves[static_cast<size_t> (i)].active)
        {
            slot = i;
            break;
        }
    }
    if (slot < 0)
        slot = nextWave;
    nextWave = (slot + 1) % kMaxWaves;
    auto& w = waves[static_cast<size_t> (slot)];
    w.active = true;
    w.hit = false;
    w.tract = tract;
    w.start = start;
    w.duration = duration;
    w.amplitude = amplitude;
    w.rgb = rgb;
}

void BrainActivity::hitNode (int nodeIndex, float amplitude, const std::array<float, 3>& rgb) noexcept
{
    nodeHeld[static_cast<size_t> (nodeIndex)].take (amplitude, rgb[0], rgb[1], rgb[2]);
}

void BrainActivity::beat (double t, float strength) noexcept
{
    const float a = std::clamp (strength, 0.0f, 1.0f);
    ++beats;
    lastBeat = t;
    for (const auto& e : event)
    {
        addWave (e.pons, t + 0.13, 0.05f, 0.55f * a, kBeatRgb);
        addWave (e.cerebellumThalamus, t + 0.18, 0.16f, 0.45f * a, kBeatRgb);
        addWave (e.thalamusPremotor, t + 0.34, 0.12f, 0.45f * a, kBeatRgb);
        addWave (e.dorsal, t + 0.32, 0.16f, 0.6f * a, kBeatRgb);
        addWave (e.premotorSma, t + 0.48, 0.1f, 0.6f * a, kBeatRgb);
        addWave (e.smaPutamen, t + 0.58, 0.1f, 0.5f * a, kBeatRgb);
    }
}

void BrainActivity::chord (double t, float right, float left) noexcept
{
    ++chords;
    if (right >= 0.5f)
    {
        ++surprises;
        lastSurprise = t;
    }
    addWave (event[kRight].ventral, t + 0.1, 0.12f, std::clamp (right, 0.0f, 1.0f), kChordRgb);
    addWave (event[kLeft].ventral, t + 0.1, 0.12f, std::clamp (left, 0.0f, 1.0f), kChordRgb);
}

void BrainActivity::anticipation (double t, float progress) noexcept
{
    ++anticipations;
    lastAnticipation = t;
    const float p = std::clamp (progress, 0.0f, 1.0f);
    for (const auto& e : event)
        addWave (e.vtaCaudate, t, 0.25f, 0.3f + 0.6f * p, kDopamineRgb);
    hitNode (node (Station::Vta, kLeft), 0.45f + 0.4f * p, kDopamineRgb);
}

void BrainActivity::drop (double t) noexcept
{
    ++drops;
    lastDrop = t;
    for (const auto& e : event)
    {
        addWave (e.vtaAccumbens, t + 0.05, 0.22f, 1.0f, kDopamineRgb);
        addWave (e.heschlAccumbens, t + 0.35, 0.22f, 0.8f, kDopamineRgb);
    }
    hitNode (node (Station::Vta, kLeft), 1.0f, kDopamineRgb);
}

// =============================================================================
// Per frame
// =============================================================================
int BrainActivity::firstAfter (double t) const noexcept
{
    int lo = 0, hi = count;
    while (lo < hi)
    {
        const int mid = (lo + hi) / 2;
        if (record (mid).time > t)
            hi = mid;
        else
            lo = mid + 1;
    }
    return lo;
}

void BrainActivity::update (double t, double dt) noexcept
{
    if (! started)
    {
        previous = t - std::max (dt, 1.0e-3);
        started = true;
    }
    else
    {
        previous = now;
    }
    now = t;
    const double frame = std::max (0.0, now - previous);

    const auto& tracts = anatomy.getTracts();
    const float trail = decayFactor (frame, kTrailSeconds), regionDecay = decayFactor (frame, kRegionSeconds);
    const float hgDecay = decayFactor (frame, kHeschlSeconds), cochDecay = decayFactor (frame, kCochleaSeconds);
    float brightest = 0.0f; // of every fibre and node (Heschl's gyrus and the cochlea: their strongest band)

    // ---- Ascending pathway: delayed readout of the history, one lookup per step for all the fibres of a tract -------------
    for (size_t ti = 0; ti < tracts.size(); ++ti)
    {
        const auto& tr = tracts[ti];
        if (tr.kind != TractKind::Auditory)
            continue;
        const size_t ch = static_cast<size_t> (channelIndex (tr.channel, tr.channelSide));
        const int rows = tr.rows, first = firstLevel[ti];
        for (int j = 0; j <= tr.segments; ++j)
        {
            const double d = tr.delayStart + (tr.delayEnd - tr.delayStart) * static_cast<double> (j) / tr.segments;
            const double b = now - d;
            int k = firstAfter (previous - d);
            if (rows == 1)
            {
                auto& h = lineHeld[static_cast<size_t> (first + j)];
                decay (h.x, trail);
                for (; k < count && record (k).time <= b; ++k)
                {
                    const auto& dr = record (k).channel[ch];
                    h.take (dr.line * tr.weight, dr.r, dr.g, dr.b);
                }
                auto& gl = lineGlow[static_cast<size_t> (first + j)];
                gl = { brightness (h.x), h.r, h.g, h.b };
                brightest = std::max (brightest, gl.level);
                normalise (gl.r, gl.g, gl.b);
                continue;
            }
            float* held = &wireHeld[static_cast<size_t> (first + j * rows)];
            for (int r = 0; r < rows; ++r)
                decay (held[r], trail);
            for (; k < count && record (k).time <= b; ++k)
            {
                const float* bands = record (k).wire[ch].data() + tr.firstBand;
                if (tr.bandsPerRow == 1)
                    for (int r = 0; r < rows; ++r)
                        held[r] = std::max (held[r], tr.weight * bands[r]);
                else
                    for (int r = 0; r < rows; ++r)
                        for (int i = 0; i < tr.bandsPerRow; ++i)
                            held[r] = std::max (held[r], tr.weight * bands[r * tr.bandsPerRow + i]);
            }
            float* levels = &wireLevels[static_cast<size_t> (first + j * rows)];
            float strongest = 0.0f;
            for (int r = 0; r < rows; ++r)
                strongest = std::max (strongest, held[r]);
            const float share = strongest > 0.0f ? 1.0f / strongest : 0.0f;
            for (int r = 0; r < rows; ++r)
            {
                levels[r] = shown (held[r]) * contrast (held[r] * share);
                brightest = std::max (brightest, levels[r]);
            }
        }
    }

    // ---- Landing spots of the ascending pathway ----------------------------------------------
    for (auto& h : nodeHeld)
        decay (h.x, regionDecay);
    for (auto& side : hgHeld)
        for (auto& v : side)
            decay (v, hgDecay);
    for (auto& side : cochHeld)
        for (auto& v : side)
            decay (v, cochDecay);
    for (auto& v : earHeld)
        decay (v, cochDecay);
    for (auto& map : relayHeld)
        for (auto& side : map)
            for (auto& v : side)
                decay (v, regionDecay);
    const auto readRegion = [this] (double delay, auto&& take)
    {
        for (int k = firstAfter (previous - delay); k < count && record (k).time <= now - delay; ++k)
            take (record (k));
    };
    for (int side = kLeft; side <= kRight; ++side)
    {
        const auto s = static_cast<size_t> (side);
        const struct
        {
            Station station;
            Channel channel;
        } spots[] = { { Station::CochlearNucleus, Channel::Ear }, { Station::Mso, Channel::OliveLow }, { Station::Lso, Channel::OliveHigh },
                      { Station::LateralLemniscus, Channel::Ascend }, { Station::InferiorColliculus, Channel::Ascend },
                      { Station::Mgn, Channel::Ascend } };
        for (const auto& spot : spots)
        {
            auto& h = nodeHeld[static_cast<size_t> (node (spot.station, side))];
            const auto ch = static_cast<size_t> (channelIndex (spot.channel, side));
            readRegion (BrainAnatomy::stationDelay (spot.station), [&h, ch] (const Record& rec)
                        { h.take (rec.channel[ch].region, rec.channel[ch].r, rec.channel[ch].g, rec.channel[ch].b); });
        }
        readRegion (BrainAnatomy::stationDelay (Station::Heschl), [this, s] (const Record& rec)
                    {
                        for (size_t b = 0; b < static_cast<size_t> (kBands); ++b)
                            hgHeld[s][b] = std::max (hgHeld[s][b], rec.hg[s][b]);
                    });
        readRegion (BrainAnatomy::stationDelay (Station::Cochlea), [this, s] (const Record& rec)
                    {
                        for (size_t b = 0; b < static_cast<size_t> (kBands); ++b)
                            cochHeld[s][b] = std::max (cochHeld[s][b], rec.coch[s][b]);
                    });
        for (const Station st : { Station::CochlearNucleus, Station::InferiorColliculus, Station::Mgn })
        {
            auto& relay = relayHeld[static_cast<size_t> (pitchMapOf (st))][s];
            readRegion (BrainAnatomy::stationDelay (st), [&relay, s, st] (const Record& rec)
                        {
                            const auto& bands = st == Station::CochlearNucleus ? rec.coch[s] : rec.up[s];
                            for (size_t b = 0; b < static_cast<size_t> (kBands); ++b)
                                relay[b] = std::max (relay[b], bands[b]);
                        });
        }
        const auto earCh = static_cast<size_t> (channelIndex (Channel::Ear, side));
        readRegion (0.0, [this, s, earCh] (const Record& rec) { earHeld[s] = std::max (earHeld[s], rec.channel[earCh].region); });
    }
    // Heschl's gyrus as one node (its strongest band) and the cochlea's (for hover and tests).
    for (int side = kLeft; side <= kRight; ++side)
    {
        const auto s = static_cast<size_t> (side);
        for (const Station st : { Station::Heschl, Station::Cochlea })
        {
            const auto& held = st == Station::Heschl ? hgHeld[s] : cochHeld[s];
            int best = 0;
            for (int b = 1; b < kBands; ++b)
                if (held[static_cast<size_t> (b)] > held[static_cast<size_t> (best)])
                    best = b;
            const auto rgb = frequencyRgb (bandHz (best));
            auto& h = nodeHeld[static_cast<size_t> (node (st, side))];
            h = Held {};
            h.take (held[static_cast<size_t> (best)], rgb[0], rgb[1], rgb[2]);
        }
        auto& ear = nodeHeld[static_cast<size_t> (node (Station::Ear, side))];
        ear = Held {};
        ear.take (earHeld[s], 0.62f, 0.68f, 0.85f);
    }

    // ---- Event waves (every strand of an event tract shows the same wave) --------------------------
    for (size_t ti = 0; ti < tracts.size(); ++ti)
        if (tracts[ti].kind != TractKind::Auditory)
            std::fill_n (eventAccum.begin() + static_cast<std::ptrdiff_t> (firstLevel[ti]), tracts[ti].segments + 1, std::array<float, 4> {});
    for (auto& w : waves)
    {
        if (! w.active)
            continue;
        const double age = now - w.start;
        if (age < 0.0)
            continue;
        const float h = static_cast<float> (age / w.duration);
        const float fade = h > 1.0f ? static_cast<float> (std::exp (-(age - w.duration) / kWaveFadeSeconds)) : 1.0f;
        if (fade < 0.03f)
        {
            w.active = false;
            continue;
        }
        const auto& tr = tracts[static_cast<size_t> (w.tract)];
        if (h >= 1.0f && ! w.hit)
        {
            w.hit = true;
            hitNode (tr.to, w.amplitude, w.rgb);
        }
        const float head = std::min (h, 1.0f);
        auto* acc = &eventAccum[static_cast<size_t> (firstLevel[static_cast<size_t> (w.tract)])];
        for (int j = 0; j <= tr.segments; ++j)
        {
            const float u = static_cast<float> (j) / static_cast<float> (tr.segments);
            if (u > head)
                break;
            const float q = w.amplitude * fade * std::exp (-(head - u) / kWaveTrail);
            auto& a = acc[j];
            a[0] += w.rgb[0] * q;
            a[1] += w.rgb[1] * q;
            a[2] += w.rgb[2] * q;
            a[3] += q;
        }
    }
    for (size_t ti = 0; ti < tracts.size(); ++ti)
    {
        if (tracts[ti].kind == TractKind::Auditory)
            continue;
        for (int j = 0; j <= tracts[ti].segments; ++j)
        {
            const auto& a = eventAccum[static_cast<size_t> (firstLevel[ti] + j)];
            auto& gl = lineGlow[static_cast<size_t> (firstLevel[ti] + j)];
            gl = { brightness (a[3]), a[0], a[1], a[2] };
            brightest = std::max (brightest, gl.level);
            normalise (gl.r, gl.g, gl.b);
        }
    }

    // ---- Node display ------------------------------------------------------------------------
    for (size_t n = 0; n < nodeHeld.size(); ++n)
    {
        const auto& h = nodeHeld[n];
        auto& gl = nodeGlow[n];
        gl.level = brightness (h.x);
        brightest = std::max (brightest, gl.level);
        gl.r = h.r;
        gl.g = h.g;
        gl.b = h.b;
        normalise (gl.r, gl.g, gl.b);
    }
    for (const auto& map : relayHeld)
        for (const auto& side : map)
            for (const float v : side)
                brightest = std::max (brightest, v);
    dark = brightest <= 0.0f;
}
} // namespace flub::app::ui::vis::brain
