// Renders a short modern-patch demo through the real Therum core:
// Am - F - C - G pads/bass with unison, warp, FM, Env2/LFO motion,
// chorus/delay/reverb. Writes 16-bit stereo WAV. Usage:
//   ./render_modern_demo [out.wav]
#include "../Source/DSP/Voicing/VoiceManager.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

static void writeWav(const char* path, const std::vector<float>& l,
                     const std::vector<float>& r, int sr)
{
    FILE* f = std::fopen(path, "wb");
    if (!f) return;
    const int n = (int)l.size();
    const int dataBytes = n * 4;
    auto w32 = [&](unsigned v){ std::fwrite(&v,4,1,f); };
    auto w16 = [&](unsigned short v){ std::fwrite(&v,2,1,f); };
    std::fwrite("RIFF",1,4,f); w32(36+dataBytes); std::fwrite("WAVEfmt ",1,8,f);
    w32(16); w16(1); w16(2); w32(sr); w32(sr*4); w16(4); w16(16);
    std::fwrite("data",1,4,f); w32(dataBytes);
    for (int i=0;i<n;++i)
    {
        for (float v : {l[(size_t)i], r[(size_t)i]})
        {
            const short s = (short)(std::clamp(v,-1.0f,1.0f) * 32767.0f);
            std::fwrite(&s,2,1,f);
        }
    }
    std::fclose(f);
}

int main(int argc, char** argv)
{
    const char* out = argc > 1 ? argv[1] : "therum_modern_demo.wav";
    const double sr = 48000.0;
    VoiceManager vm;
    vm.prepare(sr, 16);
    vm.setADSR(80.0f, 400.0f, 0.7f, 900.0f);
    vm.setEnv2ADSR(5.0f, 600.0f, 0.15f, 400.0f);

    TherumVoiceParams p;
    p.wtPosA = 0.66f; p.wtPosB = 0.33f;
    p.levelA = 0.75f; p.levelB = 0.45f;
    p.unisonA = 7; p.uniDetuneA = 22.0f; p.uniSpreadA = 0.9f;
    p.unisonB = 3; p.uniDetuneB = 12.0f; p.uniSpreadB = 0.6f;
    p.octaveB = 1;
    p.warpModeA = 1; p.warpAmtA = 0.35f;      // bend
    p.fmBA = 0.25f;
    p.subLevel = 0.35f;
    p.cutoffHz = 2600.0f; p.reso = 0.35f; p.drive = 0.2f;
    p.env2ToCutoff = 1.6f; p.env2ToWtA = 0.15f;
    p.lfoRateHz = 0.4f; p.lfoToCutoff = 0.5f; p.lfoToWtA = 0.08f;
    p.macro1 = 1.0f;
    p.chorusMix = 0.35f; p.delayMix = 0.28f; p.delayTimeMs = 375.0f;
    p.delayFeedback = 0.42f; p.reverbMix = 0.38f; p.reverbSize = 0.8f;
    p.distMix = 0.12f; p.distDrive = 0.4f;

    // Am F C G, root position triads + bass root, 3 s each.
    const int chords[4][4] = {
        {45, 57, 60, 64}, {41, 53, 57, 60}, {48, 55, 60, 64}, {43, 55, 59, 62}
    };
    std::vector<float> L, R;
    const int chordSamples = (int)(3.0 * sr);
    for (int c = 0; c < 4; ++c)
    {
        for (int n : chords[c]) vm.noteOn(n, 0.85f);
        for (int i = 0; i < chordSamples; ++i)
        {
            float l, r;
            vm.renderStereo(p, l, r);
            L.push_back(l); R.push_back(r);
        }
        for (int n : chords[c]) vm.noteOff(n);
    }
    // Tail.
    for (int i = 0; i < (int)(2.0*sr); ++i)
    {
        float l, r;
        vm.renderStereo(p, l, r);
        L.push_back(l); R.push_back(r);
    }
    double peak = 0, sq = 0;
    for (size_t i=0;i<L.size();++i)
    {
        peak = std::max(peak,(double)std::max(std::fabs(L[i]),std::fabs(R[i])));
        sq += (double)L[i]*L[i] + (double)R[i]*R[i];
    }
    std::printf("demo %.1fs peak %.4f rms %.4f -> %s\n",
                L.size()/sr, peak, std::sqrt(sq/(2.0*L.size())), out);
    writeWav(out, L, R, (int)sr);
    return 0;
}
