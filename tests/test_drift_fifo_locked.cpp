// docs/11 E42e: DriftCompensatedFifo with arrival and callback times
// (DELAY-LOCKED), against two simulated clocks.
//
// The model is the one the measurement step used (docs/13 S12's jitter
// figures): Windows makes a packet every packet / rate of the source's clock
// and hands it over 0.5 ms + jitter later; the output's callback runs once a
// period of its own clock, a little late. The delay is the nominal play time
// of a frame less its nominal play time on the device it was captured from,
// with a callback that is played one period later (the paced output).
#include "TestFramework.h"
#include "TestSignals.h"

#include "../app/Source/engine/DriftCompensatedFifo.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
#include <vector>

using flub::app::DriftCompensatedFifo;

namespace
{
struct Lateness { double bodyMs, tailP, tailMs, spikeP, spikeMs; };
constexpr Lateness kIdlePackets { 1.5, 1e-3, 0.3, 0, 0 }, kBusyPackets { 2.0, 1e-2, 0.8, 1e-5, 6.0 };
constexpr Lateness kIdleCallbacks { 0.1, 1e-3, 0.1, 0, 0 }, kBusyCallbacks { 0.4, 1e-2, 0.4, 1e-5, 4.0 };

struct Model
{
    int block = 480, packet = 480;
    double ppm = 50.0; // the output device's clock against the source's
    Lateness packets = kIdlePackets, callbacks = kIdleCallbacks;
    double seconds = 600.0, settle = 90.0;
    unsigned seed = 1;
    bool timed = true;
};

/** Runs the two clocks. The programme is a ramp of the frame number (mono),
    so every output sample says which input frame it is. */
struct Run
{
    explicit Run (const Model& m) : model (m), rng (m.seed)
    {
        fifo.prepare (1, 48000.0, 48000.0, m.block);
        out.resize (static_cast<size_t> (m.block));
        in.resize (static_cast<size_t> (m.packet));
        packetSeconds = m.packet / (48000.0 * (1.0 + 1.0e-6 * m.ppm));
        phase = u() * packetSeconds;
        nextArrival = arrival (0);
    }

    double u() { return std::uniform_real_distribution<double> (0.0, 1.0) (rng); }
    double draw (const Lateness& l)
    {
        double x = l.bodyMs * u();
        if (u() < l.tailP)
            x -= l.tailMs * std::log (1.0 - u());
        if (u() < l.spikeP)
            x += l.spikeMs * u();
        return 1.0e-3 * x;
    }
    double arrival (int64_t index)
    {
        const double due = phase + movedBy + static_cast<double> (index) * packetSeconds;
        for (const auto& [from, seconds] : moves)
            if (due >= from && due - packetSeconds < from)
                movedBy += seconds;
        lastArrival = std::max (lastArrival + 1.0e-5, phase + movedBy + static_cast<double> (index) * packetSeconds + 0.0005 + draw (model.packets));
        if (lateBy)
            lastArrival += lateBy (lastArrival);
        if (lastArrival > held.first && lastArrival < held.second)
            lastArrival = held.second;
        return lastArrival;
    }
    static uint64_t ns (double seconds) { return 5000000000ull + static_cast<uint64_t> (std::llround (1.0e9 * seconds)); }

    void push()
    {
        // Frame n carries n mod kRamp, small enough for exact floats.
        for (int i = 0; i < model.packet; ++i)
            in[static_cast<size_t> (i)] = static_cast<float> ((pushed * model.packet + i) % kRamp) / static_cast<float> (kRamp);
        if (! dropPacket (nextArrival))
            fifo.push (in.data(), model.packet, 1, model.timed ? ns (nextArrival) : 0);
        ++pushed;
        nextArrival = arrival (pushed);
    }

