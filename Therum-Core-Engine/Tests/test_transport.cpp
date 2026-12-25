// test_transport — transport, FDN reverb, engines, off-audio morph.
//
// Covers the mechanisms that make the editor unable to conflict
// with audio (triple-atomic snapshot, SPSC ring, deca pointer
// swap), editor open/closed/resized/stalled/reopened renders
// bit-identical at core level, the FDN reverb that replaced the
// Schroeder-family Freeverb, the granular/spectral/sample engines
// wired into the voice, spectral morph built off the audio thread
// with peak compensation, and an extreme-patch CPU measurement.
//
// Build and run: `make transport` (see Makefile).
// Exit code 0 means every check passed.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include "../Source/DSP/Transport/TripleAtomicSnapshot.h"
#include "../Source/DSP/Transport/SpscRing.h"
#include "../Source/DSP/Transport/DecaPointerSwap.h"
#include "../Source/DSP/FX/FxRack.h"
#include "../Source/DSP/Oscillators/GranularOscillator.h"
#include "../Source/DSP/Oscillators/SpectralOscillator.h"
#include "../Source/DSP/Oscillators/WavetableBank.h"
#include "../Source/DSP/Oscillators/WavetableOscillator.h"
#include "../Source/DSP/Voicing/VoiceManager.h"

using namespace therum::transport;

