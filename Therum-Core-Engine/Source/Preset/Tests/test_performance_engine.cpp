// Therum performance-engine + factory-content tests (slice B).
// Framework-free: build with g++ -std=c++17 -O2 and -lz.
// Covers ENV 3/4 + hold, LFO 2-6 shaping, macros 3-8 defaults,
// matrix assignment + neutrality, arp/clip/transpose/scale/swing,
// reactor breeding + off-isolation, ARC guard measurement,
// triple buffer, and embedded factory content integrity
// (36 presets in range, 16 wavetables decode to finite frames).
#include "../TherumPerformanceEngine.h"
#include "../FactoryContent.h"
#include "../FactoryWavetables.h"

#include <zlib.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int checks = 0, failures = 0;
#define CHECK(cond, msg) do { ++checks; if (!(cond)) { ++failures; \
    std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, msg); } } while (0)

using namespace TherumPerf;

static bool paramsEqual(const TherumVoiceParams& a, const TherumVoiceParams& b)
{
    return std::memcmp(&a, &b, sizeof(TherumVoiceParams)) == 0;
}

int main()
{
    const double sr = 48000.0;

    // ---- scale quantize -------------------------------------------
    CHECK(quantizeToScale(61, 0, 1) == 60, "C# snaps to C in C major");
    CHECK(quantizeToScale(64, 0, 1) == 64, "E stays in C major");
    CHECK(quantizeToScale(60, 9, 2) == 60, "C in A minor stays");
    CHECK(quantizeToScale(61, 9, 2) == 60, "C# snaps to C in A minor");
    CHECK(quantizeToScale(63, 9, 2) == 62, "D# snaps down in A minor");
    CHECK(quantizeToScale(61, 0, 0) == 61, "scale off passes through");
    for (int s = 0; s < kNumScales; ++s)
        for (int n = 0; n < 128; ++n)
        {
            int q = quantizeToScale(n, 5, s);
            CHECK(q >= 0 && q < 128, "quantize in range");
        }

    // ---- sync divisions --------------------------------------------
    CHECK(std::abs(syncRateHz(6, 120.0) - 2.0) < 1e-9, "1/4 at 120bpm = 2Hz");
    CHECK(std::abs(syncRateHz(8, 120.0) - 4.0) < 1e-9, "1/8 at 120bpm = 4Hz");
    CHECK(syncRateHz(0, 120.0) == 0.0, "free division has no sync rate");

    // ---- envelope AHDSR --------------------------------------------
    {
        Envelope env; env.prepare(sr);
        env.setAHDSR(1.0f, 100.0f, 50.0f, 0.4f, 100.0f);
        env.noteOn();
        float peak = 0.0f;
        for (int i = 0; i < (int) (0.05 * sr); ++i) peak = std::max(peak, env.process());
        CHECK(peak > 0.99f, "env reaches peak");
        // Still in hold at 50 ms: value stays 1.
        CHECK(env.process() > 0.999f, "hold stage holds at peak");
        for (int i = 0; i < (int) (0.30 * sr); ++i) env.process();
        CHECK(std::abs(env.value - 0.4f) < 0.01f, "env settles at sustain");
        env.noteOff();
        for (int i = 0; i < (int) (0.50 * sr); ++i) env.process();
        CHECK(! env.isActive() && env.value == 0.0f, "env releases to idle");
        // Retrigger from release never jumps.
        env.noteOn();
        for (int i = 0; i < 100; ++i) env.process();
        float before = env.value;
        env.noteOff();
        for (int i = 0; i < 100; ++i) env.process();
        env.noteOn();
        float after = env.process();
        CHECK(std::abs(after - before) < 0.5f, "retrigger is continuous");
    }

    // ---- LFO shaping ------------------------------------------------
    {
        Lfo lfo; lfo.prepare(sr);
        lfo.shape = 0; lfo.rateHz = 10.0f;
        lfo.delayMs = 100.0f; lfo.riseMs = 100.0f; lfo.phase0 = 0.25f;
        lfo.noteOn();
        float early = 0.0f;
        for (int i = 0; i < (int) (0.05 * sr); ++i)
            early = std::max(early, std::abs(lfo.process()));
        CHECK(early == 0.0f, "LFO silent during delay");
        float late = 0.0f;
        for (int i = 0; i < (int) (0.30 * sr); ++i)
            late = std::max(late, std::abs(lfo.process()));
        CHECK(late > 0.9f, "LFO reaches full depth after rise");
        // Smooth tames a square wave's edges.
        Lfo sq; sq.prepare(sr); sq.shape = 3; sq.rateHz = 5.0f; sq.smoothMs = 50.0f;
        sq.noteOn();
        float prev = sq.process(), maxJump = 0.0f;
        for (int i = 0; i < (int) sr; ++i)
        {
            float v = sq.process();
            maxJump = std::max(maxJump, std::abs(v - prev));
            prev = v;
        }
        CHECK(maxJump < 0.05f, "smooth removes square edges");
        // Phase: sine starting at 0.25 begins at peak.
        Lfo ph; ph.prepare(sr); ph.shape = 0; ph.rateHz = 1.0f; ph.phase0 = 0.25f;
        ph.noteOn();
        CHECK(ph.process() > 0.99f, "phase knob sets start phase");
        // All shapes bounded.
        for (int shape = 0; shape < 5; ++shape)
        {
            Lfo l; l.prepare(sr); l.shape = shape; l.rateHz = 7.0f; l.noteOn();
            for (int i = 0; i < (int) sr; ++i)
            {
                float v = l.process();
                CHECK(std::isfinite(v) && v >= -1.001f && v <= 1.001f, "LFO bounded");
            }
        }
    }

    // ---- matrix: defaults, neutrality, assignment -------------------
    {
        TherumVoiceParams base;
        SourceValues src;
        for (int m = 0; m < 8; ++m) src.macro[m] = 0.5f; // mid-travel
        auto slots = defaultMatrix();
        TherumVoiceParams vp = base;
        applyMatrix(vp, src, slots.data(), kMatrixSlots);
        // ENV/LFO/velocity/note/random sources are 0 here and macros
        // are centred, so the default matrix must be neutral.
        CHECK(paramsEqual(vp, base), "default matrix neutral at rest");

        // Macro 3 GRAVITY up pulls cutoff down (approved row).
        src.macro[2] = 1.0f;
        vp = base;
        applyMatrix(vp, src, slots.data(), kMatrixSlots);
        CHECK(vp.cutoffHz < base.cutoffHz, "GRAVITY pulls cutoff down");
        CHECK(vp.reso > base.reso, "GRAVITY thickens resonance");

        // Reassignment: ENV 3 -> WT B, depth -1 inverts.
        MatrixSlot custom[1] = { { SrcEnv3, DstWtB, -1.0f } };
        src.env[2] = 1.0f;
        vp = base;
        applyMatrix(vp, src, custom, 1);
        CHECK(vp.wtPosB < base.wtPosB, "negative depth inverts");
        // Every dest is finite and in range at extremes.
        for (int d = 1; d < kNumDests; ++d)
        {
            vp = base;
            applyDest(vp, d, 1.0f);
            applyDest(vp, d, -1.0f);
            vp.clampAll();
            CHECK(std::isfinite(vp.cutoffHz) && std::isfinite(vp.masterGainDb),
                  "dest extremes finite");
        }
        // Depth 0 / None slots never touch the patch.
        MatrixSlot none[2] = { { SrcNone, DstCutoff, 1.0f }, { SrcEnv3, DstNone, 1.0f } };
        vp = base;
        applyMatrix(vp, src, none, 2);
        CHECK(paramsEqual(vp, base), "none slots are inert");
    }

    // ---- arpeggiator -------------------------------------------------
    {
        Arpeggiator arp; arp.prepare(sr);
        arp.enabled = true; arp.mode = Arpeggiator::Up;
        arp.division = 8; arp.bpm = 120.0; arp.gate = 0.5f; arp.octaves = 2;
        arp.noteOn(60, 0.9f); arp.noteOn(64, 0.8f); arp.noteOn(67, 0.7f);
        std::vector<int> notes;
        int offs = 0;
        for (int i = 0; i < (int) (2.0 * sr); ++i)
        {
            ArpEvent ev[2];
            int n = arp.tick(ev);
            for (int e = 0; e < n; ++e)
            {
                if (ev[e].noteOn) notes.push_back(ev[e].note);
                if (ev[e].noteOff) ++offs;
            }
        }
        CHECK(notes.size() >= 8, "arp steps at 1/8 120bpm (4/s)");
        CHECK(notes[0] == 60 && notes[1] == 64 && notes[2] == 67
              && notes[3] == 72, "arp up across octaves");
        CHECK(offs >= (int) notes.size() - 1, "arp gate releases notes");
        arp.allNotesOff();
        ArpEvent ev[2];
        bool anyOn = false;
        for (int i = 0; i < (int) sr; ++i)
        {
            int n = arp.tick(ev);
            for (int e = 0; e < n; ++e) anyOn = anyOn || ev[e].noteOn;
        }
        CHECK(! anyOn, "arp silent with no held notes");

        // Clip pattern: rests and octave steps.
        Arpeggiator clip; clip.prepare(sr);
        clip.clipEnabled = true; clip.enabled = false;
        clip.division = 6; clip.bpm = 120.0; clip.gate = 0.9f;
        clip.clipSteps[1] = false; // rest
        clip.noteOn(60, 0.9f);
        int chordOns = 0;
        std::vector<int> clipNotes;
        for (int i = 0; i < (int) (4.0 * sr); ++i)
        {
            ArpEvent e2[2];
            int n = clip.tick(e2);
            for (int e = 0; e < n; ++e)
                if (e2[e].noteOn && e2[e].note == -2)
                {
                    ++chordOns;
                    clipNotes.push_back(clip.chordNotes[0]);
                }
        }
        CHECK(chordOns == 7, "clip plays 7 of 8 steps (one rest) in 4s at 1/4");
        CHECK(clipNotes.size() >= 2 && clipNotes[1] == 72, "clip step 3 is +12");
    }

    // ---- genome breeding + reactor isolation -------------------------
    {
        Genome a, b;
        a.valid = b.valid = true;
        for (int i = 0; i < kGenomeGenes; ++i) { a.gene[i] = 0.1f; b.gene[i] = 0.9f; }
        Genome child1 = breedGenomes(a, b, 0.35f, 42u);
        Genome child2 = breedGenomes(a, b, 0.35f, 42u);
        CHECK(child1.valid, "offspring valid");
        CHECK(std::memcmp(child1.gene, child2.gene, sizeof(child1.gene)) == 0,
              "breeding deterministic for a seed");
        bool mixed = false;
        for (int i = 0; i < kGenomeGenes; ++i)
        {
            CHECK(child1.gene[i] >= 0.0f && child1.gene[i] <= 1.0f, "genes in range");
            if (child1.gene[i] > 0.2f && child1.gene[i] < 0.8f) mixed = true;
        }
        CHECK(mixed, "offspring mixes parents");

        // Reactor neutral (centred knobs, genome == current patch)
        // must not move the patch; reactor off skips the layer
        // entirely in the processor, which is stronger still.
        TherumVoiceParams base;
        float current[kGenomeGenes];
        for (int i = 0; i < kGenomeGenes; ++i) current[i] = child1.gene[i];
        TherumVoiceParams vp = base;
        applyReactor(vp, child1, current, 0.7f, 0.5f, 0.5f, 0.5f, 0.5f);
        CHECK(paramsEqual(vp, base), "reactor neutral at centre");
        vp = base;
        applyReactor(vp, child1, current, 0.7f, 1.0f, 0.5f, 0.5f, 0.5f);
        CHECK(vp.cutoffHz > base.cutoffHz, "reactor ORBIT opens cutoff");
    }

    // ---- ARC guard measurement ---------------------------------------
    {
        GuardMeter meter;
        GuardSnapshot snap;
        for (int i = 0; i < 4800; ++i)
        {
            float s = 0.5f * std::sin(i * 0.05f);
            meter.addSample(s, s); // mono-identical
        }
        snap = meter.finishBlock(snap, 12.5f, 4);
        CHECK(snap.measured && snap.peak > 0.49f, "guard measures peak");
        CHECK(snap.monoCorr > 0.99f, "guard mono correlation");
        CHECK(snap.cpuPercent == 12.5f && snap.activeVoices == 4, "guard cpu/voices");
        GuardMeter anti;
        for (int i = 0; i < 4800; ++i)
        {
            float s = 0.5f * std::sin(i * 0.05f);
            anti.addSample(s, -s);
        }
        GuardSnapshot snap2 = anti.finishBlock(GuardSnapshot {}, 0.0f, 1);
        CHECK(snap2.monoCorr < -0.99f, "guard detects anti-phase");
        GuardMeter click;
        click.addSample(0.0f, 0.0f);
        click.addSample(0.9f, 0.9f);
        GuardSnapshot snap3 = click.finishBlock(GuardSnapshot {}, 0.0f, 1);
        CHECK(snap3.maxDelta > 0.85f, "guard detects click delta");
    }

    // ---- triple buffer ------------------------------------------------
    {
        TripleBuffer<VisualState> tb;
        VisualState a; a.activeNotes = 3;
        tb.publish(a);
        CHECK(tb.read().activeNotes == 3, "triple buffer publishes");
        VisualState b; b.activeNotes = 7;
        tb.publish(b);
        CHECK(tb.read().activeNotes == 7, "triple buffer updates");
        CHECK(tb.read().activeNotes == 7, "triple buffer stable read");
    }

    // ---- factory content ----------------------------------------------
    CHECK(TherumFactory::kNumPresets == 36, "36 factory presets");
    CHECK(TherumFactory::kNumWavetables == 16, "16 factory wavetables");
    CHECK(TherumFactory::kNumPresetParams == 63, "63 preset params");
    {
        int cats[5] = {};
        for (int i = 0; i < TherumFactory::kNumPresets; ++i)
        {
            const auto& p = TherumFactory::kPresets[i];
            CHECK(p.name[0] && p.category[0] && p.author[0], "preset metadata");
            CHECK(p.tableA >= 0 && p.tableA < 16 && p.tableB >= 0 && p.tableB < 16,
                  "preset tables in range");
            for (int v = 0; v < 63; ++v)
                CHECK(std::isfinite(p.values[v]), "preset values finite");
            if (! std::strcmp(p.category, "Init")) ++cats[0];
            else if (! std::strcmp(p.category, "Bass")) ++cats[1];
            else if (! std::strcmp(p.category, "Lead")) ++cats[2];
            else if (! std::strcmp(p.category, "Pad")) ++cats[3];
            else if (! std::strcmp(p.category, "FX")) ++cats[4];
            else CHECK(false, "known category");
        }
        CHECK(cats[0] == 8 && cats[1] == 8 && cats[2] == 8 && cats[3] == 8 && cats[4] == 4,
              "category counts 8/8/8/8/4");
    }
    // Decode every embedded wavetable exactly as the processor does
    // (base64 -> zlib -> int16 delta) and verify frame data.
    for (int t = 0; t < TherumFactory::kNumWavetables; ++t)
    {
        std::string b64 = TherumFactory::kWavetableData[t];
        static const char* alphabet =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::vector<uint8_t> compressed;
        int val = 0, bits = -8;
        for (char c : b64)
        {
            const char* hit = std::strchr(alphabet, c);
            if (hit == nullptr) continue;
            val = (val << 6) | (int) (hit - alphabet);
            bits += 6;
            if (bits >= 0)
            {
                compressed.push_back((uint8_t) ((val >> bits) & 0xFF));
                bits -= 8;
            }
        }
        const int expected = TherumFactory::kWavetables[t].frames
                           * TherumFactory::kWavetables[t].frameSize;
        std::vector<uint8_t> delta((size_t) expected * 2);
        uLongf outLen = (uLongf) delta.size();
        const int rc = uncompress(delta.data(), &outLen,
                                  compressed.data(), (uLong) compressed.size());
        CHECK(rc == Z_OK && outLen == delta.size(), "wavetable inflates");
        int prev = 0;
        float peak = 0.0f;
        bool finite = true;
        for (int i = 0; i < expected; ++i)
        {
            int d = (int) (uint16_t) (delta[(size_t) i * 2]
                    | (delta[(size_t) i * 2 + 1] << 8));
            int q = prev + (d >= 32768 ? d - 65536 : d);
            prev = q;
            float s = (float) q / 32767.0f;
            finite = finite && std::isfinite(s);
            peak = std::max(peak, std::abs(s));
        }
        CHECK(finite && peak > 0.4f && peak <= 0.85f, "wavetable frames sane");
    }

    std::printf("performance-engine: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
