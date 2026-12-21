cmake_minimum_required(VERSION 3.21)
project(wmr VERSION 1.19.0 LANGUAGES CXX)

# Objective-C++ is needed for the macOS-only .mm sources (MI-GAN CoreML, CoreML SDXL).
# Enable it once, up front, only on Apple so Linux/Windows never try to locate an
# ObjC++ compiler (they have none; doing this at project() scope or after the sdcpp
# submodule's project() both break). Mac always has clang/ObjC++.
if(APPLE)
    enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")

# Sources
set(SOURCES
    src/main.cpp
    src/core/blend_modes.cpp
    src/core/watermark_engine.cpp
    src/core/inpaint.cpp
    src/core/still_remove.cpp
    src/detection/ncc_detector.cpp
    src/cli/cli_app.cpp
    src/cli/batch_processor.cpp
    src/video/video_reader.cpp
    src/video/video_writer.cpp
    src/video/video_processor.cpp
    src/video/scene_detector.cpp
    src/video/notebooklm_detector.cpp
    src/video/notebooklm_gates.cpp
    src/video/geometry_detector.cpp
    src/detection/still_geometry.cpp
    src/core/paths.cpp
    src/core/macos_bundle.cpp
    src/cli/progress.cpp
    src/metadata/provenance.cpp
    src/metadata/png_chunks.cpp
    src/metadata/jpeg_markers.cpp
)

# Executable
add_executable(${PROJECT_NAME} ${SOURCES})

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/assets
)

# Compile definitions
target_compile_definitions(${PROJECT_NAME} PRIVATE
    APP_VERSION="${PROJECT_VERSION}"
    APP_NAME="${PROJECT_NAME}"
)

# Find dependencies via vcpkg
find_package(OpenCV REQUIRED)

# opencv_contrib xphoto (FSR inpaint for NotebookLM intricate backgrounds). The
# opencv_xphoto imported target exists only when the OpenCV build includes
# contrib xphoto (Homebrew opencv yes; vcpkg yes once the opencv4 `contrib`
# feature is enabled). Guarded so a build without xphoto compiles cleanly and
# falls back to NS at runtime.
if(TARGET opencv_xphoto)
    target_link_libraries(${PROJECT_NAME} PRIVATE opencv_xphoto)
    target_compile_definitions(${PROJECT_NAME} PRIVATE WMR_HAS_XPHOTO=1)
endif()

find_package(fmt REQUIRED)
find_package(CLI11 REQUIRED)
find_package(spdlog REQUIRED)
find_package(FFMPEG REQUIRED)

target_link_libraries(${PROJECT_NAME} PRIVATE
    opencv_core
    opencv_imgcodecs
    opencv_imgproc
    opencv_photo
    fmt::fmt
    CLI11::CLI11
    spdlog::spdlog
    FFMPEG::avformat
    FFMPEG::avcodec
    FFMPEG::avutil
    FFMPEG::swscale
    FFMPEG::swresample
)

# macOS system frameworks required by FFmpeg
if(APPLE)
    find_library(COREMEDIA_LIB CoreMedia)
    find_library(COREVIDEO_LIB CoreVideo)
    find_library(COREAUDIO_LIB CoreAudio)
    find_library(VIDEOTOOLBOX_LIB VideoToolbox)
    find_library(COREFOUNDATION_LIB CoreFoundation)
    find_library(AUDIOTOOLBOX_LIB AudioToolbox)
    find_library(ACCELERATE_LIB Accelerate)
    target_link_libraries(${PROJECT_NAME} PRIVATE
        ${COREMEDIA_LIB}
        ${COREVIDEO_LIB}
        ${COREAUDIO_LIB}
        ${VIDEOTOOLBOX_LIB}
        ${COREFOUNDATION_LIB}
        ${AUDIOTOOLBOX_LIB}
        ${ACCELERATE_LIB}
    )
endif()

