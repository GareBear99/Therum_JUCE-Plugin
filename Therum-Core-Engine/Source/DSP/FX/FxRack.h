#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

// Global stereo FX rack (2026-12-22). Replaces the historical fake:
// delay/reverb knobs used to only attenuate the voice. Now:
//   distortion: tanh drive blend (mix 0 = bit-identical dry)
//   chorus:     modulated stereo delay, L/R phase offset
//   delay:      ping-pong feedback delay with damping
//   reverb:     8-line feedback delay network (FDN), Householder
//               feedback matrix, per-line damping, RT60 from size
// Applied ONCE on the summed voices in VoiceManager, so tails ring
// after the last voice ends. Every module at mix 0 is skipped and
// the dry signal passes bit-identically. No allocation after
// prepare(); buffers are sized for 2 s delay at the prepared rate.
class FxRack
{
public:
    void prepare(double sampleRate)
    {
        sr = (sampleRate > 0.0 && sampleRate < 1.0e7) ? sampleRate : 44100.0;
        const size_t delayLen = (size_t)(sr * 2.0) + 4;
        delayBufL.assign(delayLen, 0.0f);
        delayBufR.assign(delayLen, 0.0f);
        delayWrite = 0;
        const size_t chorusLen = (size_t)(sr * 0.05) + 4;
        chorusBufL.assign(chorusLen, 0.0f);
        chorusBufR.assign(chorusLen, 0.0f);
        chorusWrite = 0;
        chorusPhase = 0.0;
        initReverb();
        dampL = dampR = 0.0f;
    }

    void setDelayMix(float x) { delayMix = std::isfinite(x) ? std::clamp(x, 0.0f, 1.0f) : 0.0f; }
    void setReverbMix(float x) { reverbMix = std::isfinite(x) ? std::clamp(x, 0.0f, 1.0f) : 0.0f; }
    void setDistMix(float x) { distMix = std::isfinite(x) ? std::clamp(x, 0.0f, 1.0f) : 0.0f; }
    void setDistDrive(float x) { distDrive = std::isfinite(x) ? std::clamp(x, 0.0f, 1.0f) : 0.5f; }
    void setChorusMix(float x) { chorusMix = std::isfinite(x) ? std::clamp(x, 0.0f, 1.0f) : 0.0f; }
    void setChorusRate(float hz) { chorusRate = std::isfinite(hz) ? std::clamp(hz, 0.01f, 10.0f) : 0.6f; }
    void setDelayTimeMs(float ms) { delayTimeMs = std::isfinite(ms) ? std::clamp(ms, 1.0f, 2000.0f) : 375.0f; }
    void setDelayFeedback(float x) { delayFeedback = std::isfinite(x) ? std::clamp(x, 0.0f, 0.95f) : 0.35f; }
    void setReverbSize(float x)
    {
        const float v = std::isfinite(x) ? std::clamp(x, 0.0f, 1.0f) : 0.7f;
        if (v != reverbSize)
        {
            reverbSize = v;
            updateFdnGains();
        }
    }
    void setReverbDamping(float x) { reverbDamping = std::isfinite(x) ? std::clamp(x, 0.0f, 0.95f) : 0.32f; }

    // RT60 the size control maps to: 0.35 s (small room) to 9 s
    // (cathedral), exponential so the knob feels even. Shared with
    // VoiceManager's tail estimate so the reported tail is the
    // reverb's real decay, not a guess.
    static float reverbRt60Seconds(float size)
    {
        const float v = std::isfinite(size) ? std::clamp(size, 0.0f, 1.0f) : 0.7f;
        return 0.35f * std::pow(9.0f / 0.35f, v);
    }

    bool isActive() const
    {
        return distMix > 0.0f || chorusMix > 0.0f || delayMix > 0.0f || reverbMix > 0.0f;
    }