    void until (double end)
    {
        const double T = model.block / 48000.0;
        for (; static_cast<double> (k) * T < end; ++k)
        {
            const double nominal = static_cast<double> (k) * T;
            for (int extra = skipOrRepeat (nominal); extra >= 0; --extra)
            {
                t = std::max (t + 1.0e-5, nominal + draw (model.callbacks));
                while (nextArrival <= t)
                    push();
                float* ch[1] { out.data() };
                const bool ok = fifo.pull (ch, 1, model.block, false, model.timed ? ns (t) : 0);
                const auto s = fifo.getStats();
                if (nominal >= model.settle)
                {
                    if (! baseline)
                    {
                        baseline = true;
                        underrunsBefore = s.underruns;
                        fifo.resetLevelRange();
                    }
                    mostPpmOff = std::max (mostPpmOff, std::abs (s.correctionPpm - model.ppm));
                }
                if (! ok || nominal < model.settle)
                    continue;
                // The frame in the middle of the block, unwrapped near the newest one.
                const size_t mid = static_cast<size_t> (model.block / 2);
                const double at = static_cast<double> (out[mid]) * kRamp, step = std::abs (static_cast<double> (out[mid] - out[mid - 1])) * kRamp;
                if (step > 2.0)
                    continue; // the ramp's own jump passes through the resampler here
                const auto newest = static_cast<double> (pushed * model.packet);
                double frame = std::floor (newest / kRamp) * kRamp + at;
                while (frame > newest)
                    frame -= kRamp;
                const double source = phase + (frame + DriftCompensatedFifo::fixedDelayFrames()) * packetSeconds / model.packet;
                const double delay = 1000.0 * (nominal + T + static_cast<double> (mid) / 48000.0 - source);
                least = std::min (least, delay);
                most = std::max (most, delay);
                sum += delay;
                ++count;
                latest = delay;
            }
        }
    }

    uint64_t underruns() const { return fifo.getStats().underruns - underrunsBefore; }
    double mean() const { return count > 0 ? sum / static_cast<double> (count) : 0.0; }

    static constexpr int64_t kRamp = 48000;
    Model model;
    DriftCompensatedFifo fifo;
    std::mt19937_64 rng;
    std::vector<float> in, out;
    double packetSeconds = 0.01, phase = 0.0, nextArrival = 0.0, lastArrival = 0.0, t = 0.0;
    int64_t pushed = 0, k = 1, count = 0;
    uint64_t underrunsBefore = 0;
    bool baseline = false;
    double least = 1.0e9, most = -1.0e9, sum = 0.0, latest = 0.0, mostPpmOff = 0.0;
    std::function<bool (double)> dropPacket = [] (double) { return false; };
    std::pair<double, double> held { 0.0, 0.0 }; // packets that would come between the two times come at the second
    std::vector<std::pair<double, double>> moves; // from the first time on every packet is made the second later
    double movedBy = 0.0;
    std::function<double (double)> lateBy; // one packet, the next is on time
    std::function<int (double)> skipOrRepeat = [] (double) { return 0; }; // -1: no callback this pass, 1: two
};

void report (const char* what, Run& r)
{
    const auto s = r.fifo.getStats();
    std::printf ("  %-26s %llu underruns, least left %.2f ms, delay %.2f ms (%.2f .. %.2f), correction within %.0f ppm of the clocks, margin %.1f ms\n", what,
                 static_cast<unsigned long long> (r.underruns()), s.lowestMs, r.mean(), r.least, r.most, r.mostPpmOff, s.marginMs);
}
} // namespace

TEST_CASE ("DriftFifo locked: idle PC, 480-frame packets and blocks: the delay stays within half a millisecond, no underrun")
{
    for (const double ppm : { 20.0, -100.0 })
    {
        Model m;
        m.ppm = ppm;
        m.seed = ppm > 0.0 ? 11u : 12u;
        Run r (m);
        r.until (m.seconds);
        report ("idle", r);
        CHECK (r.underruns() == 0);
        CHECK (r.fifo.getStats().locked);
        CHECK (r.mean() < 25.5);
        CHECK (r.most - r.least < 0.5);
        CHECK (r.mostPpmOff < 40.0);
        CHECK (r.fifo.getStats().lowestMs > 1.0f);
        // What the readout says a frame waits in the FIFO: the delay less the block's own period and Windows' hand-over.
        CHECK_NEAR (static_cast<double> (r.fifo.getStats().waitMs), r.mean() - 10.0, 1.8);
        CHECK_NEAR (static_cast<double> (r.fifo.getStats().producerPpm), ppm, 25.0);
    }
}

