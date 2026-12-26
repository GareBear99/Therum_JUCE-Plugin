# Contributing to Therum

Therum v1.0.0 alpha is released free for macOS, Windows and Linux. The repository licence
is Gary's decision and is still pending (docs/LICENCE-DECISIONS.md); until a
`LICENSE` file lands, no reuse grant is implied.

Build (JUCE is not vendored; point `JUCE_DIR` at a JUCE SDK, >= 8.0.11
preferred):

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DJUCE_DIR=<path to JUCE>
    cmake --build build --config Release

macOS builds are universal (x86_64 + arm64) with a 10.15 Catalina
deployment target; do not raise it. The DSP core stays framework-free (no
JUCE includes under `Therum-Core-Engine/Source/DSP`); verify with
`make -C Therum-Core-Engine/Tests check`.

Rules that keep releases honest:
- No hollow, stubbed or decorative controls presented as working.
- Every claim in README/paper must be a verified fact with a date or a
  measurement; no parity claims.
- Free forever: no activation, licence key, trial or paywall code or copy.
- Packaging: scripts/package_macos.sh, package_windows.ps1,
  package_linux.sh; verify with scripts/verify_release.sh and
  docs/RELEASE_CHECKLIST.md.