    // Clear every buffer/state (prepare does this too). Used if a
    // non-finite sample ever reaches the rack, so one bad sample
    // cannot ring NaN through delay/reverb forever.
    void reset()
    {
        std::fill(delayBufL.begin(), delayBufL.end(), 0.0f);
        std::fill(delayBufR.begin(), delayBufR.end(), 0.0f);
        std::fill(chorusBufL.begin(), chorusBufL.end(), 0.0f);
        std::fill(chorusBufR.begin(), chorusBufR.end(), 0.0f);
        dampL = dampR = 0.0f;
        for (auto& line : fdnLines)
        {
            std::fill(line.buf.begin(), line.buf.end(), 0.0f);
            line.dampState = 0.0f;
        }
    }

    void processStereo(float& l, float& r)
    {
        if (!std::isfinite(l) || !std::isfinite(r))
        {
            l = std::isfinite(l) ? l : 0.0f;
            r = std::isfinite(r) ? r : 0.0f;
            reset();
        }
        if (distMix > 0.0f)
        {
            const float g = 1.0f + distDrive * 15.0f;
            const float norm = 1.0f / std::tanh(g * 0.7f);
            l += distMix * (std::tanh(g * l) * norm * 0.7f - l);
            r += distMix * (std::tanh(g * r) * norm * 0.7f - r);
        }
        if (chorusMix > 0.0f && !chorusBufL.empty())
        {
            chorusBufL[chorusWrite] = l;
            chorusBufR[chorusWrite] = r;
            const double base = sr * 0.012;
            const double depth = sr * 0.006;
            const double ph = chorusPhase * 6.283185307179586;
            const float cl = readChorus(chorusBufL, base + depth * std::sin(ph));
            const float cr = readChorus(chorusBufR, base + depth * std::sin(ph + 3.141592653589793));
            l += chorusMix * 0.5f * (cl - l);
            r += chorusMix * 0.5f * (cr - r);
            chorusWrite = (chorusWrite + 1) % chorusBufL.size();
            chorusPhase += (double)chorusRate / sr;
            if (chorusPhase >= 1.0) chorusPhase -= 1.0;
        }
        if (delayMix > 0.0f && !delayBufL.empty())
        {
            const size_t d = std::min(delayBufL.size() - 1,
                                      (size_t)(delayTimeMs * 0.001 * sr) + 1);
            const size_t read = (delayWrite + delayBufL.size() - d) % delayBufL.size();
            const float dl = delayBufL[read];
            const float dr = delayBufR[read];
            // Ping-pong: each side feeds the other, damped.
            dampL += 0.35f * (dr - dampL); if (std::fabs(dampL) < 1e-15f) dampL = 0.0f;
            dampR += 0.35f * (dl - dampR); if (std::fabs(dampR) < 1e-15f) dampR = 0.0f;
            // Flush below -140 dBFS so the tail reaches exact
            // digital silence instead of ringing denormals forever.
            const float wl = l + dampL * delayFeedback;
            const float wr = r + dampR * delayFeedback;
            delayBufL[delayWrite] = std::fabs(wl) < 1e-7f ? 0.0f : wl;
            delayBufR[delayWrite] = std::fabs(wr) < 1e-7f ? 0.0f : wr;
            delayWrite = (delayWrite + 1) % delayBufL.size();
            l += delayMix * dl;
            r += delayMix * dr;
        }
        if (reverbMix > 0.0f)
        {
            float wetL = 0.0f, wetR = 0.0f;
            processReverb(l, r, wetL, wetR);
            l += reverbMix * wetL;
            r += reverbMix * wetR;
        }
    }

    // Historical mono entry point.
    float process(float in)
    {
        float l = in, r = in;
        processStereo(l, r);
        return l;
    }

private:
    // 8-line FDN (Jot & Chaigne): mutually prime delay lengths, a
    // Householder feedback matrix (orthogonal, so the network is
    // stable for any per-line gains below 1 and echo density grows
    // exponentially instead of ringing at comb spacings), one-pole
    // damping in each line so high frequencies decay faster than
    // lows, and per-line gains set from the target RT60:
    //   g_i = 10^(-3 * len_i / (RT60 * sr))
    // Stereo comes from different input-injection and output-tap
    // sign patterns for L and R over the one shared network, which
    // decorrelates the wet channels without a second network.
    struct FdnLine
    {
        std::vector<float> buf;
        size_t idx = 0;
        float dampState = 0.0f;
        float gain = 0.0f;
    };
    static constexpr int kFdnLines = 8;
    FdnLine fdnLines[kFdnLines];
    float reverbDamping = 0.32f;

