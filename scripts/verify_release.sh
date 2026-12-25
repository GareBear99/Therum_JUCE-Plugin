#!/usr/bin/env bash
# Verify exact release artefacts in a dist directory:
#  - SHA256SUMS.txt checksums
#  - no stub content / activation gating inside the artefacts listing
# Usage: ./scripts/verify_release.sh [dist-dir]
set -euo pipefail
DIST="${1:-dist}"
test -d "$DIST" || { echo "no such directory: $DIST" >&2; exit 1; }

cd "$DIST"
test -f SHA256SUMS.txt || { echo "missing SHA256SUMS.txt" >&2; exit 1; }
if command -v sha256sum >/dev/null 2>&1; then
  sha256sum -c SHA256SUMS.txt
else
  shasum -a 256 -c SHA256SUMS.txt
fi

# Artefact filenames must never ship stub-labelled content.
if ls | grep -qi "_stub"; then
  echo "BLOCKER: stub-labelled artefact present" >&2; exit 1
fi
for f in Therum-v*-macOS.dmg Therum-v*-Windows.zip Therum-v*-Linux.tar.gz; do
  test -f "$f" || { echo "BLOCKER: missing $f" >&2; exit 1; }
done
echo "verify_release: checksums OK, all three platform artefacts present."
echo "Still required by hand: pluginval strictness 10 per OS/format, auval,"
echo "every-control matrix, 30-min soak, Gary ear/eye (docs/RELEASE_CHECKLIST.md)."
