#include "BrainAnatomy.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace flub::app::ui::vis::brain
{
namespace
{
constexpr float kPi = 3.14159265358979f;

/** Deterministic xorshift32 (the same cloud on every platform and run). */
struct Rng
{
    uint32_t state = 0x9e3779b9u;
    float next() noexcept
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return static_cast<float> (state >> 8) / 16777216.0f; // [0, 1)
    }
    /** A uniformly distributed unit vector. */
    Vec3 direction() noexcept
    {
        const float z = next() * 2.0f - 1.0f;
        const float p = next() * 2.0f * kPi;
        const float r = std::sqrt (std::max (0.0f, 1.0f - z * z));
        return { r * std::cos (p), r * std::sin (p), z };
    }
    /** A step in a random direction, `least` .. `most` long. Every draw is its own statement here and in the callers: two draws
        inside one expression or argument list come in another order on another compiler. */
    Vec3 step (float least, float most) noexcept
    {
        const float size = least + (most - least) * next();
        return direction() * size;
    }
};

float sideSign (int side) noexcept
{
    return side == kRight ? 1.0f : -1.0f;
}

/** The drawn ear and cochlea (outside the head, as the approved mockup draws them). */
constexpr Vec3 kEarDrawn { 1.2f, -0.12f, 0.0f };
constexpr Vec3 kCochleaDrawn { 1.0f, -0.24f, 0.02f };
constexpr float kSpiralTurns = 2.5f, kSpiralRadius = 0.075f;

// Heschl's gyrus: its two ends (MNI, right side).
constexpr Vec3 kHeschlLowMni { 56.0f, -11.0f, 3.0f };   // anterolateral: low frequencies
constexpr Vec3 kHeschlHighMni { 38.0f, -29.0f, 10.0f }; // posteromedial: high frequencies

Vec3 mirror (Vec3 v, int side) noexcept
{
    return { v.x * sideSign (side), v.y, v.z };
}

/** The dorsal cochlear nucleus from the station's centre (which stands for the ventral one), right side. */
constexpr Vec3 kDorsalPart { -0.008f, 0.03f, -0.04f };
/** Half the length of a relay's drawn pitch map. */
constexpr float kMapHalf = 0.034f;

/** Which way the low notes lie in a relay's pitch map (a unit vector; right side, +x outwards): lower and outer in the cochlear
    nucleus (Muniak et al. 2013, mouse), upper, back and outer in the colliculus (De Martino et al. 2013), lower and outer in the
    geniculate (after Moerel et al. 2015). */
Vec3 pitchAxis (Station s) noexcept
{
    switch (s)
    {
        case Station::CochlearNucleus: return { 0.33f, -0.944f, 0.0f };
        case Station::InferiorColliculus: return { 0.577f, 0.577f, -0.577f };
        default: return { 0.707f, -0.707f, 0.0f };
    }
}

/** Uniform Catmull-Rom through the waypoints, resampled to `count` points equally spaced along its length. */
void sampleCurve (const std::vector<Vec3>& way, int count, std::vector<Vec3>& out)
{
    std::vector<Vec3> dense;
    const int spans = static_cast<int> (way.size()) - 1;
    constexpr int kPerSpan = 32;
    const auto at = [&way] (int i) { return way[static_cast<size_t> (std::clamp (i, 0, static_cast<int> (way.size()) - 1))]; };
    for (int s = 0; s < spans; ++s)
    {
        const Vec3 p0 = s == 0 ? at (0) * 2.0f - at (1) : at (s - 1);
        const Vec3 p1 = at (s), p2 = at (s + 1);
        const Vec3 p3 = s + 2 > spans ? at (spans) * 2.0f - at (spans - 1) : at (s + 2);
        for (int k = 0; k < kPerSpan; ++k)
        {
            const float t = static_cast<float> (k) / kPerSpan, t2 = t * t, t3 = t2 * t;
            const Vec3 v = (p1 * 2.0f + (p2 - p0) * t + (p0 * 2.0f - p1 * 5.0f + p2 * 4.0f - p3) * t2 + (p1 * 3.0f - p0 - p2 * 3.0f + p3) * t3) * 0.5f;
            dense.push_back (v);
        }
    }
    dense.push_back (way.back());
    std::vector<float> cumulative (dense.size(), 0.0f);
    for (size_t i = 1; i < dense.size(); ++i)
        cumulative[i] = cumulative[i - 1] + length (dense[i] - dense[i - 1]);
    const float total = cumulative.back();
    size_t j = 0;
    for (int i = 0; i < count; ++i)
    {
        const float want = total * static_cast<float> (i) / static_cast<float> (count - 1);
        while (j + 2 < dense.size() && cumulative[j + 1] < want)
            ++j;
        const float span = cumulative[j + 1] - cumulative[j];
        const float f = span > 1.0e-9f ? std::clamp ((want - cumulative[j]) / span, 0.0f, 1.0f) : 0.0f;
        out.push_back (lerp (dense[j], dense[j + 1], f));
    }
    out[out.size() - static_cast<size_t> (count)] = way.front();
    out.back() = way.back();
}

/** Uniform cubic B-spline drawn towards the waypoints (through the first and the last), resampled to `count` points equally
    spaced along its length: rounder than sampleCurve, no tight bends. */
void sampleLoose (const std::vector<Vec3>& way, int count, std::vector<Vec3>& out)
{
    const int n = static_cast<int> (way.size());
    const auto at = [&way, n] (int i)
    {
        if (i < 0)
            return way[0] * 2.0f - way[1];
        if (i >= n)
            return way[static_cast<size_t> (n - 1)] * 2.0f - way[static_cast<size_t> (n - 2)];
        return way[static_cast<size_t> (i)];
    };
    std::vector<Vec3> dense;
    constexpr int kPerSpan = 6;
    for (int s = 0; s < n - 1; ++s)
        for (int k = 0; k < kPerSpan; ++k)
        {
            const float t = static_cast<float> (k) / kPerSpan, t2 = t * t, t3 = t2 * t;
            dense.push_back ((at (s - 1) * (1.0f - 3.0f * t + 3.0f * t2 - t3) + at (s) * (4.0f - 6.0f * t2 + 3.0f * t3)
                              + at (s + 1) * (1.0f + 3.0f * t + 3.0f * t2 - 3.0f * t3) + at (s + 2) * t3)
                             * (1.0f / 6.0f));
        }
    dense.push_back (way.back());
    sampleCurve (dense, count, out);
}

float hueToRgb (float p, float q, float t) noexcept
{
    if (t < 0.0f)
        t += 1.0f;
    if (t > 1.0f)
        t -= 1.0f;
    if (t < 1.0f / 6.0f)
        return p + (q - p) * 6.0f * t;
    if (t < 0.5f)
        return q;
    if (t < 2.0f / 3.0f)
        return p + (q - p) * (2.0f / 3.0f - t) * 6.0f;
    return p;
}
} // namespace

