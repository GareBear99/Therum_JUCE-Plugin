// Comb + Formant filter engines for the voice filter slot.
// Serum-class types Therum's enum promised but never implemented
// (2026-12-17 foundation work, Gary: build Therum from foundation
// comparing aspects to Serum).
//
// Comb: feedback comb, delay = sr/cutoff samples (fractional,
// linear interp), feedback = resonance*0.92, one-pole damping in
// the loop so highs decay faster (string-like). Cutoff 20..8000 Hz.
// Fixed 4096-sample ring (covers 20 Hz at 48k=2400, 96k=4800 ->
// clamped delay), no allocation after construction.
//
// Formant: three parallel two-pole resonators at vowel formant
// frequencies; cutoff (log 100..4000 Hz) morphs A->E->I->O->U.
// Resonance sets resonator Q (4..24). Gains normalized.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

class CombFilter
{
public:
    void prepare(double sampleRate) { sr = (sampleRate > 0 && sampleRate < 1.0e7) ? sampleRate : 44100.0; reset(); }
    void reset() { buf.fill(0.0f); write = 0; dampState = 0.0f; }
    void setCutoff(float hz) { if (std::isfinite(hz)) cutoff = std::clamp(hz, 20.0f, 8000.0f); }
    void setResonance(float r) { if (std::isfinite(r)) reso = std::clamp(r, 0.0f, 1.0f); }
    float getCutoff() const { return cutoff; }

    float process(float x)
    {
        if (!std::isfinite(x)) x = 0.0f;
        const float delay = std::clamp((float)(sr / cutoff), 2.0f, (float)kSize - 2.0f);
        const float readPos = (float)write - delay;
        const int i0 = ((int)std::floor(readPos)) & (kSize - 1);
        const int i1 = (i0 + 1) & (kSize - 1);
        const float frac = readPos - std::floor(readPos);
        const float delayed = buf[i0] + frac * (buf[i1] - buf[i0]);
        // Damping: brighter at low resonance settings is wrong way;
        // keep fixed gentle damping, feedback carries resonance.
        dampState += 0.35f * (delayed - dampState);
        const float fb = reso * 0.92f;
        const float y = x + fb * dampState;
        buf[write] = std::isfinite(y) ? y : 0.0f;
        write = (write + 1) & (kSize - 1);
        return y * (1.0f - 0.75f * fb); // tame peak gain
    }
private:
    static constexpr int kSize = 8192;
    std::array<float, kSize> buf{};
    int write = 0;
    double sr = 44100.0;
    float cutoff = 1000.0f, reso = 0.5f, dampState = 0.0f;
};

class FormantFilter
{
public:
    void prepare(double sampleRate) { sr = (sampleRate > 0 && sampleRate < 1.0e7) ? sampleRate : 44100.0; update(); reset(); }
    void reset() { for (auto& r : res) r = {}; }
    void setCutoff(float hz) { if (std::isfinite(hz)) { cutoff = std::clamp(hz, 100.0f, 4000.0f); update(); } }
    void setResonance(float r) { if (std::isfinite(r)) { reso = std::clamp(r, 0.0f, 1.0f); update(); } }
    float getCutoff() const { return cutoff; }

    float process(float x)
    {
        if (!std::isfinite(x)) x = 0.0f;
        float y = 0.0f;
        for (auto& r : res)
        {
            // Two-pole resonator (Klatt): y = x + 2Rcos(w) y1 - R^2 y2
            const float out = r.gain * x + r.c1 * r.y1 - r.c2 * r.y2;
            r.y2 = r.y1; r.y1 = std::isfinite(out) ? out : 0.0f;
            y += out;
        }
        return y;
    }
private:
    struct Resonator { float gain=0,c1=0,c2=0,y1=0,y2=0; };
    // Vowel formants F1,F2,F3 (Hz): A E I O U
    static constexpr float kVowels[5][3] = {
        {730,1090,2440},{530,1840,2480},{270,2290,3010},{570,840,2410},{300,870,2240}};
    static constexpr float kGains[3] = {1.0f, 0.55f, 0.28f};

    void update()
    {
        const float t = std::clamp((std::log(cutoff/100.0f)/std::log(40.0f)), 0.0f, 1.0f) * 4.0f;
        const int v = std::min(3, (int)t); const float f = t - v;
        const float q = 4.0f + reso * 20.0f;
        for (int i = 0; i < 3; ++i)
        {
            const float freq = std::clamp(kVowels[v][i] + f*(kVowels[v+1][i]-kVowels[v][i]),
                                          80.0f, (float)sr*0.45f);
            const float bw = freq / q;
            const float R = std::exp(-3.14159265f * bw / (float)sr);
            res[i].c1 = 2.0f * R * std::cos(2.0f*3.14159265f*freq/(float)sr);
            res[i].c2 = R * R;
            res[i].gain = kGains[i] * (1.0f - R) * 2.0f;
        }
    }
    Resonator res[3];
    double sr = 44100.0;
    float cutoff = 800.0f, reso = 0.5f;
};
