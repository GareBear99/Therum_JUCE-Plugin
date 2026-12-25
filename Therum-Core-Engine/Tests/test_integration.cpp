// Integration gate (2026-12-25): the DSP interface consumption.
// Per-oscillator banks drive voices, extension knobs are audible,
// ENV3/4 + LFO2-6 are per-voice, transport channels carry the
// processor path, extreme/automation/preset-switch stress stays
// finite, sample-rate/block invariance, editor-stalled identity,
// CPU measurement. Prints exact check counts.
#include "../Source/DSP/Voicing/VoiceManager.h"
#include <chrono>
#include <ctime>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

static long checks = 0, failures = 0;
#define CHECK(cond, msg) do { ++checks; if (!(cond)) { ++failures; \
    std::printf("FAIL %d %s\n", __LINE__, msg); } } while (0)

using Buf = std::vector<float>; // interleaved stereo

static TherumVoiceParams baseParams()
{
    TherumVoiceParams p;
    p.levelA = 0.8f; p.levelB = 0.0f; p.subLevel = 0.0f; p.noiseLevel = 0.0f;
    p.cutoffHz = 18000.0f; p.reso = 0.15f; p.macro1 = 1.0f;
    p.distMix = p.chorusMix = p.delayMix = p.reverbMix = 0.0f;
    return p;
}

static Buf render(VoiceManager& vm, const TherumVoiceParams& p, int samples)
{
    Buf out((size_t)samples * 2);
    for (int i = 0; i < samples; ++i)
    {
        float l, r;
        vm.renderStereo(p, l, r);
        out[(size_t)i * 2] = l; out[(size_t)i * 2 + 1] = r;
        ++checks;
        if (!std::isfinite(l) || !std::isfinite(r)) ++failures;
    }
    return out;
}

static double rms(const Buf& b, int ch = -1)
{
    double s = 0; long n = 0;
    for (size_t i = 0; i < b.size(); ++i)
        if (ch < 0 || (int)(i % 2) == ch) { s += (double)b[i] * b[i]; ++n; }
    return n ? std::sqrt(s / (double)n) : 0.0;
}
static double diffRms(const Buf& a, const Buf& b)
{
    double s = 0; size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) { double d = a[i] - b[i]; s += d * d; }
    return n ? std::sqrt(s / (double)n) : 0.0;
}
static float peak(const Buf& b)
{
    float m = 0; for (float x : b) m = std::max(m, std::fabs(x)); return m;
}

