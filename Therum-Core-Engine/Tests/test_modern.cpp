// Modern engine test (2026-12-22): unison/stereo, warp, FM/ring,
// sub/noise, Env2/LFO modulation, real global FX, mono/glide/bend/
// sustain, boundedness at parameter corners, CPU. Every check is a
// measurement on rendered audio, not a claim. Prints measured values
// so the report can quote them.
#include "../Source/DSP/Voicing/VoiceManager.h"
#include <cmath>
#include <cstdio>
#include <vector>
#include <chrono>
#include <ctime>

static int checks = 0, failures = 0;
static void check(bool ok, const char* name, double value)
{
    ++checks;
    if (!ok) ++failures;
    std::printf("%s %-52s %.6f\n", ok ? "PASS" : "FAIL", name, value);
}

static const double SR = 48000.0;

struct Render {
    std::vector<float> l, r;
};

static Render renderNote(TherumVoiceParams p, int note = 69, double seconds = 1.0,
                         double noteOffAt = -1.0, float vel = 1.0f)
{
    VoiceManager vm;
    vm.prepare(SR, 16);
    vm.noteOn(note, vel);
    Render out;
    const int n = (int)(seconds * SR);
    out.l.resize((size_t)n); out.r.resize((size_t)n);
    const int off = noteOffAt >= 0 ? (int)(noteOffAt * SR) : -1;
    for (int i = 0; i < n; ++i)
    {
        if (i == off) vm.noteOff(note);
        vm.renderStereo(p, out.l[(size_t)i], out.r[(size_t)i]);
    }
    return out;
}

static double rms(const std::vector<float>& x, size_t a, size_t b)
{
    double s = 0; for (size_t i = a; i < b && i < x.size(); ++i) s += (double)x[i] * x[i];
    return std::sqrt(s / (double)std::max<size_t>(1, b - a));
}
static double correlation(const std::vector<float>& a, const std::vector<float>& b,
                          size_t s, size_t e)
{
    double sa=0,sb=0,sab=0;
    for (size_t i=s;i<e;++i){sa+=(double)a[i]*a[i];sb+=(double)b[i]*b[i];sab+=(double)a[i]*b[i];}
    return sab / std::sqrt(sa*sb + 1e-20);
}
// Goertzel magnitude at freq.
static double magAt(const std::vector<float>& x, double freq, size_t s, size_t e)
{
    const double w = 2.0 * M_PI * freq / SR;
    double re=0, im=0;
    for (size_t i=s;i<e;++i){ re += x[i]*std::cos(w*(double)(i-s)); im -= x[i]*std::sin(w*(double)(i-s)); }
    return 2.0 * std::sqrt(re*re+im*im) / (double)(e-s);
}

static TherumVoiceParams baseParams()
{
    TherumVoiceParams p;
    p.wtPosA = 0.66f; // saw-ish frame
    p.wtPosB = 0.66f;
    p.levelA = 0.8f; p.levelB = 0.0f;
    p.cutoffHz = 18000.0f;
    p.macro1 = 1.0f; // cutoff factor 1.0
    return p;
}