    void initReverb()
    {
        // Prime-ish lengths at 44.1 kHz (30..65 ms), scaled by rate.
        static const int tune[kFdnLines] =
            { 1327, 1627, 1897, 2053, 2251, 2399, 2617, 2851 };
        const double scale = sr / 44100.0;
        for (int i = 0; i < kFdnLines; ++i)
        {
            fdnLines[i].buf.assign(
                (size_t)std::max(16.0, tune[i] * scale) + 1, 0.0f);
            fdnLines[i].idx = 0;
            fdnLines[i].dampState = 0.0f;
        }
        updateFdnGains();
    }

    void updateFdnGains()
    {
        const double rt60 = (double)reverbRt60Seconds(reverbSize);
        for (auto& line : fdnLines)
        {
            if (line.buf.empty())
            {
                line.gain = 0.0f;
                continue;
            }
            const double lenSec = (double)line.buf.size() / sr;
            line.gain = (float)std::pow(10.0, -3.0 * lenSec / rt60);
        }
    }

    void processReverb(float inL, float inR, float& wetL, float& wetR)
    {
        // Injection / tap sign patterns (rows are near-orthogonal).
        static const float inSignL[kFdnLines] = { 1, 1, 1, 1, 1, 1, 1, 1 };
        static const float inSignR[kFdnLines] = { 1,-1, 1,-1, 1,-1, 1,-1 };
        static const float outSignL[kFdnLines] = { 1, 1,-1,-1, 1, 1,-1,-1 };
        static const float outSignR[kFdnLines] = { 1,-1,-1, 1,-1, 1, 1,-1 };
        const float inScale = 0.30f;
        float damped[kFdnLines];
        float sum = 0.0f;
        wetL = 0.0f;
        wetR = 0.0f;
        for (int i = 0; i < kFdnLines; ++i)
        {
            FdnLine& line = fdnLines[i];
            const float y = line.buf[line.idx];
            line.dampState += (1.0f - reverbDamping) * (y - line.dampState);
            if (std::fabs(line.dampState) < 1e-15f)
                line.dampState = 0.0f;
            damped[i] = line.dampState;
            sum += damped[i];
            wetL += outSignL[i] * y;
            wetR += outSignR[i] * y;
        }
        const float mean = sum * (2.0f / (float)kFdnLines);
        for (int i = 0; i < kFdnLines; ++i)
        {
            FdnLine& line = fdnLines[i];
            // Householder: fb_i = g_i * (damped_i - 2/N * sum).
            const float fb = line.gain * (damped[i] - mean);
            const float inject = inScale * (inSignL[i] * inL
                                            + inSignR[i] * inR) * 0.5f;
            const float w = inject + fb;
            // Flush below -140 dBFS so the tail reaches exact
            // digital silence instead of ringing denormals forever.
            line.buf[line.idx] = std::fabs(w) < 1e-7f ? 0.0f : w;
            line.idx = (line.idx + 1) % line.buf.size();
        }
        wetL *= 0.30f;
        wetR *= 0.30f;
    }

    float readChorus(const std::vector<float>& buf, double delaySamples) const
    {
        const double pos = (double)chorusWrite - delaySamples;
        const double n = (double)buf.size();
        double p = std::fmod(pos, n);
        if (p < 0.0) p += n;
        const size_t i0 = (size_t)p;
        const size_t i1 = (i0 + 1) % buf.size();
        const float f = (float)(p - (double)i0);
        return buf[i0] + f * (buf[i1] - buf[i0]);
    }

    double sr = 44100.0;
    float delayMix = 0.0f, reverbMix = 0.0f, distMix = 0.0f;
    float distDrive = 0.5f, chorusMix = 0.0f, chorusRate = 0.6f;
    float delayTimeMs = 375.0f, delayFeedback = 0.35f, reverbSize = 0.7f;

    std::vector<float> delayBufL, delayBufR, chorusBufL, chorusBufR;
    size_t delayWrite = 0, chorusWrite = 0;
    double chorusPhase = 0.0;
    float dampL = 0.0f, dampR = 0.0f;
};