static std::shared_ptr<WavetableBank> makeBank(int kind)
{
    auto bank = std::make_shared<WavetableBank>();
    std::vector<float> frame(2048);
    for (int f = 0; f < 8; ++f)
    {
        for (int i = 0; i < 2048; ++i)
        {
            double ph = (double)i / 2048.0;
            double v = kind == 0 ? std::sin(ph * 6.283185307 * (1 + f))
                       : kind == 1 ? (ph < 0.5 ? 0.8 : -0.8)
                                   : std::sin(ph * 6.283185307 * 3.0 + f);
            frame[(size_t)i] = (float)v;
        }
        bank->addFrame(frame.data(), 2048);
    }
    bank->buildMipmaps();
    return bank;
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const int SR = 48000;

    // ---- per-oscillator banks drive voices ----
    {
        auto renderWithBank = [&](std::shared_ptr<const WavetableBank> a,
                                  std::shared_ptr<const WavetableBank> b) {
            VoiceManager vm; vm.prepare(SR, 16);
            vm.setOscillatorBanks(a, b);
            auto p = baseParams(); p.wtPosA = 0.5f;
            vm.noteOn(60, 0.9f);
            return render(vm, p, SR / 2);
        };
        Buf def = renderWithBank(nullptr, nullptr);
        Buf bankA = renderWithBank(makeBank(0), nullptr);
        Buf bankA2 = renderWithBank(makeBank(1), nullptr);
        CHECK(rms(def) > 0.001, "default bank sounds");
        CHECK(diffRms(def, bankA) > 0.001, "factory-style bank A changes audio");
        CHECK(diffRms(bankA, bankA2) > 0.001, "different bank A changes audio");
        // Held-note bank swap (preset switching): no NaN, no click bomb.
        VoiceManager vm; vm.prepare(SR, 16);
        auto p = baseParams();
        vm.noteOn(60, 0.9f); vm.noteOn(64, 0.9f);
        Buf held;
        for (int blk = 0; blk < 36; ++blk)
        {
            if (blk % 6 == 0)
                vm.setOscillatorBanks(makeBank(blk / 6 % 3), makeBank((blk / 6 + 1) % 3));
            Buf part = render(vm, p, 2048);
            held.insert(held.end(), part.begin(), part.end());
        }
        CHECK(peak(held) < 1.5f, "held-note bank swaps bounded");
        float maxStep = 0;
        for (size_t i = 2; i < held.size(); ++i)
            maxStep = std::max(maxStep, std::fabs(held[i] - held[i - 2]));
        std::printf("bank swap max step %.4f peak %.4f\n", maxStep, peak(held));
        CHECK(maxStep < 0.5f, "held-note bank swap no click bomb");
    }

    // ---- extension knobs audible (each vs default) ----
    auto extRender = [&](auto&& mutate, int note = 60, int samples = 24000) {
        VoiceManager vm; vm.prepare(SR, 16);
        TherumVoiceParamsExtension ext;
        auto p = baseParams();
        mutate(ext, p);
        vm.setExtension(ext);
        vm.noteOn(note, 0.9f);
        return render(vm, p, samples);
    };
    {
        Buf ref = extRender([](auto&, auto&) {});
        CHECK(diffRms(ref, extRender([](auto& e, auto&) { e.oscPhaseA = 0.5f; })) > 1e-4,
              "osc phase audible");
        CHECK(diffRms(ref, extRender([](auto& e, auto&) { e.oscRandA = 1.0f; })) > 1e-4,
              "osc rand audible");
        // sub octave/pan (sub only)
        auto subOnly = [](int oct, float pan) {
            return [=](TherumVoiceParamsExtension& e, TherumVoiceParams& p) {
                p.levelA = 0.0f; p.subLevel = 0.9f; e.subOctave = oct; e.subPan = pan;
            };
        };
        Buf subM1 = extRender(subOnly(-1, 0.0f));
        Buf subM2 = extRender(subOnly(-2, 0.0f));
        Buf sub0 = extRender(subOnly(0, 0.0f));
        Buf subPanL = extRender(subOnly(-1, -1.0f));
        CHECK(rms(subM1) > 0.001, "sub sounds");
        CHECK(diffRms(subM1, subM2) > 0.001, "sub octave -2 audible");
        CHECK(diffRms(subM1, sub0) > 0.001, "sub octave 0 audible");
        CHECK(rms(subPanL, 0) > rms(subPanL, 1) * 4.0, "sub pan left");
        // noise type/pitch/phase/rand/pan (noise only)
        auto noiseOnly = [](int type, float pitch, float phase, float rand, float pan) {
            return [=](TherumVoiceParamsExtension& e, TherumVoiceParams& p) {
                p.levelA = 0.0f; p.noiseLevel = 0.8f;
                e.noiseType = type; e.noisePitch = pitch; e.noisePhase = phase;
                e.noiseRand = rand; e.noisePan = pan;
            };
        };
        Buf white = extRender(noiseOnly(0, 0, 0, 0, 0));
        Buf pink = extRender(noiseOnly(1, 0, 0, 0, 0));
        Buf brown = extRender(noiseOnly(2, 0, 0, 0, 0));
        CHECK(rms(white) > 0.001 && rms(pink) > 0.001 && rms(brown) > 0.001,
              "noise types sound");
        CHECK(diffRms(white, pink) > 0.001, "pink differs from white");
        CHECK(diffRms(white, brown) > 0.001, "brown differs from white");
        // spectral tilt: pink/brown have more low energy (lag-1 autocorr)
        auto autocorr = [](const Buf& b) {
            double num = 0, den = 0;
            for (size_t i = 2; i < b.size(); i += 2)
            { num += (double)b[i] * b[i - 2]; den += (double)b[i] * b[i]; }
            return den ? num / den : 0.0;
        };
        std::printf("noise autocorr white %.3f pink %.3f brown %.3f\n",
                    autocorr(white), autocorr(pink), autocorr(brown));
        CHECK(autocorr(pink) > autocorr(white) + 0.2, "pink low-tilted");
        CHECK(autocorr(brown) > autocorr(pink), "brown more low-tilted");
        CHECK(diffRms(white, extRender(noiseOnly(0, -1, 0, 0, 0))) > 0.001,
              "noise pitch dark audible");
        CHECK(diffRms(white, extRender(noiseOnly(0, 1, 0, 0, 0))) > 0.001,
              "noise pitch bright audible");
        CHECK(diffRms(white, extRender(noiseOnly(0, 0, 0.5f, 0, 0))) > 0.001,
              "noise phase audible");
        CHECK(diffRms(white, extRender(noiseOnly(0, 0, 0, 1, 0))) > 0.001,
              "noise rand audible");
        Buf noisePanR = extRender(noiseOnly(0, 0, 0, 0, 1.0f));
        CHECK(rms(noisePanR, 1) > rms(noisePanR, 0) * 4.0, "noise pan right");
        // filter mix/pan
        auto filt = [](float mix, float pan) {
            return [=](TherumVoiceParamsExtension& e, TherumVoiceParams& p) {
                p.cutoffHz = 200.0f; p.wtPosA = 0.75f;
                e.filterMix = mix; e.filterPan = pan;
            };
        };
        Buf wet = extRender(filt(1.0f, 0.0f));
        Buf dry = extRender(filt(0.0f, 0.0f));
        Buf half = extRender(filt(0.5f, 0.0f));
        Buf wetPanL = extRender(filt(1.0f, -1.0f));
        CHECK(rms(dry) > rms(wet) * 1.5, "filter mix dry brighter/louder");
        CHECK(diffRms(wet, half) > 1e-4, "filter mix half audible");
        CHECK(rms(wetPanL, 0) > rms(wetPanL, 1) * 4.0, "filter pan left");
        // ENV1 hold: level stays at peak through hold vs decay
        auto holdRender = [&](float holdMs) {
            VoiceManager vm; vm.prepare(SR, 16);
            vm.setAHDSR(5.0f, holdMs, 100.0f, 0.0f, 100.0f);
            auto p = baseParams();
            vm.noteOn(60, 0.9f);
            return render(vm, p, SR / 2);
        };
        Buf noHold = holdRender(0.0f), hold = holdRender(300.0f);
        auto windowRms = [](const Buf& b, double from, double to) {
            Buf w(b.begin() + (size_t)(from * 48000) * 2,
                  b.begin() + (size_t)(to * 48000) * 2);
            return rms(w);
        };
        std::printf("env1 hold window rms nohold %.5f hold %.5f\n",
                    windowRms(noHold, 0.15, 0.25), windowRms(hold, 0.15, 0.25));
        CHECK(windowRms(hold, 0.15, 0.25) > windowRms(noHold, 0.15, 0.25) * 3.0,
              "ENV1 hold audible");
        // glide curve: mono glide pitch trajectory differs, endpoints same
        auto glideRender = [&](float curve) {
            VoiceManager vm; vm.prepare(SR, 16);
            TherumVoiceParamsExtension ext; ext.glideCurve = curve;
            vm.setExtension(ext);
            auto p = baseParams(); p.monoMode = true; p.glideMs = 300.0f;
            p.glideCurve = curve;
            vm.noteOn(48, 0.9f);
            render(vm, p, SR / 4);
            vm.noteOn(72, 0.9f);
            return render(vm, p, SR / 2);
        };
        Buf g0 = glideRender(0.0f), gPos = glideRender(1.0f), gNeg = glideRender(-1.0f);
        std::printf("glide diffs pos %.6f neg %.6f rms %.5f\n",
                    diffRms(g0, gPos), diffRms(g0, gNeg), rms(g0));
        CHECK(diffRms(g0, gPos) > 1e-4, "glide curve convex audible");
        CHECK(diffRms(g0, gNeg) > 1e-4, "glide curve concave audible");
        CHECK(diffRms(gPos, gNeg) > 1e-4, "glide curves differ");
    }

    // ---- per-voice ENV3/4 + LFO2-6 ----
    {
        // Two notes staggered: ENV3->cutoff per voice means the
        // second note's attack does not reopen the first voice.
        auto stagger = [&](bool perVoiceMatrix) {
            VoiceManager vm; vm.prepare(SR, 16);
            auto p = baseParams();
            p.cutoffHz = 300.0f;
            p.env3A = 5; p.env3D = 200; p.env3S = 0.0f; p.env3R = 100;
            if (perVoiceMatrix)
                p.matrix[0] = { 3, 1, 1.0f }; // ENV3 -> cutoff
            vm.noteOn(48, 0.9f);
            render(vm, p, SR / 2); // env3 decayed
            vm.noteOn(72, 0.9f);
            return render(vm, p, SR / 4);
        };
        Buf withM = stagger(true), withoutM = stagger(false);
        CHECK(diffRms(withM, withoutM) > 1e-4, "ENV3 matrix per-voice audible");
        // LFO2 -> pan A per voice: stereo balance oscillates.
        VoiceManager vm; vm.prepare(SR, 16);
        auto p = baseParams();
        p.lfo2to6[0].rateHz = 2.0f; p.lfo2to6[0].shape = 0;
        p.matrix[0] = { 6, 7, 1.0f }; // LFO2 -> pan A
        vm.noteOn(60, 0.9f);
        Buf lfoPan = render(vm, p, SR);
        Buf firstHalf(lfoPan.begin(), lfoPan.begin() + SR);
        Buf secondHalf(lfoPan.begin() + SR, lfoPan.end());
        double bal1 = rms(firstHalf, 0) - rms(firstHalf, 1);
        double bal2 = rms(secondHalf, 0) - rms(secondHalf, 1);
        std::printf("lfo2 pan balance halves %.4f %.4f\n", bal1, bal2);
        CHECK(bal1 * bal2 < 0.0, "LFO2 per-voice pan oscillates");
        // ENV4 + LFO3-6 sources each audible via matrix to wtPos/level
        for (int src = 4; src <= 10; ++src)
        {
            VoiceManager v2; v2.prepare(SR, 16);
            auto q = baseParams(); q.levelB = 0.6f;
            q.env4A = 5; q.env4D = 300; q.env4S = 0.2f; q.env4R = 100;
            for (int i = 0; i < 5; ++i) { q.lfo2to6[i].rateHz = 3.0f + i; }
            q.matrix[0] = { src, 6, 1.0f }; // -> level B
            v2.noteOn(60, 0.9f);
            Buf a = render(v2, q, SR / 2);
            VoiceManager v3; v3.prepare(SR, 16);
            auto q2 = q; q2.matrix[0] = { 0, 0, 0.0f };
            v3.noteOn(60, 0.9f);
            Buf b = render(v3, q2, SR / 2);
            char msg[64]; std::snprintf(msg, sizeof msg, "source %d per-voice audible", src);
            CHECK(diffRms(a, b) > 1e-5, msg);
        }
    }

    // ---- engines surface ----
    for (int engine = 0; engine < 4; ++engine)
    {
        VoiceManager vm; vm.prepare(SR, 16);
        auto p = baseParams(); p.engineA = engine; p.engineB = engine;
        p.levelB = 0.5f;
        vm.noteOn(60, 0.9f);
        Buf b = render(vm, p, SR / 2);
        char msg[64]; std::snprintf(msg, sizeof msg, "engine %d sounds", engine);
        CHECK(rms(b) > 0.0005, msg);
        std::printf("engine %d rms %.5f peak %.4f\n", engine, rms(b), peak(b));
    }

    // ---- transport: triple-atomic publish/acquire identity ----
    {
        VoiceManager a, b;
        a.prepare(SR, 16); b.prepare(SR, 16);
        auto p = baseParams();
        a.noteOn(60, 0.9f); b.noteOn(60, 0.9f);
        Buf ra, rb;
        for (int i = 0; i < SR / 2; ++i)
        {
            float l, r;
            a.publishParams(p); a.renderStereo(l, r);
            ra.push_back(l); ra.push_back(r);
            b.renderStereo(p, l, r);
            rb.push_back(l); rb.push_back(r);
        }
        CHECK(diffRms(ra, rb) == 0.0, "triple-atomic path bit-identical");
        // SPSC control ring notes
        VoiceManager c; c.prepare(SR, 16);
        c.pushControlEvent(therum::transport::ControlEvent::noteOn(65, 0.9f));
        Buf rc = render(c, p, SR / 4);
        CHECK(rms(rc) > 0.001, "SPSC note sounds");
        // visual snapshot published
        therum::transport::AudioVisualSnapshot snap;
        bool fresh = c.acquireVisualSnapshot(snap);
        CHECK(fresh && snap.activeVoices >= 1 && snap.peakL > 0.0f,
              "visual snapshot populated");
        // deca animation publish does not touch audio
        VoiceManager d, e;
        d.prepare(SR, 16); e.prepare(SR, 16);
        d.noteOn(60, 0.9f); e.noteOn(60, 0.9f);
        Buf rd, re;
        for (int i = 0; i < SR / 2; ++i)
        {
            if (i % 512 == 0)
            {
                auto& slot = d.animationSwap().writeSlot();
                slot.sequence = (std::uint64_t)i;
                slot.phaseSeconds = i / (double)SR;
                slot.editorOpen = (i % 4096) < 2048; // open/closed/stalled
                slot.width = 1100 + (i % 7) * 40;    // resized
                d.animationSwap().publish();
            }
            float l, r;
            d.renderStereo(p, l, r); rd.push_back(l); rd.push_back(r);
            e.renderStereo(p, l, r); re.push_back(l); re.push_back(r);
        }
        CHECK(diffRms(rd, re) == 0.0, "editor animation bit-identical");
    }

    // ---- extreme patches + automation stress ----
    {
        VoiceManager vm; vm.prepare(SR, 16);
        auto p = baseParams();
        for (int n = 0; n < 16; ++n) vm.noteOn(36 + n * 3, 1.0f);
        unsigned rng = 999;
        Buf out;
        for (int blk = 0; blk < 200; ++blk)
        {
            rng = rng * 1664525u + 1013904223u;
            float u = ((rng >> 8) & 0xFFFF) / 65535.0f;
            p.wtPosA = u; p.wtPosB = 1 - u;
            p.cutoffHz = 20.0f + u * 19980.0f;
            p.reso = u; p.drive = 1 - u; p.fmBA = u; p.ringBA = 1 - u;
            p.warpModeA = blk % 6; p.warpAmtA = u;
            p.warpModeB = (blk + 3) % 6; p.warpAmtB = 1 - u;
            p.unisonA = 1 + blk % 7; p.unisonB = 1 + (blk + 3) % 7;
            p.levelA = p.levelB = 1.0f; p.subLevel = 1.0f; p.noiseLevel = 1.0f;
            p.distMix = p.chorusMix = p.delayMix = p.reverbMix = u;
            p.delayFeedback = 0.95f; p.masterGainDb = 12.0f;
            p.engineA = blk % 4; p.engineB = (blk + 1) % 4;
            p.matrix[0] = { 3, 1, 1.0f };
            p.matrix[1] = { 6, 3, -1.0f };
            TherumVoiceParamsExtension ext;
            ext.noiseType = blk % 3; ext.filterMix = u;
            ext.filterPan = u * 2 - 1; ext.subOctave = -(blk % 3);
            vm.setExtension(ext);
            Buf part = render(vm, p, 512);
            out.insert(out.end(), part.begin(), part.end());
        }
        std::printf("extreme peak %.4f rms %.4f\n", peak(out), rms(out));
        CHECK(peak(out) <= 1.01f, "extreme bounded by limiter");
        // garbage params
        TherumVoiceParams g;
        g.cutoffHz = NAN; g.wtPosA = INFINITY; g.levelA = NAN;
        g.glideMs = NAN; g.matrix[0] = { 99, 99, NAN };
        VoiceManager vg; vg.prepare(SR, 16); vg.noteOn(60, 0.9f);
        Buf gb = render(vg, g, 4096);
        CHECK(peak(gb) < 1.5f, "garbage params bounded");
    }

    // ---- sample rates / block invariance ----
    {
        for (int sr : { 22050, 44100, 48000, 88200, 96000, 192000 })
        {
            VoiceManager vm; vm.prepare(sr, 16);
            auto p = baseParams();
            vm.noteOn(60, 0.9f);
            Buf b = render(vm, p, sr / 2);
            char msg[64]; std::snprintf(msg, sizeof msg, "sr %d sounds finite", sr);
            CHECK(rms(b) > 0.0005 && peak(b) < 1.5f, msg);
        }
        // block-size invariance at processor-equivalent level:
        // per-sample render is block independent by construction;
        // verify chunked vs single calls identical.
        VoiceManager a, b;
        a.prepare(SR, 16); b.prepare(SR, 16);
        auto p = baseParams(); p.delayMix = 0.3f; p.reverbMix = 0.3f;
        a.noteOn(60, 0.9f); b.noteOn(60, 0.9f);
        Buf ra = render(a, p, 8192);
        Buf rb;
        for (int chunk : { 1, 7, 64, 512, 1024, 4096, 2488 })
        {
            Buf part = render(b, p, chunk);
            rb.insert(rb.end(), part.begin(), part.end());
        }
        CHECK(ra.size() == rb.size() && diffRms(ra, rb) == 0.0,
              "block chunking bit-identical");
    }

    // ---- CPU ----
    {
        auto bench = [&](const char* name, TherumVoiceParams p, int notes) {
            VoiceManager vm; vm.prepare(SR, 16);
            for (int n = 0; n < notes; ++n) vm.noteOn(48 + n * 2, 0.9f);
            render(vm, p, 4096); // warm
            // Process CPU time (shared-VM wall time is throttled),
            // best of 3 x 2 s.
            double sec = 1e9; Buf b;
            for (int rep = 0; rep < 3; ++rep)
            {
                std::clock_t c0 = std::clock();
                b = render(vm, p, SR * 2);
                double s = (double)(std::clock() - c0) / CLOCKS_PER_SEC;
                sec = std::min(sec, s);
            }
            std::printf("CPU %-28s %.2f%% of one core (2s audio, peak %.3f)\n",
                        name, sec / 2.0 * 100.0, peak(b));
            return sec / 2.0 * 100.0;
        };
        auto p = baseParams();
        bench("1 voice default", p, 1);
        bench("16 voices default", p, 16);
        p.unisonA = 7; p.unisonB = 7; p.levelB = 0.6f;
        p.matrix[0] = { 3, 1, 1.0f }; p.matrix[1] = { 6, 7, 1.0f };
        p.matrix[2] = { 4, 4, 1.0f }; p.matrix[3] = { 8, 4, 1.0f };
        double extreme = bench("16v unison7+7 matrix", p, 16);
        p.engineA = 1; p.engineB = 2;
        bench("16v granular+spectral", p, 16);
        // Shared 1.5-vCPU VM at -O2; the Mac/Release figure is a
        // separate gate. Bound is a regression tripwire, not a claim.
        CHECK(extreme < 200.0, "extreme CPU regression bound (VM)");
    }

    std::printf("test_integration: %ld checks, %ld failures\n", checks, failures);
    return failures ? 1 : 0;
}
