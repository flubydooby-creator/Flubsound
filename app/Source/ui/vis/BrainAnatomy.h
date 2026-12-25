// Flubsound Pro - the brain visualiser's anatomy (visualiser "brain", docs/06 §6.4.2).
//
// A fixed, approximate model of the human auditory pathway and the areas music
// reaches beyond it, built once (deterministic) and shared by every BrainView:
//
//   * Stations (nodes): the ear and cochlea, cochlear nucleus, superior olive
//     (MSO and LSO), the nuclei of the lateral lemniscus, inferior colliculus,
//     medial geniculate nucleus, Heschl's gyrus (primary auditory cortex),
//     premotor cortex, SMA, putamen, ventrolateral thalamus, cerebellum,
//     inferior frontal gyrus, caudate, nucleus accumbens (each on both sides)
//     and the VTA (midline). Positions come from approximate MNI coordinates
//     (kMni in BrainAnatomy.cpp, the table in docs/06 §6.4.2) mapped to the
//     view's axes by fromMni: x lateral (+ right), y up, z front, 90 mm per
//     unit. The ear and cochlea are drawn outside the head (their real place
//     in the petrous bone would be hidden by the temporal lobe); cortical
//     areas sit on the drawn cortex nearest their coordinate.
//   * Tracts: bundles of separate fibres from one station to another. A
//     hearing tract has one fibre per frequency group (a row: one band in the
//     nerve and the radiation, three or four neighbouring ones in between), so
//     low and high notes run on wires of their own; every fibre is a smooth
//     curve (Catmull-Rom) with a course of its own. The fibres of a tract
//     share a time grid (Tract::segments steps) with the display delays
//     (seconds, 20 x the real latency) at its two ends. The auditory nerve
//     leaves the drawn cochlea along its whole spiral, each fibre at its
//     Greenwood place, opens into a wide, curved sheet, gathers again and
//     splits at the cochlear nucleus: one branch forward (the ventral nucleus),
//     one back (the dorsal nucleus, a small lobe behind and above).
//     Each cochlear nucleus feeds both MSOs alike and its own LSO; its crossed
//     path to the other LSO runs through the trapezoid body and the MNTB
//     (inhibitory there). The pathway crosses above the olive: the LSO's
//     output and the cochlear nucleus's direct routes (over the back to the
//     other lateral lemniscus, below the olive straight to the other inferior
//     colliculus) go to the other side, the MSO's output stays on its side.
//     The crossings lie one behind the other, apart from each other.
//     The radiation fans out onto Heschl's gyrus, each fibre at its own place.
//     Beyond hearing the lines are functional routes (some of them several
//     steps), loose bundles of a few strands that spread over their targets.
//     One nerve fibre drawn stands for about a thousand real ones, and the
//     bundles are spread wider apart than life so they can be told apart.
//   * The point cloud: two folded hemispheres with the lateral and central
//     sulci left open, the cerebellum, the brainstem, Heschl's gyrus (each
//     point with its tonotopic coordinate) and one blob per nucleus (two for
//     the cochlear nucleus).
//   * Tonotopic maps: cochleaPlace (Greenwood 1990: the base answers high
//     frequencies, the apex low), heschlCoordinate (the classic gradient:
//     low anterolateral, high posteromedial along Heschl's gyrus) and, for the
//     points of the cochlear nucleus, the inferior colliculus and the medial
//     geniculate, a simple low-to-high axis each (pitchAxis).
// Pure data and geometry, no JUCE graphics. Any thread once built.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace flub::app::ui::vis::brain
{
struct Vec3
{
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

Vec3 operator+ (Vec3 a, Vec3 b) noexcept;
Vec3 operator- (Vec3 a, Vec3 b) noexcept;
Vec3 operator* (Vec3 a, float s) noexcept;
float length (Vec3 v) noexcept;
Vec3 lerp (Vec3 a, Vec3 b, float t) noexcept;

constexpr int kLeft = 0, kRight = 1;

/** Frequency analysis shared with the activity model: kBands log-spaced bands, kLowHz .. kHighHz. */
constexpr int kBands = 32;
constexpr double kLowHz = 30.0, kHighHz = 16000.0;
/** Centre frequency of band b. */
double bandHz (int band) noexcept;
/** The signal colour of a frequency (HSL hue 0 (red) at 30 Hz .. 0.52 (cyan) at 16 kHz on a log axis, s 0.95, l 0.58), 0..1 RGB. */
std::array<float, 3> frequencyRgb (double hz) noexcept;

/** The kinds of station; a node is a station on one side (the VTA is one midline node). */
enum class Station : uint8_t
{
    Ear,
    Cochlea,
    CochlearNucleus,
    Mso,
    Lso,
    LateralLemniscus,
    InferiorColliculus,
    Mgn,
    Heschl,
    Premotor,
    Sma,
    Putamen,
    Ventrolateral,
    Cerebellum,
    Ifg,
    Caudate,
    Accumbens,
    Vta,
    Count
};

constexpr int kNumStations = static_cast<int> (Station::Count);
constexpr int kNumNodes = 2 * (kNumStations - 1) + 1; // the VTA once

/** Node index of a station on a side (the VTA ignores the side). */
constexpr int node (Station s, int side) noexcept
{
    return s == Station::Vta ? kNumNodes - 1 : 2 * static_cast<int> (s) + (side == kRight ? 1 : 0);
}

/** What lights a node's points. */
enum class NodeKind : uint8_t
{
    Ear,       // drawn as a ring
    Cochlea,   // drawn as a spiral (its own tonotopic display)
    Nucleus,   // a blob of points
    Cortex,    // a patch of the drawn cortex
    Heschl,    // the tonotopic strip
    Cerebellum // the cerebellar hemisphere
};

struct Node
{
    Station station = Station::Ear;
    int side = kLeft;              // kLeft / kRight; the VTA is kLeft
    NodeKind kind = NodeKind::Nucleus;
    const char* name = "";         // "Cochlear nucleus"
    const char* role = "";         // what it does here (tooltip)
    bool heuristic = false;        // lit by a detected musical feature (beat, chord, build-up / drop)
    Vec3 mni;                      // approximate MNI (mm), real place (kMni)
    Vec3 position;                 // where it is drawn (view units)
    float extent = 0.05f;          // drawn size (radius, view units): tracts start / end within it
};

/** What a tract carries. */
enum class TractKind : uint8_t
{
    Auditory, // the band activity, delayed along the ascending pathway
    Beat,     // beat onsets (Grahn and Brett 2007)
    Chord,    // chord changes, the ERAN (Koelsch)
    Dopamine  // build-up and drop (Salimpoor et al. 2011, 2013)
};

/** The activity an auditory tract carries, band by band (BrainActivity's channels). */
enum class Channel : uint8_t
{
    Ear,       // one ear (side = the ear); to the MSO its low bands, to the LSO its high ones (kLowHighSplitHz)
    Ascend,    // one side from the lateral lemniscus up: 0.35 x the same-side ear + 0.65 x the other ear
    OliveLow,  // the MSO: kMsoEachEar x each ear's low bands (excited by both ears alike)
    OliveHigh, // the LSO: its own ear's high bands minus kLsoInhibition x the other ear's (inhibited through the MNTB)
    Radiation, // Ascend with the hemispheric weighting (after Zatorre and Belin 2001)
    None       // not auditory
};
constexpr int kNumChannelKinds = 5;
constexpr double kLowHighSplitHz = 1500.0;
/** The bands below kLowHighSplitHz (0 .. kLowBands - 1): band 19 is 1.41 kHz, band 20 1.72 kHz. */
constexpr int kLowBands = 20;
constexpr float kIpsilateral = 0.35f, kContralateral = 0.65f;
/** The superior olive (Grothe, Pecka and McAlpine 2010): the MSO weighs both ears alike; the LSO is excited by its own
    ear and inhibited by the other one, so it answers the side where a high sound is louder (about half for a centred one). */
constexpr float kMsoEachEar = 0.5f, kLsoInhibition = 0.5f;

/** A bundle of fibres from one station to another. Its fibres share the time grid 0 .. segments. */
struct Tract
{
    const char* name = "";
    TractKind kind = TractKind::Auditory;
    int from = 0, to = 0;   // node indices
    int side = kLeft;       // the side it belongs to (its from side; the midline VTA's tracts: their target side)
    Channel channel = Channel::None;
    int channelSide = kLeft;
    float weight = 1.0f;    // activity scale (the 35 / 65 split)
    float delayStart = 0.0f, delayEnd = 0.0f; // display seconds after the sound reaches the ear (auditory only)
    int segments = 16;      // steps of its time grid (at most BrainAnatomy::kMaxSegments)
    int rows = 1;           // what its fibres carry: frequency groups, low to high (1: undivided - the ear canal, the event tracts)
    int firstBand = 0;      // row r holds the bands firstBand + r x bandsPerRow and the bandsPerRow - 1 above it
    int bandsPerRow = kBands;
    int firstFibre = 0, numFibres = 0; // into BrainAnatomy::getFibres()
    // How it is drawn.
    float light = 1.0f;     // how strongly it shows (the main path 1, the side routes of the brainstem less)
    float lightAtStart = 0.4f, lightAtEnd = 0.4f; // and at its very ends, inside the landing spots (full after a seventh of its length)
    bool edged = false;     // with a dark edge, so it passes visibly over what lies behind it
    Vec3 centre;            // where it counts as being when the tracts are drawn back to front
};

/** One fibre of a tract: a curve whose point k is at step firstStep + k of the tract's time grid (it ends at the last step;
    only the nerve's second branches start late, at the split). */
struct Fibre
{
    int tract = 0;
    int row = 0;             // the tract's row it carries
    int firstStep = 0;
    int numPoints = 0;
    int firstPoint = 0;      // into BrainAnatomy::getFibrePoints()
    float radius = 0.0016f;  // half the drawn width when unlit (view units)
    float shade = 1.0f;      // a little of its own brightness
};

enum class PointKind : uint8_t
{
    Cortex,
    Cerebellum,
    Brainstem,
    Heschl,
    Nucleus,
    Putamen,
    Caudate,
    Limbic // accumbens, VTA
};

struct Point
{
    Vec3 p;
    PointKind kind = PointKind::Cortex;
    int8_t side = 0;
    int16_t node = -1;   // the landing spot it belongs to (-1: none)
    int8_t pitchMap = -1;  // the relay with a pitch map it lies in (pitchMapOf), or -1
    float tonotopy = 0.0f; // Heschl's gyrus and those relays: 0 low .. 1 high
};

/** The relays whose points light by pitch, as Heschl's gyrus does: 0 the cochlear nucleus, 1 the inferior colliculus, 2 the
    medial geniculate; -1 for every other station. */
constexpr int kPitchMaps = 3;
constexpr int pitchMapOf (Station s) noexcept
{
    return s == Station::CochlearNucleus ? 0 : (s == Station::InferiorColliculus ? 1 : (s == Station::Mgn ? 2 : -1));
}

class BrainAnatomy
{
public:
    static constexpr int kMaxSegments = 40;
    static constexpr int kSpiralPoints = 91;
    static constexpr int kRingPoints = 48;
    static constexpr float kMmPerUnit = 90.0f;
    /** The nerve fibres drawn per ear (one per band), and about how many real ones they stand for (Makary et al. 2011). */
    static constexpr int kNerveFibres = kBands, kRealNerveFibres = 30000;
    /** Steps of the nerve's grid from the split to its end in the cochlear nucleus. */
    static constexpr int kSplitSteps = 6;
    /** The display slow-down of the ascending pathway (real latency x kSlowDown). */
    static constexpr float kSlowDown = 20.0f;
    /** Real latencies after the sound reaches the cochlea (s): CN, SOC, NLL, IC, MGN, cortex. */
    static constexpr float kLatencyCn = 0.002f, kLatencySoc = 0.0035f, kLatencyNll = 0.0045f, kLatencyIc = 0.0055f, kLatencyMgn = 0.009f,
                           kLatencyCortex = 0.015f;
    /** Display lead-in for the ear canal (the sound is drawn entering the cochlea). */
    static constexpr float kCanalSeconds = 0.02f;

    /** The shared instance (built on first use). */
    static const BrainAnatomy& get();

    BrainAnatomy();

    // ---- Mapping ----------------------------------------------------------------------
    /** MNI (mm) to the view's axes: x = x / 90, y = (z - 10) / 90, z = (y + 18) / 90. */
    static Vec3 fromMni (Vec3 mni) noexcept;
    /** Place on the basilar membrane for a frequency (Greenwood 1990, human: f = 165.4 (10^(2.1 x) - 0.88),
        x from the apex): 0 at the base (high frequencies) .. 1 at the apex (low). */
    static float cochleaPlace (double hz) noexcept;
    /** Position along Heschl's gyrus for a frequency: 0 (30 Hz, anterolateral) .. 1 (16 kHz, posteromedial). */
    static float heschlCoordinate (double hz) noexcept;
    /** Display delay (s) at which the sound reaches a station (auditory stations; 0 for others). */
    static float stationDelay (Station s) noexcept;

    /** A point on the drawn cochlea's spiral: place 0 = base (outer turn) .. 1 = apex (centre). */
    Vec3 cochleaPoint (int side, float place) const noexcept;
    /** A point on Heschl's gyrus: t 0 = the low-frequency (anterolateral) end .. 1 = the high (posteromedial) end. */
    Vec3 heschlPoint (int side, float t) const noexcept;
    Vec3 earCentre (int side) const noexcept;

    // ---- Data -------------------------------------------------------------------------
    const std::array<Node, kNumNodes>& getNodes() const noexcept { return nodes; }
    const Node& getNode (int index) const noexcept { return nodes[static_cast<size_t> (index)]; }
    const std::vector<Tract>& getTracts() const noexcept { return tracts; }
    const std::vector<Fibre>& getFibres() const noexcept { return fibres; }
    const std::vector<Vec3>& getFibrePoints() const noexcept { return fibrePoints; }
    /** The frequency at the middle of a tract's row (Hz, geometric; divided auditory tracts). */
    static double rowHz (const Tract& tract, int row) noexcept;
    /** The index of the tract with this name, or -1. */
    int findTract (const char* name) const noexcept;
    const std::vector<Point>& getPoints() const noexcept { return points; }
    /** The cochlea spirals (kSpiralPoints each, base first) and the ear rings (kRingPoints each, closed). */
    const std::vector<Vec3>& getSpiral (int side) const noexcept { return spirals[static_cast<size_t> (side)]; }
    const std::vector<Vec3>& getRing (int side) const noexcept { return rings[static_cast<size_t> (side)]; }
    /** Place (0 base .. 1 apex) of spiral point i. */
    static float spiralPlace (int i) noexcept { return static_cast<float> (i) / static_cast<float> (kSpiralPoints - 1); }

    /** The approximate MNI table (right side; x is mirrored for the left). */
    struct MniEntry
    {
        Station station;
        Vec3 mni;
        const char* source;
    };
    static const std::vector<MniEntry>& mniTable();

private:
    void buildNodes();
    void buildPoints();
    void placeCorticalNodes();
    void buildTracts();
    /** Starts a tract; addFibre then adds its fibres. */
    Tract& addTract (const char* name, TractKind kind, int from, int to, int side, int segments);
    void addFibre (int row, const std::vector<Vec3>& waypoints, float radius, float shade, int firstStep = 0, bool loose = false);
    void buildHearing (int side);
    void buildBeyondHearing (int side);
    /** `count` places spread over a cortical node's patch (points of the cloud), for the strands that end there. */
    std::vector<Vec3> patchPlaces (int nodeIndex, int count) const;

    std::array<Node, kNumNodes> nodes {};
    std::vector<Tract> tracts;
    std::vector<Fibre> fibres;
    std::vector<Vec3> fibrePoints;
    std::vector<Point> points;
    std::array<std::vector<Vec3>, 2> spirals, rings;
};
} // namespace flub::app::ui::vis::brain