// =============================================================================
// Small vector helpers
// =============================================================================
Vec3 operator+ (Vec3 a, Vec3 b) noexcept { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
Vec3 operator- (Vec3 a, Vec3 b) noexcept { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
Vec3 operator* (Vec3 a, float s) noexcept { return { a.x * s, a.y * s, a.z * s }; }
float length (Vec3 v) noexcept { return std::sqrt (v.x * v.x + v.y * v.y + v.z * v.z); }
Vec3 lerp (Vec3 a, Vec3 b, float t) noexcept { return a + (b - a) * t; }

double bandHz (int band) noexcept
{
    const double t = static_cast<double> (std::clamp (band, 0, kBands - 1)) / (kBands - 1);
    return kLowHz * std::pow (kHighHz / kLowHz, t);
}

std::array<float, 3> frequencyRgb (double hz) noexcept
{
    const double f = std::log2 (std::max (hz, 1.0));
    const auto x = static_cast<float> (std::clamp ((f - std::log2 (kLowHz)) / (std::log2 (kHighHz) - std::log2 (kLowHz)), 0.0, 1.0));
    const float h = 0.52f * x, s = 0.95f, l = 0.58f;
    const float q = l < 0.5f ? l * (1.0f + s) : l + s - l * s;
    const float p = 2.0f * l - q;
    return { hueToRgb (p, q, h + 1.0f / 3.0f), hueToRgb (p, q, h), hueToRgb (p, q, h - 1.0f / 3.0f) };
}

// =============================================================================
// The table
// =============================================================================
const std::vector<BrainAnatomy::MniEntry>& BrainAnatomy::mniTable()
{
    // Approximate MNI coordinates (mm) of the right-side structure; x is mirrored for the left.
    // docs/06 §6.4.2 lists them with their sources.
    static const std::vector<MniEntry> table {
        { Station::Ear, { 108.0f, -18.0f, -1.0f }, "drawn beside the head, not an atlas place" },
        { Station::Cochlea, { 33.0f, -22.0f, -38.0f }, "petrous temporal bone, approximate (drawn outside the head)" },
        { Station::CochlearNucleus, { 14.0f, -43.0f, -45.0f }, "pontomedullary junction, dorsolateral; approximate" },
        { Station::Mso, { 9.0f, -34.0f, -40.0f }, "superior olive, medial part; approximate" },
        { Station::Lso, { 13.0f, -35.0f, -41.0f }, "superior olive, lateral part; approximate" },
        { Station::LateralLemniscus, { 13.0f, -35.0f, -25.0f }, "nuclei of the lateral lemniscus, lateral pons; approximate" },
        { Station::InferiorColliculus, { 6.0f, -35.0f, -10.0f }, "midbrain tectum; approximate" },
        { Station::Mgn, { 15.0f, -26.0f, -6.0f }, "thalamus, medial geniculate body; approximate" },
        { Station::Heschl, { 47.0f, -20.0f, 7.0f }, "Te1.0, Morosan et al. 2001 (approximate centre)" },
        { Station::Premotor, { 30.0f, -4.0f, 58.0f }, "dorsal premotor, after Mayka et al. 2006 (approximate)" },
        { Station::Sma, { 4.0f, -7.0f, 55.0f }, "SMA proper, after Mayka et al. 2006 (approximate)" },
        { Station::Putamen, { 25.0f, 2.0f, 0.0f }, "Harvard-Oxford subcortical atlas centre (approximate)" },
        { Station::Ventrolateral, { 13.0f, -13.0f, 6.0f }, "thalamus, ventrolateral nucleus; approximate" },
        { Station::Cerebellum, { 24.0f, -64.0f, -24.0f }, "cerebellar lobule VI; approximate" },
        { Station::Ifg, { 50.0f, 14.0f, 12.0f }, "pars opercularis (BA 44); approximate" },
        { Station::Caudate, { 13.0f, 12.0f, 10.0f }, "Harvard-Oxford subcortical atlas, caudate head (approximate)" },
        { Station::Accumbens, { 10.0f, 12.0f, -8.0f }, "Harvard-Oxford subcortical atlas centre (approximate)" },
        { Station::Vta, { 0.0f, -16.0f, -12.0f }, "ventral midbrain (both sides at about x = 4); approximate" },
    };
    return table;
}

// =============================================================================
// Mapping
// =============================================================================
Vec3 BrainAnatomy::fromMni (Vec3 mni) noexcept
{
    return { mni.x / kMmPerUnit, (mni.z - 10.0f) / kMmPerUnit, (mni.y + 18.0f) / kMmPerUnit };
}

float BrainAnatomy::cochleaPlace (double hz) noexcept
{
    // Greenwood (1990), human: f = A (10^(a x) - k), x = distance from the apex (0..1).
    constexpr double kA = 165.4, kAlpha = 2.1, kK = 0.88;
    const double fromApex = std::log10 (std::max (hz, 1.0) / kA + kK) / kAlpha;
    return static_cast<float> (std::clamp (1.0 - fromApex, 0.0, 1.0));
}

float BrainAnatomy::heschlCoordinate (double hz) noexcept
{
    const double t = (std::log2 (std::max (hz, 1.0)) - std::log2 (kLowHz)) / (std::log2 (kHighHz) - std::log2 (kLowHz));
    return static_cast<float> (std::clamp (t, 0.0, 1.0));
}

float BrainAnatomy::stationDelay (Station s) noexcept
{
    switch (s)
    {
        case Station::Cochlea: return kCanalSeconds;
        case Station::CochlearNucleus: return kCanalSeconds + kSlowDown * kLatencyCn;
        case Station::Mso:
        case Station::Lso: return kCanalSeconds + kSlowDown * kLatencySoc;
        case Station::LateralLemniscus: return kCanalSeconds + kSlowDown * kLatencyNll;
        case Station::InferiorColliculus: return kCanalSeconds + kSlowDown * kLatencyIc;
        case Station::Mgn: return kCanalSeconds + kSlowDown * kLatencyMgn;
        case Station::Heschl: return kCanalSeconds + kSlowDown * kLatencyCortex;
        default: return 0.0f;
    }
}

Vec3 BrainAnatomy::cochleaPoint (int side, float place) const noexcept
{
    const float u = std::clamp (place, 0.0f, 1.0f);
    const float th = u * kSpiralTurns * 2.0f * kPi;
    const float r = kSpiralRadius * (1.0f - 0.72f * u);
    const Vec3 c = mirror (kCochleaDrawn, side);
    return { c.x, c.y + r * std::sin (th), c.z + r * std::cos (th) };
}

Vec3 BrainAnatomy::heschlPoint (int side, float t) const noexcept
{
    return lerp (fromMni (mirror (kHeschlLowMni, side)), fromMni (mirror (kHeschlHighMni, side)), std::clamp (t, 0.0f, 1.0f));
}

Vec3 BrainAnatomy::earCentre (int side) const noexcept
{
    return mirror (kEarDrawn, side);
}

// =============================================================================
// Build
// =============================================================================
const BrainAnatomy& BrainAnatomy::get()
{
    static const BrainAnatomy instance;
    return instance;
}

BrainAnatomy::BrainAnatomy()
{
    buildNodes();
    buildPoints();
    placeCorticalNodes();
    // Top to bottom: drawn in this order, consecutive points land on nearby rows of the frame (cache friendly;
    // the brain mostly turns about the vertical axis).
    std::stable_sort (points.begin(), points.end(), [] (const Point& a, const Point& b) { return a.p.y > b.p.y; });
    buildTracts();
}

void BrainAnatomy::buildNodes()
{
    struct Info
    {
        Station s;
        NodeKind kind;
        const char* name;
        const char* role;
        bool heuristic;
        float extent;
    };
    static const Info info[] = {
        { Station::Ear, NodeKind::Ear, "Ear", "Sound enters through the ear canal, the single line to the cochlea (air, not a nerve).", false, 0.13f },
        { Station::Cochlea, NodeKind::Cochlea, "Cochlea",
          "Splits the sound into frequencies: high notes at its base (outer turn), low notes at its apex (centre). Each of the 32 "
          "wires that leave it stands for about a thousand of the hearing nerve's roughly 30,000 fibres and carries the notes of its "
          "place; they are drawn much wider apart than in life.",
          false, 0.08f },
        { Station::CochlearNucleus, NodeKind::Nucleus, "Cochlear nucleus",
          "First stop in the brainstem (about 2 ms): every fibre of the auditory nerve ends here, on the same side, and splits in two: "
          "one branch to the front part, one to the back. From here several routes run side by side, most of them to the other side; "
          "they really lie within millimetres of each other.",
          false, 0.05f },
        { Station::Mso, NodeKind::Nucleus, "Superior olive: MSO",
          "Medial superior olive (about 3.5 ms): excited by both ears alike, it compares their timing for low frequencies (where a "
          "sound is). Its output stays on its own side.",
          false, 0.03f },
        { Station::Lso, NodeKind::Nucleus, "Superior olive: LSO",
          "Lateral superior olive (about 3.5 ms): excited by its own ear and inhibited by the other ear (through the trapezoid body "
          "and the MNTB), so it lights for the side where a high sound is louder. Its output crosses to the other side.",
          false, 0.03f },
        { Station::LateralLemniscus, NodeKind::Nucleus, "Lateral lemniscus",
          "The ascending tract to the midbrain and its nuclei (about 4.5 ms). The LSO's output and the cochlear nucleus's direct route "
          "cross to it, so from here on each side carries mostly the other ear.",
          false, 0.03f },
        { Station::InferiorColliculus, NodeKind::Nucleus, "Inferior colliculus",
          "Midbrain hub of the hearing pathway (about 5.5 ms): every ascending route meets here.", false, 0.05f },
        { Station::Mgn, NodeKind::Nucleus, "Medial geniculate nucleus",
          "The thalamus's hearing relay (about 9 ms) to the auditory cortex.", false, 0.05f },
        { Station::Heschl, NodeKind::Heschl, "Heschl's gyrus (primary auditory cortex)",
          "Arrives about 15 ms after the ear, buried in the lateral sulcus. In the classic picture low notes land at its front outer "
          "end, high notes at its back inner end. Percussive sound (fast changes in time) weighs a little more on the left, tonal "
          "sound (fine detail in pitch) on the right: a simplification of Zatorre and Belin 2001.",
          false, 0.15f },
        { Station::Premotor, NodeKind::Cortex, "Premotor cortex",
          "Movement planning: lights on the beat, from the auditory cortex (dorsal stream) and the thalamus.", true, 0.1f },
        { Station::Sma, NodeKind::Cortex, "Supplementary motor area (SMA)",
          "Timing and the urge to move: part of the beat network (Grahn and Brett 2007).", true, 0.1f },
        { Station::Putamen, NodeKind::Nucleus, "Putamen", "Basal ganglia: keeps the beat (Grahn and Brett 2007).", true, 0.1f },
        { Station::Ventrolateral, NodeKind::Nucleus, "Ventrolateral thalamus",
          "Relays the cerebellum's timing to the premotor cortex (the tract crosses the midline).", true, 0.05f },
        { Station::Cerebellum, NodeKind::Cerebellum, "Cerebellum",
          "Timing: lights on the beat (its input comes through the pons from the other side) and sends it to the opposite thalamus.",
          true, 0.15f },
        { Station::Ifg, NodeKind::Cortex, "Inferior frontal gyrus",
          "Musical syntax: a chord that does not fit the key answers here about 0.2 s later, mostly on the right (the ERAN, Koelsch).",
          true, 0.1f },
        { Station::Caudate, NodeKind::Nucleus, "Caudate",
          "Dopamine during the anticipation of a peak: lights in a build-up (Salimpoor et al. 2011).", true, 0.08f },
        { Station::Accumbens, NodeKind::Nucleus, "Nucleus accumbens",
          "Dopamine and reward at a peak moment (Salimpoor et al. 2011: listeners' chills; 2013: its coupling with the auditory "
          "cortex); here the detected drop stands in for that moment.",
          true, 0.05f },
        { Station::Vta, NodeKind::Nucleus, "Ventral tegmental area (VTA)",
          "Midbrain dopamine neurons: the VTA mainly feeds the nucleus accumbens, the neighbouring substantia nigra mainly the "
          "caudate (drawn here as one source).",
          true, 0.06f },
    };
    const auto& table = mniTable();
    for (const auto& i : info)
    {
        Vec3 mni;
        for (const auto& e : table)
            if (e.station == i.s)
                mni = e.mni;
        for (int side = kLeft; side <= kRight; ++side)
        {
            if (i.s == Station::Vta && side == kRight)
                continue;
            auto& n = nodes[static_cast<size_t> (node (i.s, side))];
            n.station = i.s;
            n.side = side;
            n.kind = i.kind;
            n.name = i.name;
            n.role = i.role;
            n.heuristic = i.heuristic;
            n.extent = i.extent;
            n.mni = mirror (mni, side);
            n.position = fromMni (n.mni);
        }
    }
    for (int side = kLeft; side <= kRight; ++side)
    {
        nodes[static_cast<size_t> (node (Station::Ear, side))].position = earCentre (side);
        nodes[static_cast<size_t> (node (Station::Cochlea, side))].position = mirror (kCochleaDrawn, side);
        nodes[static_cast<size_t> (node (Station::Heschl, side))].position = heschlPoint (side, 0.5f);
    }
}

void BrainAnatomy::buildPoints()
{
    Rng rng;
    points.reserve (12500);
    const auto add = [this] (Vec3 p, PointKind kind, int side, int nodeIndex, float tonotopy)
    {
        Point pt;
        pt.p = p;
        pt.kind = kind;
        pt.side = static_cast<int8_t> (side);
        pt.node = static_cast<int16_t> (nodeIndex);
        pt.tonotopy = tonotopy;
        points.push_back (pt);
    };

    // Cortex: two folded ellipsoids (the approved mockup's shape), the lateral (Sylvian) and central sulci left open,
    // the medial walls drawn in towards the midline.
    for (int i = 0; i < 9000; ++i)
    {
        const int side = (i % 2) != 0 ? kRight : kLeft;
        const float s = sideSign (side);
        const auto d = rng.direction();
        if (d.x * s < -0.55f)
            continue;
        if (std::abs (d.x) > 0.42f && d.z > -0.35f && std::abs (d.y + 0.12f - 0.2f * d.z) < 0.035f)
            continue; // lateral sulcus
        if (d.y > 0.25f && std::abs (d.z - 0.05f - 0.15f * d.y) < 0.022f)
            continue; // central sulcus
        const float f = 1.0f + 0.05f * std::sin (17.0f * d.z + 5.0f * std::sin (6.0f * d.y)) * std::sin (13.0f * d.y + 4.0f * std::cos (9.0f * d.z));
        float x = s * 0.37f + 0.43f * d.x * f, y = 0.6f * d.y * f;
        const float z = 0.95f * d.z * f;
        if (y < -0.36f)
            y = -0.36f + (y + 0.36f) * 0.35f;
        if (d.x * s < -0.4f)
            x = s * 0.05f + (x - s * 0.05f) * 0.3f;
        add ({ x, y, z }, PointKind::Cortex, side, -1, 0.0f);
    }

    // Cerebellum: two folded halves under the occipital lobe (each half is its node).
    for (int i = 0; i < 900; ++i)
    {
        const auto d = rng.direction();
        const float f = 1.0f + 0.07f * std::sin (60.0f * d.y);
        const int side = d.x < 0.0f ? kLeft : kRight;
        add ({ 0.52f * d.x * f, -0.5f + 0.22f * d.y * f, -0.49f + 0.3f * d.z * f }, PointKind::Cerebellum, side,
             node (Station::Cerebellum, side), 0.0f);
    }

    // Brainstem: midbrain (top) to medulla, wider at the pons.
    const Vec3 top = fromMni ({ 0.0f, -22.0f, -2.0f }), bottom = fromMni ({ 0.0f, -44.0f, -64.0f });
    for (int i = 0; i < 420; ++i)
    {
        const float t = rng.next(), a = rng.next() * 2.0f * kPi;
        const float bulge = 1.0f + 0.25f * std::exp (-((t - 0.4f) / 0.2f) * ((t - 0.4f) / 0.2f));
        const float rx = (0.1f + 0.02f * rng.next()) * bulge, rz = (0.075f + 0.015f * rng.next()) * bulge;
        const Vec3 c = lerp (top, bottom, t);
        add ({ c.x + rx * std::cos (a), c.y, c.z + rz * std::sin (a) }, PointKind::Brainstem, 0, -1, 0.0f);
    }

    // Heschl's gyrus: a strip along its axis, each point with its tonotopic coordinate.
    for (int side = kLeft; side <= kRight; ++side)
        for (int i = 0; i < 560; ++i)
        {
            const float u = rng.next();
            const Vec3 p = heschlPoint (side, u);
            add ({ p.x + (rng.next() - 0.5f) * 0.06f, p.y + (rng.next() - 0.5f) * 0.035f, p.z + (rng.next() - 0.5f) * 0.07f }, PointKind::Heschl,
                 side, node (Station::Heschl, side), u);
        }

    // Nuclei: one blob each, denser in the middle.
    struct Blob
    {
        Station s;
        Vec3 radius;
        int count;
        PointKind kind;
    };
    static const Blob blobs[] = {
        { Station::CochlearNucleus, { 0.045f, 0.04f, 0.05f }, 90, PointKind::Nucleus },
        { Station::Mso, { 0.022f, 0.02f, 0.035f }, 50, PointKind::Nucleus },
        { Station::Lso, { 0.022f, 0.02f, 0.035f }, 50, PointKind::Nucleus },
        { Station::LateralLemniscus, { 0.02f, 0.04f, 0.025f }, 40, PointKind::Nucleus },
        { Station::InferiorColliculus, { 0.045f, 0.035f, 0.04f }, 90, PointKind::Nucleus },
        { Station::Mgn, { 0.04f, 0.035f, 0.045f }, 90, PointKind::Nucleus },
        { Station::Ventrolateral, { 0.045f, 0.04f, 0.05f }, 80, PointKind::Nucleus },
        { Station::Putamen, { 0.055f, 0.085f, 0.13f }, 200, PointKind::Putamen },
        { Station::Caudate, { 0.045f, 0.055f, 0.12f }, 160, PointKind::Caudate },
        { Station::Accumbens, { 0.045f, 0.04f, 0.05f }, 120, PointKind::Limbic },
        { Station::Vta, { 0.06f, 0.03f, 0.045f }, 100, PointKind::Limbic },
    };
    for (const auto& b : blobs)
        for (int side = kLeft; side <= kRight; ++side)
        {
            if (b.s == Station::Vta && side == kRight)
                continue;
            const int n = node (b.s, side);
            const Vec3 c = nodes[static_cast<size_t> (n)].position;
            for (int i = 0; i < b.count; ++i)
            {
                const auto d = rng.direction();
                const float q = std::cbrt (rng.next());
                add ({ c.x + b.radius.x * d.x * q, c.y + b.radius.y * d.y * q, c.z + b.radius.z * d.z * q }, b.kind, side, n, 0.0f);
            }
        }

    // The cochlear nucleus's dorsal part, where the second branch of every nerve fibre ends: a small lobe behind and above (its
    // own random numbers, so the rest of the cloud stays where it was).
    Rng extra;
    extra.state = 0x3c6ef372u;
    for (int side = kLeft; side <= kRight; ++side)
    {
        const int n = node (Station::CochlearNucleus, side);
        const Vec3 c = nodes[static_cast<size_t> (n)].position + mirror (kDorsalPart, side);
        for (int i = 0; i < 40; ++i)
        {
            const auto d = extra.direction();
            const float q = std::cbrt (extra.next());
            add ({ c.x + 0.03f * d.x * q, c.y + 0.026f * d.y * q, c.z + 0.03f * d.z * q }, PointKind::Nucleus, side, n, 0.0f);
        }
    }

    // The stations with a pitch map: where each of their points lies on it.
    for (auto& p : points)
        if (p.node >= 0)
        {
            const auto& n = nodes[static_cast<size_t> (p.node)];
            const int map = pitchMapOf (n.station);
            if (map < 0)
                continue;
            Vec3 d = p.p - n.position;
            d.x *= sideSign (n.side);
            if (n.station == Station::CochlearNucleus && d.z < 0.6f * kDorsalPart.z)
                d = d - kDorsalPart; // each part of the cochlear nucleus has a map of its own
            const Vec3 low = pitchAxis (n.station);
            p.pitchMap = static_cast<int8_t> (map);
            p.tonotopy = std::clamp (0.5f - (d.x * low.x + d.y * low.y + d.z * low.z) / (2.0f * kMapHalf), 0.0f, 1.0f);
        }
}

void BrainAnatomy::placeCorticalNodes()
{
    // Premotor, SMA and IFG sit on the drawn cortex: the mean of the 8 cortex points nearest their coordinate.
    for (const Station s : { Station::Premotor, Station::Sma, Station::Ifg })
        for (int side = kLeft; side <= kRight; ++side)
        {
            auto& n = nodes[static_cast<size_t> (node (s, side))];
            const Vec3 target = fromMni (n.mni);
            std::array<std::pair<float, size_t>, 8> best;
            best.fill ({ 1.0e9f, 0 });
            for (size_t i = 0; i < points.size(); ++i)
            {
                const auto& p = points[i];
                if (p.kind != PointKind::Cortex || p.side != side)
                    continue;
                const float d = length (p.p - target);
                if (d < best.back().first)
                {
                    best.back() = { d, i };
                    std::sort (best.begin(), best.end());
                }
            }
            Vec3 sum;
            for (const auto& b : best)
                sum = sum + points[b.second].p;
            n.position = sum * (1.0f / static_cast<float> (best.size()));
        }

    // Cortex points near those patches belong to them (the closest patch, if it is near enough).
    for (auto& p : points)
    {
        if (p.kind != PointKind::Cortex)
            continue;
        float bestWeight = 0.0f;
        int bestNode = -1;
        for (const Station s : { Station::Premotor, Station::Sma, Station::Ifg })
        {
            const int n = node (s, p.side);
            const Vec3 d = p.p - nodes[static_cast<size_t> (n)].position;
            const float w = std::exp (-(d.x * d.x + d.y * d.y + d.z * d.z) / (s == Station::Ifg ? 0.014f : 0.02f));
            if (w > bestWeight)
            {
                bestWeight = w;
                bestNode = n;
            }
        }
        if (bestWeight >= 0.35f)
            p.node = static_cast<int16_t> (bestNode);
    }
}

// =============================================================================
// Tracts: bundles of fibres
// =============================================================================
Tract& BrainAnatomy::addTract (const char* name, TractKind kind, int from, int to, int side, int segments)
{
    Tract t;
    t.name = name;
    t.kind = kind;
    t.from = from;
    t.to = to;
    t.side = side;
    t.segments = segments;
    t.firstFibre = static_cast<int> (fibres.size());
    if (kind == TractKind::Auditory)
    {
        const auto& a = nodes[static_cast<size_t> (from)];
        const auto& b = nodes[static_cast<size_t> (to)];
        t.delayStart = a.station == Station::Ear ? 0.0f : stationDelay (a.station);
        t.delayEnd = stationDelay (b.station);
    }
    tracts.push_back (t);
    return tracts.back();
}

void BrainAnatomy::addFibre (int row, const std::vector<Vec3>& waypoints, float radius, float shade, int firstStep, bool loose)
{
    auto& t = tracts.back();
    Fibre f;
    f.tract = static_cast<int> (tracts.size()) - 1;
    f.row = row;
    f.firstStep = firstStep;
    f.numPoints = t.segments + 1 - firstStep;
    f.firstPoint = static_cast<int> (fibrePoints.size());
    f.radius = radius;
    f.shade = shade;
    if (loose)
        sampleLoose (waypoints, f.numPoints, fibrePoints);
    else
        sampleCurve (waypoints, f.numPoints, fibrePoints);
    fibres.push_back (f);
    ++t.numFibres;
}

int BrainAnatomy::findTract (const char* name) const noexcept
{
    for (size_t i = 0; i < tracts.size(); ++i)
        if (std::strcmp (tracts[i].name, name) == 0)
            return static_cast<int> (i);
    return -1;
}

double BrainAnatomy::rowHz (const Tract& tract, int row) noexcept
{
    const int first = tract.firstBand + row * tract.bandsPerRow;
    return std::sqrt (bandHz (first) * bandHz (first + tract.bandsPerRow - 1));
}

std::vector<Vec3> BrainAnatomy::patchPlaces (int nodeIndex, int count) const
{
    // Farthest-point sampling of the patch's points: the strands end on dots of the cortex, spread over it.
    const auto& n = nodes[static_cast<size_t> (nodeIndex)];
    std::vector<Vec3> places;
    while (static_cast<int> (places.size()) < count)
    {
        float bestDistance = -1.0f;
        Vec3 best = n.position;
        for (const auto& p : points)
        {
            if (p.node != nodeIndex || length (p.p - n.position) > 0.95f * n.extent)
                continue;
            float d = places.empty() ? 1.0f / (1.0f + length (p.p - n.position)) : 1.0e9f;
            for (const auto& q : places)
                d = std::min (d, length (p.p - q));
            if (d > bestDistance)
            {
                bestDistance = d;
                best = p.p;
            }
        }
        places.push_back (best);
    }
    return places;
}

namespace
{
constexpr float kWire = 0.0014f, kStrand = 0.0017f; // half widths of the unlit fibres (view units)

/** Where a bundle passes: the place of its middle fibre, how far its lowest / highest fibre lies from it (-/+ spread) and how the
    outer ones bend away (a curved sheet of fibres in cross-section, never a flat one). Own-side coordinates: +x is the
    tract's own side, -x the other one. */
struct Stop
{
    Vec3 p, spread, bow;
};

/** The place of the fibre at q (0 lowest .. 1 highest of the bundle) in a stop. */
Vec3 along (const Stop& s, float q) noexcept
{
    const float v = 2.0f * q - 1.0f;
    return s.p + s.spread * v + s.bow * (v * v - 0.4f);
}

float smooth (float from, float to, float x) noexcept
{
    const float t = std::clamp ((x - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

Vec3 cross (Vec3 a, Vec3 b) noexcept { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }

// The auditory nerve's open part (nerveOffset): half its width, how deep its curved cross-section is, how the section is turned
// about the nerve (radians; in the middle, and from there to either end), where along the way it is widest, and what is left of
// the spread at the brainstem. Found by a search over a full turn of the view (15-degree steps): from no side do the
// wires double back, meet in a spike or close up to one line, but for the moment an ear points straight at the viewer.
constexpr float kNerveHalf = 0.12f, kNerveDepth = 0.075f, kNerveRoll = 0.34f, kNerveTwist = -0.23f, kNerveWidest = 0.46f, kNerveEnd = 0.16f;

/** How far the nerve fibre with v = -1 (lowest) .. 1 (highest) lies from the nerve's middle at u = 0 (cochlea) .. 1 (brainstem),
    `direction` being the nerve's course there: a rolled sheet that opens and closes smoothly (a bell along the way). */
Vec3 nerveOffset (float v, float u, Vec3 direction) noexcept
{
    const Vec3 t = direction * (1.0f / length (direction));
    Vec3 up = Vec3 { 0.0f, 1.0f, 0.0f } - t * t.y;
    up = up * (1.0f / length (up));
    const Vec3 out = cross (t, up);
    const float across = kNerveHalf * v, deep = kNerveDepth * (v * v - 0.87f);
    const float turn = kNerveRoll + kNerveTwist * (0.5f - u);
    const float x = u < kNerveWidest ? 0.5f * u / kNerveWidest : 0.5f + 0.5f * (u - kNerveWidest) / (1.0f - kNerveWidest);
    const float bell = std::pow (std::max (0.0f, std::sin (kPi * x)), 1.4f);
    const float open = u < kNerveWidest ? bell : kNerveEnd + (1.0f - kNerveEnd) * bell;
    return (up * (across * std::cos (turn) - deep * std::sin (turn)) + out * (across * std::sin (turn) + deep * std::cos (turn))) * open;
}
} // namespace

void BrainAnatomy::buildTracts()
{
    // Cochlea spirals (base first) and ear rings.
    for (int side = kLeft; side <= kRight; ++side)
    {
        auto& spiral = spirals[static_cast<size_t> (side)];
        for (int i = 0; i < kSpiralPoints; ++i)
            spiral.push_back (cochleaPoint (side, spiralPlace (i)));
        auto& ring = rings[static_cast<size_t> (side)];
        const Vec3 c = earCentre (side);
        for (int i = 0; i < kRingPoints; ++i)
        {
            const float a = 2.0f * kPi * static_cast<float> (i) / static_cast<float> (kRingPoints);
            ring.push_back ({ c.x, c.y + 0.13f * std::sin (a), c.z + 0.13f * std::cos (a) });
        }
    }
    for (int side = kLeft; side <= kRight; ++side)
    {
        buildHearing (side);
        buildBeyondHearing (side);
    }
    // Where each tract counts as being when the view draws them back to front: its middle, but the nerve's where it meets the
    // brainstem's routes (not where the ear is).
    for (auto& t : tracts)
    {
        const bool nerve = nodes[static_cast<size_t> (t.from)].station == Station::Cochlea;
        Vec3 sum;
        int count = 0;
        for (int i = t.firstFibre; i < t.firstFibre + t.numFibres; ++i)
        {
            const auto& f = fibres[static_cast<size_t> (i)];
            for (int k = nerve ? kMaxSegments - kSplitSteps - f.firstStep : 0; k < f.numPoints; ++k, ++count)
                sum = sum + fibrePoints[static_cast<size_t> (f.firstPoint + k)];
        }
        t.centre = sum * (1.0f / static_cast<float> (count));
    }
}

void BrainAnatomy::buildHearing (int s)
{
    const int o = 1 - s;
    Rng rng;
    rng.state = 0x51ed270bu; // the same small irregularities on both sides (mirrored)
    const auto name = [s] (const char* left, const char* right) { return s == kLeft ? left : right; };
    const auto N = [s] (Station st) { return node (st, s); };
    const auto O = [o] (Station st) { return node (st, o); };
    // Own-side coordinates of a station (+x: this side).
    const auto own = [this] (Station st)
    {
        const Vec3 p = nodes[static_cast<size_t> (node (st, kRight))].position;
        return Vec3 { std::abs (p.x), p.y, p.z };
    };
    const auto mm = [] (float x, float y, float z) { return fromMni ({ x, y, z }); };
    // In a dense bundle every second fibre is dimmer at rest, so it still shows its threads.
    const auto shade = [&rng] (int row) { return (row % 2 == 0 ? 0.86f : 0.56f) + 0.14f * rng.next(); };

    // ---- Landing places by pitch (g: 0 = 30 Hz .. 1 = 16 kHz; l: the same within the bundle) ---------------------------
    // Two tracts that meet at a station meet wire on wire. The places lie on the station's pitch map (pitchAxis), each a
    // little off the line, so a bundle does not end in a straight cut.
    const auto onMap = [&own] (Station st, float g, float half)
    {
        const Vec3 axis = pitchAxis (st);
        const float off = 0.007f * std::sin (23.0f * g + 0.7f);
        return own (st) + axis * (half * (1.0f - 2.0f * g)) + cross (axis, { 0.0f, 0.0f, 1.0f }) * off + Vec3 { 0.0f, 0.0f, 0.009f * std::cos (31.0f * g) };
    };
    // The cochlear nucleus: the ventral part in front, the dorsal one behind and above, each with its own map.
    const auto ventral = [&onMap] (float, float g) { return onMap (Station::CochlearNucleus, g, 0.019f) + Vec3 { 0.0f, -0.005f, 0.032f }; };
    const auto dorsal = [&onMap] (float, float g) { return onMap (Station::CochlearNucleus, g, 0.012f) + Vec3 { -0.004f, 0.017f, -0.032f }; };
    const auto mso = [&own] (float l, float) { return own (Station::Mso) + Vec3 { -0.016f, 0.004f, 0.016f } * (2.0f * l - 1.0f); };
    const auto lso = [&own] (float l, float) { return own (Station::Lso) + Vec3 { -0.012f, 0.0f, 0.018f } * (2.0f * l - 1.0f); };
    // The nuclei of the lateral lemniscus: side by side, low notes outside (no pitch ladder is known here).
    const auto nll = [&own] (float, float g)
    {
        const float v = 2.0f * g - 1.0f;
        return own (Station::LateralLemniscus) + Vec3 { -0.023f * v, 0.008f * std::sin (19.0f * g), 0.022f * (v * v - 0.4f) - 0.006f * v };
    };
    const auto ic = [&onMap] (float, float g) { return onMap (Station::InferiorColliculus, g, 0.032f); };
    const auto mgn = [&onMap] (float, float g) { return onMap (Station::Mgn, g, 0.03f); };

    /** A divided tract: one fibre per frequency group through its stops. `light`: how strongly it is shown (the main path 1). */
    const auto bundle = [&] (const char* tractName, int from, int to, Channel channel, int channelSide, float weight, float light, int segments, int firstBand,
                             int bands, int perRow, auto&& start, const std::vector<Stop>& stops, auto&& end, float radius)
    {
        auto& t = addTract (tractName, TractKind::Auditory, from, to, s, segments);
        t.channel = channel;
        t.channelSide = channelSide;
        t.weight = weight;
        t.light = light;
        t.edged = true;
        t.firstBand = firstBand;
        t.bandsPerRow = perRow;
        t.rows = bands / perRow;
        const int rows = t.rows;
        for (int r = 0; r < rows; ++r)
        {
            const float l = static_cast<float> (r) / static_cast<float> (rows - 1);
            const float g = (static_cast<float> (firstBand + r * perRow) + 0.5f * static_cast<float> (perRow - 1)) / static_cast<float> (kBands - 1);
            std::vector<Vec3> way { mirror (start (l, g), s) };
            for (const auto& stop : stops)
                way.push_back (mirror (along (stop, l) + rng.step (0.0f, 0.0025f), s));
            way.push_back (mirror (end (l, g), s));
            addFibre (r, way, radius, 0.85f + 0.15f * rng.next());
        }
    };

    // ---- The ear canal: air, one line --------------------------------------------------------------------------------
    {
        auto& t = addTract (name ("canal-L", "canal-R"), TractKind::Auditory, N (Station::Ear), N (Station::Cochlea), s, 12);
        t.channel = Channel::Ear;
        t.channelSide = s;
        addFibre (0, { earCentre (s), mirror ({ 1.12f, -0.15f, 0.04f }, s), cochleaPoint (s, 0.0f) }, 0.004f, 1.0f);
    }

    // ---- The auditory nerve ------------------------------------------------------------------------------------------
    // Each fibre leaves the spiral at its Greenwood place. The real nerve is a rolled-up sheet sorted by pitch (low notes in the
    // core, high ones outside; Arnesen and Osen 1978, cat); here the roll is half opened and much wider on the way, so the
    // fibres can be told apart, and gathers again before the brainstem.
    {
        auto& t = addTract (name ("nerve-L", "nerve-R"), TractKind::Auditory, N (Station::Cochlea), N (Station::CochlearNucleus), s, kMaxSegments);
        t.channel = Channel::Ear;
        t.channelSide = s;
        t.rows = kNerveFibres;
        t.bandsPerRow = 1;
        t.edged = true;
        t.lightAtStart = 0.1f; // the wires leave the coil out of the dark: the lit spiral shows
        const Vec3 cochlea = own (Station::Cochlea);
        constexpr int kSteps = 14;
        std::vector<Vec3> centre;
        sampleCurve ({ cochlea, { 0.74f, -0.35f, -0.05f }, { 0.43f, -0.503f, -0.176f }, { 0.21f, -0.604f, -0.236f }, own (Station::CochlearNucleus) }, kSteps + 1, centre);
        for (int r = 0; r < kNerveFibres; ++r)
        {
            const float q = static_cast<float> (r) / static_cast<float> (kNerveFibres - 1);
            const Vec3 start = cochleaPoint (kRight, cochleaPlace (bandHz (r)));
            // Not quite evenly spaced (up to a tenth of a gap off), and neighbours wander together a little.
            const float v = 2.0f * q - 1.0f + (rng.next() - 0.5f) * 0.2f * 2.0f / static_cast<float> (kNerveFibres - 1);
            const float sway = 0.0025f * std::sin (9.0f * q + 1.0f);
            std::vector<Vec3> way { start };
            for (int i = 1; i < kSteps; ++i)
            {
                const float u = static_cast<float> (i) / kSteps;
                const Vec3 course = centre[static_cast<size_t> (i + 1)] - centre[static_cast<size_t> (i - 1)];
                const float onSpiral = 1.0f - smooth (0.0f, 0.314f, u);
                way.push_back (centre[static_cast<size_t> (i)] + (start - cochlea) * onSpiral + nerveOffset (v, u, course)
                               + Vec3 { 0.0f, sway * std::sin (2.0f * kPi * u), 0.0f });
            }
            way.push_back (ventral (q, q));
            for (auto& p : way)
                p = mirror (p, s);
            addFibre (r, way, kWire, shade (r));
        }
        // The split: every fibre sends a second branch back to the dorsal part, from where it reaches the nucleus.
        const int trunk = tracts.back().firstFibre;
        for (int r = 0; r < kNerveFibres; ++r)
        {
            const float q = static_cast<float> (r) / static_cast<float> (kNerveFibres - 1);
            const auto f = fibres[static_cast<size_t> (trunk + r)];
            const int first = f.numPoints - 1 - kSplitSteps;
            const Vec3 at = fibrePoints[static_cast<size_t> (f.firstPoint + first)];
            const Vec3 before = fibrePoints[static_cast<size_t> (f.firstPoint + first - 1)];
            const Vec3 end = mirror (dorsal (q, q), s);
            addFibre (r, { at, lerp (at, end, 0.45f) + (at - before) * 0.9f, end }, kWire, f.shade, first);
        }
    }

    // ---- The superior olive (Grothe, Pecka and McAlpine 2010) ----------------------------------------------------------
    // Each cochlear nucleus excites both MSOs alike (low bands) and its own LSO (high bands); its crossed path to the other LSO
    // runs through the trapezoid body to the MNTB, which inhibits that LSO (thinner, at half weight). The crossings lie one
    // behind the other, as in life: the direct route in front and lowest, the trapezoid body, the LSO's output, the dorsal
    // route behind.
    constexpr int kHighBands = kBands - kLowBands, kLowGroup = 4, kHighGroup = 3, kGroup = 4;
    const auto toOther = [] (auto&& place)
    {
        return [place] (float l, float g)
        {
            const Vec3 p = place (l, g);
            return Vec3 { -p.x, p.y, p.z };
        };
    };
    bundle (name ("cn-mso-ipsi-L", "cn-mso-ipsi-R"), N (Station::CochlearNucleus), N (Station::Mso), Channel::Ear, s, kMsoEachEar, 0.9f, 12, 0, kLowBands, kLowGroup, ventral,
            { { mm (12.3f, -37.4f, -45.0f), { 0.0f, 0.008f, 0.008f }, {} } }, mso, kWire);
    bundle (name ("cn-mso-contra-L", "cn-mso-contra-R"), N (Station::CochlearNucleus), O (Station::Mso), Channel::Ear, s, kMsoEachEar, 1.0f, 20, 0, kLowBands, kLowGroup,
            ventral,
            { { mm (8.0f, -33.0f, -49.0f), { 0.0f, 0.01f, 0.018f }, {} },
              { mm (0.0f, -30.0f, -49.5f), { 0.0f, 0.012f, 0.02f }, {} },
              { mm (-6.0f, -31.0f, -46.0f), { 0.0f, 0.01f, 0.016f }, {} } },
            toOther (mso), kWire);
    bundle (name ("cn-lso-ipsi-L", "cn-lso-ipsi-R"), N (Station::CochlearNucleus), N (Station::Lso), Channel::Ear, s, 1.0f, 0.9f, 12, kLowBands, kHighBands, kHighGroup,
            ventral, { { mm (14.6f, -37.8f, -43.6f), { 0.0f, 0.004f, 0.008f }, {} } }, lso, kWire);
    bundle (name ("cn-lso-contra-L", "cn-lso-contra-R"), N (Station::CochlearNucleus), O (Station::Lso), Channel::Ear, s, kLsoInhibition, 0.7f, 20, kLowBands, kHighBands,
            kHighGroup, ventral,
            { { mm (8.0f, -37.0f, -46.5f), { 0.0f, 0.008f, 0.012f }, {} },
              { mm (0.0f, -34.5f, -45.5f), { 0.0f, 0.01f, 0.012f }, {} },
              { mm (-6.0f, -33.5f, -43.5f), { 0.0f, 0.008f, 0.01f }, {} } }, // the MNTB
            toOther (lso), 0.75f * kWire);

    // ---- Up to the midbrain --------------------------------------------------------------------------------------------
    // The MSO's output stays on its side, the LSO's crosses above the olives; the cochlear nucleus's direct routes (one ear, the
    // spectrum; drawn fainter than the path through the olive) cross behind (the dorsal and intermediate striae, over the back
    // of the brainstem, to the nuclei of the lateral lemniscus) and in front (the ventral nucleus's, through the trapezoid body
    // and past the olive, straight to the colliculus; Oertel et al. 2011).
    bundle (name ("mso-nll-L", "mso-nll-R"), N (Station::Mso), N (Station::LateralLemniscus), Channel::OliveLow, s, 1.0f, 1.0f, 12, 0, kLowBands, kLowGroup, mso,
            { { mm (11.5f, -33.5f, -32.5f), { -0.02f, 0.0f, 0.008f }, {} } }, nll, kWire);
    bundle (name ("lso-nll-L", "lso-nll-R"), N (Station::Lso), O (Station::LateralLemniscus), Channel::OliveHigh, s, 1.0f, 0.9f, 20, kLowBands, kHighBands, kHighGroup, lso,
            { { mm (8.0f, -37.0f, -38.5f), { 0.0f, 0.012f, 0.008f }, {} },
              { mm (0.0f, -38.5f, -37.5f), { 0.0f, 0.014f, 0.008f }, {} },
              { mm (-8.0f, -37.5f, -33.0f), { 0.0f, 0.012f, 0.01f }, {} } },
            toOther (nll), kWire);
    bundle (name ("cn-nll-contra-L", "cn-nll-contra-R"), N (Station::CochlearNucleus), O (Station::LateralLemniscus), Channel::Ear, s, kContralateral, 0.7f, 24, 0, kBands,
            kGroup, dorsal,
            { { mm (10.0f, -46.5f, -38.5f), { 0.0f, 0.016f, -0.01f }, {} },
              { mm (0.0f, -46.0f, -35.0f), { 0.0f, 0.022f, -0.008f }, {} },
              { mm (-8.5f, -42.0f, -31.0f), { 0.004f, 0.016f, -0.008f }, {} } },
            toOther (nll), kWire);
    bundle (name ("cn-ic-contra-L", "cn-ic-contra-R"), N (Station::CochlearNucleus), O (Station::InferiorColliculus), Channel::Ear, s, kContralateral, 0.75f, 32, 0, kBands,
            kGroup, ventral,
            { { mm (8.5f, -29.0f, -49.5f), { 0.0f, 0.014f, 0.018f }, {} },
              { mm (0.0f, -25.0f, -51.0f), { 0.0f, 0.018f, 0.018f }, {} },
              { mm (-9.0f, -26.5f, -47.5f), { 0.012f, 0.016f, 0.014f }, {} },
              { mm (-14.0f, -29.0f, -39.0f), { 0.017f, 0.004f, 0.012f }, {} },
              { mm (-14.8f, -31.5f, -28.0f), { 0.017f, 0.0f, 0.01f }, {} },
              { mm (-12.0f, -34.0f, -16.5f), { 0.016f, -0.006f, 0.012f }, {} } },
            toOther (ic), kWire);

    // ---- Lemniscus, brachium, radiation ----------------------------------------------------------------------------------
    bundle (name ("nll-ic-L", "nll-ic-R"), N (Station::LateralLemniscus), N (Station::InferiorColliculus), Channel::Ascend, s, 1.0f, 1.0f, 14, 0, kBands, kGroup, nll,
            { { mm (13.0f, -34.5f, -17.0f), { -0.026f, -0.004f, 0.01f }, {} } }, ic, kWire);
    bundle (name ("ic-mgn-L", "ic-mgn-R"), N (Station::InferiorColliculus), N (Station::Mgn), Channel::Ascend, s, 1.0f, 1.0f, 14, 0, kBands, kGroup, ic,
            { { mm (12.0f, -31.0f, -10.5f), { -0.008f, -0.018f, 0.014f }, { 0.006f, 0.0f, 0.0f } } }, mgn, kWire);
    // The auditory radiation: out of the thalamus, then a fan, each fibre from below onto its own place along Heschl's gyrus (low
    // notes run on to the outer front end, so their fibres are the longest).
    {
        auto& t = addTract (name ("radiation-L", "radiation-R"), TractKind::Auditory, N (Station::Mgn), N (Station::Heschl), s, 28);
        t.channel = Channel::Radiation;
        t.channelSide = s;
        t.rows = kBands;
        t.bandsPerRow = 1;
        const Stop out { { 0.262f, -0.152f, -0.082f }, { -0.008f, 0.05f, -0.016f }, { 0.0f, 0.0f, 0.02f } };
        for (int r = 0; r < kBands; ++r)
        {
            const float q = static_cast<float> (r) / static_cast<float> (kBands - 1);
            const Vec3 end = heschlPoint (kRight, heschlCoordinate (bandHz (r)));
            const Vec3 a = along (out, q) + rng.step (0.0f, 0.003f);
            const Vec3 b = lerp (a, end, 0.52f) + Vec3 { 0.0f, -0.03f, 0.0f } + rng.step (0.0f, 0.004f);
            addFibre (r, { mirror (mgn (q, q), s), mirror (a, s), mirror (b, s), mirror (end, s) }, kWire, shade (r));
        }
    }
}

void BrainAnatomy::buildBeyondHearing (int s)
{
    const int o = 1 - s;
    Rng rng;
    rng.state = 0x2f6e2b1u;
    const auto name = [s] (const char* left, const char* right) { return s == kLeft ? left : right; };
    const auto N = [s] (Station st) { return node (st, s); };
    const auto pos = [this] (int n) { return nodes[static_cast<size_t> (n)].position; };
    const auto at = [s] (float x, float y, float z) { return mirror ({ x, y, z }, s); };
    /** `count` places in a ball around a station (within its drawn size). */
    const auto around = [&] (int n, int count, float part)
    {
        const float size = part * nodes[static_cast<size_t> (n)].extent;
        std::vector<Vec3> places;
        for (int i = 0; i < count; ++i)
            places.push_back (pos (n) + rng.step (0.35f * size, size));
        return places;
    };
    /** The same around the midline VTA, on this side of it. */
    const auto midbrain = [&] (int count)
    {
        auto places = around (node (Station::Vta, s), count, 0.6f);
        for (auto& p : places)
            p.x = sideSign (s) * std::max (0.004f, std::abs (p.x));
        return places;
    };
    /** `count` places along Heschl's gyrus. */
    const auto gyrus = [this, s] (int count, float from, float to)
    {
        std::vector<Vec3> places;
        for (int i = 0; i < count; ++i)
            places.push_back (heschlPoint (s, from + (to - from) * static_cast<float> (i) / static_cast<float> (std::max (1, count - 1))));
        return places;
    };
    /** A loose bundle: strand i from starts[i] through the waypoints (each strand on its own line, `loose` apart) to ends[i]. */
    const auto strands = [&] (const std::vector<Vec3>& starts, const std::vector<Vec3>& way, const std::vector<Vec3>& ends, float loose)
    {
        for (size_t i = 0; i < starts.size(); ++i)
        {
            const Vec3 lane = rng.step (0.45f * loose, loose);
            std::vector<Vec3> w { starts[i] };
            for (const auto& p : way)
                w.push_back (p + lane + rng.step (0.0f, 0.3f * loose));
            w.push_back (lerp (w.back(), ends[i], 0.6f) + rng.step (0.0f, 0.7f * loose));
            w.push_back (ends[i]);
            addFibre (0, w, kStrand, 0.72f + 0.28f * rng.next(), 0, true);
        }
    };
    /** Starts an event tract: its strands fray out at both ends. */
    const auto tract = [&] (const char* left, const char* right, TractKind kind, int from, int to, int segments)
    {
        auto& t = addTract (name (left, right), kind, from, to, s, segments);
        t.lightAtStart = t.lightAtEnd = 0.12f;
    };

    // ---- Beat network (Grahn and Brett 2007) ---------------------------------------
    // Inferior colliculus -> the basilar pons -> the opposite cerebellar hemisphere (the pontocerebellar fibres cross
    // the midline in the basilar pons, then enter the opposite hemisphere through its middle cerebellar peduncle);
    // with the crossed cerebellothalamic tract the loop crosses twice.
    {
        const int ic = N (Station::InferiorColliculus), cerebellum = node (Station::Cerebellum, o);
        tract ("pons-cerebellum-L", "pons-cerebellum-R", TractKind::Beat, ic, cerebellum, 28);
        const auto from = around (ic, 6, 0.6f);
        const auto to = around (cerebellum, 6, 0.95f);
        strands (from, { at (0.06f, -0.33f, -0.12f), at (0.0f, -0.45f, -0.04f), at (-0.16f, -0.46f, -0.22f) }, to, 0.03f);
    }
    // Cerebellum -> the opposite ventrolateral thalamus (crossing in the midbrain).
    {
        const int cerebellum = N (Station::Cerebellum), thalamus = node (Station::Ventrolateral, o);
        tract ("cerebellum-thalamus-L", "cerebellum-thalamus-R", TractKind::Beat, cerebellum, thalamus, 28);
        const auto from = around (cerebellum, 6, 0.95f);
        const auto to = around (thalamus, 6, 0.8f);
        strands (from, { at (0.1f, -0.33f, -0.33f), at (0.0f, -0.22f, -0.2f), at (-0.06f, -0.12f, -0.06f) }, to, 0.022f);
    }
    const auto premotor = patchPlaces (N (Station::Premotor), 8), sma = patchPlaces (N (Station::Sma), 7), ifg = patchPlaces (N (Station::Ifg), 8);
    const auto first = [] (const std::vector<Vec3>& places, size_t count) { return std::vector<Vec3> (places.begin(), places.begin() + static_cast<std::ptrdiff_t> (count)); };
    tract ("thalamus-premotor-L", "thalamus-premotor-R", TractKind::Beat, N (Station::Ventrolateral), N (Station::Premotor), 24);
    strands (around (N (Station::Ventrolateral), 7, 0.8f), { at (0.23f, 0.14f, 0.07f), at (0.285f, 0.33f, 0.11f) }, first (premotor, 7), 0.034f);
    // The dorsal stream: half of the strands deep and direct (the arcuate), half by way of the parietal lobe.
    tract ("dorsal-L", "dorsal-R", TractKind::Beat, N (Station::Heschl), N (Station::Premotor), 28);
    strands (gyrus (4, 0.62f, 0.98f), { at (0.45f, 0.14f, -0.13f), at (0.42f, 0.33f, 0.0f) }, { premotor[0], premotor[2], premotor[4], premotor[6] }, 0.028f);
    strands (gyrus (4, 0.7f, 1.0f), { at (0.52f, 0.13f, -0.24f), at (0.54f, 0.31f, -0.24f), at (0.46f, 0.45f, -0.04f) },
             { premotor[1], premotor[3], premotor[5], premotor[7] }, 0.034f);
    tract ("premotor-sma-L", "premotor-sma-R", TractKind::Beat, N (Station::Premotor), N (Station::Sma), 14);
    strands (first (premotor, 6), { at (0.19f, 0.51f, 0.14f) }, first (sma, 6), 0.03f);
    tract ("sma-putamen-L", "sma-putamen-R", TractKind::Beat, N (Station::Sma), N (Station::Putamen), 24);
    strands (sma, { at (0.12f, 0.3f, 0.17f), at (0.2f, 0.09f, 0.2f) }, around (N (Station::Putamen), 7, 0.85f), 0.032f);

    // ---- Chord surprise: to the inferior frontal gyrus ----------------------------------------
    // Two ways (Frey et al. 2008): the ventral one from the front of the temporal lobe through the extreme capsule, and the
    // dorsal one over the arcuate.
    tract ("ventral-L", "ventral-R", TractKind::Chord, N (Station::Heschl), N (Station::Ifg), 24);
    strands (gyrus (5, 0.02f, 0.4f), { at (0.52f, -0.13f, 0.14f), at (0.47f, -0.13f, 0.25f) }, { ifg[0], ifg[1], ifg[3], ifg[5], ifg[6] }, 0.024f);
    strands (gyrus (3, 0.5f, 0.8f), { at (0.5f, 0.1f, -0.06f), at (0.53f, 0.2f, 0.06f), at (0.56f, 0.17f, 0.22f) }, { ifg[2], ifg[4], ifg[7] }, 0.026f);

    // ---- Reward (Salimpoor et al. 2011, 2013) ----------------------------------------
    // Auditory cortex -> the orbitofrontal cortex -> the nucleus accumbens (Martinez-Molina et al. 2019).
    tract ("heschl-accumbens-L", "heschl-accumbens-R", TractKind::Dopamine, N (Station::Heschl), N (Station::Accumbens), 28);
    strands (gyrus (6, 0.1f, 0.5f), { at (0.42f, -0.2f, 0.16f), at (0.33f, -0.26f, 0.38f), at (0.22f, -0.25f, 0.42f) }, around (N (Station::Accumbens), 6, 0.9f), 0.028f);
    // Dopamine: a loose spray out of the midbrain that spreads in the striatum.
    const int vta = node (Station::Vta, s);
    {
        tract ("vta-accumbens-L", "vta-accumbens-R", TractKind::Dopamine, vta, N (Station::Accumbens), 20);
        const auto from = midbrain (7);
        const auto to = around (N (Station::Accumbens), 7, 0.95f);
        strands (from, { at (0.04f, -0.26f, 0.12f), at (0.075f, -0.24f, 0.23f) }, to, 0.026f);
    }
    {
        tract ("vta-caudate-L", "vta-caudate-R", TractKind::Dopamine, vta, N (Station::Caudate), 20);
        const auto from = midbrain (8);
        const auto to = around (N (Station::Caudate), 8, 0.95f);
        strands (from, { at (0.06f, -0.15f, 0.09f), at (0.105f, -0.05f, 0.2f) }, to, 0.032f);
    }
}
} // namespace flub::app::ui::vis::brain
