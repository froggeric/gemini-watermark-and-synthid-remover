#!/usr/bin/env bash
# Package a macOS .app bundle into a compressed UDZO .dmg with an Applications
# folder symlink so users can drag wmr.app straight into /Applications (avoiding
# Gatekeeper App Translocation).
#
# Usage: create_macos_dmg.sh <wmr.app> <out.dmg> [volume-name]
set -euo pipefail

APP="${1:?usage: $0 <wmr.app> <out.dmg> [volume-name]}"
DMG="${2:?usage: $0 <wmr.app> <out.dmg> [volume-name]}"
VOLNAME="${3:-wmr}"

[ -d "$APP" ] || { echo "error: app bundle not found: $APP" >&2; exit 1; }

STAGE="$(mktemp -d -t wmr_dmg_stage)"
trap 'rm -rf "$STAGE"' EXIT

# ditto preserves code signatures, stapled tickets, and extended attributes.
ditto "$APP" "$STAGE/$(basename "$APP")"
ln -s /Applications "$STAGE/Applications"

mkdir -p "$(dirname "$DMG")"
rm -f "$DMG"

hdiutil create \
    -volname "$VOLNAME" \
    -srcfolder "$STAGE" \
    -ov \
    -format UDZO \
    "$DMG"

echo "Created DMG -> $DMG"
