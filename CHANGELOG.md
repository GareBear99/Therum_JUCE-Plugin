# Therum Changelog

## v1.0.0 — 2026-12-25
First public release, all platforms, free with no activation.
- macOS 10.15 Catalina or later, Intel + Apple silicon universal DMG:
  VST3 / AU / Standalone.
- Windows 10 or later (x86_64) ZIP: VST3 / Standalone.
- Linux (x86_64) tar.gz: VST3 / Standalone.
- SHA256SUMS.txt beside the downloads; INSTALL.txt inside each artefact.
- Builds unsigned and not notarized; Gatekeeper / SmartScreen steps in
  the release notes and INSTALL.txt.
- Two oscillators (wavetable/granular/spectral/sample), sub, noise,
  dual filters, ENV1-4, LFO1-6, 8 macros, 16-slot mod matrix,
  arpeggiator/clip, FX rack with 8-line FDN reverb, 36 factory presets,
  16 factory wavetables, Living Reactor add-on (Genome Breeder, ARC Guard).
- Zero latency, no oversampling, Catalina-safe CPU drawing, no GPU.
- VM matrix zero failures: 3,671,612 DSP + 4,843,624 processor-exercise +
  2,375,732 processor-integration + 243,872 performance + 8,590 content
  checks; 30-minute soak finite throughout.

## Verified milestones
- 2026-12-23 — ARC AudioBench NMR alias test: mipped wavetable render PASS
  (997 Hz, 48 kHz, 0 alias peaks above -80 dBFS); naive control FAIL.
- 2026-11-07 — First VST3 + AU build (x86_64, ad-hoc signed); auval and
  pluginval strictness 10 passed on that build.
