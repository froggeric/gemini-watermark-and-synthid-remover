#!/usr/bin/env bash
set -euo pipefail

# Configure macOS build using MacPorts dependencies.
# Build directory: build2
# Generator: Ninja

cmake -B build -S . -G Ninja \
  -DOpenCV_DIR=/opt/local/libexec/opencv4/cmake \
  -Dfmt_DIR=/opt/local/lib/libfmt12/cmake/fmt \
  -DCMAKE_PREFIX_PATH=/opt/local \
  -DPKG_CONFIG_EXECUTABLE=/opt/local/bin/pkg-config \
  -Davformat_INCLUDE_DIR=/opt/local/include \
  -Davcodec_INCLUDE_DIR=/opt/local/include \
  -Davutil_INCLUDE_DIR=/opt/local/include \
  -Dswscale_INCLUDE_DIR=/opt/local/include \
  -Dswresample_INCLUDE_DIR=/opt/local/include \
  -Davformat_LIBRARY=/opt/local/lib/libavformat.dylib \
  -Davcodec_LIBRARY=/opt/local/lib/libavcodec.dylib \
  -Davutil_LIBRARY=/opt/local/lib/libavutil.dylib \
  -Dswscale_LIBRARY=/opt/local/lib/libswscale.dylib \
  -Dswresample_LIBRARY=/opt/local/lib/libswresample.dylib
