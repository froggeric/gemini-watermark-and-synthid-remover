## macOS — Build and Distribution

### Requirements

- macOS
- Xcode Command Line Tools
- CMake
- Ninja
- MacPorts
- OpenCV
- FFmpeg
- fmt
- spdlog

### Configure

```bash
./scripts/configure-macos-macports.sh
```

### Build

```bash
cmake --build build --parallel
```

### Run tests

```bash
ctest --test-dir build --output-on-failure
```

### Complete build and packaging

Run the automated build script:

```bash
./scripts/build-macos.sh
```

Optional version:

```bash
WMR_VERSION=1.0.0 ./scripts/build-macos.sh
```

### Distribution artifacts

Generated files are stored in `dist/`:

- `WMR.app` — macOS application bundle.
- `WMR-macOS.dmg` — drag-and-drop installer.
- `WMR-macOS.pkg` — macOS package installer.

### Manual packaging

Create the application:

```bash
mkdir -p dist

./scripts/package_macos_app.sh \
  build/wmr \
  dist/WMR.app \
  1.0.0 \
  0
```

Create DMG:

```bash
./scripts/create_macos_dmg.sh \
  dist/WMR.app \
  dist/WMR-macOS.dmg \
  WMR
```

Create PKG:

```bash
pkgbuild \
  --component dist/WMR.app \
  --install-location /Applications \
  --identifier com.wmr.app \
  --version 1.0.0 \
  dist/WMR-macOS.pkg
```

### Important distribution notes

- Verify bundled dynamic libraries before distributing.
- MacPorts dependencies may need to be copied into the application bundle.
- Test on a clean macOS installation without MacPorts.
- Developer ID signing and Apple notarization are recommended for public distribution.
- Verify Apple Silicon and Intel architecture compatibility.