TEST_CASE ("DriftFifo locked: without times the level loop runs as before and wanders by milliseconds")
{
    Model m;
    m.ppm = 20.0;
    m.timed = false;
    m.seconds = 600.0;
    Run r (m);
    r.until (m.seconds);
    report ("no times (before)", r);
    CHECK (! r.fifo.getStats().locked);
    CHECK (r.most - r.least > 2.0);
}

TEST_CASE ("DriftFifo locked: busy PC (late packets and callbacks): the margin grows by itself and the delay stays bounded")
{
    Model m;
    m.packets = kBusyPackets;
    m.callbacks = kBusyCallbacks;
    m.ppm = -50.0;
    m.seconds = 900.0;
    m.seed = 5;
    Run r (m);
    r.until (m.seconds);
    report ("busy", r);
    CHECK (r.underruns() <= 1);
    CHECK (r.most < 31.0);
    CHECK (r.mean() < 28.0);
}

TEST_CASE ("DriftFifo locked: 128-frame blocks of 480-frame packets, and 128-frame packets into 480-frame blocks")
{
    for (const auto& [block, packet] : { std::pair { 128, 480 }, std::pair { 480, 128 } })
    {
        Model m;
        m.block = block;
        m.packet = packet;
        m.seconds = 240.0;
        Run r (m);
        r.until (m.seconds);
        report (block == 128 ? "blocks of 128" : "packets of 128", r);
        CHECK (r.underruns() == 0);
        CHECK (r.most - r.least < 0.5);
        // The margin: 4 ms, and 0.4 of what a packet is shorter than a block
        // (four times as many packets an hour, so more of the late ones:
        // 27 dropouts in 30 simulated busy hours without it, 4 with it).
        const double margin = 4.0 + 0.4 * std::max (0.0, 1000.0 * (block - packet) / 48000.0);
        CHECK_NEAR (static_cast<double> (r.fifo.getStats().marginMs), margin, 0.1);
        // One block played later + one block + the margin.
        CHECK (r.mean() < 2.0 * 1000.0 * block / 48000.0 + margin + 2.0);
    }
}

TEST_CASE ("DriftFifo locked: a wanted extra delay is reached and given back at 1 ms a second, without a dropout")
{
    Model m;
    m.settle = 60.0;
    Run r (m);
    r.until (80.0);
    const double before = r.latest;
    r.fifo.setExtraDelay (480.0);
    r.until (85.0);
    CHECK (! r.fifo.isSettled());
    CHECK (r.latest - before > 3.0);
    CHECK (r.latest - before < 6.0);
    r.until (95.0);
    CHECK (r.fifo.isSettled());
    CHECK_NEAR (r.latest - before, 10.0, 0.4);
    // The device takes that block at once (the paced output grows): the level drops by it, the delay in here is as before.
    r.skipOrRepeat = [] (double nominal) { return std::abs (nominal - 96.0) < 0.004 ? 1 : 0; };
    r.until (95.985);
    r.fifo.setExtraDelay (0.0);
    r.fifo.shiftDelay (-480.0);
    r.until (110.0);
    CHECK_NEAR (r.latest - before, 0.0, 0.4);
    CHECK (r.underruns() == 0);
    // ... and one block less taken (it shrinks): 10 ms more in here, gone ten seconds later.
    r.skipOrRepeat = [] (double nominal) { return std::abs (nominal - 111.0) < 0.004 ? -1 : 0; };
    r.until (110.985);
    r.fifo.shiftDelay (480.0);
    r.until (111.2);
    CHECK_NEAR (r.latest - before, 10.0, 0.7);
    r.until (124.0);
    CHECK_NEAR (r.latest - before, 0.0, 0.4);
    CHECK (r.underruns() == 0);
    CHECK (r.mostPpmOff < 1100.0);
}

TEST_CASE ("DriftFifo locked: a gap at the output leaves a block in here; it is taken back at 1 ms a second, not chased")
{
    Model m;
    m.settle = 60.0;
    Run r (m);
    r.until (80.0);
    const double before = r.latest;
    r.skipOrRepeat = [] (double nominal) { return std::abs (nominal - 81.0) < 0.004 ? -1 : 0; }; // a pass without a callback
    r.until (81.5);
    CHECK_NEAR (r.latest - before, 10.0, 1.0);
    r.until (94.0);
    CHECK_NEAR (r.latest - before, 0.0, 0.6);
    CHECK (r.mostPpmOff < 1100.0);
    CHECK (r.underruns() == 0);
}

