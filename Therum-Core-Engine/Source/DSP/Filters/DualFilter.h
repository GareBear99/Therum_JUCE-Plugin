// DualFilter — two Simper SVF cores with series / parallel routing.
//
// Paper section 4.5, rank 3: the dual filter is the second half of
// the voice (Serum 2 parity: two independent filters, series or
// parallel). Each half is a full SvfFilter (LP/HP/BP/Notch, resonance
// via Q, drive), so the two halves can be different types at
// different cutoffs.
//
// Routing:
//   Serial   — b(a(x)): the second filter shapes the first's output.
//   Parallel — (a(x) + b(x)) / 2: the two filters shape the same
//              input and are mixed equally.
//   Split    — crossover: a forced LP + b forced HP, summed
//              (implemented 2026-12-17). Cutoffs set independently;
//              same cutoff = flat-ish recombine, offset = scoop/peak.
#pragma once
#include "SvfFilter.h"

class DualFilter
{
public:
    enum class Routing { Serial, Parallel, Split };

    void prepare(double sampleRate)
    {
        a.prepare(sampleRate);
        b.prepare(sampleRate);
        // Defaults so process() before any setter is a real filter,
        // not an uninitialised-coefficient passthrough.
        a.setCutoff(1000.0f); a.setQ(0.7071f);
        b.setCutoff(1000.0f); b.setQ(0.7071f);
    }

    void setRouting(Routing r) { routing = r;
        if (r == Routing::Split) { a.setType(SvfFilter::Type::LowPass);
                                   b.setType(SvfFilter::Type::HighPass); } }
    void setTypeA(SvfFilter::Type t) { a.setType(t); }
    void setTypeB(SvfFilter::Type t) { b.setType(t); }
    void setCutoffA(float hz) { a.setCutoff(hz); }
    void setCutoffB(float hz) { b.setCutoff(hz); }
    void setQA(float q) { a.setQ(q); }
    void setQB(float q) { b.setQ(q); }
    void setDriveA(float d) { a.setDrive(d); }
    void setDriveB(float d) { b.setDrive(d); }
    void reset() { a.reset(); b.reset(); }

    float process(float x)
    {
        switch (routing)
        {
            case Routing::Serial:   return b.process(a.process(x));
            case Routing::Parallel: return 0.5f * (a.process(x) + b.process(x));
            case Routing::Split:    return a.process(x) + b.process(x);
        }
        return x;
    }

private:
    Routing routing = Routing::Serial;
    SvfFilter a;
    SvfFilter b;
};