# Windows system libraries required by FFmpeg
if(WIN32)
    target_link_libraries(${PROJECT_NAME} PRIVATE
        ws2_32 crypt32 bcrypt secur32 ncrypt mfplat mfuuid strmiids
    )
endif()

# x264 is a transitive dependency of FFmpeg's libx264 codec (static linking)
find_library(X264_LIBRARY NAMES x264 PATHS ${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/lib NO_DEFAULT_PATH)
if(NOT X264_LIBRARY)
    find_library(X264_LIBRARY NAMES x264)
endif()
if(X264_LIBRARY)
    target_link_libraries(${PROJECT_NAME} PRIVATE ${X264_LIBRARY})
endif()

# Platform-specific flags
if(APPLE)
    target_compile_options(${PROJECT_NAME} PRIVATE -Wall -Wextra -Wpedantic)
elseif(UNIX)
    target_compile_options(${PROJECT_NAME} PRIVATE -Wall -Wextra -Wpedantic)
    target_link_options(${PROJECT_NAME} PRIVATE -static-libgcc -static-libstdc++)
elseif(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /W4 /utf-8)
    target_compile_definitions(${PROJECT_NAME} PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
    if(VCPKG_TARGET_TRIPLET MATCHES "static")
        # Static CRT (/MT) for the project AND subprojects (NCNN + glslang via
        # add_subdirectory), so the whole link matches the x64-windows-static
        # vcpkg deps (which are /MT). The VARIABLE form sets the default for
        # every target created afterward (incl. ncnn), while the target
        # property pins wmr itself. Without this ncnn builds /MD -> LNK2005
        # (msvcprt vs libcpmt) + LNK2019 (__imp_nearbyintf/erff/fesetround,
        # dynamic-ucrt import stubs the static-ucrt link can't resolve).
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
        set_property(TARGET ${PROJECT_NAME} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
    endif()
endif()

# Release optimizations
if(CMAKE_BUILD_TYPE STREQUAL "Release")
    if(NOT MSVC)
        target_compile_options(${PROJECT_NAME} PRIVATE -O3)
    else()
        target_compile_options(${PROJECT_NAME} PRIVATE /O2)
    endif()
endif()

# AI denoise (FDnCNN via NCNN/Vulkan) — opt-in. OFF by default keeps the lean
# default build volk/NCNN-free. Runs BEFORE the tests subdirectory so the volk
# imported target exists when tests/CMakeLists.txt's mirror block executes.
option(WMR_BUILD_AI_DENOISE "Build FDnCNN AI denoise (NCNN/Vulkan)" OFF)
if(WMR_BUILD_AI_DENOISE)
    # The NCNN submodule must be present.
    if(NOT EXISTS "${CMAKE_SOURCE_DIR}/external/ncnn/ncnn-20260113-src/CMakeLists.txt")
        message(FATAL_ERROR "NCNN submodule missing. Run: git submodule update --init --recursive")
    endif()

    # volk provides the Vulkan loader bindings used by the ncnn_shim.
    find_package(volk CONFIG REQUIRED)

    # Diagnostic-only: surfaces where CMake's FindVulkan resolved the loader.
    find_package(Vulkan QUIET)

    # Configure the in-tree NCNN as a static lib. Vulkan GPU support is ON by
    # default; the macOS x86_64 cross-build sets WMR_NCNN_VULKAN=OFF (CPU-only
    # AI) because on APPLE NCNN's simplevk does STATIC Vulkan linkage and needs
    # a build-time libvulkan — but there is no x86_64 Vulkan dylib on the arm64
    # runner to link against. (Linux/Windows use simplevk's runtime dlopen
    # fallback, so they keep Vulkan with no build-time loader.) Cache knobs are
    # set BEFORE add_subdirectory so NCNN picks them up.
    option(WMR_NCNN_VULKAN "Build NCNN with Vulkan GPU support (OFF = CPU-only AI denoise)" ON)
    set(NCNN_VULKAN ${WMR_NCNN_VULKAN} CACHE BOOL "" FORCE)
    set(NCNN_SHARED_LIB OFF CACHE BOOL "" FORCE)
    set(NCNN_OPENMP OFF CACHE BOOL "" FORCE)
    set(NCNN_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(NCNN_BUILD_BENCHMARK OFF CACHE BOOL "" FORCE)
    set(NCNN_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(NCNN_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
    set(NCNN_ENABLE_LTO OFF CACHE BOOL "" FORCE)
    add_subdirectory(${CMAKE_SOURCE_DIR}/external/ncnn/ncnn-20260113-src ncnn)

    target_sources(${PROJECT_NAME} PRIVATE
        src/core/ai_denoise.cpp
        src/core/ai_denoise_model.cpp
    )

    if(TARGET volk::volk)
        set(WMR_VOLK_TARGET volk::volk)
    else()
        set(WMR_VOLK_TARGET volk)
    endif()

    target_link_libraries(${PROJECT_NAME} PRIVATE ncnn ${WMR_VOLK_TARGET})
    target_compile_definitions(${PROJECT_NAME} PRIVATE WMR_AI_DENOISE=1)
endif()

# MI-GAN inpainter (ONNX Runtime, CPU) for NotebookLM intricate backgrounds — the
# DEFAULT intricate-scene method (no user flag; uniform scenes use NS). OFF by
# default keeps the lean dev build ORT-free. Rather than the vcpkg onnxruntime
# port (heavy source build -> threatens the Windows 6 h CI cap), the OFFICIAL
# ONNX Runtime prebuilt for the host platform is fetched into the build tree at
# configure time (file(DOWNLOAD) + SHA256) and exposed as an IMPORTED shared-lib
# target. This keeps ORT out of the CI build path entirely (no build-time hit)
# and pins a known-good version (1.27.1). NOTE: ORT dropped osx-x86_64 prebuilts
# after v1.23.0, so the macOS Intel cross-build sets WMR_BUILD_AI_MIGAN=OFF
# (MI-GAN unavailable there; the complexity gate falls back to NS). The model
# (assets/migan_pipeline_v2.onnx) is resolved by MiganInpainter relative to the
# executable at runtime.
option(WMR_BUILD_AI_MIGAN "Build MI-GAN inpainter for NotebookLM intricate backgrounds (CoreML on macOS, ONNX Runtime on Linux/Windows)" OFF)
if(WMR_BUILD_AI_MIGAN)
  if(APPLE)
    # ---- macOS: native CoreML (replaces ORT). CoreML is a system framework (no
    # vendored lib) and the .mlpackage is arch-neutral, so this enables BOTH
    # arm64 and x86_64 — Intel Macs (previously MI-GAN-OFF) gain MI-GAN. ~28 ms
    # /frame on the ANE (vs ORT-CPU ~225 ms; A/B-verified Δ1.9/255). ----
    enable_language(OBJCXX)
    find_library(COREML_LIB CoreML REQUIRED)
    find_library(FOUNDATION_LIB Foundation REQUIRED)
    target_sources(${PROJECT_NAME} PRIVATE src/core/migan_coreml_inpainter.mm)
    target_link_libraries(${PROJECT_NAME} PRIVATE ${COREML_LIB} ${FOUNDATION_LIB})
    target_compile_definitions(${PROJECT_NAME} PRIVATE WMR_AI_MIGAN=1 WMR_AI_MIGAN_COREML=1)

    # Ship the .mlpackage DIRECTORY next to the binary (copy_directory — the model
    # is a multi-file bundle, not a single file; copy_if_different won't work).
    set(MIGAN_MLPACKAGE "${CMAKE_SOURCE_DIR}/assets/migan_512_places2_fp16.mlpackage")
    if(EXISTS "${MIGAN_MLPACKAGE}")
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${MIGAN_MLPACKAGE}"
                "$<TARGET_FILE_DIR:${PROJECT_NAME}>/migan_512_places2_fp16.mlpackage")
    endif()
  else()
    # ---- Linux/Windows: ONNX Runtime CPU (unchanged). ----
    set(ORT_VERSION "1.27.1")
    set(ORT_HASH_linux-x64 "25b1ef1fea1acd210d63f8f24dc870ad6e077795ce1f54876252c6d3803c15af")
    set(ORT_HASH_win-x64   "2e00414a63fdef0914cd5a5ede6c707844878e0c08e1b6693842f0451b2df2a1")

    if(WIN32)
        set(ORT_PLATFORM "win-x64")
        set(ORT_ARCHIVE "onnxruntime-${ORT_PLATFORM}-${ORT_VERSION}.zip")
        set(ORT_LIBFILE "lib/onnxruntime.dll")
        set(ORT_IMPLIB "lib/onnxruntime.lib")
    else()
        set(ORT_PLATFORM "linux-x64")
        set(ORT_ARCHIVE "onnxruntime-${ORT_PLATFORM}-${ORT_VERSION}.tgz")
        set(ORT_LIBFILE "lib/libonnxruntime.so")      # symlink -> .so.1 -> .so.1.27.1
        set(ORT_IMPLIB "")
    endif()

    set(ORT_ROOT "${CMAKE_BINARY_DIR}/onnxruntime-${ORT_PLATFORM}-${ORT_VERSION}")
    set(ORT_STAMP "${ORT_ROOT}/.ort.stamp")
    if(NOT EXISTS "${ORT_STAMP}")
        set(ORT_URL "https://github.com/microsoft/onnxruntime/releases/download/v${ORT_VERSION}/${ORT_ARCHIVE}")
        message(STATUS "Fetching ONNX Runtime ${ORT_VERSION} (${ORT_PLATFORM})...")
        file(DOWNLOAD "${ORT_URL}" "${CMAKE_BINARY_DIR}/${ORT_ARCHIVE}"
             STATUS ort_dl_status SHOW_PROGRESS
             EXPECTED_HASH "SHA256=${ORT_HASH_${ORT_PLATFORM}}")
        list(GET ort_dl_status 0 ort_dl_rc)
        if(ort_dl_rc)
            list(GET ort_dl_status 1 ort_dl_msg)
            message(FATAL_ERROR "ONNX Runtime download failed: ${ort_dl_msg}")
        endif()
        file(ARCHIVE_EXTRACT INPUT "${CMAKE_BINARY_DIR}/${ORT_ARCHIVE}" DESTINATION "${ORT_ROOT}.extract")
        file(REMOVE_RECURSE "${ORT_ROOT}")
        file(RENAME "${ORT_ROOT}.extract/onnxruntime-${ORT_PLATFORM}-${ORT_VERSION}" "${ORT_ROOT}")
        file(REMOVE_RECURSE "${ORT_ROOT}.extract")
        file(WRITE "${ORT_STAMP}" "${ORT_VERSION}\n")
    endif()

    add_library(wmr_ort SHARED IMPORTED)
    set_target_properties(wmr_ort PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${ORT_ROOT}/include"
        IMPORTED_LOCATION "${ORT_ROOT}/${ORT_LIBFILE}")
    if(ORT_IMPLIB)
        set_property(TARGET wmr_ort APPEND PROPERTY IMPORTED_IMPLIB "${ORT_ROOT}/${ORT_IMPLIB}")
    endif()

    target_sources(${PROJECT_NAME} PRIVATE src/core/migan_inpainter.cpp)
    target_link_libraries(${PROJECT_NAME} PRIVATE wmr_ort)
    # Let a local dev build find the ORT shared lib from the build tree at runtime.
    set_property(TARGET ${PROJECT_NAME} APPEND PROPERTY BUILD_RPATH "${ORT_ROOT}/lib")
    if(WIN32)
        # Windows resolves the DLL from the exe dir; co-locate it post-build so dev
        # runs + the CI smoke (build/wmr.exe) load onnxruntime.dll. (Linux finds it
        # via BUILD_RPATH.)
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${ORT_ROOT}/lib/onnxruntime.dll" "$<TARGET_FILE_DIR:${PROJECT_NAME}>/onnxruntime.dll")
    endif()
    target_compile_definitions(${PROJECT_NAME} PRIVATE WMR_AI_MIGAN=1)

    # Ship the MI-GAN model next to the binary when it is present in assets/ so a
    # dev build runs without the WMR_MIGAN_MODEL env override.
    if(EXISTS "${CMAKE_SOURCE_DIR}/assets/migan_pipeline_v2.onnx")
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_SOURCE_DIR}/assets/migan_pipeline_v2.onnx"
                "$<TARGET_FILE_DIR:${PROJECT_NAME}>/migan_pipeline_v2.onnx")
    endif()
  endif()
endif()

# SynthID diffusion-regen (SDXL img2img via leejet/stable-diffusion.cpp) — opt-in.
# OFF by default keeps the lean build stable-diffusion/ggml/curl-free. Must run
# BEFORE add_subdirectory(tests) so the stable-diffusion target exists when the
# tests mirror this block.
option(WMR_BUILD_REGEN "Build SynthID diffusion-regen (stable-diffusion.cpp SDXL img2img)" OFF)
# CPU-only regen: force every stable-diffusion.cpp GPU backend off (CUDA, Vulkan,
# Metal, OpenCL). For CI legs that have no GPU toolchain (the ubuntu/windows
# runners, and the macOS x86_64 cross-build): Vulkan needs the loader + glslc
# (absent on the ubuntu runner), sdcpp-on-MSVC was never CI-validated with a GPU
# backend, and Metal does not cross-compile to x86_64. CI can only smoke the CPU
# path anyway (no usable GPU on the runners), so CPU-only is the green
# cross-platform default; the release binary still runs `--synthid-attack regen`
# (CPU; slow but correct). GPU backends for faster regen are an out-of-band /
# real-hardware follow-up.
option(WMR_REGEN_CPU_ONLY "Force the regen backend to CPU-only (no CUDA/Vulkan/Metal/OpenCL); for CI legs without a GPU toolchain" OFF)
if(WMR_BUILD_REGEN)
    set(SD_SUBMODULE "${CMAKE_SOURCE_DIR}/external/stable-diffusion.cpp")
    if(NOT EXISTS "${SD_SUBMODULE}/CMakeLists.txt")
        message(FATAL_ERROR "stable-diffusion.cpp submodule missing. Run: git submodule update --init --recursive external/stable-diffusion.cpp")
    endif()

    # Pick exactly one backend per platform to COMPILE IN (each sets the matching
    # GGML_*). The RUNTIME backend string is left EMPTY (auto): per upstream
    # docs/backend.md, stable-diffusion.cpp then selects GPU -> integrated GPU ->
    # CPU on its own, so a box with no usable GPU gracefully runs on CPU without us
    # guessing a device name like "cuda0"/"vulkan0". An explicit override is handled
    # by regen_backend_string (regen_backend.cpp); the default is empty/auto.
    if(WMR_REGEN_CPU_ONLY)
        set(SD_CUDA   OFF CACHE BOOL "" FORCE)
        set(SD_VULKAN OFF CACHE BOOL "" FORCE)
        set(SD_METAL  OFF CACHE BOOL "" FORCE)
        set(SD_OPENCL OFF CACHE BOOL "" FORCE)
        # sdcpp's SD_* -> GGML_* mapping only ENABLES ggml backends (if(SD_METAL)
        # set(GGML_METAL ON)); it never disables them. ggml then independently
        # defaults GGML_METAL=ON on APPLE (and would default Vulkan/CUDA on their
        # respective hosts), so SD_METAL=OFF alone leaves the Metal backend built.
        # Force the GGML_* defaults off too so CPU-only is real, not just "no
        # sdcpp-selected backend".
        set(GGML_CUDA   OFF CACHE BOOL "" FORCE)
        set(GGML_VULKAN OFF CACHE BOOL "" FORCE)
        set(GGML_METAL  OFF CACHE BOOL "" FORCE)
        set(GGML_OPENCL OFF CACHE BOOL "" FORCE)
    elseif(APPLE)
        set(SD_METAL  ON  CACHE BOOL "" FORCE)
        set(SD_CUDA   OFF CACHE BOOL "" FORCE)
        set(SD_VULKAN OFF CACHE BOOL "" FORCE)
    else()
        # linux/windows: compile CUDA if the toolkit is visible, else Vulkan.
        find_program(NVCC nvcc)
        if(NVCC)
            set(SD_CUDA   ON  CACHE BOOL "" FORCE)
            set(SD_VULKAN OFF CACHE BOOL "" FORCE)
        else()
            set(SD_CUDA   OFF CACHE BOOL "" FORCE)
            set(SD_VULKAN ON  CACHE BOOL "" FORCE)
        endif()
        set(SD_METAL OFF CACHE BOOL "" FORCE)
    endif()

    # Portable ggml-cpu ISA baseline (ON by default): ggml defaults GGML_NATIVE=ON,
    # which probes the build host CPU (FindSIMD.cmake on MSVC -> /arch:AVX512 on
    # GitHub Actions runners; -march=native on GCC/Clang). Binaries built with
    # AVX-512 crash immediately with STATUS_ILLEGAL_INSTRUCTION / SIGILL on any
    # consumer CPU lacking AVX-512 (GitHub issues #6, #7, #8). Disabling
    # GGML_NATIVE and pinning an x86-64-v3 (AVX2+FMA+F16C+BMI2) baseline on
    # x86_64 and ARMv8.2-A+dotprod+fp16 (Apple M1 baseline) on arm64 keeps the
    # single-binary static build fast and portable across machines. Local source
    # builders who want host-native instructions (e.g. AVX-512) can opt in via
    # -DWMR_REGEN_PORTABLE=OFF.
    option(WMR_REGEN_PORTABLE "Build ggml-cpu with a portable baseline ISA (AVX2 on x86_64, ARMv8.2+dotprod+fp16 on arm64; no AVX-512 / -march=native)" ON)
    if(WMR_REGEN_PORTABLE)
        set(GGML_NATIVE      OFF CACHE BOOL "" FORCE)
        set(GGML_SSE42       ON  CACHE BOOL "" FORCE)
        set(GGML_AVX         ON  CACHE BOOL "" FORCE)
        set(GGML_AVX2        ON  CACHE BOOL "" FORCE)
        set(GGML_BMI2        ON  CACHE BOOL "" FORCE)
        set(GGML_FMA         ON  CACHE BOOL "" FORCE)
        set(GGML_F16C        ON  CACHE BOOL "" FORCE)
        set(GGML_AVX_VNNI    OFF CACHE BOOL "" FORCE)
        set(GGML_AVX512      OFF CACHE BOOL "" FORCE)
        set(GGML_AVX512_VBMI OFF CACHE BOOL "" FORCE)
        set(GGML_AVX512_VNNI OFF CACHE BOOL "" FORCE)
        set(GGML_AVX512_BF16 OFF CACHE BOOL "" FORCE)
        set(GGML_AMX_TILE    OFF CACHE BOOL "" FORCE)
        set(GGML_AMX_INT8    OFF CACHE BOOL "" FORCE)
        set(GGML_AMX_BF16    OFF CACHE BOOL "" FORCE)
        set(_wmr_target_arch "${CMAKE_SYSTEM_PROCESSOR}")
        if(APPLE AND CMAKE_OSX_ARCHITECTURES)
            set(_wmr_target_arch "${CMAKE_OSX_ARCHITECTURES}")
        endif()
        if(_wmr_target_arch MATCHES "^(arm64|aarch64|ARM64)$")
            set(GGML_CPU_ARM_ARCH "armv8.2-a+dotprod+fp16" CACHE STRING "" FORCE)
            message(STATUS "Regen: portable CPU baseline -> GGML_NATIVE OFF, ARMv8.2-A+dotprod+fp16")
        else()
            message(STATUS "Regen: portable CPU baseline -> GGML_NATIVE OFF, AVX2/FMA/F16C/BMI2 (no AVX-512)")
        endif()
    elseif(APPLE AND CMAKE_OSX_ARCHITECTURES)
        # macOS cross-arch build (x86_64 on an arm64 host): ggml's GGML_NATIVE host-cpu
        # probe runs the HOST compiler with -mcpu=native, extracts the HOST flag
        # (-mcpu=apple-m1), then feeds it to the TARGET x86_64 compile, which the x86_64
        # compiler rejects ("unknown target CPU 'apple-m1'"). Disable the probe whenever
        # the target arch is not the host arch even when WMR_REGEN_PORTABLE=OFF.
        list(FIND CMAKE_OSX_ARCHITECTURES "${CMAKE_HOST_SYSTEM_PROCESSOR}" _wmr_regen_host_arch_idx)
        if(_wmr_regen_host_arch_idx EQUAL -1)
            set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
            message(STATUS "Regen: macOS cross-arch build -> GGML_NATIVE OFF (avoids the host-cpu -mcpu probe)")
        endif()
    endif()

    set(SD_BUILD_EXAMPLES    OFF CACHE BOOL "" FORCE)
    set(SD_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(SD_WEBP              OFF CACHE BOOL "" FORCE)
    set(SD_WEBM              OFF CACHE BOOL "" FORCE)

    # ggml + stable-diffusion are C11 (target_compile_features c_std_11); the
    # top-level project() declares only CXX. enable_language(C) here (mirroring
    # the MI-GAN block's enable_language(OBJCXX)) so the C compiler + its feature
    # set is known before add_subdirectory pulls in ggml.
    enable_language(C)

    # MSVC: sdcpp's src/stable-diffusion.cpp is a very large translation unit that
    # exceeds the default COFF section count -> fatal error C1128 ("number of
    # sections exceeded object file format limit: compile with /bigobj"). /bigobj
    # raises the limit and is harmless on smaller TUs. Set on CMAKE_*_FLAGS BEFORE
    # add_subdirectory so the ggml + stable-diffusion targets inherit it.
    if(MSVC)
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /bigobj")
        set(CMAKE_C_FLAGS  "${CMAKE_C_FLAGS} /bigobj")
    endif()

    add_subdirectory(${SD_SUBMODULE} stable-diffusion)

    # Vendored kissfft (BSD-3-Clause) for the regen detail-restoration 2D FFT.
    # Floating-point build (default kiss_fft_scalar = float); the inverse is NOT
    # scaled by 1/N internally, regen_restore.cpp applies 1/N to match numpy. The
    # C sources compile under the C standard already enabled by the regen block's
    # enable_language(C) above. A small STATIC library keeps the C/C++ boundary
    # clean and lets MSVC pick up /bigobj-free C flags from the parent scope.
    add_library(kissfft STATIC
        external/kissfft/kiss_fft.c
        external/kissfft/kiss_fftnd.c
    )
    target_include_directories(kissfft PUBLIC external/kissfft)
    if(MSVC)
        target_compile_options(kissfft PRIVATE /W1)  # kissfft is clean C; /W4 is noisy on it
    else()
        target_compile_options(kissfft PRIVATE -w)   # silence kissfft's own warnings
    endif()

    find_package(CURL REQUIRED)
    find_package(OpenSSL REQUIRED)
    # Task 1's link probe (tests/unit/regen_link_probe.cpp) proved the vendor links;
    # it stays on disk but is no longer compiled into wmr. The 4 feature sources are
    # APPENDED one-per-task in Tasks 2-5. Do NOT list files that do not exist yet.
    target_sources(${PROJECT_NAME} PRIVATE
        src/core/regen_backend.cpp
        src/core/regen_tiling.cpp
        src/core/model_downloader.cpp
        src/core/regenerator.cpp
        src/core/regen_restore.cpp
    )
    target_link_libraries(${PROJECT_NAME} PRIVATE stable-diffusion CURL::libcurl OpenSSL::Crypto kissfft)
    target_compile_definitions(${PROJECT_NAME} PRIVATE WMR_BUILD_REGEN=1)
endif()

# CoreML SDXL img2img (Euler scheduler + pipeline, macOS only) — opt-in. OFF by
# default keeps the lean build Accelerate-free (the flag requires APPLE).
# Runs BEFORE add_subdirectory(tests) so the tests mirror block sees the flag.
option(WMR_BUILD_AI_COREML_SD "Build CoreML SDXL img2img pipeline (macOS only)" OFF)
if(WMR_BUILD_AI_COREML_SD)
    if(NOT APPLE)
        message(FATAL_ERROR "WMR_BUILD_AI_COREML_SD is macOS-only (requires Accelerate framework)")
    endif()

    # Find frameworks
    find_library(ACCELERATE_LIB Accelerate REQUIRED)
    find_library(COREML_LIB CoreML REQUIRED)
    find_library(FOUNDATION_LIB Foundation REQUIRED)

    target_sources(${PROJECT_NAME} PRIVATE
        src/core/coreml_sd_scheduler.cpp
        src/core/coreml_sd_pipeline.mm
        src/core/coreml_sd_model_fetch.cpp
        src/core/coreml_cache.cpp
    )
    target_link_libraries(${PROJECT_NAME} PRIVATE ${ACCELERATE_LIB} ${COREML_LIB} ${FOUNDATION_LIB})
    target_compile_definitions(${PROJECT_NAME} PRIVATE WMR_BUILD_AI_COREML_SD=1)
endif()

# Update check (notify-only). Runs BEFORE add_subdirectory(tests) so the tests
# mirror block below sees the cached option.
option(WMR_UPDATE_CHECK "Check for a newer wmr release on startup (notify-only)" ON)
if(WMR_UPDATE_CHECK)
    find_package(CURL REQUIRED)
    # paths.cpp lives in the top-level SOURCES list (ungated; regen also uses
    # it), so it is NOT listed here again (would be a duplicate-source error).
    target_sources(${PROJECT_NAME} PRIVATE src/core/update_check.cpp)
    target_link_libraries(${PROJECT_NAME} PRIVATE CURL::libcurl)
    target_compile_definitions(${PROJECT_NAME} PRIVATE WMR_UPDATE_CHECK=1)
endif()

# Embedded local web UI (wmr gui / no-args). Runs BEFORE add_subdirectory(tests)
# so the tests mirror block below sees the cached option. Header-only vendored
# deps: no vcpkg.json change, seconds of compile per leg.
option(WMR_BUILD_GUI "Embedded local web UI (graphical mode)" ON)
if(WMR_BUILD_GUI)
    target_include_directories(${PROJECT_NAME} PRIVATE
        ${CMAKE_SOURCE_DIR}/external/httplib
        ${CMAKE_SOURCE_DIR}/external/json
    )
    target_sources(${PROJECT_NAME} PRIVATE
        src/gui/gui_build.cpp
        src/gui/security.cpp
        src/gui/http_server.cpp
        src/gui/browser.cpp
        src/gui/image_sniff.cpp
        src/gui/run_dir.cpp
        src/gui/jobs.cpp
        src/gui/options.cpp
        src/gui/api.cpp
        src/gui/embedded_ui.cpp
        src/gui/launch.cpp
        src/gui/update.cpp
    )
    target_compile_definitions(${PROJECT_NAME} PRIVATE WMR_BUILD_GUI=1)
    if(WIN32)
        # ShellExecuteW (browser launch) + BCryptGenRandom (CSPRNG; no auto-link pragma)
        target_link_libraries(${PROJECT_NAME} PRIVATE shell32 bcrypt)
    endif()
endif()

# Tests
option(WMR_BUILD_TESTS "Build test suite" ON)
if(WMR_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
