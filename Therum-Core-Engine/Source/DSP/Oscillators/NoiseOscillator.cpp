#include "NoiseOscillator.h"
#include <algorithm>
#include <cmath>

float NoiseOscillator::process()
{
    state = state * 1664525u + 1013904223u;
    return ((state >> 8) & 0xFFFF) / 32768.0f - 1.0f;
}

float NoiseOscillator::process(int type, float pitch, double sampleRate)
{
    const float white = process();
    float out = white;
    if (type == 1) // pink, ~-3 dB/oct
    {
        pink0 = 0.99765f * pink0 + white * 0.0990460f;
        pink1 = 0.96300f * pink1 + white * 0.2965164f;
        pink2 = 0.57000f * pink2 + white * 1.0526913f;
        out = (pink0 + pink1 + pink2 + white * 0.1848f) * 0.55f;
    }
    else if (type == 2) // brown, ~-6 dB/oct, leaky so it cannot wander off
    {
        brown = (brown + 0.02f * white) / 1.02f;
        out = std::clamp(brown * 3.5f, -1.0f, 1.0f);
    }
    if (pitch != 0.0f && sampleRate > 0.0)
    {
        // Pitch tilt around the untouched centre: dark = lowpass
        // sweeping 8 kHz -> 150 Hz, bright = high shelf to +12 dB.
        if (pitch < 0.0f)
        {
            const float fc = 8000.0f * std::pow(150.0f / 8000.0f, -pitch);
            const float c = 1.0f - std::exp(-6.2831853f * fc / (float) sampleRate);
            lpState += (out - lpState) * c;
            out = lpState * (1.0f + (-pitch) * 0.7f); // makeup
        }
        else
        {
            const float c = 1.0f - std::exp(-6.2831853f * 3000.0f / (float) sampleRate);
            hpState += (out - hpState) * c;
            out += (out - hpState) * pitch * 3.0f;
        }
    }
    return std::isfinite(out) ? std::clamp(out, -1.5f, 1.5f) : 0.0f;
}
