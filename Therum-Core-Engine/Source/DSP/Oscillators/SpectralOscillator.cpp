#include "SpectralOscillator.h"
#include <algorithm>
#include <cmath>

namespace
{
constexpr double kPi2 = 6.2831853071795864769;
float sanitize(float x, float lo, float hi, float fallback)
{
    return std::isfinite(x) ? std::clamp(x, lo, hi) : fallback;
}
} // namespace

void SpectralOscillator::prepare(double sampleRate)
{
    sr = (sampleRate > 0.0 && sampleRate < 1.0e7) ? sampleRate : 44100.0;
    gainsForBrightness = -1.0f; // force gain rebuild
    updateActiveHarmonics();
    reset();
}

void SpectralOscillator::reset()
{
    phase = 0.0;
}

void SpectralOscillator::setFrequency(float hz)
{
    freq = sanitize(hz, 0.0f, (float)(sr * 0.5), 261.63f);
    updateActiveHarmonics();
}

void SpectralOscillator::setBrightness(float x)
{
    brightness = sanitize(x, 0.0f, 1.0f, 0.5f);
}

void SpectralOscillator::setTilt(float x)
{
    tilt = sanitize(x, -1.0f, 1.0f, 0.0f);
}

void SpectralOscillator::updateActiveHarmonics()
{
    if (freq <= 0.0f)
    {
        activeHarmonics = kMaxHarmonics;
        return;
    }
    // Highest harmonic strictly below Nyquist, with a small guard
    // so a harmonic never sits exactly on the fold.
    const int fit = (int)std::floor((sr * 0.495) / (double)freq);
    activeHarmonics = std::clamp(fit, 1, kMaxHarmonics);
}

void SpectralOscillator::recomputeGains()
{
    // Rolloff exponent: 2.2 (dark, near-sine) .. 0.55 (bright).
    const double exponent = 2.2 - 1.65 * (double)brightness;
    double sum = 0.0;
    for (int k = 1; k <= kMaxHarmonics; ++k)
    {
        double amp = std::pow((double)k, -exponent);
        // Tilt: +/-6 dB per octave of harmonic index at full tilt,
        // centred so the fundamental is untouched.
        amp *= std::pow(2.0, (double)tilt * std::log2((double)k) * 0.5);
        gains[k - 1] = (float)amp;
        sum += amp;
    }
    // Normalise by the full-bank sum (not the active subset) so
    // pitch changes that drop harmonics do not pump the level, and
    // the worst-case peak (all harmonics in phase) stays <= 0.95.
    const double scale = sum > 0.0 ? 0.95 / sum : 0.0;
    for (auto& g : gains)
        g = (float)((double)g * scale);
    gainsForBrightness = brightness;
    gainsForTilt = tilt;
}

float SpectralOscillator::process()
{
    if (brightness != gainsForBrightness || tilt != gainsForTilt)
        recomputeGains();

    const double x = phase * kPi2;
    const double cosX = std::cos(x);
    double sinPrev = 0.0;            // sin(0)
    double sinCurr = std::sin(x);    // sin(1x)
    double sum = (double)gains[0] * sinCurr;
    for (int k = 2; k <= activeHarmonics; ++k)
    {
        const double sinNext = 2.0 * cosX * sinCurr - sinPrev;
        sum += (double)gains[k - 1] * sinNext;
        sinPrev = sinCurr;
        sinCurr = sinNext;
    }

    phase += (double)freq / sr;
    phase -= std::floor(phase);
    return std::isfinite(sum)
        ? (float)std::clamp(sum, -1.0, 1.0) : 0.0f;
}
