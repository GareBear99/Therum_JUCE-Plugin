# Therum Benchmarks

Status: v1.0.0 released 2026-12-25. Figures below are the only verified measurements;
they are bounded exactly as measured and support no broader claim. The
measurement suite lives in ARC AudioBench
(`docs/THERUM_BENCHMARK_SUITE.md` there); figures here are copied from ARC,
never rounded into a claim ARC does not support.

## Verified so far

| Measurement | Result | Conditions | Date |
|---|---|---|---|
| ARC NMR alias test, mipped wavetable | PASS — 0 alias peaks above −80 dBFS floor, fundamental −4.462 dBFS, 23 harmonics | 997 Hz, 48 kHz, float WAV harness render | 2026-12-23 (results created 2026-12-24) |
| ARC NMR alias test, naive control | FAIL — +42.10 dB NMR @ 287.1 Hz, worst alias −44.11 dBFS | same harness; proves the test still detects aliasing | 2026-12-23 |
| ARC alias controls (not Therum itself) | naive saw ASR −15.849 dB, worst alias −38.252 dBFS @ 22078 Hz, FAIL; band-limited 0 aliases PASS | control renders only | 2026-11-05 |
| auval + pluginval strictness 10 | PASS | first VST3+AU build, x86_64, ad-hoc signed | 2026-11-07 |
| VM test matrix | 0 failures: 3,671,612 DSP + 4,843,624 processor-exercise + 2,375,732 integration + 243,872 performance + 8,590 content checks | v1.0.0 release build | 2026-12-25 |
| 30-minute soak | 86,400,000 samples, zero non-finite values | v1.0.0 | 2026-12-25 |
| CPU | 3.8% of one core at 1 voice; 31.9% at 16 voices; 131.4% extreme full-unison matrix patch | shared VM, bounded as measured | 2026-12-25 |
| Editor identity | open/closed/resized/stalled/reopened renders bit-identical | v1.0.0 | 2026-12-25 |

## Not yet measured (bounded claims only)

- Alias/NMR across pitch (55 Hz–8 kHz), sample rates (44.1/48/96/192 kHz),
  warp modes, unison counts, morph positions and extreme patches; the naive
  control must still FAIL in every run.
- CPU: 1/8/16/max voices, max unison, extreme patch, Intel Mac + Windows +
  Linux; idle/denormal behaviour.
- Identity nulls: FX bypass vs dry, Living Reactor off vs dry, editor
  open vs closed vs reopened renders (bit-identical or max-abs-diff named).
- Latency: reported vs measured impulse.
- Filter response/cramping for Therum's own SVF and ladder (existing ARC
  cramping section is an RBJ reference, not Therum).
- Ableton AU + VST3 separately on an Intel Mac (Gary ear/eye gate).

No Serum-parity or superiority claim is made or supported by the figures
above. One 997 Hz render does not prove alias performance across pitch,
rate, warp, unison or extremes.