TEST_CASE ("DriftFifo locked: gaps at the output again and again: the delay stays bounded and comes back afterwards")
{
    // Every gap leaves a block in here and only 2 ms are taken back before
    // the next: before the bound this went to the ring's own limit, 1 s.
    Model m;
    m.settle = 60.0;
    Run r (m);
    r.until (60.5);
    const double before = r.latest;
    r.skipOrRepeat = [last = 60.0] (double nominal) mutable
    {
        if (nominal < last + 2.0 || nominal > 150.0)
            return 0;
        last = nominal;
        return -1;
    };
    r.until (150.0);
    const auto s = r.fifo.getStats();
    std::printf ("  44 gaps of 10 ms, one every 2 s: delay %.1f ms, at most %.1f, %llu skips\n", before, r.most, static_cast<unsigned long long> (s.skips));
    CHECK (r.most - before < DriftCompensatedFifo::kMaxStepMs + 11.0);
    CHECK (s.skips >= 10);
    CHECK (s.skips <= 20); // not one for every gap
    CHECK (s.overflows == s.skips);
    CHECK (r.underruns() == 0);
    r.until (180.0);
    CHECK_NEAR (r.latest - before, 0.0, 0.6);
    CHECK (r.underruns() == 0);
}

TEST_CASE ("DriftFifo locked: what is skipped is faded over, no click")
{
    DriftCompensatedFifo fifo;
    fifo.prepare (1, 48000.0, 48000.0, 480);
    std::vector<float> packet (480), out (480);
    float* ch[1] { out.data() };
    uint64_t t = 1000000000ull;
    double angle = 0.0, y1 = 0.0, y2 = 0.0, bend = 0.0, peak = 0.0, trough = 1.0;
    for (int i = 0; i < 2000; ++i, t += 10000000ull)
    {
        for (auto& v : packet)
        {
            v = static_cast<float> (0.5 * std::sin (angle));
            angle += 2.0 * flub::kPi * 187.0 / 48000.0;
        }
        fifo.push (packet.data(), 480, 1, t);
        if (i == 1000 || i == 1050 || i == 1100) // three gaps at the output: 30 ms more in here
            continue;
        const bool streaming = fifo.pull (ch, 1, 480, false, t + 300000ull);
        double blockPeak = 0.0;
        for (const float v : out)
        {
            if (streaming && i > 100)
                bend = std::max (bend, std::abs (v - 2.0 * y1 + y2));
            y2 = y1;
            y1 = v;
            blockPeak = std::max (blockPeak, static_cast<double> (std::abs (v)));
        }
        if (i > 100)
        {
            peak = std::max (peak, blockPeak);
            trough = std::min (trough, blockPeak);
        }
    }
    const auto s = fifo.getStats();
    // A fade of 5 ms bends where it begins and ends by at most its own slope; a hard cut bends by up to 1.
    const double fade = 0.5 * 0.5 * flub::kPi / 240.0;
    std::printf ("  largest bend %.5f (a fade's own at most %.5f), block peaks %.3f .. %.3f, %llu skip, %.1f ms dropped\n", bend, fade, trough, peak,
                 static_cast<unsigned long long> (s.skips), static_cast<double> (s.droppedFrames) / 48.0);
    CHECK (s.skips == 1);
    CHECK (s.droppedFrames > 24u * 48u);
    CHECK (s.droppedFrames <= 30u * 48u);
    CHECK (s.underruns == 0);
    CHECK (bend < fade);
    CHECK (peak < 0.72); // equal power: at most 3 dB up where the two places agree
    CHECK (trough > 0.4);
}

