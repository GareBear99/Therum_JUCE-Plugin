#pragma once
#include <cstdint>
#include <vector>

// Granular oscillator: overlapping Hann-windowed grains read from a
// source buffer at a pitch-tracked rate. The default source is a
// generated harmonic cycle (bright saw-like spectrum, peak <= 1), so
// the engine sounds with no content loaded; setSource() points it at
// caller-owned sample data instead (the data must outlive the
// oscillator and must not change while rendering).
//
// Grain size and density (overlap) are the musical controls:
// density 0 spawns grains back to back (overlap 1, pulsing),
// density 1 overlaps up to 8 grains (smooth cloud). Position scans
// the grain start point through the source, spray randomises it.
// The grain scheduler is deterministic: reset() reseeds the spray
// generator, so the same note retriggered renders bit-identically.
// Fixed grain pool, no allocation after prepare(), output bounded.
class GranularOscillator
{
public:
    static constexpr int kMaxGrains = 32;

    void prepare(double sampleRate);
    void reset(); // note start: clear grains, reseed spray
    void setSeed(std::uint32_t seed) { baseSeed = seed ? seed : 1u; }
    void setFrequency(float hz);
    void setGrainSizeMs(float x);
    void setDensity(float x);   // 0..1 -> overlap 1..8
    void setPosition(float x);  // 0..1 scan through the source
    void setSpray(float x);     // 0..1 start-point randomisation
    // Caller-owned source; rootHz is the pitch the data sounds at
    // rate 1. Pass nullptr to return to the built-in cycle.
    void setSource(const std::vector<float>* data, float rootHz);

    float process();

    int getActiveGrainCount() const;

private:
    struct Grain
    {
        bool active = false;
        double readPos = 0.0;   // fractional source index
        double rate = 1.0;      // source samples per output sample
        int age = 0;
        int length = 1;         // grain length in output samples
    };

    float readSource(double pos) const;
    std::uint32_t nextRandom();

    double sr = 44100.0;
    float freq = 261.63f;
    float grainSizeMs = 60.0f;
    float density = 0.5f;
    float position = 0.0f;
    float spray = 0.25f;

    std::vector<float> builtinCycle; // generated in prepare()
    const std::vector<float>* source = nullptr; // nullptr = builtin
    float rootHz = 21.533f; // sr/2048 at 44.1 kHz, set in prepare()

    Grain grains[kMaxGrains];
    int samplesToNextGrain = 0;
    std::uint32_t baseSeed = 22222u;
    std::uint32_t rngState = 22222u;
};