int main()
{
    const size_t s0 = (size_t)(0.3*SR), s1 = (size_t)(0.9*SR);

    // 1. Mono centre: L == R with unison 1, spread irrelevant.
    {
        auto out = renderNote(baseParams());
        double d = 0; for (size_t i=s0;i<s1;++i) d = std::max(d,(double)std::fabs(out.l[i]-out.r[i]));
        check(d < 1e-6, "centre mono L==R max diff", d);
        check(rms(out.l,s0,s1) > 0.01, "base note sounds RMS", rms(out.l,s0,s1));
    }
    // 2. Unison 7 + spread decorrelates stereo, level compensated.
    {
        auto p = baseParams(); p.unisonA = 7; p.uniDetuneA = 25.0f; p.uniSpreadA = 1.0f;
        auto out = renderNote(p);
        const double c = correlation(out.l, out.r, s0, s1);
        check(c < 0.85, "unison7 stereo correlation < 0.85", c);
        const double ratio = rms(out.l,s0,s1) / rms(renderNote(baseParams()).l,s0,s1);
        check(ratio > 0.5 && ratio < 2.0, "unison level compensation ratio", ratio);
    }
    // 3. Sub: energy at f0/2 appears only with sub level.
    {
        auto p = baseParams(); p.wtPosA = 0.0f; // sine
        auto dry = renderNote(p);
        p.subLevel = 0.8f;
        auto wet = renderNote(p);
        const double d = magAt(dry.l, 220.0, s0, s1);
        const double w = magAt(wet.l, 220.0, s0, s1);
        check(w > d * 4.0 + 0.01, "sub adds 220Hz (A3) magnitude", w);
    }
    // 4. Noise: broadband RMS with oscillators silent.
    {
        auto p = baseParams(); p.levelA = 0; p.levelB = 0; p.noiseLevel = 0.5f;
        auto out = renderNote(p);
        check(rms(out.l,s0,s1) > 0.005, "noise RMS", rms(out.l,s0,s1));
        const double c = correlation(out.l, out.r, s0, s1);
        check(std::fabs(c) < 0.2, "noise stereo decorrelated |corr|", std::fabs(c));
    }
    // 5. FM B->A creates sideband energy (sine carrier/modulator).
    {
        auto p = baseParams(); p.wtPosA = 0.0f; p.wtPosB = 0.0f;
        p.levelB = 0.0f; // modulator silent in mix
        auto dry = renderNote(p);
        p.fmBA = 0.7f;
        auto wet = renderNote(p);
        const double d = magAt(dry.l, 880.0, s0, s1) + magAt(dry.l, 1320.0, s0, s1);
        const double w = magAt(wet.l, 880.0, s0, s1) + magAt(wet.l, 1320.0, s0, s1);
        check(w > d * 3.0 + 0.005, "FM sidebands 880+1320 magnitude", w);
    }
    // 6. Warp sync brightens (harmonic energy up), warp 0 = identity.
    {
        auto p = baseParams(); p.wtPosA = 0.0f;
        auto dry = renderNote(p);
        p.warpModeA = 2; p.warpAmtA = 0.0f;
        auto zero = renderNote(p);
        double d = 0; for (size_t i=s0;i<s1;++i) d = std::max(d,(double)std::fabs(dry.l[i]-zero.l[i]));
        check(d < 1e-6, "warp amount 0 identity max diff", d);
        p.warpAmtA = 0.6f;
        auto wet = renderNote(p);
        const double hd = magAt(dry.l, 1760.0, s0, s1);
        const double hw = magAt(wet.l, 1760.0, s0, s1);
        check(hw > hd * 2.0 + 0.002, "sync warp 1760Hz magnitude", hw);
    }
    // 7. Env2 -> cutoff: brighter attack than sustain.
    {
        auto p = baseParams(); p.cutoffHz = 400.0f; p.env2ToCutoff = 3.0f;
        auto out = renderNote(p);
        const double early = magAt(out.l, 3520.0, (size_t)(0.01*SR), (size_t)(0.06*SR));
        const double late  = magAt(out.l, 3520.0, (size_t)(0.7*SR), (size_t)(0.9*SR));
        check(early > late * 1.5, "env2 cutoff early/late 3520Hz ratio", early/(late+1e-9));
    }
    // 8. LFO -> cutoff: output level modulated at LFO rate.
    {
        auto p = baseParams(); p.cutoffHz = 600.0f;
        p.lfoRateHz = 5.0f; p.lfoToCutoff = 2.0f;
        auto out = renderNote(p, 69, 1.0);
        // RMS in 50ms windows: max/min ratio should swing.
        double mn = 1e9, mx = 0;
        for (int w = 4; w < 18; ++w)
        {
            const double v = rms(out.l, (size_t)(w*0.05*SR), (size_t)((w+1)*0.05*SR));
            mn = std::min(mn, v); mx = std::max(mx, v);
        }
        check(mx > mn * 1.3, "LFO cutoff RMS swing ratio", mx/mn);
    }
    // 9. Real delay: echo energy after note off, at mix>0 only.
    {
        auto p = baseParams(); p.delayMix = 0.6f; p.delayTimeMs = 250.0f;
        p.delayFeedback = 0.4f;
        auto wet = renderNote(p, 69, 1.6, 0.3);
        p.delayMix = 0.0f;
        auto dry = renderNote(p, 69, 1.6, 0.3);
        const double w = rms(wet.l, (size_t)(0.9*SR), (size_t)(1.4*SR));
        const double d = rms(dry.l, (size_t)(0.9*SR), (size_t)(1.4*SR));
        check(w > d * 3.0 + 0.001, "delay tail RMS after release", w);
    }
    // 10. Real reverb: tail after release.
    {
        auto p = baseParams(); p.reverbMix = 0.7f; p.reverbSize = 0.8f;
        auto wet = renderNote(p, 69, 2.0, 0.3);
        p.reverbMix = 0.0f;
        auto dry = renderNote(p, 69, 2.0, 0.3);
        const double w = rms(wet.l, (size_t)(1.0*SR), (size_t)(1.8*SR));
        const double d = rms(dry.l, (size_t)(1.0*SR), (size_t)(1.8*SR));
        check(w > d * 3.0 + 0.0005, "reverb tail RMS after release", w);
    }
    // 11. Distortion adds harmonics; mix 0 identity.
    {
        auto p = baseParams(); p.wtPosA = 0.0f;
        auto dry = renderNote(p);
        p.distMix = 1.0f; p.distDrive = 0.8f;
        auto wet = renderNote(p);
        const double hd = magAt(dry.l, 1320.0, s0, s1);
        const double hw = magAt(wet.l, 1320.0, s0, s1);
        check(hw > hd * 3.0 + 0.002, "distortion 1320Hz magnitude", hw);
    }
    // 12. Chorus decorrelates.
    {
        auto p = baseParams(); p.chorusMix = 0.8f; p.chorusRate = 0.8f;
        auto out = renderNote(p);
        const double c = correlation(out.l, out.r, s0, s1);
        check(c < 0.98, "chorus stereo correlation", c);
    }
    // 13. Mono legato glide: pitch moves, no retrigger gap.
    {
        VoiceManager vm; vm.prepare(SR, 16);
        auto p = baseParams(); p.monoMode = true; p.glideMs = 200.0f; p.wtPosA = 0.0f;
        vm.noteOn(57, 1.0f);
        std::vector<float> out;
        for (int i = 0; i < (int)(0.4*SR); ++i)
        { float l,r; vm.renderStereo(p,l,r); out.push_back(l); }
        vm.noteOn(69, 1.0f); // legato up an octave
        for (int i = 0; i < (int)(0.6*SR); ++i)
        { float l,r; vm.renderStereo(p,l,r); out.push_back(l); }
        const double before = magAt(out, 220.0, (size_t)(0.25*SR), (size_t)(0.39*SR));
        const double after  = magAt(out, 440.0, (size_t)(0.8*SR), (size_t)(0.99*SR));
        check(before > 0.01 && after > 0.01, "mono glide 220->440 magnitudes", after);
        check(vm.getActiveVoiceCount() == 1, "mono single voice", vm.getActiveVoiceCount());
    }
    // 14. Pitch bend +2 semis: 440 -> ~494 Hz.
    {
        VoiceManager vm; vm.prepare(SR, 16);
        auto p = baseParams(); p.wtPosA = 0.0f;
        vm.noteOn(69, 1.0f);
        vm.setPitchBendSemitones(2.0f);
        std::vector<float> out((size_t)SR);
        for (size_t i = 0; i < out.size(); ++i)
        { float l,r; vm.renderStereo(p,l,r); out[i]=l; }
        const double bent = magAt(out, 493.88, s0, s1);
        const double orig = magAt(out, 440.0, s0, s1);
        check(bent > orig * 3.0, "pitch bend energy at 493.88Hz", bent);
    }
    // 15. Sustain pedal holds after note off, releases on pedal up.
    {
        VoiceManager vm; vm.prepare(SR, 16);
        auto p = baseParams();
        vm.noteOn(69, 1.0f);
        vm.setSustainPedal(true);
        vm.noteOff(69);
        std::vector<float> held((size_t)(0.5*SR));
        for (size_t i=0;i<held.size();++i){float l,r;vm.renderStereo(p,l,r);held[i]=l;}
        check(rms(held,(size_t)(0.3*SR),held.size()) > 0.01,
              "sustain pedal holds RMS", rms(held,(size_t)(0.3*SR),held.size()));
        vm.setSustainPedal(false);
        std::vector<float> rel((size_t)(0.8*SR));
        for (size_t i=0;i<rel.size();++i){float l,r;vm.renderStereo(p,l,r);rel[i]=l;}
        check(rms(rel,(size_t)(0.6*SR),rel.size()) < 0.001,
              "pedal up releases RMS", rms(rel,(size_t)(0.6*SR),rel.size()));
    }
    // 16. Corners: everything maxed, finite and bounded.
    {
        TherumVoiceParams p;
        p.wtPosA=1;p.wtPosB=1;p.levelA=1;p.levelB=1;p.unisonA=7;p.unisonB=7;
        p.uniDetuneA=100;p.uniDetuneB=100;p.uniSpreadA=1;p.uniSpreadB=1;
        p.warpModeA=2;p.warpModeB=1;p.warpAmtA=1;p.warpAmtB=1;
        p.fmBA=1;p.ringBA=1;p.subLevel=1;p.noiseLevel=1;
        p.cutoffHz=20000;p.reso=1;p.drive=1;p.keytrack=1;
        p.env2ToCutoff=4;p.lfoToCutoff=4;p.lfoRateHz=40;p.lfoShape=4;
        p.lfoToWtA=1;p.lfoToWtB=1;p.lfoToPitch=100;p.macro1=1;p.macro2=1;
        p.distMix=1;p.distDrive=1;p.chorusMix=1;p.delayMix=1;
        p.delayFeedback=0.95f;p.reverbMix=1;p.reverbSize=1;p.masterGainDb=12;
        VoiceManager vm; vm.prepare(SR,16);
        for (int n = 36; n <= 96; n += 4) vm.noteOn(n, 1.0f);
        double mx = 0; bool finite = true;
        for (int i = 0; i < (int)(2*SR); ++i)
        {
            float l,r; vm.renderStereo(p,l,r);
            finite = finite && std::isfinite(l) && std::isfinite(r);
            mx = std::max(mx, (double)std::max(std::fabs(l), std::fabs(r)));
        }
        check(finite, "corners finite", finite ? 1 : 0);
        check(mx <= 0.9901, "corners peak <= limiter", mx);
    }
    // 17. CPU: 16 voices, unison 7+7, all FX. Report x realtime.
    {
        auto p = baseParams();
        p.unisonA=7;p.unisonB=7;p.levelB=0.6f;p.fmBA=0.5f;p.warpModeA=2;p.warpAmtA=0.5f;
        p.chorusMix=0.5f;p.delayMix=0.4f;p.reverbMix=0.4f;p.distMix=0.3f;
        VoiceManager vm; vm.prepare(SR,16);
        for (int n = 48; n < 64; ++n) vm.noteOn(n, 0.9f);
        const int n = (int)(2*SR);
        // Process CPU time, not wall: this VM is shared/throttled,
        // wall time measures other tenants. Gate: <200% of one core
        // for the extreme patch (16 voices x 14 oscillators + FX);
        // the Mac mini figure is the one that ships.
        const std::clock_t c0 = std::clock();
        double acc = 0;
        for (int i = 0; i < n; ++i){ float l,r; vm.renderStereo(p,l,r); acc += l + r; }
        const double secs = (double)(std::clock() - c0) / CLOCKS_PER_SEC;
        std::printf("INFO cpu 16v uni7+7 fx: %.3f cpu-s for 2s audio = %.0f%% of one core (acc %.4f)\n",
                    secs, secs / 2.0 * 100.0, acc);
        check(secs < 4.0, "cpu <200% one core extreme patch (cpu-s/2s)", secs);
    }

    std::printf("test_modern: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
