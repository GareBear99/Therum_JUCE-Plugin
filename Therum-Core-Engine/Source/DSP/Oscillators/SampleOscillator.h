#pragma once
#include <vector>

// Sample oscillator: pitch-tracked looped playback of caller-owned
// sample data (the VoiceManager owns the buffer; it must outlive
// the oscillator and must not change while rendering). Playback
// rate is frequency / rootHz, linearly interpolated, looped over
// the whole buffer with a short crossfade at the seam so a
// non-periodic sample does not click once per loop. Position,
// rate and data are sanitised: no data, non-finite values or a
// garbage rate produce silence or a clamped rate, never NaN/UB.
class SampleOscillator
{
public:
    void prepare(double sampleRate);
    void reset(); // note start: back to the loop start
    void setSampleData(const std::vector<float>* newData) { data = newData; }
    void setRootHz(float hz);
    void setFrequency(float hz);
    void setPlaybackRate(float x) { rate = x; }
    // Position in samples (historical setter).
    void setPosition(float x) { pos = x; }
    float process();

private:
    const std::vector<float>* data = nullptr;
    double sr = 44100.0;
    float rootHz = 261.63f;
    float freq = 261.63f;
    bool freqDriven = false;
    double pos = 0.0;
    float rate = 1.0f;
};
