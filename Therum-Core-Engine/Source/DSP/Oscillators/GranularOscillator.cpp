#include "GranularOscillator.h"
#include <algorithm>
#include <cmath>

namespace
{
constexpr int kCycleSize = 2048;
constexpr double kPi2 = 6.2831853071795864769;
float sanitize(float x, float lo, float hi, float fallback)
{
    return std::isfinite(x) ? std::clamp(x, lo, hi) : fallback;
}
} // namespace

void GranularOscillator::prepare(double sampleRate)
{
    sr = (sampleRate > 0.0 && sampleRate < 1.0e7) ? sampleRate : 44100.0;
    // Harmonic cycle: 1/k spectrum (saw-like) with a gentle top-end
    // rolloff, peak-normalised to 0.9 so grains stay bounded.
    builtinCycle.assign(kCycleSize, 0.0f);
    double peak = 0.0;
    for (int i = 0; i < kCycleSize; ++i)
    {
        const double ph = kPi2 * (double)i / (double)kCycleSize;
        double v = 0.0;
        for (int k = 1; k <= 48; ++k)
            v += std::sin(ph * (double)k) / (double)k
               * std::exp(-(double)k / 36.0);
        builtinCycle[(size_t)i] = (float)v;
        peak = std::max(peak, std::fabs(v));
    }
    if (peak > 0.0)
        for (auto& s : builtinCycle)
            s = (float)((double)s * (0.9 / peak));
    if (source == nullptr)
        rootHz = (float)(sr / (double)kCycleSize);
    reset();
}

void GranularOscillator::reset()
{
    for (auto& g : grains)
        g.active = false;
    samplesToNextGrain = 0;
    rngState = baseSeed;
}

void GranularOscillator::setFrequency(float hz)
{
    freq = sanitize(hz, 0.0f, (float)(sr * 0.5), 261.63f);
}

void GranularOscillator::setGrainSizeMs(float x)
{
    grainSizeMs = sanitize(x, 5.0f, 500.0f, 60.0f);
}

void GranularOscillator::setDensity(float x)
{
    density = sanitize(x, 0.0f, 1.0f, 0.5f);
}

void GranularOscillator::setPosition(float x)
{
    position = sanitize(x, 0.0f, 1.0f, 0.0f);
}

void GranularOscillator::setSpray(float x)
{
    spray = sanitize(x, 0.0f, 1.0f, 0.25f);
}

void GranularOscillator::setSource(const std::vector<float>* data, float root)
{
    source = (data != nullptr && !data->empty()) ? data : nullptr;
    rootHz = source != nullptr
        ? sanitize(root, 1.0f, 20000.0f, 261.63f)
        : (float)(sr / (double)kCycleSize);
}

std::uint32_t GranularOscillator::nextRandom()
{
    // xorshift32: deterministic across platforms and retriggers.
    std::uint32_t x = rngState;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rngState = x ? x : 1u;
    return rngState;
}

float GranularOscillator::readSource(double pos) const
{
    const std::vector<float>& buf = source != nullptr ? *source : builtinCycle;
    if (buf.empty())
        return 0.0f;
    const double n = (double)buf.size();
    double p = std::fmod(pos, n);
    if (p < 0.0)
        p += n;
    const size_t i0 = (size_t)p;
    const size_t i1 = (i0 + 1) % buf.size();
    const float frac = (float)(p - (double)i0);
    const float a = buf[i0];
    const float b = buf[i1];
    return (std::isfinite(a) && std::isfinite(b)) ? a + frac * (b - a) : 0.0f;
}

int GranularOscillator::getActiveGrainCount() const
{
    int n = 0;
    for (const auto& g : grains)
        if (g.active)
            ++n;
    return n;
}

float GranularOscillator::process()
{
    if (builtinCycle.empty())
        prepare(sr); // never prepared: build the default cycle once

    const int grainLen = std::max(16,
        (int)std::lround((double)grainSizeMs * 0.001 * sr));
    const double overlap = 1.0 + (double)density * 7.0; // 1..8
    const int spawnInterval = std::max(1,
        (int)std::lround((double)grainLen / overlap));

    if (--samplesToNextGrain <= 0)
    {
        samplesToNextGrain = spawnInterval;
        for (auto& g : grains)
        {
            if (g.active)
                continue;
            const std::vector<float>& buf =
                source != nullptr ? *source : builtinCycle;
            const double jitter = spray > 0.0f
                ? ((double)(nextRandom() >> 8) / 16777216.0 - 0.5)
                      * (double)spray * 0.5
                : 0.0;
            double start = (double)position + jitter;
            start -= std::floor(start);
            g.active = true;
            g.age = 0;
            g.length = grainLen;
            g.rate = rootHz > 0.0f ? (double)freq / (double)rootHz : 1.0;
            g.readPos = start * (double)buf.size();
            break;
        }
    }

    double sum = 0.0;
    for (auto& g : grains)
    {
        if (!g.active)
            continue;
        const double t = (double)g.age / (double)g.length;
        const double window = 0.5 - 0.5 * std::cos(kPi2 * t); // Hann
        sum += window * (double)readSource(g.readPos);
        g.readPos += g.rate;
        if (++g.age >= g.length)
            g.active = false;
    }

    // Hann windows at this spacing sum to roughly overlap/2; the
    // 1.7/overlap scale keeps the cloud near unity and bounded
    // below the source peak for every density.
    const double out = sum * (1.7 / overlap);
    return std::isfinite(out)
        ? (float)std::clamp(out, -1.0, 1.0) : 0.0f;
}
