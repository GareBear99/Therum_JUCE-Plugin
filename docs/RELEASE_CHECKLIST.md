# Therum Release Checklist — All-Platform Professional (HARD GATES)
Gary: "finish everyhting in it" + "tested flawless and properly non conflictive throughout".
Rule: every box must pass on the EXACT release artefacts. Any failure = name the exact cell (gate/row/column/format/OS), fix, re-run whole affected row. Hollow/stubbed/decorative = blocker. No publish if not clean. Approval freezes exact artefact.

## A. Source freeze
- [ ] All 41 modified + 6 untracked files reviewed, committed; `git status --porcelain` clean; release commit tagged; DMG/zip/tar built from tag only
- [ ] Version Gary-approved, identical in CMake project(), UI, DMG/zip/tar names, site, README, release notes, INSTALL.txt
- [ ] No activation/licence-key/trial/unlock/paywall code or copy (grep clean); free, no gating, voluntary support link never blocks download
- [ ] LICENSE present; JUCE licence tier/attribution confirmed in writing
- [ ] Presets: every shipped preset real + loadable + auditioned; zero `*_stub` shipped; preset count in copy = files shipped
- [ ] Every engine finished: wavetable, sample, granular, spectral, noise, sub, unison, warp, filters (SVF/ladder/comb/formant as labelled), env/LFO/mod-matrix/macros, FX rack as real bus, Living Reactor (Genome Breeder/ARC Guard in DSP+state, not presentation), Ultra quality measurably distinct from Standard or label removed by Gary rescope
- [ ] DSP core framework-free (`make check`); full test suite green, counts recorded

## B. Builds (all platforms, professional)
- [ ] macOS universal x86_64+arm64, deployment 10.15, VST3+AU+Standalone; `lipo -archs` + `otool LC_BUILD_VERSION minos 10.15` on all 3 binaries
- [ ] Windows VST3+Standalone (AU n/a), Linux VST3+Standalone; CI green on macos/windows/ubuntu from tag; JUCE pinned/provisioned; VST3_AUTO_MANIFEST decision recorded
- [ ] pluginval strictness 10 PASS each OS/format (logs kept); auval -v aumu Thrm GB99 PASS (log kept), 44.1/48/96/192 kHz renders
- [ ] CPU measured: 1/8/16/max voices, unison max, extreme patch, Intel Mac mini + Windows + Linux; no denormal/idle drone

## C. Packaging
- [ ] macOS: HFS+ DMG, retina branded Finder window, vst3+component+app+Applications alias, INSTALL.txt inside; Developer ID sign (hardened runtime+timestamp) bundles→DMG→notarize→staple→spctl; or plain unsigned limitation + Gary decision recorded
- [ ] Windows zip + Linux tar.gz, each with INSTALL.txt, versioned names Therum-v<version>-<OS>.<ext>
- [ ] SHA256SUMS.txt for DMG/zip/tar + each bundle; download-back verification of published files
- [ ] Metadata stripped from all shipped media/files; only clean title/artist or none
- [ ] Site/repo/paper/ARC/tracker updated live SAME PASS; every label/button/link clicked as visitor; DOWNLOAD NOW→website; DMG first macOS row; no YOUR SYSTEM; no referral on site/repo/DMG; No AI declared anywhere

## D. Every control exercised (non-conflictive matrix, part 1)
For EACH control on EACH tab (OSC/MIX/FX/MATRIX/GLOBAL/REACTOR): sweep full range, min/max/step, while note held + while idle, editor open + closed, AU + VST3, record audible/measurable effect matching label.
- [ ] No decorative/hollow control; no control affects a system it does not name (cross-talk = failing cell)
- [ ] Parameter automation: every automatable param automated in Live, sample-accurate, no zipper, no crash, recall exact
- [ ] Host state: save/reopen project → identical sound + UI (bit-identical render editor-open vs closed vs reopened)
- [ ] Preset switch with held notes, during release tail, during automation: no stuck notes, no click/blast, voices handled as specified
- [ ] FX bypass = dry identity (null test); Reactor off = identity (null test); each FX/engine bypass individually null where claimed

## E. Extremes / stress (matrix, part 2)
- [ ] Extreme patches: all params min, all max, max resonance+drive+feedback, max unison×max polyphony, fastest LFO/env, extreme warp/morph, sub+noise+spectral+granular all on — no NaN/Inf, no runaway, limiter/ceiling behaviour as labelled, CPU bounded
- [ ] Polyphony/unison: voice stealing, mono/legato/glide, sustain pedal, pitch bend, aftertouch/MPE as labelled, 128-note flood, stuck-note recovery
- [ ] Automation stress: all params automated simultaneously, dense breakpoints, tempo-synced LFO at tempo extremes
- [ ] Sample rates 44.1/48/88.2/96/176.4/192 kHz × block sizes 32/64/128/256/512/1024/2048: identical pitch/timing, no alias blow-up, no crash on rate/block change mid-playback
- [ ] Editor-stalled: editor open/close ×50 while playing, resize, tab storm, editor closed render = editor open render bit-identical, UI freeze never blocks audio
- [ ] 30-minute stability soak: continuous playing + automation + preset changes + editor toggling, AU and VST3 separately, Intel Mac Ableton; zero crash/dropout/stuck note; log kept
- [ ] Ableton AU + VST3 separately on Gary Intel Mac; Standalone from Applications, device selection, identical editor
- [ ] Windows + Linux DAW smoke (at least one host each) or platform not advertised

## F. ARC measurements (same pass, see arc-therum-plan.md)
- [ ] Alias+NMR across pitch (55 Hz–8 kHz), rates, warp modes, unison counts, extreme patches; naive control must still FAIL
- [ ] THERUM_BENCHMARK_SUITE.md + results committed; BENCHMARKS.md updated; figures in paper/site = ARC figures exactly

## G. Gary gate
- [ ] Gary ear/eye on exact DMG build in Live approves; approval freezes artefact — any change restarts affected gates

## H. Publish (only after A–G)
- [ ] GitHub release from tag, assets+checksums attached, notes = proven facts + limitations
- [ ] Site live verified, HUB status updated, tracker updated same pass, submissions per tracker (No AI, no referral)
- [ ] First-day install-failure monitoring (AU missing, Gatekeeper) answered from INSTALL.txt

## I. Failing-cell log (exact cell named, never "some issues")
| Date | Gate/row | Format/OS/host | Exact failing cell | Evidence (log/render) | Fix commit | Re-run result |
|---|---|---|---|---|---|---|
