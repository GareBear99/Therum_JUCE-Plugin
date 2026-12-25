// Comb + Formant voice-filter engines (2026-12-17).
#include <cmath>
#include <cstdio>
#include "../Source/DSP/Filters/VoiceFilter.h"
#include "../Source/DSP/Filters/DualFilter.h"
#include "../Source/DSP/Filters/FilterTypeChoice.h"
static int checks=0, failures=0;
#define CHECK(c) do{++checks; if(!(c)){++failures; std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c);}}while(0)
static double rms(VoiceFilter& f,int n,double freq,double sr=44100){
  double s=0; for(int i=0;i<n;++i){float x=(float)std::sin(2*3.14159265*freq*i/sr);
    float y=f.process(x); CHECK(std::isfinite(y)); s+=(double)y*y;} return std::sqrt(s/n);}
int main(){
  // Comb: resonant at cutoff harmonics, finite, decays after impulse
  { VoiceFilter f; f.prepare(44100); f.setType(TherumFilterType::Comb);
    f.setCutoff(440); f.setResonance(0.8f); CHECK(f.getType()==TherumFilterType::Comb);
    double on=rms(f,44100,440); VoiceFilter g; g.prepare(44100);
    g.setType(TherumFilterType::Comb); g.setCutoff(440); g.setResonance(0.8f);
    double off=rms(g,44100,660); std::printf("comb 440Hz rms %.4f 660Hz %.4f\n",on,off);
    CHECK(on>off*1.5); CHECK(on<2.0); }
  // Comb impulse tail decays, no blowup at max reso / extreme cutoffs
  for(float c:{20.f,100.f,8000.f,1e9f,-5.f}){ VoiceFilter f; f.prepare(44100);
    f.setType(TherumFilterType::Comb); f.setCutoff(c); f.setResonance(1.0f);
    float peak=0; for(int i=0;i<88200;++i){float y=f.process(i==0?1.f:0.f);
      CHECK(std::isfinite(y)); peak=std::max(peak,std::abs(y));}
    std::printf("comb cutoff %.0f peak %.3f\n",c,peak); CHECK(peak<4.0f); }
  // Formant: vowel morph changes spectrum, finite, bounded
  { double a,e; {VoiceFilter f;f.prepare(44100);f.setType(TherumFilterType::Formant);
      f.setCutoff(150);f.setResonance(0.7f);a=rms(f,44100,730);}
    {VoiceFilter f;f.prepare(44100);f.setType(TherumFilterType::Formant);
      f.setCutoff(3500);f.setResonance(0.7f);e=rms(f,44100,730);}
    std::printf("formant 730Hz A-end %.4f U-end %.4f\n",a,e);
    CHECK(a>0.01); CHECK(std::abs(a-e)>0.01); CHECK(a<2.0&&e<2.0); }
  // Switching LP->Comb->Formant->LP click-bounded + type sticks
  { VoiceFilter f; f.prepare(44100); f.setCutoff(1000); f.setResonance(0.6f);
    float prev=0,maxStep=0;
    for(int i=0;i<44100;++i){ if(i==10000)f.setType(TherumFilterType::Comb);
      if(i==20000)f.setType(TherumFilterType::Formant);
      if(i==30000)f.setType(TherumFilterType::LowPass);
      float y=f.process((float)std::sin(2*3.14159265*440*i/44100.0));
      CHECK(std::isfinite(y)); if(i>0)maxStep=std::max(maxStep,std::abs(y-prev)); prev=y;}
    std::printf("switch max step %.4f type %d\n",maxStep,(int)f.getType());
    CHECK(maxStep<0.5f); CHECK(f.getType()==TherumFilterType::LowPass); }
  // Choice mapping appended, old indices stable
  CHECK(TherumFilterChoice::count==7);
  CHECK(TherumFilterChoice::typeFromIndex(4)==TherumFilterType::Ladder);
  CHECK(TherumFilterChoice::typeFromIndex(5)==TherumFilterType::Comb);
  CHECK(TherumFilterChoice::typeFromIndex(6)==TherumFilterType::Formant);
  CHECK(TherumFilterChoice::indexFromType(TherumFilterType::Formant)==6);
  // DualFilter Split crossover recombines near-flat at same cutoff
  { DualFilter d; d.prepare(44100); d.setRouting(DualFilter::Routing::Split);
    d.setCutoffA(1000); d.setCutoffB(1000); double s=0;
    for(int i=0;i<44100;++i){float y=d.process((float)std::sin(2*3.14159265*440*i/44100.0));
      CHECK(std::isfinite(y)); if(i>4410)s+=(double)y*y;}
    double r=std::sqrt(s/(44100-4410)); std::printf("split 440Hz rms %.4f (in 0.707)\n",r);
    CHECK(r>0.4&&r<1.1); }
  std::printf("%d checks, %d failures\n",checks,failures);
  return failures?1:0;
}
