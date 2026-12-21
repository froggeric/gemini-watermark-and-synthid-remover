#!/usr/bin/env bash
# Assemble a self-contained macOS wmr.app bundle ready for Developer ID signing,
# notarisation, and stapling.
#
# Layout produced under <out-app>/ (e.g. staging/wmr.app):
#   Contents/
#     Info.plist
#     MacOS/wmr                             single real Mach-O binary (no bash wrapper)
#     Frameworks/                           (when bundle-vulkan=1, i.e. arm64)
#       libvulkan.1.dylib                   @rpath/libvulkan.1.dylib
#       libMoltenVK.dylib                   @rpath/libMoltenVK.dylib
#       MoltenVK_icd.json                   library_path: libMoltenVK.dylib
#     Resources/
#       wmr.icns
#       migan_512_places2_fp16.mlpackage/
#
# Usage: package_macos_app.sh <binary> <out-app> <version> [bundle-vulkan: 0|1]
set -euo pipefail

BIN="${1:?usage: $0 <binary> <out-app> <version> [bundle-vulkan: 0|1]}"
APP="${2:?usage: $0 <binary> <out-app> <version> [bundle-vulkan: 0|1]}"
VER="${3:?usage: $0 <binary> <out-app> <version> [bundle-vulkan: 0|1]}"
BUNDLE_VK="${4:-1}"

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ICNS="$ROOT/assets/wmr.icns"
MLPKG="$ROOT/assets/migan_512_places2_fp16.mlpackage"

[ -f "$BIN" ] || { echo "error: binary not found: $BIN" >&2; exit 1; }
[ -f "$ICNS" ] || { echo "error: icon not found: $ICNS (run python3 scripts/make_icon.py)" >&2; exit 1; }
[ -d "$MLPKG" ] || { echo "error: MI-GAN model not found: $MLPKG" >&2; exit 1; }

rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"

cp "$BIN" "$APP/Contents/MacOS/wmr"
chmod 755 "$APP/Contents/MacOS/wmr"

cp "$ICNS" "$APP/Contents/Resources/wmr.icns"
cp -R "$MLPKG" "$APP/Contents/Resources/migan_512_places2_fp16.mlpackage"

cat > "$APP/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleDevelopmentRegion</key>
    <string>en</string>
    <key>CFBundleDisplayName</key>
    <string>wmr</string>
    <key>CFBundleExecutable</key>
    <string>wmr</string>
    <key>CFBundleIconFile</key>
    <string>wmr</string>
    <key>CFBundleIdentifier</key>
    <string>com.froggeric.wmr</string>
    <key>CFBundleInfoDictionaryVersion</key>
    <string>6.0</string>
    <key>CFBundleName</key>
    <string>wmr</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>CFBundleShortVersionString</key>
    <string>${VER}</string>
    <key>CFBundleVersion</key>
    <string>${VER}</string>
    <key>LSMinimumSystemVersion</key>
    <string>14.0</string>
    <key>LSUIElement</key>
    <true/>
    <key>NSHighResolutionCapable</key>
    <true/>
    <key>NSHumanReadableCopyright</key>
    <string>Copyright 2026 Frédéric Guigand</string>
</dict>
</plist>
PLIST

if [ "$BUNDLE_VK" = "1" ]; then
    VULKAN_LOADER_LIB="$(brew --prefix vulkan-loader)/lib/libvulkan.1.dylib"
    MOLTENVK_LIB="$(brew --prefix molten-vk)/lib/libMoltenVK.dylib"
    for f in "$VULKAN_LOADER_LIB" "$MOLTENVK_LIB"; do
        if [ ! -f "$f" ]; then
            echo "error: not found: $f (install: brew install vulkan-loader molten-vk)" >&2
            exit 1
        fi
    done

    mkdir -p "$APP/Contents/Frameworks"
    cp -L "$VULKAN_LOADER_LIB" "$APP/Contents/Frameworks/libvulkan.1.dylib"
    cp -L "$MOLTENVK_LIB"      "$APP/Contents/Frameworks/libMoltenVK.dylib"
    chmod 644 "$APP/Contents/Frameworks/libvulkan.1.dylib" \
              "$APP/Contents/Frameworks/libMoltenVK.dylib"

    # Place the JSON manifest in Contents/Resources/ (not Contents/Frameworks/):
    # macOS codesign rejects non-code data files inside Contents/Frameworks/.
    # library_path is resolved relative to the manifest file by the Vulkan loader.
    cat > "$APP/Contents/Resources/MoltenVK_icd.json" <<'JSON'
{
    "file_format_version": "1.0.0",
    "ICD": {
        "library_path": "../Frameworks/libMoltenVK.dylib",
        "api_version": "1.4.0",
        "is_portability_driver": true
    }
}
JSON

    OLD_VK="$(otool -L "$APP/Contents/MacOS/wmr" | grep 'libvulkan' | awk '{print $1}' | sed 's/^[[:space:]]*//' | head -1 || true)"
    if [ -n "$OLD_VK" ]; then
        install_name_tool -change "$OLD_VK" "@rpath/libvulkan.1.dylib" "$APP/Contents/MacOS/wmr"
    fi
    install_name_tool -add_rpath "@executable_path/../Frameworks" "$APP/Contents/MacOS/wmr" 2>/dev/null || true
    install_name_tool -id "@rpath/libvulkan.1.dylib" "$APP/Contents/Frameworks/libvulkan.1.dylib"
    install_name_tool -id "@rpath/libMoltenVK.dylib" "$APP/Contents/Frameworks/libMoltenVK.dylib"

    # Re-sign ad-hoc after install_name_tool so the staging bundle can launch
    # immediately (Developer ID signing replaces these in sign_and_notarize_macos.sh).
    codesign --force --sign - "$APP/Contents/Frameworks/libvulkan.1.dylib"
    codesign --force --sign - "$APP/Contents/Frameworks/libMoltenVK.dylib"
fi

codesign --force --sign - "$APP/Contents/MacOS/wmr"
codesign --force --sign - "$APP"

# Sanity: the bundled Mach-O must launch cleanly (catches broken @rpath/signing early).
"$APP/Contents/MacOS/wmr" --version --no-update-check >/dev/null 2>&1 || {
    echo "error: bundled $APP/Contents/MacOS/wmr fails to launch" >&2
    exit 1
}

echo "Packaged macOS app bundle -> $APP (version=$VER, vulkan=$BUNDLE_VK)"
