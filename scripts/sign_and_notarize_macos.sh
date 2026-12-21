#!/usr/bin/env bash
# Sign a macOS wmr.app bundle with the Developer ID Application identity
# (hardened runtime), notarise and staple wmr.app, wrap it into a .dmg with an
# Applications shortcut, then sign, notarise, and staple the .dmg.
#
# Both wmr.app and the .dmg carry stapled notarisation tickets so Gatekeeper
# accepts them cleanly in Finder (online or offline).
#
# Usage: sign_and_notarize_macos.sh <wmr.app> <out-dmg>
# Env:   AC_API_KEY_ID, AC_API_KEY_ISSUER, AC_API_KEY (base64 of the .p8)
#        (the identity is resolved at runtime from the keychain the caller
#         imported; see the "Import code-signing certificate" workflow step.)
set -euo pipefail

APP="${1:?usage: $0 <wmr.app> <out-dmg>}"
DMG="${2:?usage: $0 <wmr.app> <out-dmg>}"
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ENT="$SCRIPT_DIR/wmr.entitlements"

[ -d "$APP" ] || { echo "error: not an app bundle directory: $APP" >&2; exit 1; }
for v in AC_API_KEY_ID AC_API_KEY_ISSUER AC_API_KEY; do
    [ -n "${!v:-}" ] || { echo "error: env $v is empty" >&2; exit 1; }
done
[ -f "$ENT" ] || { echo "error: entitlements not found: $ENT" >&2; exit 1; }

# 1. Resolve the Developer ID Application identity SHA-1 hash from the keychain
#    (using the 40-char ASCII hash avoids locale/UTF-8 issues with accented names).
IDENTITY="$(security find-identity -p codesigning -v | awk '/Developer ID Application:/ { print $2; exit }' || true)"
[ -n "$IDENTITY" ] || { echo "error: no 'Developer ID Application' identity in keychain" >&2; exit 1; }
echo "Signing with identity SHA-1: $IDENTITY"

SIGN_OPTS=(--force --options runtime --sign "$IDENTITY" --timestamp)

# 2. Sign innermost-first: Frameworks dylibs -> main executable -> .app bundle.
if [ -d "$APP/Contents/Frameworks" ]; then
    find "$APP/Contents/Frameworks" -type f -name '*.dylib' -print0 \
        -exec codesign "${SIGN_OPTS[@]}" {} \;
fi

codesign "${SIGN_OPTS[@]}" --entitlements "$ENT" "$APP/Contents/MacOS/wmr"
codesign "${SIGN_OPTS[@]}" --entitlements "$ENT" "$APP"

# 3. Verify the full bundle signature deeply.
codesign --verify --deep --strict --verbose=2 "$APP"

# 4. Write the App Store Connect .p8 key to a private temp file (mode 600).
TMP_DIR="$(mktemp -d -t wmr_notary)"
trap 'rm -rf "$TMP_DIR"' EXIT
KEY_FILE="$TMP_DIR/authkey.p8"
chmod 700 "$TMP_DIR"
# macOS base64 decode flag is -D (BSD), NOT --decode (GNU).
printf '%s' "$AC_API_KEY" | base64 -D > "$KEY_FILE"
chmod 600 "$KEY_FILE"

notarize() {
    local artifact="$1"
    echo "Submitting $(basename "$artifact") to Apple notary service..."
    xcrun notarytool submit "$artifact" \
        --key "$KEY_FILE" \
        --key-id "$AC_API_KEY_ID" \
        --issuer "$AC_API_KEY_ISSUER" \
        --wait
}

# 5. Notarise wmr.app (via temporary ditto zip) and STAPLE directly to wmr.app.
APP_ZIP="$TMP_DIR/wmr.app.zip"
ditto -c -k --keepParent "$APP" "$APP_ZIP"
notarize "$APP_ZIP"

xcrun stapler staple "$APP"
xcrun stapler validate "$APP"

# Verify Gatekeeper acceptance of wmr.app itself (must be Notarized Developer ID).
spctl --assess --type execute --verbose=4 "$APP"

# 6. Build the .dmg containing the stapled wmr.app + /Applications symlink.
"$SCRIPT_DIR/create_macos_dmg.sh" "$APP" "$DMG" "wmr"

# 7. Sign, notarise, and staple the .dmg itself.
codesign --force --sign "$IDENTITY" --timestamp "$DMG"
notarize "$DMG"
xcrun stapler staple "$DMG"
xcrun stapler validate "$DMG"

echo "Done (signed, notarised, and stapled): $DMG"
