# Therum v1.0.0 — free, no activation

Therum is a free wavetable synthesizer: Serum-exact layout in Therum's
original colours, Living Reactor add-on, zero latency, no oversampling,
Catalina-safe CPU drawing, no GPU. Free forever — no activation, no
licence key, no account.

## DOWNLOAD NOW

- **macOS 10.15 Catalina or later, Intel + Apple silicon (universal):**
  `Therum-v1.0.0-macOS.dmg` — VST3 / AU / Standalone
- **Windows 10 or later (x86_64):** `Therum-v1.0.0-Windows.zip` — VST3 / Standalone
- **Linux (x86_64):** `Therum-v1.0.0-Linux.tar.gz` — VST3 / Standalone
- `SHA256SUMS.txt` — verify your download before installing.

Website: https://garebear99.github.io/Therum_JUCE-Plugin/

## Install

`INSTALL.txt` inside each artefact has the exact paths. macOS:
VST3 → `~/Library/Audio/Plug-Ins/VST3/`, AU →
`~/Library/Audio/Plug-Ins/Components/`, Standalone → drag Therum.app to
Applications, then rescan in your DAW (`auval -v aumu Thrm GB99` if the
AU is missing). Windows VST3 → `C:\Program Files\Common Files\VST3\`.
Linux VST3 → `~/.vst3/`.

## What is in this build

Two oscillators with wavetable, granular, spectral and sample engines,
sub and noise, dual filters, ENV1–4, LFO1–6, eight macros, sixteen-slot
modulation matrix, arpeggiator and clip, keyboard with pitch/mod wheels,
FX rack with eight-line FDN reverb, thirty-six factory presets, sixteen
factory wavetables, user WAV import, and the Living Reactor add-on with
Genome Breeder and ARC Guard. Triple-atomic parameter/visual snapshots,
SPSC control ring, deca animation swap — editor open, closed, resized,
stalled and reopened renders measured bit-identical.

## Measurements

VM test matrix, zero failures: 3,671,612 DSP checks; 4,843,624
processor-exercise checks (all 255 parameters at both ends, all 36
presets); 2,375,732 processor-integration checks; 243,872
performance-engine checks; 8,590 content checks; 30-minute soak,
86,400,000 samples, zero non-finite values. ARC AudioBench NMR alias
test: mipped wavetable PASS, 0 alias peaks above −80 dBFS at 997 Hz /
48 kHz, naive control FAIL. CPU on a shared VM: 3.8% of one core at one
voice, 31.9% at sixteen voices; the extreme sixteen-voice full-unison
matrix patch measured 131.4% of one VM core, so extreme patches are
heavy. Full record: BENCHMARK.md and PAPER.md in the repository.

## Signing — stated plainly

These builds are **unsigned and not notarized**. macOS Gatekeeper will
warn on first open: right-click (Control-click) Therum.app and choose
Open, or allow it in System Settings → Privacy & Security. Windows
SmartScreen may warn on first run: More info → Run anyway. A signed,
notarized build requires a Developer ID / code-signing certificate.

## Known limitations

Granular/spectral engine selection is reachable by host automation; the
approved layout has no selector slot yet. Extreme unison patches are
CPU-heavy (measured above). Report problems at
https://github.com/GareBear99/Therum_JUCE-Plugin/issues with version,
OS, DAW and format.
