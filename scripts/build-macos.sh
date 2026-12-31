#!/usr/bin/env bash
set -Eeuo pipefail

# WMR - Complete macOS build and packaging
# Usage:
#   ./scripts/build-macos.sh
#
# Optional environment variables:
#   WMR_VERSION=1.0.0
#   BUILD_DIR=build
#   BUNDLE_VULKAN=0
#   BUILD_JOBS=8

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

BUILD_DIR="${BUILD_DIR:-build}"
DIST_DIR="$ROOT_DIR/dist"
VERSION="${WMR_VERSION:-1.0.0}"
BUNDLE_VULKAN="${BUNDLE_VULKAN:-0}"
BUILD_JOBS="${BUILD_JOBS:-$(sysctl -n hw.ncpu 2>/dev/null || echo 4)}"

APP="$DIST_DIR/WMR.app"
DMG="$DIST_DIR/WMR-macOS.dmg"
PKG="$DIST_DIR/WMR-macOS.pkg"

log() {
    printf '\n\033[1;34m==> %s\033[0m\n' "$1"
}

fail() {
    echo "ERROR: $1" >&2
    exit 1
}

trap 'echo "Build failed at line $LINENO." >&2' ERR

[[ "$(uname -s)" == "Darwin" ]] || fail "This script requires macOS."

for cmd in cmake ninja pkgbuild hdiutil; do
    command -v "$cmd" >/dev/null 2>&1 ||
        fail "Required command not found: $cmd"
done

[[ -x scripts/configure-macos-macports.sh ]] ||
    fail "configure-macos-macports.sh is not executable"

[[ -f scripts/package_macos_app.sh ]] ||
    fail "package_macos_app.sh not found"

[[ -f scripts/create_macos_dmg.sh ]] ||
    fail "create_macos_dmg.sh not found"

mkdir -p "$DIST_DIR"

# 1. Configure
log "1/7 - Configuring CMake with MacPorts"

./scripts/configure-macos-macports.sh

# 2. Build
log "2/7 - Building WMR"

cmake --build "$BUILD_DIR" --parallel "$BUILD_JOBS"

[[ -x "$BUILD_DIR/wmr" ]] ||
    fail "Executable $BUILD_DIR/wmr was not generated"

# 3. Tests
log "3/7 - Running tests"

ctest --test-dir "$BUILD_DIR" --output-on-failure

# 4. Remove previous packages
log "4/7 - Preparing distribution directory"

rm -rf "$APP"
rm -f "$DMG" "$PKG"

# 5. Package application
log "5/7 - Creating WMR.app"

./scripts/package_macos_app.sh \
    "$BUILD_DIR/wmr" \
    "$APP" \
    "$VERSION" \
    "$BUNDLE_VULKAN"

[[ -x "$APP/Contents/MacOS/wmr" ]] ||
    fail "WMR.app executable missing"

[[ -f "$APP/Contents/Info.plist" ]] ||
    fail "WMR.app Info.plist missing"

# 6. Generate DMG
log "6/7 - Creating DMG"

./scripts/create_macos_dmg.sh \
    "$APP" \
    "$DMG" \
    "WMR"

[[ -s "$DMG" ]] || fail "DMG generation failed"

# 7. Generate PKG
log "7/7 - Creating PKG"

pkgbuild \
    --component "$APP" \
    --install-location /Applications \
    --identifier com.wmr.app \
    --version "$VERSION" \
    "$PKG"

[[ -s "$PKG" ]] || fail "PKG generation failed"

# Summary
log "BUILD COMPLETED SUCCESSFULLY"

echo
echo "Version: $VERSION"
echo "Architecture: $(uname -m)"
echo
echo "Generated files:"
du -sh "$APP" "$DMG" "$PKG"

echo
echo "Distribution directory:"
echo "$DIST_DIR"
echo
echo "WMR.app       : $APP"
echo "DMG           : $DMG"
echo "PKG           : $PKG"
echo
