#pragma once
// Noise source: white (historical LCG, bit-identical at defaults),
// pink (Kellett-style one-pole bank) and brown (leaky integrator),
// with a pitch tilt: negative = one-pole lowpass darkening,
// positive = high-shelf brightening, 0 = untouched white path.
class NoiseOscillator
{
public:
    float process();
    float process(int type, float pitch, double sampleRate);
    void setSeed(unsigned int s) { state = s ? s : 22222u; }
    // Deterministic start offset: advance the generator by a
    // phase-proportional number of steps (noise PHASE / RAND).
    void advance(unsigned int steps)
    {
        for (unsigned int i = 0; i < steps; ++i)
            state = state * 1664525u + 1013904223u;
        pink0 = pink1 = pink2 = brown = lpState = hpState = 0.0f;
    }
    void resetColour() { pink0 = pink1 = pink2 = brown = lpState = hpState = 0.0f; }
private:
    unsigned int state = 22222u;
    float pink0 = 0.0f, pink1 = 0.0f, pink2 = 0.0f;
    float brown = 0.0f, lpState = 0.0f, hpState = 0.0f;
};
