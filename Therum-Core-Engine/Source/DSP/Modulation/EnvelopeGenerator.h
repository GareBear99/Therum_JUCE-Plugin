#pragma once
class EnvelopeGenerator
{
public:
    void prepare(double sampleRate) { sr = (sampleRate > 0.0 && sampleRate < 1.0e7) ? sampleRate : 44100.0; }
    void setADSR(float aMs, float dMs, float s, float rMs);
    void setAHDSR(float aMs, float hMs, float dMs, float s, float rMs);
    void noteOn();
    void noteOff();
    float process();

    // True once the envelope has run to zero after release (stage idle).
    // A voice uses this to know its release tail is done and it can stop.
    bool isFinished() const { return stage == 0; }
    // Release time in seconds, for the host's tail-length reporting.
    float getReleaseSeconds() const { return releaseMs * 0.001f; }

private:
    double sr = 44100.0;
    float attackMs = 10.0f;
    float decayMs = 120.0f;
    float sustain = 0.75f;
    float releaseMs = 220.0f;

    int stage = 0; // 0 idle, 1 attack, 2 decay, 3 sustain, 4 release, 5 hold
    float value = 0.0f;
    float holdMs = 0.0f;
    double holdSamplesLeft = 0.0;
};
