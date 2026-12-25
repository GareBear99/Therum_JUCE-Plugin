#pragma once
#include <algorithm>
#include <cmath>

// Low-frequency oscillator (modern modulation source).
// Shapes: sine, triangle, saw, square, sample-and-hold (deterministic
// xorshift, seeded per voice so renders are reproducible). Output is
// bipolar -1..1 via processBipolar(); process() keeps the historical
// unipolar 0..1 contract.
class LfoGenerator
{
public:
    enum class Shape { Sine = 0, Triangle, Saw, Square, SampleHold };

    void prepare(double sampleRate) { sr = (sampleRate > 0.0 && sampleRate < 1.0e7) ? sampleRate : 44100.0; }
    void setRate(float hz) { rate = std::isfinite(hz) ? std::clamp(hz, 0.0f, 1000.0f) : 0.0f; }
    void setShape(Shape s) { shape = s; }
    void setSeed(unsigned int s) { rng = s ? s : 22222u; }
    void resetPhase(float p = 0.0f) { phase = std::isfinite(p) ? p - std::floor(p) : 0.0f; held = nextRandom(); }

    float processBipolar()
    {
        float out = 0.0f;
        switch (shape)
        {
            case Shape::Sine:     out = std::sin(phase * 6.28318530718f); break;
            case Shape::Triangle: out = phase < 0.5f ? (4.0f * phase - 1.0f)
                                                     : (3.0f - 4.0f * phase); break;
            case Shape::Saw:      out = 2.0f * phase - 1.0f; break;
            case Shape::Square:   out = phase < 0.5f ? 1.0f : -1.0f; break;
            case Shape::SampleHold: out = held; break;
        }
        phase += rate / (float)sr;
        if (phase >= 1.0f)
        {
            phase -= std::floor(phase);
            held = nextRandom();
        }
        return out;
    }

    float process() { return 0.5f + 0.5f * processBipolar(); }
    // Advance phase without computing output (unreferenced LFOs
    // stay in sync for when a matrix slot starts using them).
    void advance(float hz)
    {
        phase += (std::isfinite(hz) ? hz : 0.0f) / (float)sr;
        if (phase >= 1.0f) { phase -= std::floor(phase); held = nextRandom(); }
    }

private:
    float nextRandom()
    {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return ((rng >> 8) & 0xFFFF) / 32768.0f - 1.0f;
    }

    double sr = 44100.0;
    float rate = 2.0f;
    float phase = 0.0f;
    float held = 0.0f;
    Shape shape = Shape::Sine;
    unsigned int rng = 22222u;
};
