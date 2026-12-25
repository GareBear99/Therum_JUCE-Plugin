<!-- Fill every bracket from the EXACT release artefacts only, after
     docs/RELEASE_CHECKLIST.md gates A-G pass. Delete this comment. -->
# Therum v<VERSION> — free, no activation

Downloads (DMG first for macOS):
- macOS 10.15 Catalina or later, Intel + Apple silicon universal:
  `Therum-v<VERSION>-macOS.dmg` (VST3 / AU / Standalone)
- Windows 10 or later (x86_64): `Therum-v<VERSION>-Windows.zip` (VST3 / Standalone)
- Linux (x86_64): `Therum-v<VERSION>-Linux.tar.gz` (VST3 / Standalone)
- `SHA256SUMS.txt` — verify your download before installing.

Install: `INSTALL.txt` inside each artefact has the exact paths. macOS:
VST3 → `~/Library/Audio/Plug-Ins/VST3/`, AU →
`~/Library/Audio/Plug-Ins/Components/`, Standalone → drag to Applications,
then rescan in your DAW (`auval -v aumu Thrm GB99` if the AU is missing).

What is in this build: [only features that passed the every-control matrix]

Measurements: [ARC AudioBench figures + link, copied exactly]

Known limitations: [exact list, no softening]

Signing: [truthful statement — Developer ID signed/notarized, or unsigned
with the exact Gatekeeper / SmartScreen steps]
