// Release-gate test (2026-12-23): the checks a free release must pass
// that the feature tests did not cover — exact silence, garbage /
// non-finite parameter survival and recovery, state-blob recall,
// block-size invariance, sample-rate range, zero-latency onset,
// wavetable frame count/import, every filter type at its corners,
// and typical-patch CPU. Known gaps are printed as INFO, never
// silently passed: granular/spectral oscillators are silent
// placeholders, sample oscillator is orphaned, quality Ultra ==
// Standard at the DSP level, MPE/preset library do not exist.
#include "../Source/DSP/Voicing/VoiceManager.h"
#include "../Source/DSP/Oscillators/GranularOscillator.h"
#include "../Source/DSP/Oscillators/SpectralOscillator.h"
#include "../Source/DSP/Oscillators/SampleOscillator.h"
#include "../Source/DSP/Utils/WavImport.h"
#include "../Source/DSP/Filters/VoiceFilter.h"
#include "../Source/DSP/Filters/FilterTypeChoice.h"
#include "../Source/DSP/Oscillators/SampleOscillator.h"
#include "../Source/Core/ParameterIDs.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <set>
#include <string>
#include <vector>
#include <ctime>

static int checks = 0, failures = 0;
static void check(bool ok, const char* name, double value)
{
    ++checks;
    if (!ok) ++failures;
    std::printf("%s %-56s %.6f\n", ok ? "PASS" : "FAIL", name, value);
}
static const double SR = 48000.0;
static const float NaNf = std::numeric_limits<float>::quiet_NaN();
static const float Inf = std::numeric_limits<float>::infinity();

struct Stats { double peak = 0, rms = 0; bool finite = true; };
static Stats render(VoiceManager& vm, const TherumVoiceParams& p, int n,
                    std::vector<float>* keepL = nullptr)
{
    Stats s; double sq = 0;
    for (int i = 0; i < n; ++i)
    {
        float l, r; vm.renderStereo(p, l, r);
        s.finite = s.finite && std::isfinite(l) && std::isfinite(r);
        s.peak = std::max(s.peak, (double)std::max(std::fabs(l), std::fabs(r)));
        sq += (double)l * l;
        if (keepL) keepL->push_back(l);
    }
    s.rms = std::sqrt(sq / std::max(1, n));
    return s;
}
static TherumVoiceParams base()
{
    TherumVoiceParams p;
    p.wtPosA = 0.66f; p.wtPosB = 0.33f; p.levelA = 0.8f; p.levelB = 0.5f;
    p.cutoffHz = 12000.0f; p.macro1 = 1.0f;
    return p;
}
static void poison(TherumVoiceParams& p, float v)
{
    float* f = reinterpret_cast<float*>(&p);
    // Only the leading float run is contiguous-safe to stomp via the
    // named fields below; do it field by field instead.
    (void)f;
    p.wtPosA=p.wtPosB=p.levelA=p.levelB=p.fineA=p.fineB=p.panA=p.panB=v;
    p.uniDetuneA=p.uniDetuneB=p.uniSpreadA=p.uniSpreadB=v;
    p.warpAmtA=p.warpAmtB=p.fmBA=p.ringBA=p.subLevel=p.noiseLevel=v;
    p.cutoffHz=p.reso=p.drive=p.keytrack=p.env2ToCutoff=p.lfoToCutoff=v;
    p.velToCutoff=p.lfoRateHz=p.lfoToWtA=p.lfoToWtB=p.lfoToPitch=v;
    p.env2ToWtA=p.macro1=p.macro2=p.pitchBendSemis=p.glideMs=v;
    p.distMix=p.distDrive=p.chorusMix=p.chorusRate=v;
    p.delayMix=p.delayTimeMs=p.delayFeedback=p.reverbMix=p.reverbSize=v;
    p.masterGainDb=v;
}

