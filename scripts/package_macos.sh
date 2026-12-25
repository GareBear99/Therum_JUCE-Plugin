#!/usr/bin/env bash
# Package Therum for macOS: universal (Intel 10.15+ / Apple silicon 11+)
# VST3 + AU + Standalone in a proper HFS+ DMG with Applications alias and
# INSTALL.txt. Signing/notarization run only when credentials are provided:
#   DEVELOPER_ID="Developer ID Application: ..."  (signs bundles + DMG)
#   NOTARY_PROFILE=<notarytool keychain profile>  (notarizes + staples)
# Without them the DMG is unsigned and INSTALL.txt says so plainly.
# Optional: DMG_BACKGROUND=<retina png> for the branded Finder window.
set -euo pipefail

VERSION="${VERSION:?set VERSION, e.g. VERSION=0.2.0}"
BUILD="${1:-build}"
OUT="${2:-dist}"
ART="$BUILD/Therum_artefacts/Release"
DMG_NAME="Therum-v${VERSION}-macOS.dmg"

for b in "VST3/Therum.vst3" "AU/Therum.component" "Standalone/Therum.app"; do
  test -d "$ART/$b" || { echo "missing $b under $ART" >&2; exit 1; }
  bin=$(find "$ART/$b/Contents/MacOS" -type f | head -1)
  lipo -archs "$bin" | grep -q x86_64 || { echo "not universal (no x86_64): $b" >&2; exit 1; }
  lipo -archs "$bin" | grep -q arm64  || { echo "not universal (no arm64): $b" >&2; exit 1; }
  otool -l "$bin" | grep -A3 LC_BUILD_VERSION | grep -q "minos 10.15" \
    || { echo "minos is not 10.15: $b" >&2; exit 1; }
done

mkdir -p "$OUT"
STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
cp -R "$ART/VST3/Therum.vst3" "$STAGE/"
cp -R "$ART/AU/Therum.component" "$STAGE/"
cp -R "$ART/Standalone/Therum.app" "$STAGE/"
ln -s /Applications "$STAGE/Applications"

if [ -n "${DEVELOPER_ID:-}" ]; then
  for b in Therum.vst3 Therum.component Therum.app; do
    codesign --force --options runtime --timestamp \
      --sign "$DEVELOPER_ID" "$STAGE/$b"
    codesign --verify --strict "$STAGE/$b"
  done
  SIGNING_NOTE="Signed with Developer ID (hardened runtime, timestamp)."
else
  SIGNING_NOTE="UNSIGNED build: macOS Gatekeeper will warn on first open. Right-click (Control-click) Therum.app and choose Open, or allow it in System Settings > Privacy & Security. This limitation is stated plainly; a signed/notarized build requires a Developer ID."
fi

cat > "$STAGE/INSTALL.txt" <<EOF
THERUM v${VERSION} — FREE. No activation, no licence key, no account.
macOS 10.15 Catalina or later, Intel and Apple silicon (universal).

INSTALL:
  VST3       -> ~/Library/Audio/Plug-Ins/VST3/
  AU         -> ~/Library/Audio/Plug-Ins/Components/
  Standalone -> drag Therum.app onto the Applications alias in this DMG.
(System-wide plug-in folders: /Library/Audio/Plug-Ins/VST3/ and
 /Library/Audio/Plug-Ins/Components/)

Then rescan plug-ins in your DAW. If the AU does not appear, restart the
DAW and check:  auval -v aumu Thrm GB99

${SIGNING_NOTE}

Verify your download against SHA256SUMS.txt published beside it.
Report problems at https://github.com/GareBear99/Therum_JUCE-Plugin/issues
with version, macOS version, DAW and format (AU/VST3/Standalone).
EOF

if [ -n "${DMG_BACKGROUND:-}" ]; then
  mkdir -p "$STAGE/.background"
  cp "$DMG_BACKGROUND" "$STAGE/.background/background.png"
fi

# HFS+ DMG (GlueMaid proper-DMG standard), compressed UDZO.
hdiutil create -volname "Therum v${VERSION}" -srcfolder "$STAGE" \
  -fs HFS+ -format UDZO -ov "$OUT/$DMG_NAME"

if [ -n "${DEVELOPER_ID:-}" ]; then
  codesign --force --timestamp --sign "$DEVELOPER_ID" "$OUT/$DMG_NAME"
fi
if [ -n "${NOTARY_PROFILE:-}" ]; then
  xcrun notarytool submit "$OUT/$DMG_NAME" \
    --keychain-profile "$NOTARY_PROFILE" --wait
  xcrun stapler staple "$OUT/$DMG_NAME"
  xcrun stapler validate "$OUT/$DMG_NAME"
  spctl --assess --type open --context context:primary-signature \
    --verbose "$OUT/$DMG_NAME"
fi

(cd "$OUT" && shasum -a 256 "$DMG_NAME" > "$DMG_NAME.sha256")
echo "Packaged $OUT/$DMG_NAME"
cat "$OUT/$DMG_NAME.sha256"
