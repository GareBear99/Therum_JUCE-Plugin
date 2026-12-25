#!/usr/bin/env bash
# Package Therum for Linux: VST3 + Standalone + INSTALL.txt -> tar.gz + sha256.
set -euo pipefail
VERSION="${VERSION:?set VERSION, e.g. VERSION=0.2.0}"
BUILD="${1:-build}"
OUT="${2:-dist}"
ART="$BUILD/Therum_artefacts/Release"
NAME="Therum-v${VERSION}-Linux"

test -d "$ART/VST3/Therum.vst3" || { echo "missing VST3 under $ART" >&2; exit 1; }
test -f "$ART/Standalone/Therum" || { echo "missing Standalone under $ART" >&2; exit 1; }

mkdir -p "$OUT"
STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
mkdir -p "$STAGE/$NAME"
cp -R "$ART/VST3/Therum.vst3" "$STAGE/$NAME/"
cp "$ART/Standalone/Therum" "$STAGE/$NAME/"
cat > "$STAGE/$NAME/INSTALL.txt" <<EOF
THERUM v${VERSION} — FREE. No activation, no licence key, no account.
Linux (x86_64).

INSTALL:
  VST3       -> ~/.vst3/   (system-wide: /usr/lib/vst3/ or /usr/local/lib/vst3/)
  Standalone -> run ./Therum from the extracted folder.

Then rescan plug-ins in your DAW.
Verify your download against SHA256SUMS.txt published beside it.
Report problems at https://github.com/GareBear99/Therum_JUCE-Plugin/issues
with version, distribution, DAW and format.
EOF
tar -czf "$OUT/$NAME.tar.gz" -C "$STAGE" "$NAME"
(cd "$OUT" && sha256sum "$NAME.tar.gz" > "$NAME.tar.gz.sha256")
echo "Packaged $OUT/$NAME.tar.gz"
cat "$OUT/$NAME.tar.gz.sha256"
