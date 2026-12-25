#include "SampleOscillator.h"
#include <algorithm>
#include <cmath>

void SampleOscillator::prepare(double sampleRate)
{
    sr = (sampleRate > 0.0 && sampleRate < 1.0e7) ? sampleRate : 44100.0;
    reset();
}

void SampleOscillator::reset()
{
    pos = 0.0;
}

void SampleOscillator::setRootHz(float hz)
{
    rootHz = std::isfinite(hz) ? std::clamp(hz, 1.0f, 20000.0f) : 261.63f;
}

void SampleOscillator::setFrequency(float hz)
{
    freq = std::isfinite(hz)
        ? std::clamp(hz, 0.0f, (float)(sr * 0.5)) : 261.63f;
    freqDriven = true;
}

float SampleOscillator::process()
{
    if (data == nullptr || data->empty())
        return 0.0f;
    if (!std::isfinite(pos))
        pos = 0.0;
    const double r = freqDriven
        ? (rootHz > 0.0f ? (double)freq / (double)rootHz : 1.0)
        : (std::isfinite(rate)
               ? (double)std::clamp(rate, -4.0f, 4.0f) : 1.0);
    const double size = (double)data->size();
    double p = std::fmod(pos, size);
    if (p < 0.0)
        p += size;

    auto readAt = [this, size](double q) {
        double w = std::fmod(q, size);
        if (w < 0.0)
            w += size;
        const size_t i0 = (size_t)w;
        const size_t i1 = (i0 + 1) % data->size();
        const float frac = (float)(w - (double)i0);
        const float a = (*data)[i0];
        const float b = (*data)[i1];
        return (std::isfinite(a) && std::isfinite(b))
            ? a + frac * (b - a) : 0.0f;
    };

    float out = readAt(p);
    // Loop-seam crossfade: within the last 256 samples (or the last
    // eighth of a short buffer) blend toward the loop start so the
    // wrap does not click on non-periodic material. A periodic
    // buffer is unaffected in character (the blend is between two
    // points of the same cycle, 256 samples apart in phase only
    // when the buffer is not an exact cycle).
    const double fadeLen = std::min(256.0, size * 0.125);
    const bool seamMismatch =
        std::fabs((*data).front() - (*data).back()) > 0.01f;
    if (seamMismatch && fadeLen > 1.0 && p > size - fadeLen)
    {
        const double t = (p - (size - fadeLen)) / fadeLen; // 0..1
        const float head = readAt(p - (size - fadeLen));
        out = (float)((1.0 - t) * (double)out + t * (double)head);
    }

    pos = p + r;
    return std::isfinite(out) ? out : 0.0f;
}