int main()
{
    // 1. Exact silence: fresh instance, default (wet) FX mixes, no note.
    {
        VoiceManager vm; vm.prepare(SR, 16);
        TherumVoiceParams p; // processor defaults: delay/reverb/dist wet
        p.delayMix = 0.10f; p.reverbMix = 0.15f; p.distMix = 0.10f;
        auto s = render(vm, p, (int)SR);
        check(s.peak == 0.0, "silence: no-note peak exactly 0", s.peak);
        check(vm.getTailLengthSeconds() > 0.5f,
              "tail reported before first render (s)", vm.getTailLengthSeconds());
    }
    // 2. Tail decays to exact silence (delay fb .95 + reverb size 1).
    {
        VoiceManager vm; vm.prepare(SR, 16);
        auto p = base();
        p.delayMix = 1; p.delayFeedback = 0.95f; p.delayTimeMs = 100;
        p.reverbMix = 1; p.reverbSize = 1; p.chorusMix = 1;
        vm.noteOn(69, 1.0f); render(vm, p, (int)(0.5 * SR));
        vm.noteOff(69); render(vm, p, (int)(24 * SR));
        auto s = render(vm, p, (int)SR);
        check(s.peak == 0.0, "silence: FX tail exact 0 after 24.5s", s.peak);
    }
    // 3. Garbage parameters: NaN / +inf / -inf everywhere, then recovery.
    for (float v : {NaNf, Inf, -Inf})
    {
        VoiceManager vm; vm.prepare(SR, 16);
        vm.setADSR(v, v, v, v); vm.setEnv2ADSR(v, v, v, v);
        vm.setPitchBendSemitones(v);
        vm.noteOn(69, v);
        auto p = base(); poison(p, v);
        p.unisonA = 999; p.unisonB = -5; p.warpModeA = 99; p.lfoShape = -3;
        p.octaveA = 99; p.octaveB = -99;
        auto s = render(vm, p, (int)SR);
        check(s.finite && s.peak <= 0.9901, "garbage params finite+bounded peak", s.peak);
        vm.allNotesOff(); vm.setPitchBendSemitones(0);
        vm.setADSR(10, 120, 0.75f, 220);
        render(vm, base(), (int)(0.5 * SR));
        vm.noteOn(69, 1.0f);
        auto s2 = render(vm, base(), (int)SR);
        check(s2.finite && s2.rms > 0.01, "recovery after garbage RMS", s2.rms);
    }
    // 4. Garbage notes / velocity / bend extremes.
    {
        VoiceManager vm; vm.prepare(SR, 16);
        vm.noteOn(-1000, 5.0f); vm.noteOn(10000, NaNf); vm.noteOn(127, 1.0f);
        vm.setPitchBendSemitones(1e9f);
        auto p = base(); p.octaveA = 2; p.octaveB = 2;
        auto s = render(vm, p, (int)SR);
        check(s.finite && s.peak <= 0.9901, "garbage notes/bend finite peak", s.peak);
        vm.noteOff(-1000); vm.noteOff(10000); vm.allNotesOff();
        check(vm.getActiveVoiceCount() >= 0, "voice count sane", vm.getActiveVoiceCount());
    }
    // 5. State-blob recall: params round-trip bit-identical render;
    //    random garbage blob renders finite/bounded after clampAll.
    {
        auto p = base(); p.unisonA = 5; p.warpModeA = 2; p.warpAmtA = 0.4f;
        p.fmBA = 0.3f; p.delayMix = 0.3f; p.reverbMix = 0.3f;
        std::vector<unsigned char> blob(sizeof(p));
        std::memcpy(blob.data(), &p, sizeof(p));
        TherumVoiceParams q; std::memcpy(&q, blob.data(), sizeof(q));
        VoiceManager a, b; a.prepare(SR, 16); b.prepare(SR, 16);
        a.noteOn(60, 0.9f); b.noteOn(60, 0.9f);
        std::vector<float> la, lb;
        render(a, p, (int)SR, &la); render(b, q, (int)SR, &lb);
        double d = 0; for (size_t i = 0; i < la.size(); ++i)
            d = std::max(d, (double)std::fabs(la[i] - lb[i]));
        check(d == 0.0, "state recall render bit-identical max diff", d);
        unsigned rng = 12345;
        for (auto& byte : blob) { rng = rng * 1664525u + 1013904223u; byte = (unsigned char)(rng >> 24); }
        TherumVoiceParams g; std::memcpy(&g, blob.data(), sizeof(g));
        VoiceManager c; c.prepare(SR, 16); c.noteOn(69, 1.0f);
        auto s = render(c, g, (int)SR);
        check(s.finite && s.peak <= 0.9901, "garbage state blob finite peak", s.peak);
    }
    // 6. Parameter IDs: unique, non-empty (63 params).
    {
        const char* ids[] = {
            TherumParams::masterGain, TherumParams::qualityMode,
            TherumParams::oscA_wtPos, TherumParams::oscA_level, TherumParams::oscA_detune,
            TherumParams::oscA_morphMode, TherumParams::oscA_morphPhase,
            TherumParams::oscB_wtPos, TherumParams::oscB_level, TherumParams::oscB_detune,
            TherumParams::oscB_morphMode, TherumParams::oscB_morphPhase,
            TherumParams::sub_level, TherumParams::noise_level,
            TherumParams::filter1_cutoff, TherumParams::filter1_reso,
            TherumParams::filter1_drive, TherumParams::filter1_type,
            TherumParams::env1_attack, TherumParams::env1_decay,
            TherumParams::env1_sustain, TherumParams::env1_release,
            TherumParams::macro1, TherumParams::macro2,
            TherumParams::fx_reverbMix, TherumParams::fx_delayMix, TherumParams::fx_distMix,
            TherumParams::oscA_octave, TherumParams::oscB_octave,
            TherumParams::oscA_pan, TherumParams::oscB_pan,
            TherumParams::oscA_unison, TherumParams::oscB_unison,
            TherumParams::oscA_uniSpread, TherumParams::oscB_uniSpread,
            TherumParams::oscA_warpMode, TherumParams::oscB_warpMode,
            TherumParams::oscA_warpAmt, TherumParams::oscB_warpAmt,
            TherumParams::fmBA, TherumParams::ringBA, TherumParams::filter1_keytrack,
            TherumParams::env2_attack, TherumParams::env2_decay,
            TherumParams::env2_sustain, TherumParams::env2_release,
            TherumParams::env2_toCutoff, TherumParams::env2_toWtA,
            TherumParams::lfo_rate, TherumParams::lfo_shape, TherumParams::lfo_toCutoff,
            TherumParams::lfo_toWtA, TherumParams::lfo_toWtB, TherumParams::lfo_toPitch,
            TherumParams::vel_toCutoff, TherumParams::voice_mode, TherumParams::glide_ms,
            TherumParams::fx_distDrive, TherumParams::fx_chorusMix, TherumParams::fx_chorusRate,
            TherumParams::fx_delayTime, TherumParams::fx_delayFeedback, TherumParams::fx_reverbSize };
        std::set<std::string> seen;
        bool ok = true;
        for (auto* id : ids) ok = ok && id[0] && seen.insert(id).second;
        check(ok && seen.size() == 63, "parameter IDs unique count", (double)seen.size());
    }
    // 7. Block-size invariance: same absolute-sample events/param step,
    //    chunked 1 / 64 / 512 / 4096, spectral morph + moving WT pos.
    {
        auto run = [](int chunk) {
            VoiceManager vm; vm.prepare(SR, 16);
            // Offline-bounce determinism: morph serviced on a fixed
            // sample grid, so block chunking cannot change audio.
            vm.setDeterministicMorph(true);
            vm.setMorphA(WavetableOscillator::MorphMode::Spectral,
                         WavetableOscillator::MorphPhase::ZeroAll);
            auto p = base(); p.unisonA = 3; p.delayMix = 0.2f; p.reverbMix = 0.2f;
            std::vector<float> out;
            const int total = (int)SR;
            for (int start = 0; start < total; start += chunk)
                for (int i = start; i < std::min(total, start + chunk); ++i)
                {
                    if (i == 1000) vm.noteOn(64, 0.9f);
                    if (i == 20000) { p.cutoffHz = 800.0f; p.wtPosA = 0.1f; }
                    if (i == 30000) vm.noteOff(64);
                    float l, r; vm.renderStereo(p, l, r); out.push_back(l);
                }
            return out;
        };
        auto ref = run(1);
        double worst = 0;
        for (int chunk : {64, 512, 4096})
        {
            auto o = run(chunk);
            for (size_t i = 0; i < ref.size(); ++i)
                worst = std::max(worst, (double)std::fabs(ref[i] - o[i]));
        }
        check(worst == 0.0, "block invariance max diff (1/64/512/4096)", worst);
    }
    // 8. Sample rates across the host range: finite, bounded, sounds.
    for (double sr : {8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0})
    {
        VoiceManager vm; vm.prepare(sr, 16); vm.noteOn(69, 1.0f);
        auto s = render(vm, base(), (int)(sr * 0.5));
        check(s.finite && s.peak <= 0.9901 && s.rms > 0.005,
              "sample-rate render RMS", s.rms);
        std::printf("INFO sr %.0f peak %.4f rms %.4f\n", sr, s.peak, s.rms);
    }
    // 9. Zero-latency onset: energy within the first samples of note-on.
    {
        VoiceManager vm; vm.prepare(SR, 16);
        auto p = base(); p.wtPosA = 1.0f; p.levelB = 0;
        vm.noteOn(69, 1.0f);
        int first = -1;
        for (int i = 0; i < 64; ++i)
        {
            float l, r; vm.renderStereo(p, l, r);
            if (first < 0 && std::fabs(l) > 1e-5f) first = i;
        }
        check(first >= 0 && first <= 2, "onset first audible sample index", first);
    }
    // 10. Wavetable: default bank is 4 frames; Serum-size import works;
    //     NaN float WAV cannot poison the bank.
    {
        WavetableBank bank; bank.buildDefaultBank();
        check(bank.getFrameCount() == 4, "default bank frame count", bank.getFrameCount());
        std::printf("INFO default bank: 4 frames (sine/tri/saw/square), "
                    "no table library / selection state\n");
        // Synthetic 256-frame x 2048 float WAV (Serum table shape).
        std::vector<unsigned char> wav;
        auto put32 = [&](unsigned v){ for (int i=0;i<4;++i) wav.push_back((unsigned char)(v>>(8*i))); };
        auto put16 = [&](unsigned v){ for (int i=0;i<2;++i) wav.push_back((unsigned char)(v>>(8*i))); };
        auto tag = [&](const char* t){ for (int i=0;i<4;++i) wav.push_back((unsigned char)t[i]); };
        const int frames = 256, len = 2048;
        tag("RIFF"); put32(36 + frames*len*4); tag("WAVE");
        tag("fmt "); put32(16); put16(3); put16(1); put32(44100);
        put32(44100*4); put16(4); put16(32);
        tag("data"); put32(frames*len*4);
        for (int f = 0; f < frames; ++f)
            for (int i = 0; i < len; ++i)
            {
                float v = (f == 0 && i == 0) ? NaNf
                    : std::sin(6.2831853f * i / len) * (0.5f + 0.5f * f / frames);
                unsigned u; std::memcpy(&u, &v, 4); put32(u);
            }
        WavetableBank imported;
        auto res = importWav(imported, wav.data(), wav.size());
        check(res.ok && res.framesAdded == 256, "Serum-size import frames", res.framesAdded);
        const bool mipsOk = imported.buildMipmaps();
        check(mipsOk, "imported bank mip level count", imported.getMipLevelCount());
        WavetableOscillator osc; osc.prepare(SR); osc.setBank(&imported);
        osc.setFrequency(997.0f); osc.setPosition(0.5f);
        double peak = 0; bool fin = true;
        for (int i = 0; i < (int)SR; ++i)
        { float y = osc.process(); fin = fin && std::isfinite(y);
          peak = std::max(peak, (double)std::fabs(y)); }
        check(fin && peak > 0.1 && peak < 2.0, "imported table sounds peak", peak);
        osc.setFrequency(1e9f);
        fin = true; for (int i = 0; i < 4096; ++i) fin = fin && std::isfinite(osc.process());
        check(fin, "osc freq 1e9 clamped finite", osc.getFrequency());
        osc.setFrequency(NaNf); osc.setPosition(NaNf);
        fin = true; for (int i = 0; i < 4096; ++i) fin = fin && std::isfinite(osc.process());
        check(fin, "osc NaN freq/pos finite", osc.getFrequency());
    }
    // 11. Every filter type at corners + SVF reso survives type switch.
    for (int t = 0; t < 7; ++t)
    {
        VoiceManager vm; vm.prepare(SR, 16);
        vm.setFilterType(TherumFilterChoice::typeFromIndex(t));
        vm.noteOn(45, 1.0f); vm.noteOn(69, 1.0f); vm.noteOn(96, 1.0f);
        auto p = base(); p.reso = 1; p.drive = 1; p.cutoffHz = 20000;
        auto s = render(vm, p, (int)SR);
        check(s.finite && s.peak <= 0.9901, "filter type corner peak", s.peak);
        std::printf("INFO filter %s peak %.4f rms %.4f\n",
                    TherumFilterChoice::labels[(size_t)t], s.peak, s.rms);
    }
    {
        auto rmsFor = [](bool switched) {
            VoiceFilter f; f.prepare(SR);
            f.setCutoff(1000); f.setResonance(1.0f);
            if (switched) { for (int i=0;i<1000;++i) f.process(0.0f);
                            f.setType(TherumFilterType::HighPass);
                            f.setType(TherumFilterType::LowPass); }
            double sq = 0; const int n = (int)SR;
            for (int i = 0; i < n; ++i)
            { float y = f.process((float)std::sin(6.2831853 * 1000 * i / SR));
              if (i > n/2) sq += (double)y*y; }
            return std::sqrt(sq / (n/2));
        };
        const double direct = rmsFor(false), switched = rmsFor(true);
        check(std::fabs(direct - switched) < 0.05 * direct,
              "SVF reso Q survives type switch RMS", switched);
    }
    // 12. Quality modes: Eco differs; Standard vs Ultra identical (gap).
    {
        auto runQ = [](int q) {
            VoiceManager vm; vm.prepare(SR, 16); vm.setQuality(q);
            vm.noteOn(69, 1.0f); std::vector<float> o;
            render(vm, base(), (int)(0.5*SR), &o); return o;
        };
        auto eco = runQ(0), std_ = runQ(1), ultra = runQ(2);
        double dEco = 0, dUltra = 0;
        for (size_t i = 0; i < eco.size(); ++i)
        { dEco = std::max(dEco, (double)std::fabs(eco[i]-std_[i]));
          dUltra = std::max(dUltra, (double)std::fabs(ultra[i]-std_[i])); }
        check(dEco > 0.0, "Eco (linear) differs from Standard max diff", dEco);
        std::printf("INFO quality Standard vs Ultra max diff %.6f "
                    "(identical: Ultra label currently buys nothing)\n", dUltra);
    }
    // 13. Granular / spectral / sample engines sound and are bounded.
    {
        GranularOscillator g; SpectralOscillator sp;
        g.prepare(SR); g.setFrequency(440.0f); g.reset();
        sp.prepare(SR); sp.setFrequency(440.0f); sp.reset();
        double gPeak = 0, spPeak = 0, gSq = 0, spSq = 0;
        for (int i = 0; i < (int)SR; ++i)
        {
            const float gv = g.process(), sv = sp.process();
            gPeak = std::max(gPeak, (double)std::fabs(gv));
            spPeak = std::max(spPeak, (double)std::fabs(sv));
            gSq += (double)gv * gv; spSq += (double)sv * sv;
        }
        check(gPeak > 0.1 && gPeak <= 1.0 && std::sqrt(gSq / SR) > 0.02,
              "granular sounds, bounded, peak", gPeak);
        check(spPeak > 0.1 && spPeak <= 1.0 && std::sqrt(spSq / SR) > 0.02,
              "spectral sounds, bounded, peak", spPeak);
        SampleOscillator so;
        check(so.process() == 0.0f, "sample osc no-data silence", 0);
        std::vector<float> data(2048);
        for (int i = 0; i < 2048; ++i) data[(size_t)i] = std::sin(6.2831853f*i/2048);
        so.setSampleData(&data); so.setPlaybackRate(1.0f);
        double peak = 0; for (int i = 0; i < 4096; ++i)
            peak = std::max(peak, (double)std::fabs(so.process()));
        check(peak > 0.9, "sample osc with data sounds, peak", peak);
        std::printf("INFO granular/spectral/sample wired into voice "
                    "(engineA/B); no MPE, no preset library, "
                    "no mod matrix routes\n");
    }
    // 14. Typical-patch CPU: 8 voices, unison 3+3, FX on.
    {
        auto p = base(); p.unisonA = 3; p.unisonB = 3; p.fmBA = 0.2f;
        p.chorusMix = 0.3f; p.delayMix = 0.25f; p.reverbMix = 0.3f;
        VoiceManager vm; vm.prepare(SR, 16);
        for (int n = 48; n < 56; ++n) vm.noteOn(n, 0.9f);
        const std::clock_t c0 = std::clock();
        auto s = render(vm, p, (int)(2*SR));
        const double secs = (double)(std::clock() - c0) / CLOCKS_PER_SEC;
        std::printf("INFO cpu typical 8v uni3+3 fx: %.3f cpu-s / 2s = %.0f%% "
                    "of one core (VM; Mac mini figure ships)\n", secs, secs/2*100);
        check(s.finite && secs < 3.0, "typical CPU <150% one core (cpu-s/2s)", secs);
    }
    std::printf("test_release: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
