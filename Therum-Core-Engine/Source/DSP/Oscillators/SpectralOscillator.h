#pragma once

// Spectral (additive) oscillator: a harmonic bank whose amplitudes
// follow a brightness/tilt spectral envelope. Brightness 0 is a
// near-sine (steep 1/k^2.2 rolloff), brightness 1 is saw-bright
// (1/k^0.55); tilt shifts energy between low and high harmonics
// without changing the overall level. Amplitudes are normalised by
// their sum, so the output is bounded by 1 for every setting, and
// harmonics at or above Nyquist are never generated (no aliasing
// from the bank itself at any pitch).
//
// One sine/cosine pair per sample: sin(k*phase) for all k comes
// from the Chebyshev recurrence sin((k+1)x) = 2cos(x)sin(kx) -
// sin((k-1)x), so 64 harmonics cost 64 multiply-adds, no table and
// no per-harmonic transcendental. Gains are recomputed only when
// brightness/tilt actually move.
class SpectralOscillator
{
public:
    static constexpr int kMaxHarmonics = 64;

    void prepare(double sampleRate);
    void reset(); // note start: phase to zero
    void setFrequency(float hz);
    void setBrightness(float x); // 0..1
    void setTilt(float x);       // -1..1

    float process();

    int getActiveHarmonics() const { return activeHarmonics; }

private:
    void recomputeGains();
    void updateActiveHarmonics();

    double sr = 44100.0;
    float freq = 261.63f;
    float brightness = 0.5f;
    float tilt = 0.0f;
    double phase = 0.0; // cycles
    float gains[kMaxHarmonics] {};
    float gainsForBrightness = -1.0f;
    float gainsForTilt = 2.0f;
    int activeHarmonics = kMaxHarmonics;
};