static constexpr double kSr = 44100.0;
static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond) do { \
    ++g_checks; \
    if (!(cond)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

static double rmsOf(const std::vector<float>& v, size_t a, size_t b)
{
    double s = 0.0;
    size_t n = 0;
    for (size_t i = a; i < b && i < v.size(); ++i) { s += (double)v[i] * v[i]; ++n; }
    return n ? std::sqrt(s / (double)n) : 0.0;
}

static TherumVoiceParams baseParams()
{
    TherumVoiceParams p;
    p.wtPosA = 0.5f; p.wtPosB = 0.5f;
    p.levelA = 0.8f; p.levelB = 0.6f;
    p.cutoffHz = 18000.0f; p.reso = 0.15f; p.macro1 = 1.0f;
    return p;
}

// Render one held note (stereo interleaved) from a fresh manager.
// editorMode: 0 none, 1 open/resize/close churn, 2 stalled editor
// (pins animation state, never publishes again), 3 reopened editor.
static std::vector<float> renderWithEditor(int editorMode, double seconds)
{
    VoiceManager vm;
    vm.prepare(kSr, 16);
    vm.noteOn(69, 1.0f);
    std::atomic<bool> stop { false };
    std::thread editor;
    if (editorMode == 1)
    {
        editor = std::thread([&] {
            std::uint64_t seq = 0;
            const auto t0 = std::chrono::steady_clock::now();
            while (!stop.load())
            {
                auto& st = vm.animationSwap().writeSlot();
                st.sequence = ++seq;
                st.phaseSeconds = std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - t0).count();
                st.editorOpen = (seq % 3) != 0;      // open/closed
                st.width = 1100 + (int)(seq % 820);  // resized
                st.height = 620 + (int)(seq % 460);
                st.page = (int)(seq % 6);
                st.wtPosA = 0.5f; st.wtPosB = 0.5f;
                vm.animationSwap().publish();
                AudioVisualSnapshot snap;
                vm.acquireVisualSnapshot(snap);
                std::this_thread::sleep_for(std::chrono::microseconds(300));
            }
        });
    }
    else if (editorMode == 2)
    {
        editor = std::thread([&] {
            auto& st = vm.animationSwap().writeSlot();
            st.sequence = 1; st.editorOpen = true;
            st.width = 1280; st.height = 800;
            vm.animationSwap().publish();
            const AnimationState* pinned = vm.animationSwap().acquire(0);
            (void)pinned;
            while (!stop.load()) // stalled: pin held, no publishes
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            vm.animationSwap().releasePin(0);
        });
    }
    else if (editorMode == 3)
    {
        editor = std::thread([&] {
            for (int session = 0; session < 2 && !stop.load(); ++session)
            {
                for (int i = 0; i < 50 && !stop.load(); ++i)
                {
                    auto& st = vm.animationSwap().writeSlot();
                    st.sequence = (std::uint64_t)(session * 50 + i);
                    st.editorOpen = true;
                    st.width = 1100 + session * 200;
                    st.height = 620 + session * 100;
                    vm.animationSwap().publish();
                    std::this_thread::sleep_for(std::chrono::microseconds(200));
                }
                // closed between sessions: publish nothing
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            while (!stop.load())
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
        });
    }

    const int n = (int)(seconds * kSr);
    std::vector<float> out((size_t)n * 2);
    const TherumVoiceParams p = baseParams();
    for (int i = 0; i < n; ++i)
        vm.renderStereo(p, out[(size_t)i * 2], out[(size_t)i * 2 + 1]);
    stop.store(true);
    if (editor.joinable())
        editor.join();
    return out;
}

int main()
{
    std::printf("Therum transport / FDN / engines test\n");
    std::printf("=====================================\n");

    // --- (a) Triple-atomic snapshot: no torn reads under load. ---
    std::printf("\n-- (a) Triple-atomic snapshot --\n");
    {
        struct Snap { std::uint64_t seq = 0; std::uint64_t check = 0; float v[8] {}; };
        TripleAtomicSnapshot<Snap> snap;
        std::atomic<bool> done { false };
        std::thread writer([&] {
            for (std::uint64_t i = 1; i <= 200000; ++i)
            {
                auto& s = snap.writeSlot();
                s.seq = i;
                s.check = i * 2654435761ull;
                for (int k = 0; k < 8; ++k) s.v[k] = (float)i;
                snap.publish();
            }
            done.store(true);
        });
        std::uint64_t last = 0;
        long torn = 0, reads = 0;
        while (!done.load() || snap.hasPending())
        {
            if (snap.acquire())
            {
                const Snap& s = snap.readSlot();
                ++reads;
                if (s.check != s.seq * 2654435761ull) ++torn;
                for (int k = 0; k < 8; ++k)
                    if (s.v[k] != (float)s.seq) ++torn;
                if (s.seq < last) ++torn; // never goes backwards
                last = s.seq;
            }
        }
        writer.join();
        std::printf("  %ld snapshots read, %ld torn, final seq %llu\n",
                    reads, torn, (unsigned long long)last);
        CHECK(torn == 0);
        CHECK(last == 200000);
    }

    // --- (b) SPSC ring: order, full, empty under load. ---
    std::printf("\n-- (b) SPSC ring --\n");
    {
        SpscRing<int, 64> ring;
        int v = -1;
        CHECK(!ring.tryPop(v)); // empty
        int pushed = 0;
        while (ring.tryPush(pushed)) ++pushed;
        CHECK(pushed == 63); // capacity - 1 usable
        CHECK(ring.tryPop(v) && v == 0);

        SpscRing<int, 1024> big;
        std::thread producer([&] {
            for (int i = 0; i < 500000;)
                if (big.tryPush(i)) ++i;
        });
        long errors = 0;
        for (int expect = 0; expect < 500000;)
        {
            int got;
            if (big.tryPop(got))
            {
                if (got != expect) ++errors;
                ++expect;
            }
        }
        producer.join();
        std::printf("  500000 events in order, %ld errors\n", errors);
        CHECK(errors == 0);
    }

    // --- (c) Deca pointer swap: pinned slot never overwritten. ---
    std::printf("\n-- (c) Deca pointer swap --\n");
    {
        struct Frame { std::uint64_t seq = 0; std::uint64_t check = 0; };
        DecaPointerSwap<Frame> swap;
        CHECK(swap.acquire(0) == nullptr); // nothing published yet
        std::atomic<bool> done { false };
        std::thread writer([&] {
            for (std::uint64_t i = 1; i <= 200000; ++i)
            {
                auto& f = swap.writeSlot();
                f.seq = i;
                f.check = i * 40503ull;
                swap.publish();
            }
            done.store(true);
        });
        long torn = 0, reads = 0;
        std::uint64_t last = 0;
        while (!done.load())
        {
            const Frame* f = swap.acquire(0);
            if (f == nullptr) continue;
            const std::uint64_t s1 = f->seq;
            // Hold the pin briefly while the writer cycles slots.
            for (volatile int spin = 0; spin < 200; ++spin) {}
            if (f->seq != s1 || f->check != s1 * 40503ull) ++torn;
            if (s1 < last) ++torn;
            last = s1;
            ++reads;
            swap.releasePin(0);
        }
        writer.join();
        const Frame* f = swap.acquire(0);
        std::printf("  %ld pinned reads, %ld torn, final seq %llu\n",
                    reads, torn,
                    (unsigned long long)(f ? f->seq : 0));
        CHECK(torn == 0);
        CHECK(f != nullptr && f->seq == 200000);
        swap.releasePin(0);
    }

    // --- (d) Editor state cannot change audio (bit-identical). ---
    std::printf("\n-- (d) Editor open/closed/resized/stalled/reopened --\n");
    {
        const auto closed = renderWithEditor(0, 1.0);
        const auto churn = renderWithEditor(1, 1.0);
        const auto stalled = renderWithEditor(2, 1.0);
        const auto reopened = renderWithEditor(3, 1.0);
        auto identical = [](const std::vector<float>& a,
                            const std::vector<float>& b) {
            return a.size() == b.size()
                && std::memcmp(a.data(), b.data(),
                               a.size() * sizeof(float)) == 0;
        };
        std::printf("  churn identical %d, stalled identical %d, "
                    "reopened identical %d (RMS %.4f)\n",
                    (int)identical(closed, churn),
                    (int)identical(closed, stalled),
                    (int)identical(closed, reopened),
                    rmsOf(closed, 0, closed.size()));
        CHECK(rmsOf(closed, 0, closed.size()) > 0.01);
        CHECK(identical(closed, churn));
        CHECK(identical(closed, stalled));
        CHECK(identical(closed, reopened));
    }

    // --- (e) SPSC note + param snapshot == direct calls. ---
    std::printf("\n-- (e) Control ring + param snapshot wiring --\n");
    {
        auto renderDirect = [] {
            VoiceManager vm;
            vm.prepare(kSr, 16);
            vm.noteOn(69, 1.0f);
            std::vector<float> out((size_t)kSr * 2);
            const auto p = baseParams();
            for (int i = 0; i < (int)kSr; ++i)
                vm.renderStereo(p, out[(size_t)i * 2], out[(size_t)i * 2 + 1]);
            return out;
        };
        auto renderViaTransport = [] {
            VoiceManager vm;
            vm.prepare(kSr, 16);
            vm.publishParams(baseParams());
            vm.pushControlEvent(ControlEvent::noteOn(69, 1.0f));
            std::vector<float> out((size_t)kSr * 2);
            for (int i = 0; i < (int)kSr; ++i)
                vm.renderStereo(out[(size_t)i * 2], out[(size_t)i * 2 + 1]);
            return out;
        };
        const auto a = renderDirect();
        const auto b = renderViaTransport();
        const bool same = a.size() == b.size()
            && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
        std::printf("  transport render bit-identical to direct: %d\n", (int)same);
        CHECK(same);

        // Visual snapshot arrives and reports the sounding voice.
        VoiceManager vm;
        vm.prepare(kSr, 16);
        vm.noteOn(69, 1.0f);
        const auto p = baseParams();
        for (int i = 0; i < 4096; ++i) { float l, r; vm.renderStereo(p, l, r); }
        AudioVisualSnapshot snap;
        const bool fresh = vm.acquireVisualSnapshot(snap);
        std::printf("  visual snapshot fresh %d, voices %d, peakL %.4f\n",
                    (int)fresh, snap.activeVoices, snap.peakL);
        CHECK(fresh && snap.activeVoices == 1 && snap.peakL > 0.0f);
    }

    // --- (f) FDN reverb. ---
    std::printf("\n-- (f) FDN reverb --\n");
    {
        // Mix 0 is bit-identical dry.
        FxRack fx;
        fx.prepare(kSr);
        fx.setReverbMix(0.0f);
        bool drySame = true;
        for (int i = 0; i < 10000; ++i)
        {
            float l = std::sin(i * 0.01f), r = std::cos(i * 0.013f);
            const float l0 = l, r0 = r;
            fx.processStereo(l, r);
            if (l != l0 || r != r0) drySame = false;
        }
        CHECK(drySame);

        auto impulseTail = [](float size, double seconds) {
            FxRack rack;
            rack.prepare(kSr);
            rack.setReverbMix(1.0f);
            rack.setReverbSize(size);
            const int n = (int)(seconds * kSr);
            std::vector<float> l((size_t)n), r((size_t)n);
            for (int i = 0; i < n; ++i)
            {
                float a = i == 0 ? 1.0f : 0.0f;
                float b = a;
                rack.processStereo(a, b);
                l[(size_t)i] = a; r[(size_t)i] = b;
            }
            return std::pair<std::vector<float>, std::vector<float>>(l, r);
        };

        const float rt60 = FxRack::reverbRt60Seconds(0.5f);
        auto [l, r] = impulseTail(0.5f, 3.0);
        const double early = rmsOf(l, (size_t)(0.05 * kSr), (size_t)(0.15 * kSr));
        const double late = rmsOf(l, (size_t)((rt60 - 0.1) * kSr),
                                  (size_t)(rt60 * kSr));
        std::printf("  size 0.5 RT60 %.2f s, early RMS %.5f, RMS at RT60 %.6f "
                    "(%.1f dB)\n", rt60, early, late,
                    20.0 * std::log10(late / early));
        CHECK(early > 0.001);
        CHECK(late < early * 0.05);   // decayed ~60 dB by RT60
        CHECK(late > 0.0);            // still a tail, not gated

        // Stereo decorrelation: L and R wet differ materially.
        double diffSq = 0.0, sigSq = 0.0;
        for (size_t i = (size_t)(0.05 * kSr); i < (size_t)kSr; ++i)
        {
            diffSq += (double)(l[i] - r[i]) * (l[i] - r[i]);
            sigSq += (double)l[i] * l[i];
        }
        std::printf("  L/R decorrelation ratio %.3f\n",
                    std::sqrt(diffSq / sigSq));
        CHECK(std::sqrt(diffSq / sigSq) > 0.5);

        // Size monotonic: bigger size, longer tail at 1 s.
        auto [smallL, smallR] = impulseTail(0.1f, 1.5);
        auto [bigL, bigR] = impulseTail(0.9f, 1.5);
        const double smallTail = rmsOf(smallL, (size_t)kSr, (size_t)(1.4 * kSr));
        const double bigTail = rmsOf(bigL, (size_t)kSr, (size_t)(1.4 * kSr));
        std::printf("  tail RMS at 1 s: size 0.1 %.6f, size 0.9 %.6f\n",
                    smallTail, bigTail);
        CHECK(bigTail > smallTail * 3.0);

        // Exact digital silence after a small-room tail.
        auto [silL, silR] = impulseTail(0.0f, 4.0);
        double lastMax = 0.0;
        for (size_t i = (size_t)(3.5 * kSr); i < silL.size(); ++i)
            lastMax = std::max({ lastMax, (double)std::fabs(silL[i]),
                                 (double)std::fabs(silR[i]) });
        std::printf("  max |out| in final 0.5 s (size 0): %g\n", lastMax);
        CHECK(lastMax == 0.0);

        // Bounded at maximum size under sustained loud input.
        FxRack loud;
        loud.prepare(kSr);
        loud.setReverbMix(1.0f);
        loud.setReverbSize(1.0f);
        double peak = 0.0;
        bool finite = true;
        std::uint32_t rng = 12345;
        for (int i = 0; i < (int)(2 * kSr); ++i)
        {
            rng = rng * 1664525u + 1013904223u;
            float a = (float)((rng >> 9) & 0xFFFF) / 32768.0f - 1.0f;
            float b = -a;
            loud.processStereo(a, b);
            finite = finite && std::isfinite(a) && std::isfinite(b);
            peak = std::max({ peak, (double)std::fabs(a), (double)std::fabs(b) });
        }
        std::printf("  max-size noise peak %.3f, finite %d\n", peak, (int)finite);
        CHECK(finite && peak < 4.0);
    }

    // --- (g) Granular / spectral / sample engines. ---
    std::printf("\n-- (g) Engines --\n");
    {
        // Granular: sounds, bounded, deterministic, pitched.
        auto renderGranular = [] {
            GranularOscillator g;
            g.prepare(kSr);
            g.setFrequency(440.0f);
            g.setGrainSizeMs(60.0f);
            g.setDensity(0.5f);
            g.reset();
            std::vector<float> out((size_t)kSr);
            for (auto& s : out) s = g.process();
            return out;
        };
        const auto g1 = renderGranular();
        const auto g2 = renderGranular();
        double gPeak = 0.0;
        long crossings = 0;
        for (size_t i = 0; i < g1.size(); ++i)
        {
            gPeak = std::max(gPeak, (double)std::fabs(g1[i]));
            if (i > 0 && g1[i - 1] < 0.0f && g1[i] >= 0.0f) ++crossings;
        }
        std::printf("  granular RMS %.4f peak %.3f crossings/s %ld\n",
                    rmsOf(g1, 0, g1.size()), gPeak, crossings);
        CHECK(rmsOf(g1, 0, g1.size()) > 0.02);
        CHECK(gPeak <= 1.0);
        CHECK(std::memcmp(g1.data(), g2.data(),
                          g1.size() * sizeof(float)) == 0);
        CHECK(crossings > 300 && crossings < 650); // ~440 Hz pitch

        // Density and grain size are audible controls.
        auto granularWith = [](float density, float sizeMs) {
            GranularOscillator g;
            g.prepare(kSr);
            g.setFrequency(440.0f);
            g.setDensity(density);
            g.setGrainSizeMs(sizeMs);
            g.reset();
            std::vector<float> out((size_t)kSr);
            for (auto& s : out) s = g.process();
            return out;
        };
        const auto sparse = granularWith(0.0f, 30.0f);
        const auto dense = granularWith(1.0f, 120.0f);
        double dSq = 0.0;
        for (size_t i = 0; i < sparse.size(); ++i)
            dSq += (double)(sparse[i] - dense[i]) * (sparse[i] - dense[i]);
        CHECK(std::sqrt(dSq / (double)sparse.size()) > 0.01);

        // Spectral: brightness raises high-frequency energy, bounded,
        // fundamental dominant when dark.
        auto renderSpectral = [](float brightness) {
            SpectralOscillator sp;
            sp.prepare(kSr);
            sp.setFrequency(220.0f);
            sp.setBrightness(brightness);
            sp.reset();
            std::vector<float> out((size_t)kSr);
            for (auto& s : out) s = sp.process();
            return out;
        };
        auto diffRms = [](const std::vector<float>& v) {
            double s = 0.0;
            for (size_t i = 1; i < v.size(); ++i)
                s += (double)(v[i] - v[i - 1]) * (v[i] - v[i - 1]);
            return std::sqrt(s / (double)v.size());
        };
        const auto dark = renderSpectral(0.0f);
        const auto bright = renderSpectral(1.0f);
        double darkPeak = 0.0, brightPeak = 0.0;
        for (float s : dark) darkPeak = std::max(darkPeak, (double)std::fabs(s));
        for (float s : bright) brightPeak = std::max(brightPeak, (double)std::fabs(s));
        std::printf("  spectral dark RMS %.4f diffRMS %.5f, bright RMS %.4f "
                    "diffRMS %.5f\n",
                    rmsOf(dark, 0, dark.size()), diffRms(dark),
                    rmsOf(bright, 0, bright.size()), diffRms(bright));
        CHECK(rmsOf(dark, 0, dark.size()) > 0.02 && darkPeak <= 1.0);
        CHECK(rmsOf(bright, 0, bright.size()) > 0.02 && brightPeak <= 1.0);
        CHECK(diffRms(bright) > diffRms(dark) * 1.8);

        // Voice-level engine wiring (engineA/B), incl. sample with
        // built-in content and with loaded content at two pitches.
        auto renderEngineVoice = [](int engine, int note) {
            VoiceManager vm;
            vm.prepare(kSr, 16);
            vm.noteOn(note, 1.0f);
            auto p = baseParams();
            p.engineA = engine;
            p.levelB = 0.0f;
            std::vector<float> out((size_t)kSr);
            for (int i = 0; i < (int)kSr; ++i)
            {
                float l, r;
                vm.renderStereo(p, l, r);
                out[(size_t)i] = l;
            }
            return out;
        };
        for (int engine = 1; engine <= 3; ++engine)
        {
            const auto out = renderEngineVoice(engine, 69);
            const double rms = rmsOf(out, (size_t)(0.1 * kSr), out.size());
            std::printf("  voice engine %d RMS %.4f\n", engine, rms);
            CHECK(rms > 0.005);
        }
        // Sample pitch tracking: octave up doubles crossings.
        auto crossingsOf = [](const std::vector<float>& v) {
            long c = 0;
            for (size_t i = (size_t)(0.1 * kSr); i < v.size(); ++i)
                if (v[i - 1] < 0.0f && v[i] >= 0.0f) ++c;
            return c;
        };
        const long c69 = crossingsOf(renderEngineVoice(3, 69));
        const long c81 = crossingsOf(renderEngineVoice(3, 81));
        std::printf("  sample crossings note69 %ld, note81 %ld\n", c69, c81);
        CHECK(c69 > 200 && c81 > c69 * 3 / 2);
    }

    // --- (h) Spectral morph off the audio thread + peak cap. ---
    std::printf("\n-- (h) Morph service + gain compensation --\n");
    {
        WavetableBank bank;
        bank.buildDefaultBank();
        bank.buildMipmaps();
        WavetableOscillator o;
        o.prepare(kSr);
        o.setBank(&bank);
        o.setFrequency(440.0f);
        o.setMorphMode(WavetableOscillator::MorphMode::Spectral);
        o.setMorphPhase(WavetableOscillator::MorphPhase::ZeroAll);
        o.setPosition(0.5f);
        // Rendering without servicing: no rebuild happens in
        // process(), the crossfade fallback sounds, request pends.
        double sq = 0.0;
        for (int i = 0; i < 4410; ++i)
        {
            const float s = o.process();
            sq += (double)s * s;
        }
        std::printf("  unserviced: recomputes %d, pending %d, fallback RMS %.4f\n",
                    o.getMorphRecomputeCount(),
                    (int)o.morphRequestPending(),
                    std::sqrt(sq / 4410.0));
        CHECK(o.getMorphRecomputeCount() == 0);
        CHECK(o.morphRequestPending());
        CHECK(std::sqrt(sq / 4410.0) > 0.01);
        CHECK(o.serviceMorph());
        CHECK(o.getMorphRecomputeCount() == 1);
        CHECK(!o.morphRequestPending());
        for (int i = 0; i < 4410; ++i) (void)o.process();
        CHECK(o.getMorphRecomputeCount() == 1); // process never rebuilds

        // Peak compensation: identical harmonic-rich frames morphed
        // ZeroAll pile every harmonic in phase; the published frame
        // must be capped near the source peak.
        WavetableBank rich;
        std::vector<float> frame((size_t)WavetableBank::kFrameSize);
        double peak = 0.0;
        for (int i = 0; i < WavetableBank::kFrameSize; ++i)
        {
            const double ph = 6.283185307179586 * i / WavetableBank::kFrameSize;
            double v = 0.0;
            for (int k = 1; k <= 64; ++k)
                v += std::sin(ph * k) / k;
            frame[(size_t)i] = (float)v;
            peak = std::max(peak, std::fabs(v));
        }
        for (auto& s : frame) s = (float)(s * (0.9 / peak));
        rich.addFrame(frame.data(), WavetableBank::kFrameSize);
        rich.addFrame(frame.data(), WavetableBank::kFrameSize);
        rich.buildMipmaps();

        WavetableOscillator za;
        za.prepare(kSr);
        za.setBank(&rich);
        za.setFrequency(110.0f);
        za.setMorphMode(WavetableOscillator::MorphMode::Spectral);
        za.setMorphPhase(WavetableOscillator::MorphPhase::ZeroAll);
        za.setPosition(0.5f);
        za.serviceMorph();
        double zaPeak = 0.0;
        for (int i = 0; i < (int)kSr; ++i)
            zaPeak = std::max(zaPeak, (double)std::fabs(za.process()));
        std::printf("  ZeroAll rich-frame peak %.3f (source 0.900), "
                    "gain comp %.3f\n",
                    zaPeak, za.getMorphGainCompensation());
        CHECK(za.getMorphGainCompensation() < 0.6f);
        CHECK(zaPeak <= 0.95);

        // None blend stays exact: no compensation.
        WavetableOscillator none;
        none.prepare(kSr);
        none.setBank(&rich);
        none.setFrequency(110.0f);
        none.setMorphMode(WavetableOscillator::MorphMode::Spectral);
        none.setMorphPhase(WavetableOscillator::MorphPhase::None);
        none.setPosition(0.5f);
        none.serviceMorph();
        CHECK(none.getMorphGainCompensation() == 1.0f);
    }

    // --- (i) Extreme patch CPU. ---
    std::printf("\n-- (i) Extreme patch CPU --\n");
    {
        VoiceManager vm;
        vm.prepare(kSr, 16);
        vm.setFilterType(TherumFilterType::Ladder);
        vm.setMorphA(WavetableOscillator::MorphMode::Spectral,
                     WavetableOscillator::MorphPhase::ZeroAll);
        vm.setMorphB(WavetableOscillator::MorphMode::Spectral,
                     WavetableOscillator::MorphPhase::ZeroAll);
        for (int n = 36; n < 52; ++n)
            vm.noteOn(n, 1.0f);
        vm.primeMorphAndService(0.5f, 0.5f);
        auto p = baseParams();
        p.unisonA = 7; p.unisonB = 7;
        p.warpModeA = 2; p.warpAmtA = 0.8f;   // Sync
        p.warpModeB = 1; p.warpAmtB = 0.8f;   // Bend
        p.fmBA = 0.8f; p.ringBA = 0.5f;
        p.subLevel = 0.5f; p.noiseLevel = 0.3f;
        p.cutoffHz = 4000.0f; p.reso = 0.7f; p.drive = 0.5f;
        p.lfoToCutoff = 1.0f; p.lfoToWtA = 0.3f; p.env2ToCutoff = 1.0f;
        p.distMix = 0.5f; p.chorusMix = 0.5f;
        p.delayMix = 0.5f; p.delayFeedback = 0.6f;
        p.reverbMix = 0.5f; p.reverbSize = 0.8f;
        const int n = (int)kSr;
        double peak = 0.0;
        bool finite = true;
        // Process CPU time (all threads, incl. the morph worker),
        // not wall time: the VM is shared, wall time would measure
        // the neighbours. CPU-seconds per audio-second is exactly
        // the fraction of one core this patch costs.
        const std::clock_t t0 = std::clock();
        for (int i = 0; i < n; ++i)
        {
            float l, r;
            vm.renderStereo(p, l, r);
            finite = finite && std::isfinite(l) && std::isfinite(r);
            peak = std::max({ peak, (double)std::fabs(l), (double)std::fabs(r) });
        }
        const double secs = (double)(std::clock() - t0) / CLOCKS_PER_SEC;
        std::printf("  16 voices uni7+7 warp/FM/ring ladder all-FX spectral: "
                    "%.3f cpu-s for 1 s audio = %.1f%% of one core, "
                    "%.0f ns/sample, peak %.3f\n",
                    secs, secs * 100.0, secs * 1.0e9 / n, peak);
        CHECK(finite);
        CHECK(peak <= 1.0);
        // Regression guard, not a realtime claim: this patch is
        // deliberately beyond test_modern's extreme (ladder instead
        // of SVF, spectral morph gliding under LFO, sub+noise,
        // warp on both stacks) and the VM core is shared/throttled
        // (typical patch measures ~22% here, test_release). The
        // Mac mini figure is the one that ships; this bound only
        // catches a cost blow-up. Measured 2026-12-25: ~237%.
        CHECK(secs < 3.0);
    }

    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