TEST_CASE ("DriftFifo locked: a producer that pauses is no underrun and starts again without a fade")
{
    DriftCompensatedFifo fifo;
    fifo.prepare (1, 48000.0, 48000.0, 480);
    fifo.allowPauses (true);
    std::vector<float> packet (480, 0.25f), out (480);
    float* ch[1] { out.data() };
    uint64_t t = 1000000000ull;
    const auto run = [&] (int passes, bool sounding)
    {
        for (int i = 0; i < passes; ++i, t += 10000000ull)
        {
            if (sounding)
                fifo.push (packet.data(), 480, 1, t);
            fifo.pull (ch, 1, 480, false, t + 300000ull);
        }
    };
    run (500, true);
    CHECK (fifo.getStats().locked);
    CHECK (fifo.getStats().underruns == 0);
    const float margin = fifo.getStats().marginMs;
    run (200, false); // two seconds of nothing
    CHECK (fifo.getStats().underruns == 0);
    CHECK (! fifo.getStats().streaming);
    // It goes on: the first audible sample is at full level (the app's own start is not faded).
    bool heard = false;
    for (int i = 0; i < 20 && ! heard; ++i)
    {
        run (1, true);
        for (size_t k = 0; k < out.size() && ! heard; ++k)
            if (std::abs (out[k]) > 0.05f)
            {
                heard = true;
                // The resampler's own rise takes a few samples; a 5 ms fade would take 240.
                CHECK (out[std::min (out.size() - 1, k + 8)] > 0.2f);
            }
    }
    CHECK (heard);
    run (500, true);
    CHECK (fifo.getStats().pauses == 1);
    CHECK (fifo.getStats().underruns == 0);
    CHECK_NEAR (fifo.getStats().marginMs, margin, 0.01);
    CHECK (fifo.getStats().locked);
}

TEST_CASE ("DriftFifo locked: a packet that comes too late is one underrun and widens the margin by 2 ms")
{
    Model m;
    m.settle = 30.0;
    Run r (m);
    r.until (40.0);
    const float margin = r.fifo.getStats().marginMs;
    r.dropPacket = [] (double at) { return at > 41.0 && at < 41.03; }; // three packets lost
    r.until (60.0);
    CHECK (r.underruns() == 1);
    CHECK_NEAR (r.fifo.getStats().marginMs, margin + 2.0f, 0.1f);
    CHECK (r.fifo.getStats().streaming);
}

TEST_CASE ("DriftFifo locked: a player's new streams are pauses and leave the margin alone, packets that were only late do not")
{
    Model m;
    m.settle = 30.0;
    {
        // The sound between two streams was never made: five tracks, five breaks of another length.
        Run r (m);
        r.fifo.allowPauses (true);
        r.until (40.0);
        const float margin = r.fifo.getStats().marginMs;
        const double before = r.latest;
        r.dropPacket = [] (double at)
        {
            for (const auto& [from, seconds] : { std::pair { 41.0, 0.03 }, std::pair { 45.0, 0.05 }, std::pair { 50.0, 0.1 }, std::pair { 55.0, 0.3 }, std::pair { 60.0, 1.0 } })
                if (at > from && at < from + seconds)
                    return true;
            return false;
        };
        r.until (90.0);
        const auto s = r.fifo.getStats();
        std::printf ("  five new streams: %llu underruns, %llu pauses, margin %.1f -> %.1f ms, delay %.1f -> %.1f ms\n", static_cast<unsigned long long> (r.underruns()),
                     static_cast<unsigned long long> (s.pauses), static_cast<double> (margin), static_cast<double> (s.marginMs), before, r.latest);
        CHECK (r.underruns() == 0);
        CHECK (s.pauses == 5);
        CHECK_NEAR (s.marginMs, margin, 0.1f);
        CHECK_NEAR (r.latest, before, 1.0);
    }
    {
        // Three packets held up and then handed over together: nothing is missing, they came too late.
        Run r (m);
        r.fifo.allowPauses (true);
        r.held = { 41.0, 41.035 };
        r.until (40.0);
        const float margin = r.fifo.getStats().marginMs;
        r.until (41.2);
        CHECK (r.underruns() == 1); // counted at once, before the packets have shown that it was no pause
        r.until (60.0);
        const auto s = r.fifo.getStats();
        std::printf ("  packets 35 ms late: %llu underruns, %llu pauses, margin %.1f -> %.1f ms\n", static_cast<unsigned long long> (r.underruns()),
                     static_cast<unsigned long long> (s.pauses), static_cast<double> (margin), static_cast<double> (s.marginMs));
        CHECK (r.underruns() == 1);
        CHECK (s.pauses == 0);
        CHECK_NEAR (s.marginMs, margin + 2.0f, 0.1f);
        CHECK (s.streaming);
    }
}

TEST_CASE ("DriftFifo locked: a new stream moves the packets' rhythm by less than a packet: a pause too, single packets that late are not")
{
    // What Windows' app capture does when a player ends its stream and begins another (measured): packets go on, but
    // 7 to 10 ms later than before, once as it ends and once as it begins.
    Model m;
    m.settle = 30.0;
    {
        Run r (m);
        r.fifo.allowPauses (true);
        r.moves = { { 40.0, 0.0077 }, { 40.03, 0.0084 }, { 44.0, 0.0046 }, { 44.11, 0.0097 }, { 48.0, 0.0084 }, { 48.31, 0.009 }, { 52.0, 0.0049 }, { 53.0, 0.0085 } };
        r.until (39.0);
        const float margin = r.fifo.getStats().marginMs;
        const double before = r.latest;
        r.until (75.0);
        const auto s = r.fifo.getStats();
        const double after = r.latest - 1000.0 * r.movedBy;
        std::printf ("  four new streams, the rhythm %.1f ms later: %llu underruns, %llu pauses, margin %.1f -> %.1f ms, delay %.1f -> %.1f ms\n", 1000.0 * r.movedBy,
                     static_cast<unsigned long long> (r.underruns()), static_cast<unsigned long long> (s.pauses), static_cast<double> (margin),
                     static_cast<double> (s.marginMs), before, after);
        CHECK (r.underruns() == 0);
        CHECK (s.pauses >= 4);
        CHECK_NEAR (s.marginMs, margin, 0.1f);
        CHECK_NEAR (after, before, 1.0);
    }
    {
        // The rhythm moves, but the callbacks lie so that nothing runs dry: for some seconds the reserve is short by as
        // much. A late packet then costs a dropout, but it does not show that the margin is too small.
        int short_ = 0, dry = 0;
        for (unsigned seed = 1; seed <= 12; ++seed)
        {
            m.seed = seed;
            Run r (m);
            r.fifo.allowPauses (true);
            r.moves = { { 40.0, 0.0084 } };
            r.lateBy = [] (double at) { return at > 40.8 && at < 40.811 ? 0.0095 : 0.0; };
            r.until (39.0);
            const float margin = r.fifo.getStats().marginMs;
            r.until (40.7);
            const bool ranOn = r.fifo.getStats().pauses == 0 && r.fifo.getStats().waitMs < 8.0f;
            r.until (50.0);
            if (! ranOn || r.underruns() == 0)
                continue;
            ++short_;
            dry += static_cast<int> (r.underruns());
            CHECK_NEAR (r.fifo.getStats().marginMs, margin, 0.1f);
        }
        std::printf ("  a late packet while the reserve comes back after a new stream: %d of 12 runs, %d underruns, margin unchanged\n", short_, dry);
        CHECK (short_ >= 1);
        m.seed = 1;
    }
    {
        // One packet in fifty 9 ms late, the next on time: that is what the margin is for.
        Run r (m);
        r.fifo.allowPauses (true);
        int packets = 0;
        r.lateBy = [&packets] (double at) { return at > 40.0 && ++packets % 50 == 0 ? 0.009 : 0.0; };
        r.until (39.0);
        const float margin = r.fifo.getStats().marginMs;
        r.until (60.0);
        const uint64_t learning = r.underruns();
        r.until (90.0);
        const auto s = r.fifo.getStats();
        std::printf ("  single packets 9 ms late: %llu underruns while the margin grew from %.1f to %.1f ms, %llu afterwards, %llu pauses\n",
                     static_cast<unsigned long long> (learning), static_cast<double> (margin), static_cast<double> (s.marginMs),
                     static_cast<unsigned long long> (r.underruns() - learning), static_cast<unsigned long long> (s.pauses));
        CHECK (learning >= 1);
        CHECK (learning <= 6);
        CHECK (r.underruns() == learning);
        CHECK (s.pauses == 0);
        CHECK (s.marginMs > margin + 1.8f);
    }
}
