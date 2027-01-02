# ==============================================================================
# Section 1: Project, Language Standard & Independent Feature Options
# ==============================================================================
# Important: The Basis Universal encoder and transcoder libraries must be compiled with -fno-strict-aliasing (MSVC's default, and also the Linux kernel).
# It should also work without this option, but we do not test with it.
cmake_minimum_required(VERSION 3.20)

# Keep in sync with BASISU_TOOL_VERSION in basisu_tool.cpp.
project(basisu VERSION 3.0.0 LANGUAGES C CXX)

add_compile_definitions($<$<CONFIG:Debug>:_DEBUG=1> $<$<CONFIG:Debug>:DEBUG=1>)

if (CMAKE_SYSTEM_NAME STREQUAL "WASI")
    set(BASISU_BUILD_WASM TRUE)
else()
    set(BASISU_BUILD_WASM FALSE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(_basisu_is_top_level TRUE)
else()
    set(_basisu_is_top_level FALSE)
endif()

set(_basisu_default_build_tests ON)
if (DEFINED BUILD_TESTING AND NOT BUILD_TESTING)
    set(_basisu_default_build_tests OFF)
endif()

option(BASISU_STATIC "static linking" FALSE)
option(BASISU_SAN "sanitize" FALSE)
option(BASISU_EXAMPLES "build examples" TRUE)
option(BASISU_BUILD_TESTS "Build internal test executables (basisu_test, basisu_api_test)" ${_basisu_default_build_tests})
option(BASISU_STRIP "Strip Release CLI executables post-build on Unix" ON)
option(BASISU_INSTALL "Generate install rules for CLI tools" ${_basisu_is_top_level})
option(BASISU_WASM_THREADING "Enable WASI threading support" OFF)
option(BASISU_BUILD_PYTHON "Build native Python module via pybind11" OFF)
option(BASISU_DISABLE_ANDROID_ASTC_DECOMP "Disable Android ASTC decompressor" OFF)
option(BASISU_SUPPORT_XUASTC_LDR_LRDO "Enable the XUASTC LDR lossy RDO supercompressor (the XUASTC RDO level) in the encoder" TRUE)
option(BASISU_SUPPORT_WEBP "Support .WEBP source images (Wuffs WEBP/VP8 modules, ~80 KB)" TRUE)
option(BASISU_SUPPORT_FPNG "Use fpng2 as the default fast PNG writer (falls back to miniz when OFF)" ON)
# The transcoder's image API (basist::image_transcoder; raw RGBA input needs no decoder). ON by default; OFF compiles it out
# and disables Wuffs automatically (LIBJPEG/LIBJXL must also be OFF).
# ON adds no define, so the source's default applies: on with BASISD_SUPPORT_XUASTC (default 1), off without it.
include(CMakeDependentOption)
option(BASISU_IMAGE_INPUT "Transcoder image API (raw RGBA input; files need a decoder below)" ON)
option(BASISU_HDR_IMAGE_INPUT "Transcoder HDR image API (raw float/half input)" ON)
# File decoders for the transcoder's image API, and the basisu_image tool:
# Wuffs (vendored in 3rdparty/wuffs) is ON by default whenever BASISU_IMAGE_INPUT is ON (and builds basisu_image);
# libjpeg-turbo and libjxl are external (fetched with git) and OFF by default.
cmake_dependent_option(BASISU_IMAGE_DECODER_WUFFS "Transcoder JPEG/PNG/WebP/QOI/TGA/BMP/GIF input via Wuffs (3rdparty/wuffs), and build the basisu_image tool" ON "BASISU_IMAGE_INPUT" OFF)
option(BASISU_IMAGE_DECODER_LIBJPEG "Transcoder JPEG input via libjpeg-turbo (fetched with git and built statically; not in this repo)" OFF)
option(BASISU_IMAGE_DECODER_LIBJXL "Transcoder JPEG XL input via libjxl (fetched with git and built statically; not in this repo)" OFF)
option(BASISU_ASTCG_SELF_TESTS "Compile internal astcg self-tests into basisu_encoder (~4,400 LOC)" OFF)
option(BASISU_DEFAULT_USE_FAST_METRICS "Default to fast SIMD/scalar LDR PSNR and PSNR-HVS/HVS-M metrics (ON=fast, OFF=original oracle)" ON)
option(BASISU_USE_SYSTEM_ZSTD "Use system/external libzstd instead of vendored zstd/zstd.c (requires Zstd >= 1.4.0)" OFF)

# .PNG/.TGA/.JPG/.QOI/.WEBP source images are always loaded with Wuffs (3rdparty/wuffs/wuffs-v0.4.c): the older loaders were removed.

# Executables go to the source tree's bin/ by default; pass -DCMAKE_RUNTIME_OUTPUT_DIRECTORY=<dir> to put them elsewhere.
if(NOT CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/bin)
endif()

# ==============================================================================
# Section 2: Single Canonical Target Architecture Detection
# ==============================================================================
# Computes one normalized set of target-architecture booleans used everywhere below
# (replacing the older scattered MSVC / Apple / GCC / AVX2 / NEON arch checks):
#   _basisu_is_x86        - Pure x86/x64 target (FALSE on ARM/ARM64EC/Universal/RISC-V/WASI/Emscripten)
#   _basisu_is_x64        - Pure 64-bit x86_64 target (always FALSE if CMAKE_SIZEOF_VOID_P == 4)
#   _basisu_has_x86_slice - _basisu_is_x86 OR Apple Universal containing an x86_64/i386 slice
#   _basisu_is_arm64      - Little-endian 64-bit ARM target (including Apple Universal w/ arm64; excludes ARM64EC/*_be/32-bit ARM)
#   _basisu_is_arm64ec    - Windows ARM64EC target (MSVC cl.exe or clang-cl)
#   _basisu_is_win_arm    - Any Windows ARM target (ARM64EC, native ARM64, 32-bit ARM/ARMV7/thumb, big-endian ARM)
#   _basisu_arch_label    - Concise label for the configure summary
# --- BEGIN PURE TARGET ARCHITECTURE DETECTION ---
function(_basisu_detect_target_arch
    in_msvc in_apple in_emscripten in_wasm in_sizeof_void_p
    in_sys_proc in_osx_archs in_msvc_cxx_arch in_msvc_c_arch
    in_gen_plat in_cxx_target in_c_target)

    set(_is_x86 FALSE)
    set(_is_x64 FALSE)
    set(_has_x86_slice FALSE)
    set(_is_arm64 FALSE)
    set(_is_arm64ec FALSE)
    set(_is_win_arm FALSE)
    set(_arch_label "unknown")

    if (in_wasm)
        set(_arch_label "wasi-wasm32")
    elseif (in_emscripten)
        set(_arch_label "emscripten-wasm32")
    elseif (in_msvc)
        string(TOLOWER "${in_msvc_cxx_arch}" _cxx_arch)
        string(TOLOWER "${in_msvc_c_arch}" _c_arch)
        string(TOLOWER "${in_gen_plat}" _gen_plat)
        string(TOLOWER "${in_sys_proc}" _sys_proc)
        string(TOLOWER "${in_cxx_target}" _cxx_target)
        string(TOLOWER "${in_c_target}" _c_target)

        set(_has_explicit_target FALSE)
        if (NOT "${_cxx_arch}" STREQUAL "" OR
            NOT "${_c_arch}" STREQUAL "" OR
            NOT "${_gen_plat}" STREQUAL "" OR
            NOT "${_cxx_target}" STREQUAL "" OR
            NOT "${_c_target}" STREQUAL "")
            set(_has_explicit_target TRUE)
        endif()

        # Windows ARM64EC (MSVC cl.exe or clang-cl)
        if (_cxx_arch MATCHES "^arm64ec" OR
            _c_arch MATCHES "^arm64ec" OR
            _gen_plat MATCHES "^arm64ec" OR
            _sys_proc MATCHES "^arm64ec$" OR
            _cxx_target MATCHES "^arm64ec" OR
            _c_target MATCHES "^arm64ec")
            set(_is_arm64ec TRUE)
        endif()

        # Native Windows ARM64 (little-endian; excludes ARM64EC and *_be).
        # Only fall back to CMAKE_SYSTEM_PROCESSOR when no explicit target variable is set,
        # so x64 cross-builds on a Windows ARM64 host keep SSE/AVX2.
        if (NOT _is_arm64ec)
            if (_cxx_arch MATCHES "^arm64$" OR
                _c_arch MATCHES "^arm64$" OR
                _gen_plat MATCHES "^arm64$" OR
                (_cxx_target MATCHES "^(aarch64|arm64|arm64e)([_-].*)?$" AND NOT _cxx_target MATCHES "^(aarch64|arm64)_be") OR
                (_c_target MATCHES "^(aarch64|arm64|arm64e)([_-].*)?$" AND NOT _c_target MATCHES "^(aarch64|arm64)_be") OR
                (NOT _has_explicit_target AND _sys_proc MATCHES "^(arm64|aarch64)$"))
                set(_is_arm64 TRUE)
            endif()
        endif()

        # Any Windows ARM target (ARM64EC, native ARM64, 32-bit ARM/ARMV7/thumb, or big-endian ARM)
        if (_is_arm64ec OR _is_arm64 OR
            _cxx_arch MATCHES "^(arm|aarch64)" OR
            _c_arch MATCHES "^(arm|aarch64)" OR
            _gen_plat MATCHES "^(arm|aarch64)" OR
            _cxx_target MATCHES "^(arm|aarch64|thumb)" OR
            _c_target MATCHES "^(arm|aarch64|thumb)" OR
            (NOT _has_explicit_target AND _sys_proc MATCHES "^(arm|aarch64)"))
            set(_is_win_arm TRUE)
        endif()

        # Positive x86/x64 detection (never blind negation of ARM, so IA64/MIPS/arm64_be stay scalar)
        if (NOT _is_win_arm)
            set(_x86_re "^(x86_64|amd64|x64|win32|i[3-6]86|x86)([_-].*)?$")
            if (_has_explicit_target)
                if (_cxx_arch MATCHES "${_x86_re}" OR
                    _c_arch MATCHES "${_x86_re}" OR
                    _gen_plat MATCHES "${_x86_re}" OR
                    _cxx_target MATCHES "${_x86_re}" OR
                    _c_target MATCHES "${_x86_re}")
                    set(_is_x86 TRUE)
                endif()
            elseif (_sys_proc STREQUAL "" OR _sys_proc MATCHES "${_x86_re}")
                set(_is_x86 TRUE)
            endif()
        endif()

        # Pure 64-bit x86_64 on MSVC
        if (_is_x86)
            if ("${in_sizeof_void_p}" STREQUAL "8")
                set(_is_x64 TRUE)
            elseif (NOT "${in_sizeof_void_p}" STREQUAL "4")
                if (_cxx_arch MATCHES "^(x64|amd64)$" OR
                    _c_arch MATCHES "^(x64|amd64)$" OR
                    _gen_plat MATCHES "^(x64|amd64)$" OR
                    _cxx_target MATCHES "^(x86_64|amd64)([_-].*)?$" OR
                    _c_target MATCHES "^(x86_64|amd64)([_-].*)?$")
                    set(_is_x64 TRUE)
                endif()
            endif()
        endif()

        if (_is_arm64ec)
            set(_arch_label "msvc-arm64ec")
        elseif (_is_arm64)
            set(_arch_label "msvc-arm64")
        elseif (_is_win_arm)
            set(_arch_label "msvc-arm")
        elseif (_is_x64)
            set(_arch_label "msvc-x64")
        elseif (_is_x86)
            set(_arch_label "msvc-x86")
        else()
            set(_arch_label "msvc-other")
        endif()
    elseif (in_apple AND NOT "${in_osx_archs}" STREQUAL "")
        # Apple explicit architectures (single-slice or Universal).
        # Preserves _is_arm64 on Universal builds (and Xcode macros) where transcoder/basisu.h gates x86_64 off at compile time.
        if ("${in_osx_archs}" MATCHES "^(x86_64|i386)$")
            set(_is_x86 TRUE)
        endif()
        if ("${in_osx_archs}" MATCHES "^x86_64$")
            set(_is_x64 TRUE)
        endif()
        if ("${in_osx_archs}" MATCHES "(^|;)(x86_64|i386)(;|$)")
            set(_has_x86_slice TRUE)
        endif()
        if ("${in_osx_archs}" MATCHES "(^|;)(arm64|arm64e|arm64_32)(;|$)" OR
            "${in_osx_archs}" MATCHES "\\$\\(" OR
            "${in_osx_archs}" MATCHES "\\$<")
            set(_is_arm64 TRUE)
        endif()
        set(_arch_label "apple(${in_osx_archs})")
    else()
        # Non-MSVC (Linux, BSD, MinGW, native Apple with empty CMAKE_OSX_ARCHITECTURES).
        # Prefer explicit compiler target triple over host/system processor.
        if (NOT "${in_cxx_target}" STREQUAL "")
            set(_arch_raw "${in_cxx_target}")
        elseif (NOT "${in_c_target}" STREQUAL "")
            set(_arch_raw "${in_c_target}")
        else()
            set(_arch_raw "${in_sys_proc}")
        endif()
        string(TOLOWER "${_arch_raw}" _arch)
        if (NOT "${_arch}" STREQUAL "")
            set(_arch_label "${_arch}")
        endif()

        if (_arch MATCHES "^(x86_64|amd64|i[3-6]86|x86)([_-].*)?$")
            set(_is_x86 TRUE)
        endif()
        if (_arch MATCHES "^(x86_64|amd64)([_-].*)?$" AND NOT "${in_sizeof_void_p}" STREQUAL "4")
            set(_is_x64 TRUE)
        endif()
        if ((_arch MATCHES "^(aarch64|arm64|arm64e|arm64_32)([_-].*)?$" AND
             NOT _arch MATCHES "^arm64ec" AND
             NOT _arch MATCHES "^(aarch64|arm64)_be") OR
            (_arch MATCHES "^armv8([_-]?a)?$" AND "${in_sizeof_void_p}" STREQUAL "8"))
            set(_is_arm64 TRUE)
        endif()
    endif()

    if (_is_x86)
        set(_has_x86_slice TRUE)
    endif()

    set(_basisu_is_x86 ${_is_x86} PARENT_SCOPE)
    set(_basisu_is_x64 ${_is_x64} PARENT_SCOPE)
    set(_basisu_has_x86_slice ${_has_x86_slice} PARENT_SCOPE)
    set(_basisu_is_arm64 ${_is_arm64} PARENT_SCOPE)
    set(_basisu_is_arm64ec ${_is_arm64ec} PARENT_SCOPE)
    set(_basisu_is_win_arm ${_is_win_arm} PARENT_SCOPE)
    set(_basisu_arch_label "${_arch_label}" PARENT_SCOPE)
endfunction()
# --- END PURE TARGET ARCHITECTURE DETECTION ---

_basisu_detect_target_arch(
    "${MSVC}" "${APPLE}" "${EMSCRIPTEN}" "${BASISU_BUILD_WASM}" "${CMAKE_SIZEOF_VOID_P}"
    "${CMAKE_SYSTEM_PROCESSOR}" "${CMAKE_OSX_ARCHITECTURES}"
    "${MSVC_CXX_ARCHITECTURE_ID}" "${MSVC_C_ARCHITECTURE_ID}"
    "${CMAKE_GENERATOR_PLATFORM}" "${CMAKE_CXX_COMPILER_TARGET}" "${CMAKE_C_COMPILER_TARGET}"
)

# ==============================================================================
# Section 3: Arch-Dependent Options, Legacy Remap & Option Validation
# ==============================================================================
# Default to SSE 4.1 enabled on pure x86/x64 (MSVC, Linux, macOS), and off on ARM/ARM64EC/RISC-V/WASM/universal builds.
if (_basisu_is_x86)
    option(BASISU_SSE "SSE 4.1 support" TRUE)
else()
    option(BASISU_SSE "SSE 4.1 support" FALSE)
endif()

# On non-MSVC, BASISU_BUILD_X64 is a cache option (enables -m32 when OFF on 64-bit x86_64);
# on MSVC, bitness is determined by the selected toolchain/generator platform and enforced below.
if (NOT MSVC)
    if (CMAKE_SIZEOF_VOID_P EQUAL 4)
        option(BASISU_BUILD_X64 "build 64-bit" FALSE)
    else()
        option(BASISU_BUILD_X64 "build 64-bit" TRUE)
    endif()
endif()

option(BASISU_AVX2 "AVX2 support in encoder (astcg, fast metrics, bc7e_scalar, and fpng2 AVX2/AVX-512; x64 only, requires BASISU_SSE)" TRUE)
option(BASISU_NEON "ARM64 NEON SIMD support across encoder and transcoder paths (BASISU_SUPPORT_NEON / BASISD_SUPPORT_NEON)" TRUE)
option(BASISU_MARCH_NATIVE "Optimize for build host native CPU (-march=native / -mcpu=native); overrides portable ISA flags and disables binary portability" FALSE)
option(BASISU_OPENCL "OpenCL support in encoder" FALSE)

# Old option to new (BASISU_ prefixed) automatic remapping.
# unset(${NEW}) clears any shadowing normal variable in add_subdirectory() callers under CMP0126=NEW.
foreach(pair
    "STATIC;BASISU_STATIC"
    "SAN;BASISU_SAN"
    "EXAMPLES;BASISU_EXAMPLES"
    "WASM_THREADING;BASISU_WASM_THREADING"
    "BUILD_PYTHON;BASISU_BUILD_PYTHON"
    "BUILD_X64;BASISU_BUILD_X64"
    "SSE;BASISU_SSE"
    "OPENCL;BASISU_OPENCL"
)
    list(GET pair 0 OLD)
    list(GET pair 1 NEW)

    if(DEFINED ${OLD})
        message(WARNING "[BASISU] Legacy option '${OLD}' is deprecated. Use '${NEW}' instead.")
        unset(${NEW})
        set(${NEW} "${${OLD}}" CACHE BOOL "" FORCE)
    endif()
endforeach()

# On MSVC, enforce toolchain-determined BASISU_BUILD_X64 after legacy remap so a conflicting
# -DBUILD_X64=OFF or -DBASISU_BUILD_X64=OFF cannot mismatch OpenCL64.lib / OpenCL.lib or AVX2.
if (MSVC)
    if ("${CMAKE_SIZEOF_VOID_P}" STREQUAL "8" OR
        (NOT "${CMAKE_SIZEOF_VOID_P}" STREQUAL "4" AND (_basisu_is_x64 OR _basisu_is_arm64 OR _basisu_is_arm64ec)))
        set(_basisu_msvc_x64 1)
    else()
        set(_basisu_msvc_x64 0)
    endif()
    if (DEFINED BASISU_BUILD_X64 AND ((_basisu_msvc_x64 AND NOT BASISU_BUILD_X64) OR (NOT _basisu_msvc_x64 AND BASISU_BUILD_X64)))
        message(WARNING "[BASISU] BASISU_BUILD_X64 is determined by the MSVC toolchain/platform (CMAKE_SIZEOF_VOID_P=${CMAKE_SIZEOF_VOID_P}); ignoring conflicting override and using ${_basisu_msvc_x64}.")
        unset(BASISU_BUILD_X64 CACHE)
    elseif (DEFINED BUILD_X64)
        unset(BASISU_BUILD_X64 CACHE)
    endif()
    set(BASISU_BUILD_X64 ${_basisu_msvc_x64})
endif()

set(_basisu_sse_requested "${BASISU_SSE}")

# WASI clamping runs before the non-x86 BASISU_SSE warning so WASI builds stay quiet if SSE was set.
if (BASISU_BUILD_WASM)
    message(STATUS "Configuring for WASM (WASI-SDK)")

    # WASM is always 32-bit and cannot use SSE/AVX2/NEON, OpenCL, static linking, or sanitizers.
    foreach(_wasm_off_var BASISU_BUILD_X64 BASISU_SSE BASISU_AVX2 BASISU_NEON BASISU_OPENCL BASISU_STATIC BASISU_SAN)
        unset(${_wasm_off_var})
        set(${_wasm_off_var} OFF CACHE BOOL "" FORCE)
    endforeach()
endif()

if (BASISU_USE_SYSTEM_ZSTD AND (BASISU_BUILD_WASM OR EMSCRIPTEN))
    message(FATAL_ERROR "[BASISU] BASISU_USE_SYSTEM_ZSTD=ON is not supported for WASI/Emscripten WASM builds; use the vendored zstd/zstd.c.")
endif()

# SSE 4.1 is x86/x64 only: disable with a warning on ARM, ARM64EC, RISC-V, Apple Universal, or Emscripten.
if (BASISU_SSE AND NOT _basisu_is_x86)
    message(WARNING "[BASISU] BASISU_SSE=ON is x86/x64 only (SSE 4.1); disabling it for this target (${_basisu_arch_label}).")
    unset(BASISU_SSE)
    set(BASISU_SSE OFF CACHE BOOL "SSE 4.1 support" FORCE)
endif()

# Windows ARM (both native ARM64/ARM and ARM64EC): OpenCL is unsupported on Windows ARM, so disable BASISU_OPENCL with a warning.
if (MSVC AND _basisu_is_win_arm AND BASISU_OPENCL)
    message(WARNING "[BASISU] BASISU_OPENCL=ON is not supported for Windows ARM/ARM64EC builds; disabling it.")
    unset(BASISU_OPENCL)
    set(BASISU_OPENCL OFF CACHE BOOL "OpenCL support in encoder" FORCE)
endif()

if (MSVC AND BASISU_SAN)
    message(FATAL_ERROR "[BASISU] BASISU_SAN=ON is not supported in this CMakeLists.txt on MSVC (pass /fsanitize=address manually if desired).")
endif()

# Only pass -m32 when targeting 32-bit x86 from a 64-bit x86_64 GCC/Clang toolchain (never on ARM/RISC-V/WASI/Emscripten/MSVC/Apple explicit archs).
set(_basisu_use_m32 FALSE)
if (NOT MSVC AND NOT EMSCRIPTEN AND NOT BASISU_BUILD_WASM AND NOT (APPLE AND CMAKE_OSX_ARCHITECTURES) AND NOT BASISU_BUILD_X64 AND _basisu_is_x86 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(_basisu_use_m32 TRUE)
endif()

# ==============================================================================
# Section 4: Effective SIMD Resolution, Build Setup & Configuration Summary
# ==============================================================================
set(BASISU_ACTUAL_SSE 0)
if (BASISU_SSE AND _basisu_is_x86)
    set(BASISU_ACTUAL_SSE 1)
endif()

set(BASISU_ACTUAL_AVX2 0)
if (BASISU_ACTUAL_SSE AND BASISU_AVX2 AND _basisu_is_x64 AND BASISU_BUILD_X64)
    set(BASISU_ACTUAL_AVX2 1)
endif()

set(BASISU_ACTUAL_NEON 0)
if (BASISU_NEON AND _basisu_is_arm64)
    set(BASISU_ACTUAL_NEON 1)
endif()

message("Initial CMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}")
message("Initial BASISU_BUILD_X64=${BASISU_BUILD_X64}")
message("Initial BASISU_BUILD_WASM=${BASISU_BUILD_WASM}")
message("Initial BASISU_WASM_THREADING=${BASISU_WASM_THREADING}")
message("Initial BASISU_BUILD_PYTHON=${BASISU_BUILD_PYTHON}")
message("Initial BASISU_SSE=${BASISU_SSE}")
message("Initial BASISU_AVX2=${BASISU_AVX2}")
message("Initial BASISU_NEON=${BASISU_NEON}")
message("Initial BASISU_MARCH_NATIVE=${BASISU_MARCH_NATIVE}")
message("Initial BASISU_OPENCL=${BASISU_OPENCL}")
message("Initial BASISU_SAN=${BASISU_SAN}")
message("Initial BASISU_EXAMPLES=${BASISU_EXAMPLES}")
message("Initial BASISU_BUILD_TESTS=${BASISU_BUILD_TESTS}")
message("Initial BASISU_STRIP=${BASISU_STRIP}")
message("Initial BASISU_INSTALL=${BASISU_INSTALL}")
message("Initial BASISU_DISABLE_ANDROID_ASTC_DECOMP=${BASISU_DISABLE_ANDROID_ASTC_DECOMP}")
message("Initial BASISU_SUPPORT_XUASTC_LDR_LRDO=${BASISU_SUPPORT_XUASTC_LDR_LRDO}")
message("Initial BASISU_SUPPORT_FPNG=${BASISU_SUPPORT_FPNG}")
message("Initial BASISU_USE_SYSTEM_ZSTD=${BASISU_USE_SYSTEM_ZSTD}")

if (MSVC AND BASISU_BUILD_PYTHON AND NOT BASISU_BUILD_WASM)
    # Python builds link the MSVC runtime statically: the .pyd modules then need no VC++ redistributable and can't crash on an older
    # msvcp140.dll the process already loaded (VS 2022 17.10+ std::mutex). It applies to every target in this build (basisu_python links
    # basisu_encoder, shared with the executables, and both sides of a link must use the same runtime), so it's only set for Python builds,
    # which use their own build directory (build_python_win.bat). Must be set before any target is created.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

if ((NOT MSVC) AND BASISU_OPENCL)
    # With MSVC builds we use the Khronos lib/include files in the project's "OpenCL" directory, to completely avoid requiring fiddly to install vendor SDK's.
    # Otherwise we use the system's (if any).
    find_package(OpenCL)
    message(STATUS "OpenCL found: ${OPENCL_FOUND}")
    message(STATUS "OpenCL includes: ${OpenCL_INCLUDE_DIRS}")
    message(STATUS "OpenCL libraries: ${OpenCL_LIBRARIES}")
endif()

get_property(_basisu_is_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if (NOT _basisu_is_multi_config AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

if (_basisu_is_multi_config)
    message("${PROJECT_NAME} build type: multi-config")
else()
    message("${PROJECT_NAME} build type: ${CMAKE_BUILD_TYPE}")
endif()
message("Target architecture: ${_basisu_arch_label} (x86=${_basisu_is_x86}, x64=${_basisu_is_x64}, arm64=${_basisu_is_arm64}, arm64ec=${_basisu_is_arm64ec})")

if (BASISU_BUILD_X64)
    message("Building 64-bit")
else()
    message("Building 32-bit")
endif()

if (BASISU_ACTUAL_SSE)
    message("SSE enabled (requested=${_basisu_sse_requested}, effective=1)")
else()
    message("SSE disabled (requested=${_basisu_sse_requested}, effective=0)")
endif()

if (BASISU_ACTUAL_AVX2)
    message("AVX2 enabled (per-file for astcg, fast metrics & bc7e, plus fpng2 runtime-dispatched AVX2/AVX-512; requested=${BASISU_AVX2}, effective=1)")
else()
    message("AVX2 disabled (requested=${BASISU_AVX2}, effective=0)")
endif()

if (BASISU_ACTUAL_NEON)
    message("NEON enabled (requested=${BASISU_NEON}, effective=1)")
else()
    message("NEON disabled (requested=${BASISU_NEON}, effective=0)")
endif()

# Native host CPU optimization (opt-in, OFF by default; disables binary portability to older CPUs).
set(_basisu_march_native_active FALSE)
set(_basisu_march_native_flag "")
if (BASISU_MARCH_NATIVE)
    string(TOLOWER "${CMAKE_HOST_SYSTEM_PROCESSOR}" _basisu_host_proc)
    set(_basisu_host_is_arm64 FALSE)
    if (_basisu_host_proc MATCHES "^(arm64|aarch64)")
        set(_basisu_host_is_arm64 TRUE)
    endif()
    set(_basisu_host_is_x86 FALSE)
    if (_basisu_host_proc MATCHES "^(x86_64|amd64|i[3-6]86|x86)")
        set(_basisu_host_is_x86 TRUE)
    endif()

    if (BASISU_BUILD_WASM OR EMSCRIPTEN OR CMAKE_CROSSCOMPILING)
        message(STATUS "BASISU_MARCH_NATIVE=ON ignored for WASM/Emscripten/cross-compilation builds")
    elseif (APPLE AND CMAKE_OSX_ARCHITECTURES MATCHES "(;|\\$\\(|\\$<)")
        message(STATUS "BASISU_MARCH_NATIVE=ON ignored for Apple multi-architecture / Universal builds (CMAKE_OSX_ARCHITECTURES=${CMAKE_OSX_ARCHITECTURES})")
    elseif (APPLE AND NOT "${CMAKE_OSX_ARCHITECTURES}" STREQUAL "" AND ((_basisu_host_is_arm64 AND NOT _basisu_is_arm64) OR (_basisu_host_is_x86 AND NOT _basisu_is_x86)))
        message(STATUS "BASISU_MARCH_NATIVE=ON ignored for Apple cross-architecture build (host=${CMAKE_HOST_SYSTEM_PROCESSOR}, target=${CMAKE_OSX_ARCHITECTURES})")
    elseif (MSVC)
        if ((CMAKE_C_COMPILER_ID STREQUAL "Clang" OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang") AND NOT _basisu_is_arm64ec)
            include(CheckCXXCompilerFlag)
            if (_basisu_is_arm64 AND _basisu_host_is_arm64)
                check_cxx_compiler_flag("/clang:-mcpu=native" _basisu_has_clangcl_mcpu_native)
                if (_basisu_has_clangcl_mcpu_native)
                    set(_basisu_march_native_flag "/clang:-mcpu=native")
                    set(_basisu_march_native_active TRUE)
                else()
                    message(WARNING "BASISU_MARCH_NATIVE=ON: clang-cl rejected '/clang:-mcpu=native'; falling back to portable ISA flags")
                endif()
            elseif (_basisu_is_x86 AND _basisu_host_is_x86)
                check_cxx_compiler_flag("/clang:-march=native" _basisu_has_clangcl_march_native)
                if (_basisu_has_clangcl_march_native)
                    # Do NOT append global /clang:-mno-fma on clang-cl: LLVM models FMA as a dependency of AVX-512,
                    # so -mno-fma strips all __AVX512*__ features (global -mno-fma is GCC-only for the GCC 15.3 Broadwell
                    # FMA leak). clang-cl strictly honors /clang:-ffp-contract=off (applied below) for 0 FMA while
                    # keeping full AVX-512 EVEX codegen.
                    set(_basisu_march_native_flag "/clang:-march=native")
                    if (CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
                        # Prevent per-file *_avx2.cpp (/clang:-mno-fma combined with /clang:-march=native) from breaking
                        # -Werror builds on AVX10 hosts (e.g. Granite Rapids).
                        check_cxx_compiler_flag("/clang:-Wno-error=invalid-feature-combination" _basisu_has_no_err_inv_feat)
                        if (_basisu_has_no_err_inv_feat)
                            set(_basisu_march_native_flag "${_basisu_march_native_flag} /clang:-Wno-error=invalid-feature-combination")
                        endif()
                    endif()
                    set(_basisu_march_native_active TRUE)
                else()
                    message(WARNING "BASISU_MARCH_NATIVE=ON: clang-cl rejected '/clang:-march=native'; falling back to portable ISA flags")
                endif()
            else()
                message(STATUS "BASISU_MARCH_NATIVE=ON ignored for non-native or unsupported clang-cl target (host=${CMAKE_HOST_SYSTEM_PROCESSOR}, target=${_basisu_arch_label})")
            endif()
            if (_basisu_march_native_active)
                message(STATUS "BASISU_MARCH_NATIVE=ON: overriding portable ISA flags with native host tuning (${_basisu_march_native_flag}; resulting binary is NOT portable to older CPUs)")
            endif()
        elseif (CMAKE_C_COMPILER_ID MATCHES "IntelLLVM" OR CMAKE_CXX_COMPILER_ID MATCHES "IntelLLVM")
            message(STATUS "BASISU_MARCH_NATIVE=ON: Windows MSVC-mode IntelLLVM (icx) does not use -march=native; pass /QxHost manually if desired")
        else()
            message(STATUS "BASISU_MARCH_NATIVE=ON: MSVC cl.exe has no -march=native flag (uses /arch:AVX2 or /arch:AVX512); pass /arch:AVX2 manually if desired")
        endif()
    else()
        include(CheckCXXCompilerFlag)
        if (_basisu_is_arm64)
            # Clang on all AArch64 OSes (Linux, FreeBSD, Android/Termux, Apple Silicon) rejects -march=native;
            # both GCC and Clang support -mcpu=native on AArch64.
            check_cxx_compiler_flag("-mcpu=native" _basisu_has_mcpu_native)
            if (_basisu_has_mcpu_native)
                set(_basisu_march_native_flag "-mcpu=native")
                set(_basisu_march_native_active TRUE)
            else()
                message(WARNING "BASISU_MARCH_NATIVE=ON: compiler rejected '-mcpu=native'; falling back to portable ISA flags")
            endif()
        elseif (_basisu_is_x86)
            check_cxx_compiler_flag("-march=native" _basisu_has_march_native)
            if (_basisu_has_march_native)
                if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
                    # On GCC only, append -mno-fma after -march=native so x86 native builds cannot emit VEX FMA3 instructions
                    # even when GCC's auto-vectorizer ignores -ffp-contract=off (observed on GCC 15.3 Intel Broadwell).
                    # GCC's -mno-fma disables only VEX FMA3 while keeping full AVX-512 EVEX codegen.
                    # Probe -mno-fma jointly with -march=native; if rejected, fall back to portable ISA rather than dropping -mno-fma.
                    set(_basisu_saved_req_flags "${CMAKE_REQUIRED_FLAGS}")
                    set(CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS} -march=native")
                    check_cxx_compiler_flag("-mno-fma" _basisu_has_native_mno_fma)
                    set(CMAKE_REQUIRED_FLAGS "${_basisu_saved_req_flags}")
                    if (_basisu_has_native_mno_fma)
                        set(_basisu_march_native_flag "-march=native -mno-fma")
                        set(_basisu_march_native_active TRUE)
                    else()
                        message(WARNING "BASISU_MARCH_NATIVE=ON: compiler rejected '-march=native -mno-fma'; falling back to portable ISA flags")
                    endif()
                else()
                    # On Clang / AppleClang / LLVM-based compilers, do NOT append global -mno-fma: LLVM models FMA as a
                    # dependency of AVX-512, so -mno-fma strips all __AVX512*__ features. Clang strictly honors
                    # -ffp-contract=off (applied below) for 0 FMA while preserving full AVX-512 EVEX codegen.
                    set(_basisu_march_native_flag "-march=native")
                    if (CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
                        # Prevent per-file *_avx2.cpp (-mno-fma combined with -march=native) from breaking -Werror builds
                        # on AVX10 hosts (e.g. Granite Rapids).
                        check_cxx_compiler_flag("-Wno-error=invalid-feature-combination" _basisu_has_no_err_inv_feat)
                        if (_basisu_has_no_err_inv_feat)
                            set(_basisu_march_native_flag "${_basisu_march_native_flag} -Wno-error=invalid-feature-combination")
                        endif()
                    endif()
                    set(_basisu_march_native_active TRUE)
                endif()
            else()
                message(WARNING "BASISU_MARCH_NATIVE=ON: compiler rejected '-march=native'; falling back to portable ISA flags")
            endif()
        else()
            # RISC-V 64 and other non-x86/non-ARM64 native targets
            check_cxx_compiler_flag("-march=native" _basisu_has_march_native)
            if (_basisu_has_march_native)
                set(_basisu_march_native_flag "-march=native")
                set(_basisu_march_native_active TRUE)
            else()
                message(WARNING "BASISU_MARCH_NATIVE=ON: compiler rejected '-march=native'; falling back to portable ISA flags")
            endif()
        endif()
        if (_basisu_march_native_active)
            message(STATUS "BASISU_MARCH_NATIVE=ON: overriding portable ISA flags with native host tuning (${_basisu_march_native_flag}; resulting binary is NOT portable to older CPUs)")
        endif()
    endif()
endif()

if (BASISU_DISABLE_ANDROID_ASTC_DECOMP)
    add_compile_definitions(BASISU_DISABLE_ANDROID_ASTC_DECOMP=1)
else()
    add_compile_definitions(BASISU_DISABLE_ANDROID_ASTC_DECOMP=0)
endif()

if (BASISU_SUPPORT_XUASTC_LDR_LRDO)
    add_compile_definitions(BASISU_SUPPORT_XUASTC_LDR_LRDO=1)
else()
    add_compile_definitions(BASISU_SUPPORT_XUASTC_LDR_LRDO=0)
endif()

if (BASISU_SUPPORT_WEBP)
    add_compile_definitions(BASISU_SUPPORT_WEBP=1)
else()
    add_compile_definitions(BASISU_SUPPORT_WEBP=0)
endif()

# The transcoder's optional NEON paths (XUASTC/XUBC7 IDCT, ASTC decoder/packer/deblock, BC7-to-ASTC, BC1/BC4/BC7F/ETC1F/ETC2F/EAC real-time encoders, LDR/HDR mip filters; BASISD_SUPPORT_NEON): enabled only when BASISU_NEON=ON on an AArch64 target
# (excluding ARM64EC/WASM; global like BASISD_SUPPORT_SSE so the library, basisu_api_test's transcoder copy and the tools agree).
add_compile_definitions(BASISD_SUPPORT_NEON=${BASISU_ACTUAL_NEON})

# ==============================================================================
# Section 5: Compiler & Linker Flags (Non-MSVC / WASI / MSVC)
# ==============================================================================
if (NOT MSVC AND NOT BASISU_BUILD_WASM)
    set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -g")
    set(CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG} -g")
   
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
    set(CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE}")

    if (BASISU_SAN)
        message("Enabling SAN")
        
        # Full UBSan including -fsanitize=alignment and -fsanitize=float-divide-by-zero, halting immediately on any
        # sanitizer error (-fno-sanitize-recover=all) and keeping debug info (-g) for symbolized Release SAN traces.
        set(SANITIZE_FLAGS "-fsanitize=address -fno-omit-frame-pointer -fsanitize=undefined -fsanitize=float-divide-by-zero -fno-sanitize-recover=all -g")

        # Clang-only local object bounds checking (GCC does not support -fsanitize=local-bounds).
        if (CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND CMAKE_C_COMPILER_ID MATCHES "Clang")
            set(SANITIZE_FLAGS "${SANITIZE_FLAGS} -fsanitize=local-bounds")
        endif()

        # gcc's sanitizer instrumentation makes -Wstringop-overread/-overflow and -Warray-bounds report false positives (e.g. gcc 15: "source object is
        # likely at address zero"), and gcc ignores Wuffs' clang-only no_sanitize("unsigned-integer-overflow") attributes (-Wattributes).
        if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            set(SANITIZE_FLAGS "${SANITIZE_FLAGS} -Wno-stringop-overread -Wno-stringop-overflow -Wno-array-bounds -Wno-attributes")
        endif()

        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${SANITIZE_FLAGS}")
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${SANITIZE_FLAGS}")
    endif()

    # set(CMAKE_CXX_FLAGS -std=c++17)
    set(GCC_COMPILE_FLAGS "-fvisibility=hidden -fPIC -fno-strict-aliasing -D_LARGEFILE64_SOURCE=1 -D_FILE_OFFSET_BITS=64 -Wall -Wextra -Wno-misleading-indentation")
   
    if (_basisu_use_m32)
        set(GCC_COMPILE_FLAGS "${GCC_COMPILE_FLAGS} -m32")
    endif()

    # MinGW (or clang targeting windows-gnu) 32-bit x86 Windows executables: large-address-aware, like the MSVC branch's /LARGEADDRESSAWARE
    # (the 32-bit texel cap is sized for ~3.5 GB of address space; without it a 32-bit exe gets 2 GB).
    if (MINGW AND _basisu_is_x86 AND (CMAKE_SIZEOF_VOID_P EQUAL 4 OR NOT BASISU_BUILD_X64))
        set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--large-address-aware")
    endif()

    # 32-bit x86 GCC/Clang defaults to x87 80-bit scalar FP even with -msse4.1 (unlike x86-64 and MSVC SSE2),
    # which causes scalar vs float32 SSE paths (e.g. bc7f) to round differently; -mfpmath=sse aligns scalar FP with SSE.
    if (_basisu_march_native_active)
        set(_basisu_sse_flags "-DBASISU_SUPPORT_SSE=1 -DBASISD_SUPPORT_SSE=1")
    else()
        set(_basisu_sse_flags "-DBASISU_SUPPORT_SSE=1 -DBASISD_SUPPORT_SSE=1 -msse4.1")
    endif()
    if (BASISU_ACTUAL_SSE AND (NOT BASISU_BUILD_X64 OR CMAKE_SIZEOF_VOID_P EQUAL 4))
        set(_basisu_sse_flags "${_basisu_sse_flags} -mfpmath=sse")
    endif()

    if (EMSCRIPTEN)
        set(CMAKE_C_FLAGS  "${CMAKE_C_FLAGS} -s ALLOW_MEMORY_GROWTH=1 -DBASISU_SUPPORT_SSE=0 -DBASISD_SUPPORT_SSE=0")
        set(CMAKE_CXX_FLAGS  "${CMAKE_CXX_FLAGS} -s ALLOW_MEMORY_GROWTH=1 -DBASISU_SUPPORT_SSE=0 -DBASISD_SUPPORT_SSE=0")
    elseif (BASISU_STATIC)
        if (BASISU_ACTUAL_SSE)
            set(CMAKE_C_FLAGS  "${CMAKE_C_FLAGS} ${_basisu_sse_flags}")
            set(CMAKE_CXX_FLAGS  "${CMAKE_CXX_FLAGS} ${_basisu_sse_flags}")
        else()
            set(CMAKE_C_FLAGS  "${CMAKE_C_FLAGS} -DBASISU_SUPPORT_SSE=0 -DBASISD_SUPPORT_SSE=0")
            set(CMAKE_CXX_FLAGS  "${CMAKE_CXX_FLAGS} -DBASISU_SUPPORT_SSE=0 -DBASISD_SUPPORT_SSE=0")
        endif()

        set(CMAKE_EXE_LINKER_FLAGS  "${CMAKE_EXE_LINKER_FLAGS} -static-libgcc -static-libstdc++ -static")
    else()
        if (BASISU_ACTUAL_SSE)
            set(CMAKE_C_FLAGS  "${CMAKE_C_FLAGS} ${_basisu_sse_flags}")
            set(CMAKE_CXX_FLAGS  "${CMAKE_CXX_FLAGS} ${_basisu_sse_flags}")
        else()
            set(CMAKE_C_FLAGS  "${CMAKE_C_FLAGS} -DBASISU_SUPPORT_SSE=0 -DBASISD_SUPPORT_SSE=0")
            set(CMAKE_CXX_FLAGS  "${CMAKE_CXX_FLAGS} -DBASISU_SUPPORT_SSE=0 -DBASISD_SUPPORT_SSE=0")
        endif()
    endif()

    # Apply native CPU tuning BEFORE -fp-model=precise / -ffp-contract=off (and before per-file *_avx2.cpp -mno-fma;
    # global -mno-fma is GCC-only above because LLVM's -mno-fma disables AVX-512 while Clang honors -ffp-contract=off).
    if (_basisu_march_native_active)
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${_basisu_march_native_flag}")
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${_basisu_march_native_flag}")
    endif()

    # Disallow legacy MMX register allocation on x86/x86-64 GCC/Clang (placed after -march=native).
    # Under GCC 13 -flto=auto with high register pressure, LRA can spill 64-bit loads into %mm0..%mm7
    # without emitting emms, leaving the x87 FPU tag word dirty and corrupting subsequent long double / x87 math
    # (caught empirically in GCC 13 LTO api_test GROUP image after GROUP simd). -mno-mmx disables only __MMX__
    # while leaving SSE/SSE2/SSE4.1/AVX2/AVX-512 completely intact.
    if (_basisu_is_x86 AND NOT EMSCRIPTEN)
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -mno-mmx")
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -mno-mmx")
    endif()

    # No floating point contraction (FMA fusion): gcc's default is -ffp-contract=fast and clang's is "on", so on targets with FMA (every
    # ARM64 and RISC-V build, x64 with -march=native / -mfma) a*b+c can become one fused instruction and near-tied float comparisons in the
    # encoders and the XUASTC LDR decoder can flip. Off, those builds give the same output bytes as the x64 SSE / MSVC builds (MSVC's default
    # /fp:precise doesn't contract), so the goldens match on every platform. The Python wheels (python/build_wheel.py) use it too.
    # See FT-FP-DETERMINISM-1. (x87 -m32 builds still differ: 80-bit intermediates.)
    # Intel oneAPI DPC++/C++ (icx/icpx) defaults to -fp-model=fast without defining __FAST_MATH__; enforce IEEE-754 precise math
    # BEFORE -ffp-contract=off (last-wins in icx: -fp-model=precise after -ffp-contract=off would re-enable FP contraction).
    if (CMAKE_CXX_COMPILER_ID MATCHES "IntelLLVM" OR CMAKE_C_COMPILER_ID MATCHES "IntelLLVM")
        set(GCC_COMPILE_FLAGS "${GCC_COMPILE_FLAGS} -fp-model=precise")
    endif()
    set(GCC_COMPILE_FLAGS "${GCC_COMPILE_FLAGS} -ffp-contract=off -fno-math-errno")

    set(CMAKE_C_FLAGS  "${CMAKE_C_FLAGS} ${GCC_COMPILE_FLAGS}")
    set(CMAKE_C_FLAGS_RELEASE  "${CMAKE_C_FLAGS_RELEASE} ${GCC_COMPILE_FLAGS}")
    set(CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG} ${GCC_COMPILE_FLAGS}")

    set(CMAKE_CXX_FLAGS  "${CMAKE_CXX_FLAGS} ${GCC_COMPILE_FLAGS}")
    set(CMAKE_CXX_FLAGS_RELEASE  "${CMAKE_CXX_FLAGS_RELEASE} ${GCC_COMPILE_FLAGS}")
    set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} ${GCC_COMPILE_FLAGS}")

    # Clang already defaults to -fno-trapping-math; enable it on GCC only when NOT BASISU_SAN so hoisted divides can't false-trigger UBSan -fsanitize=float-divide-by-zero.
    if (NOT BASISU_SAN)
        if (CMAKE_C_COMPILER_ID STREQUAL "GNU")
            set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -fno-trapping-math")
        endif()
        if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fno-trapping-math")
        endif()
    endif()
elseif (BASISU_BUILD_WASM)
    # _WASI_EMULATED_PROCESS_CLOCKS/-lwasi-emulated-process-clocks is only for ZStd
    add_compile_definitions(_WASI_EMULATED_PROCESS_CLOCKS)
    if (BASISU_WASM_THREADING)
        add_compile_definitions(BASISU_WASI_THREADS=1)
    else()
        add_compile_definitions(BASISU_WASI_THREADS=0)
    endif()
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -lwasi-emulated-process-clocks")

    set(CMAKE_C_FLAGS   "${CMAKE_C_FLAGS} -fno-strict-aliasing -ffp-contract=off -fno-math-errno -fvisibility=hidden -Wall -Wextra -Wno-unknown-warning-option")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fno-strict-aliasing -ffp-contract=off -fno-math-errno -fvisibility=hidden -Wall -Wextra -Wno-unknown-warning-option")

    set(CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG} -g")
    set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -g")

    set(CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE} -O2")
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -O2")
    
    # We need a few MB of stack - don't skip this or WASMTime will silently allow the stack to grow into the heap or static memory, causing corruption.
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--stack-first -Wl,-z,stack-size=8388608")
else()
    add_compile_options(/W4)

    # clang-cl targeting ARM64EC predefines _M_X64 and __clang__, which makes upstream zstd.c/zstddeclib.c include <emmintrin.h>
    # and auto-enable DYNAMIC_BMI2=1 (emitting x86 BMI2 functions and __cpuid/__cpuidex calls). Disable both cleanly.
    if (NOT BASISU_USE_SYSTEM_ZSTD AND _basisu_is_arm64ec AND (CMAKE_C_COMPILER_ID STREQUAL "Clang" OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang"))
        add_compile_definitions(ZSTD_NO_INTRINSICS DYNAMIC_BMI2=0)
    endif()

    # 32-bit x86 (-A Win32) executables are linked /LARGEADDRESSAWARE: without it they get only 2 GB of address space, but the
    # 32-bit texel cap (4M texels for XUASTC/ASTC) is sized for ~3.5 GB (a 64-bit Windows host gives a large-address-aware 32-bit exe 4 GB).
    # Executables only (the flag has no effect on DLLs/.pyd modules; the Python modules are 64-bit only). Not ARM or ARM64EC, and 64-bit
    # exes are always large-address-aware. The .vcxproj Win32 configurations set <LargeAddressAware> the same way.
    if (_basisu_is_x86 AND NOT _basisu_is_x64 AND CMAKE_SIZEOF_VOID_P EQUAL 4)
        set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /LARGEADDRESSAWARE")
    endif()

    if (BASISU_ACTUAL_SSE)
        set(CMAKE_C_FLAGS  "${CMAKE_C_FLAGS} -DBASISU_SUPPORT_SSE=1 -DBASISD_SUPPORT_SSE=1")
        set(CMAKE_CXX_FLAGS  "${CMAKE_CXX_FLAGS} -DBASISU_SUPPORT_SSE=1 -DBASISD_SUPPORT_SSE=1")
        # Unlike MSVC cl.exe, clang-cl requires explicit SSE4.1 target feature for <smmintrin.h> intrinsics
        # (unless BASISU_MARCH_NATIVE overrides portable ISA flags below).
        if (NOT _basisu_march_native_active)
            if (CMAKE_C_COMPILER_ID STREQUAL "Clang")
                set(CMAKE_C_FLAGS  "${CMAKE_C_FLAGS} /clang:-msse4.1")
            endif()
            if (CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
                set(CMAKE_CXX_FLAGS  "${CMAKE_CXX_FLAGS} /clang:-msse4.1")
            endif()
        endif()
    else()
        set(CMAKE_C_FLAGS  "${CMAKE_C_FLAGS} -DBASISU_SUPPORT_SSE=0 -DBASISD_SUPPORT_SSE=0")
        set(CMAKE_CXX_FLAGS  "${CMAKE_CXX_FLAGS} -DBASISU_SUPPORT_SSE=0 -DBASISD_SUPPORT_SSE=0")
    endif()

    # Apply clang-cl native host tuning BEFORE /clang:-ffp-contract=off (and before per-file *_avx2.cpp /clang:-mno-fma;
    # no global /clang:-mno-fma here because LLVM's -mno-fma disables AVX-512 while clang-cl honors /clang:-ffp-contract=off).
    if (_basisu_march_native_active)
        if (CMAKE_C_COMPILER_ID STREQUAL "Clang")
            set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${_basisu_march_native_flag}")
        endif()
        if (CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${_basisu_march_native_flag}")
        endif()
    endif()

    # Unlike MSVC cl.exe (where /fp:precise disables FMA contraction), clang-cl defaults to -ffp-contract=on even with /fp:precise,
    # and Windows IntelLLVM (icx) defaults to /fp:fast. Put /fp:precise before /clang:-ffp-contract=off (last-wins in icx) so every
    # Windows build (x64, Win32, ARM64, ARM64EC, /arch:AVX2) stays cross-ISA bit-exact (FT-FP-DETERMINISM-1).
    if (CMAKE_C_COMPILER_ID MATCHES "IntelLLVM")
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} /fp:precise /clang:-ffp-contract=off /clang:-fno-math-errno")
    elseif (CMAKE_C_COMPILER_ID STREQUAL "Clang")
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} /clang:-ffp-contract=off /clang:-fno-math-errno")
    endif()
    if (CMAKE_CXX_COMPILER_ID MATCHES "IntelLLVM")
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /fp:precise /clang:-ffp-contract=off /clang:-fno-math-errno")
    elseif (CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /clang:-ffp-contract=off /clang:-fno-math-errno")
    endif()
endif()

# ==============================================================================
# Section 6: Targets (Libraries, CLI Tools, Examples, WASI, Python, API Tests)
# ==============================================================================
# Define the source files for the static library
set(ENCODER_LIB_SRC_LIST
    encoder/basisu_backend.cpp
    encoder/basisu_basis_file.cpp
    encoder/basisu_comp.cpp
    encoder/basisu_enc.cpp
    encoder/basisu_etc.cpp
    encoder/basisu_frontend.cpp
    encoder/basisu_gpu_texture.cpp
    encoder/basisu_pvrtc1_4.cpp
    encoder/basisu_resampler.cpp
    encoder/basisu_resampler_fast.cpp
    encoder/basisu_resample_filters.cpp
    encoder/basisu_ssim.cpp
    encoder/basisu_uastc_enc.cpp
    encoder/basisu_bc7e_scalar.cpp
    encoder/basisu_bc7e_scalar_avx2.cpp
    encoder/basisu_tex_pack.cpp
    encoder/basisu_tex_pack_containers.cpp
    encoder/basisu_tex_unpack.cpp
    encoder/basisu_tex_unpack_writers.cpp
    encoder/basisu_tex_unpack_readers.cpp
    encoder/basisu_tex_unpacker.cpp
    encoder/basisu_format_names.cpp
    encoder/basisu_bc7enc.cpp
    encoder/basisu_kernels_sse.cpp
    encoder/basisu_opencl.cpp
    3rdparty/wuffs/basisu_wuffs.cpp
    encoder/basisu_uastc_hdr_4x4_enc.cpp
    encoder/basisu_astc_hdr_6x6_enc.cpp
    encoder/basisu_astc_hdr_common.cpp
    encoder/basisu_astc_ldr_common.cpp
    encoder/basisu_astc_ldr_encode.cpp
    encoder/basisu_astc_ldr_full_encode.cpp
	encoder/basisu_astc_ldr_fencode.cpp
    encoder/basisu_astc_ldr_gencode.cpp
    encoder/basisu_astc_ldr_gencode_cpuid.cpp
    encoder/basisu_astc_ldr_gencode_sse41_emu.cpp
    encoder/basisu_astc_ldr_gencode_avx2.cpp
    encoder/basisu_metrics_fast.cpp
    encoder/basisu_metrics_fast_avx2.cpp
    encoder/basisu_xbc7_encode.cpp
    encoder/basisu_tinyexr.cpp
    transcoder/basisu_transcoder.cpp
    encoder/basisu_astc_hdr_6x6_enc.h
    encoder/basisu_astc_hdr_common.h
    encoder/basisu_backend.h
    encoder/basisu_basis_file.h
    encoder/basisu_bc7enc.h
    encoder/basisu_comp.h
    encoder/basisu_enc.h
    encoder/basisu_etc.h
    encoder/basisu_frontend.h
    encoder/basisu_gpu_texture.h
    encoder/basisu_kernels_declares.h
    encoder/basisu_kernels_imp.h
    encoder/basisu_math.h
    encoder/basisu_miniz.h
    encoder/basisu_ocl_kernels.h
    encoder/basisu_opencl.h
    encoder/basisu_pvrtc1_4.h
    encoder/basisu_resampler_filters.h
    encoder/basisu_resampler.h
    encoder/basisu_resampler_fast.h
    encoder/basisu_ssim.h
    encoder/basisu_uastc_enc.h
    encoder/basisu_uastc_legacy_bc1.inl
    encoder/basisu_bc7e_scalar.h
    encoder/basisu_bc7e_scalar_simd.h
    encoder/basisu_bc7e_scalar_simd_tables.inl
    encoder/basisu_bc7e_scalar_simd_kernels.inl
    encoder/basisu_tex_pack.h
    encoder/basisu_tex_pack_containers.h
    encoder/basisu_tex_unpack.h
    encoder/basisu_format_names.h
    encoder/basisu_uastc_hdr_4x4_enc.h
    encoder/basisu_astc_ldr_common.h
    encoder/basisu_astc_ldr_encode.h
    encoder/basisu_astc_ldr_sharpen.inl
	encoder/basisu_astc_ldr_fencode.h
    encoder/basisu_astc_ldr_gencode.h
    encoder/basisu_astc_ldr_gencode_cpuid.h
    encoder/basisu_astc_ldr_gencode_simd.h
    encoder/basisu_astc_ldr_gencode_simd_helpers.inl
    encoder/basisu_astc_ldr_gencode_scalar_fast.inl
    encoder/basisu_astc_ldr_gencode_simd_kernels.inl
    encoder/basisu_astc_ldr_gencode_sse41_kernels.inl
    encoder/basisu_astc_ldr_gencode_centiles.inl
    encoder/basisu_sse41_emu.h
    encoder/basisu_sse41_emu_map_begin.inl
    encoder/basisu_sse41_emu_map_end.inl
    encoder/basisu_metrics_fast.h
    encoder/basisu_metrics_fast_simd.h
    encoder/basisu_metrics_fast_kernels.inl
    encoder/basisu_xbc7_encode.h
    encoder/cppspmd_flow.h
    encoder/cppspmd_math_declares.h
    encoder/cppspmd_math.h
    encoder/cppspmd_sse.h
    encoder/cppspmd_type_aliases.h
    encoder/3rdparty/qoi.h
    3rdparty/wuffs/basisu_wuffs_config.h
    encoder/3rdparty/tinyexr.h
    transcoder/basisu_astc_hdr_core.h
    transcoder/basisu_astc_helpers.h
    transcoder/basisu_job_pool.h
    transcoder/basisu_containers_impl.h
    transcoder/basisu_containers.h
    transcoder/basisu_file_headers.h
    transcoder/basisu_transcoder_internal.h
    transcoder/basisu_transcoder_uastc.h
    transcoder/basisu_transcoder.h
    transcoder/basisu_image_common.inl
    transcoder/basisu_hdr_image_transcoder.inl
    transcoder/basisu_image_transcoder.inl
    transcoder/basisu_idct.h
    transcoder/basisu_idct_simd_tables.h
    transcoder/basisu_idct_scalar.h
    transcoder/basisu_idct_sse41.h
    transcoder/basisu_idct_neon.h
    transcoder/basisu_bc4_sse41.inl
    transcoder/basisu_bc4_neon.inl
    transcoder/basisu_bc7f_sse41.inl
    transcoder/basisu_bc7f_neon.inl
    transcoder/basisu_bc7_astc_sse41.inl
    transcoder/basisu_bc7_astc_neon.inl
    transcoder/basisu_astc_dec_sse41.inl
    transcoder/basisu_astc_dec_neon.inl
    transcoder/basisu_astc_pack.inl
    transcoder/basisu_astc_pack_sse41.inl
    transcoder/basisu_astc_pack_neon.inl
    transcoder/basisu_deblock.inl
    transcoder/basisu_deblock_sse41.inl
    transcoder/basisu_deblock_neon.inl
    transcoder/basisu_etc1f_sse41.inl
    transcoder/basisu_etc1f_neon.inl
    transcoder/basisu_eac_sse41.inl
    transcoder/basisu_eac_neon.inl
    transcoder/basisu_etc2f.inl
    transcoder/basisu_etc2f_sse41.inl
    transcoder/basisu_etc2f_neon.inl
    transcoder/basisu.h
)

if (NOT BASISU_DISABLE_ANDROID_ASTC_DECOMP)
    list(APPEND ENCODER_LIB_SRC_LIST
        encoder/3rdparty/android_astc_decomp.cpp
    )
endif()

if (BASISU_SUPPORT_FPNG)
    list(APPEND ENCODER_LIB_SRC_LIST
        encoder/fpng2.cpp
        encoder/fpng2.h
    )
endif()

# The encoder requires Zstd (encoder/basisu_enc.h: #error if BASISD_SUPPORT_KTX2_ZSTD is 0); only the transcoder can be built without it.
if (NOT BASISU_USE_SYSTEM_ZSTD)
    list(APPEND ENCODER_LIB_SRC_LIST zstd/zstd.h zstd/zstd.c)
endif()

# Split the 2 TUs that basisu_api_test replaces with assert/SIMD-hooked copies into basisu_encoder,
# while compiling the shared encoder/zstd/wuffs/fpng core once in an OBJECT library (basisu_encoder_core).
# basisu_encoder bundles $<TARGET_OBJECTS:basisu_encoder_core> + the 2 TUs into a single self-contained static archive
# (preserving exact single-archive compatibility on ELF/GNU ld and external consumers), while basisu_api_test links
# basisu_encoder_core directly without relying on static-archive member shadowing (which breaks lld-link on ARM64EC).
set(ENCODER_LIB_HOOKABLE_SRC_LIST
    encoder/basisu_kernels_sse.cpp
    transcoder/basisu_transcoder.cpp
)
set(ENCODER_LIB_CORE_SRC_LIST ${ENCODER_LIB_SRC_LIST})
list(REMOVE_ITEM ENCODER_LIB_CORE_SRC_LIST ${ENCODER_LIB_HOOKABLE_SRC_LIST})

add_library(basisu_encoder_deps INTERFACE)
if (BASISU_USE_SYSTEM_ZSTD)
    add_library(basisu_external_zstd INTERFACE)
    target_compile_definitions(basisu_external_zstd INTERFACE BASISD_USE_EXTERNAL_ZSTD=1)

    set(_basisu_zstd_found FALSE)
    if ((ZSTD_INCLUDE_DIR AND NOT ZSTD_LIBRARY) OR (ZSTD_LIBRARY AND NOT ZSTD_INCLUDE_DIR))
        message(FATAL_ERROR "[BASISU] BASISU_USE_SYSTEM_ZSTD=ON: both ZSTD_INCLUDE_DIR and ZSTD_LIBRARY must be set together when specifying an explicit Zstd override.")
    endif()
    if (ZSTD_INCLUDE_DIR AND ZSTD_LIBRARY)
        target_include_directories(basisu_external_zstd INTERFACE "${ZSTD_INCLUDE_DIR}")
        target_link_libraries(basisu_external_zstd INTERFACE "${ZSTD_LIBRARY}")
        set(_basisu_zstd_found TRUE)
        message(STATUS "Using external Zstd (explicit ZSTD_INCLUDE_DIR/ZSTD_LIBRARY): ${ZSTD_INCLUDE_DIR} / ${ZSTD_LIBRARY}")
    endif()

    if (NOT _basisu_zstd_found)
        if (NOT TARGET zstd::libzstd_static AND NOT TARGET zstd::libzstd_shared AND NOT TARGET zstd::libzstd)
            find_package(zstd 1.4.0 CONFIG QUIET)
        endif()
        set(_basisu_zstd_target "")
        if (BASISU_STATIC)
            if (TARGET zstd::libzstd_static)
                set(_basisu_zstd_target zstd::libzstd_static)
            elseif (TARGET zstd::libzstd)
                set(_basisu_zstd_target zstd::libzstd)
            elseif (TARGET zstd::libzstd_shared)
                set(_basisu_zstd_target zstd::libzstd_shared)
            endif()
        else()
            if (TARGET zstd::libzstd_shared)
                set(_basisu_zstd_target zstd::libzstd_shared)
            elseif (TARGET zstd::libzstd_static)
                set(_basisu_zstd_target zstd::libzstd_static)
            elseif (TARGET zstd::libzstd)
                set(_basisu_zstd_target zstd::libzstd)
            endif()
        endif()
        if (_basisu_zstd_target)
            target_link_libraries(basisu_external_zstd INTERFACE ${_basisu_zstd_target})
            set(_basisu_zstd_found TRUE)
            message(STATUS "Using system Zstd (CMake config target): ${_basisu_zstd_target}")
        endif()
    endif()

    if (NOT _basisu_zstd_found)
        set(_basisu_saved_find_suffixes "${CMAKE_FIND_LIBRARY_SUFFIXES}")
        if (BASISU_STATIC AND NOT WIN32)
            set(CMAKE_FIND_LIBRARY_SUFFIXES ".a")
        endif()

        find_package(PkgConfig QUIET)
        if (PkgConfig_FOUND)
            pkg_check_modules(ZSTD QUIET IMPORTED_TARGET libzstd>=1.4.0)
            if (TARGET PkgConfig::ZSTD)
                target_link_libraries(basisu_external_zstd INTERFACE PkgConfig::ZSTD)
                set(_basisu_zstd_found TRUE)
                message(STATUS "Using system Zstd (pkg-config): libzstd ${ZSTD_VERSION}")
            endif()
        endif()

        if (NOT _basisu_zstd_found)
            find_path(_BASISU_ZSTD_INCLUDE_DIR NAMES zstd.h)
            if (BASISU_STATIC)
                find_library(_BASISU_ZSTD_LIBRARY NAMES zstd_static libzstd_static zstd libzstd)
            else()
                find_library(_BASISU_ZSTD_LIBRARY NAMES zstd libzstd zstd_static libzstd_static)
            endif()
            if (_BASISU_ZSTD_INCLUDE_DIR AND _BASISU_ZSTD_LIBRARY)
                target_include_directories(basisu_external_zstd INTERFACE "${_BASISU_ZSTD_INCLUDE_DIR}")
                target_link_libraries(basisu_external_zstd INTERFACE "${_BASISU_ZSTD_LIBRARY}")
                set(_basisu_zstd_found TRUE)
                message(STATUS "Using system Zstd (find_path/find_library): ${_BASISU_ZSTD_INCLUDE_DIR} / ${_BASISU_ZSTD_LIBRARY}")
            endif()
        endif()

        set(CMAKE_FIND_LIBRARY_SUFFIXES "${_basisu_saved_find_suffixes}")
    endif()

    if (NOT _basisu_zstd_found)
        message(FATAL_ERROR "[BASISU] BASISU_USE_SYSTEM_ZSTD=ON: could not find system libzstd (>= 1.4.0). Install libzstd-dev / zstd or pass -DZSTD_INCLUDE_DIR=... -DZSTD_LIBRARY=... (or set -DBASISU_USE_SYSTEM_ZSTD=OFF to use vendored zstd).")
    endif()

    target_link_libraries(basisu_encoder_deps INTERFACE basisu_external_zstd)
endif()
add_library(basisu_encoder_core OBJECT ${ENCODER_LIB_CORE_SRC_LIST})
target_link_libraries(basisu_encoder_core PUBLIC basisu_encoder_deps)
add_library(basisu_encoder STATIC ${ENCODER_LIB_HOOKABLE_SRC_LIST} $<TARGET_OBJECTS:basisu_encoder_core>)
target_link_libraries(basisu_encoder PUBLIC basisu_encoder_deps)
target_compile_features(basisu_encoder PUBLIC cxx_std_17)

# The library's own compile definitions (on top of the global flags). basisu_api_test compiles its own copy of the transcoder with
# exactly these (linked against basisu_encoder_core), so keep them in this one list.
set(BASISU_LIB_DEFS BASISD_SUPPORT_KTX2_ZSTD=1)
if (BASISU_ASTCG_SELF_TESTS)
    list(APPEND BASISU_LIB_DEFS BASISU_ASTCG_ENABLE_SELF_TESTS=1)
    target_compile_definitions(basisu_encoder_deps INTERFACE BASISU_ASTCG_ENABLE_SELF_TESTS=1)
else()
    list(APPEND BASISU_LIB_DEFS BASISU_ASTCG_ENABLE_SELF_TESTS=0)
    target_compile_definitions(basisu_encoder_deps INTERFACE BASISU_ASTCG_ENABLE_SELF_TESTS=0)
endif()
if (BASISU_DEFAULT_USE_FAST_METRICS)
    target_compile_definitions(basisu_encoder_deps INTERFACE BASISU_DEFAULT_USE_FAST_METRICS=1)
else()
    target_compile_definitions(basisu_encoder_deps INTERFACE BASISU_DEFAULT_USE_FAST_METRICS=0)
endif()
# Isolate basisu_astc_ldr_gencode_sse41_emu.cpp from CMake unity builds so its scoped _mm_* macro bridge never collides with <smmintrin.h>.
set_source_files_properties(encoder/basisu_astc_ldr_gencode_sse41_emu.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE)

# Per-file AVX2 compilation for astcg, fast-metrics, and bc7e_scalar AVX2 kernels only (no FMA contraction, no LTCG COMDAT leakage to non-AVX2 hosts).
if (BASISU_ACTUAL_AVX2)
    set(_basisu_avx2_src_files
        encoder/basisu_astc_ldr_gencode_avx2.cpp
        encoder/basisu_metrics_fast_avx2.cpp
        encoder/basisu_bc7e_scalar_avx2.cpp
    )
    if (MSVC)
        if (CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR CMAKE_CXX_COMPILER_ID MATCHES "IntelLLVM")
            set_source_files_properties(${_basisu_avx2_src_files} PROPERTIES COMPILE_OPTIONS "/arch:AVX2;/clang:-mno-fma;/clang:-ffp-contract=off;/clang:-fno-lto")
        else()
            set_source_files_properties(${_basisu_avx2_src_files} PROPERTIES COMPILE_OPTIONS "/arch:AVX2;/GL-")
        endif()
    else()
        set_source_files_properties(${_basisu_avx2_src_files} PROPERTIES COMPILE_OPTIONS "-mavx2;-mno-fma;-ffp-contract=off;-fno-lto")
    endif()
endif()

if (BASISU_SUPPORT_FPNG)
    target_compile_definitions(basisu_encoder_deps INTERFACE BASISU_SUPPORT_FPNG=1 FPNG_NO_STDIO=1)
    set(_fpng_defs "")
    if (NOT BASISU_ACTUAL_SSE)
        list(APPEND _fpng_defs FPNG_NO_SSE=1)
    elseif (NOT BASISU_ACTUAL_AVX2)
        list(APPEND _fpng_defs FPNG_NO_AVX2=1)
    endif()
    if (_fpng_defs)
        set_source_files_properties(encoder/fpng2.cpp PROPERTIES COMPILE_DEFINITIONS "${_fpng_defs}")
    endif()
else()
    target_compile_definitions(basisu_encoder_deps INTERFACE BASISU_SUPPORT_FPNG=0)
endif()
# Optional transcoder image input (see the options above). The macros go into BASISU_LIB_DEFS, so basisu_api_test's transcoder copy (and its
# build fingerprint check) and basisu_image see the same values as the library. Never global: example_transcoding and the WebGL builds
# compile the transcoder on their own.
if (NOT BASISU_IMAGE_INPUT)
    if (BASISU_IMAGE_DECODER_LIBJPEG OR BASISU_IMAGE_DECODER_LIBJXL)
        message(FATAL_ERROR "BASISU_IMAGE_DECODER_LIBJPEG/_LIBJXL need BASISU_IMAGE_INPUT=ON")
    endif()
    list(APPEND BASISU_LIB_DEFS BASISD_SUPPORT_IMAGE_INPUT=0)
endif()
if (NOT BASISU_HDR_IMAGE_INPUT)
    list(APPEND BASISU_LIB_DEFS BASISD_SUPPORT_HDR_IMAGE_INPUT=0)
endif()
if (BASISU_IMAGE_DECODER_WUFFS)
    list(APPEND BASISU_LIB_DEFS BASISD_SUPPORT_IMAGE_DECODER_WUFFS=1)
    # basisu_image_transcoder.inl includes <basisu_wuffs_config.h> and <wuffs-v0.4.c> (angle brackets: see that file).
    target_include_directories(basisu_encoder_deps INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/wuffs")
endif()
if (BASISU_IMAGE_DECODER_LIBJPEG AND BASISU_BUILD_WASM)
    message(FATAL_ERROR "BASISU_IMAGE_DECODER_LIBJPEG isn't supported for WASI (libjpeg needs setjmp/longjmp): use BASISU_IMAGE_DECODER_WUFFS")
endif()
if (BASISU_IMAGE_DECODER_LIBJXL AND BASISU_BUILD_WASM)
    message(FATAL_ERROR "BASISU_IMAGE_DECODER_LIBJXL isn't supported for WASI: use BASISU_IMAGE_DECODER_WUFFS")
endif()
# libjpeg-turbo and libjxl are fetched with git at pinned release tags and built statically with this build's compiler
# (cmake/basisu_image_decoders.cmake). Only the transcoder's image API uses them; attach INTERFACE on basisu_encoder_deps so both basisu_encoder and basisu_api_test inherit them.
if (BASISU_IMAGE_DECODER_LIBJPEG OR BASISU_IMAGE_DECODER_LIBJXL)
    include(cmake/basisu_image_decoders.cmake)
    set(_image_decoder_libs "")
    if (BASISU_IMAGE_DECODER_LIBJPEG)
        list(APPEND _image_decoder_libs LIBJPEG)
    endif()
    if (BASISU_IMAGE_DECODER_LIBJXL)
        list(APPEND _image_decoder_libs LIBJXL)
    endif()
    if (_basisu_use_m32)
        basisu_add_image_decoder_libs("" ${_image_decoder_libs} FLAGS -m32) # 32-bit x86 builds (GCC_COMPILE_FLAGS above): the libraries too
    else()
        basisu_add_image_decoder_libs("" ${_image_decoder_libs})
    endif()
endif()
if (BASISU_IMAGE_DECODER_LIBJPEG)
    list(APPEND BASISU_LIB_DEFS BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG=1)
    target_link_libraries(basisu_encoder_deps INTERFACE basisu_libjpeg)
endif()
if (BASISU_IMAGE_DECODER_LIBJXL)
    list(APPEND BASISU_LIB_DEFS BASISD_SUPPORT_IMAGE_DECODER_LIBJXL=1)
    target_link_libraries(basisu_encoder_deps INTERFACE basisu_libjxl)
endif()
target_compile_definitions(basisu_encoder_core PRIVATE ${BASISU_LIB_DEFS})
target_compile_definitions(basisu_encoder PRIVATE ${BASISU_LIB_DEFS})

target_compile_definitions(basisu_encoder_deps INTERFACE
    BASISU_SUPPORT_AVX2=${BASISU_ACTUAL_AVX2}
    BASISU_SUPPORT_NEON=${BASISU_ACTUAL_NEON}
)

# Create the basisu executable and link against the static library
add_executable(basisu basisu_tool.cpp basisu_tool_gen_astc.cpp basisu_determinism_test.cpp basisu_tool_test_codecs.inl basisu_tool_etc2_test.inl basisu_determinism_goldens.inl)
target_link_libraries(basisu PRIVATE basisu_encoder)
target_compile_definitions(basisu PRIVATE ${BASISU_LIB_DEFS})

# Create the low-level regression test tool (a catch-all, one command line switch per test; no effect on the library)
if (BASISU_BUILD_TESTS)
    add_executable(basisu_test basisu_test.cpp)
    target_link_libraries(basisu_test PRIVATE basisu_encoder)
endif()

# Create the basisu_pack tool: packs source images into standard (non-supercompressed) GPU texture formats
add_executable(basisu_pack basisu_pack_tool.cpp)
target_link_libraries(basisu_pack PRIVATE basisu_encoder)

# Create the basisu_unpack tool: unpacks GPU texture files (.ktx2, .ktx, .dds, .astc, .pvr, .basis) to PNG/EXR/QOI images
add_executable(basisu_unpack basisu_unpack_tool.cpp basisu_unpack_devel.cpp basisu_unpack_fuzz.cpp basisu_unpack_test.cpp
    basisu_unpack_test_decoders.cpp basisu_unpack_test_golden.cpp basisu_unpack_test_writers.cpp basisu_unpack_test_readers.cpp basisu_unpack_test_unpacker.cpp basisu_unpack_test_cli.cpp
    basisu_unpack_test_astc_hdr.cpp)
target_link_libraries(basisu_unpack PRIVATE basisu_encoder)

# Create the basisu_image tool (needs BASISU_IMAGE_DECODER_WUFFS): transcodes .jpg/.png/.webp/.qoi/.tga/.bmp/.gif images to GPU texture formats through the
# transcoder's image input (basist::image_transcoder), writing .ktx2/.ktx/.dds/.astc files. WASI builds get basisu_image_st/_mt.wasm.
set(BASISU_BUILD_IMAGE_TOOL FALSE)
if (BASISU_IMAGE_DECODER_WUFFS)
    set(BASISU_BUILD_IMAGE_TOOL TRUE)
    add_executable(basisu_image basisu_image_tool.cpp)
    target_link_libraries(basisu_image PRIVATE basisu_encoder)
    target_compile_definitions(basisu_image PRIVATE ${BASISU_LIB_DEFS})
    if (MSVC)
        target_sources(basisu_image PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/basisu.manifest")
        set_target_properties(basisu_image PROPERTIES
            RUNTIME_OUTPUT_NAME "basisu_image"
            RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        )
    endif()
    if (BASISU_BUILD_WASM)
        # As basisu_pack: basisu_image_mt.wasm / basisu_image_st.wasm, the same memory limits, no exceptions/RTTI.
        set_target_properties(basisu_image PROPERTIES SUFFIX ".wasm")
        if (BASISU_WASM_THREADING)
            set_target_properties(basisu_image PROPERTIES OUTPUT_NAME "basisu_image_mt")
        else()
            set_target_properties(basisu_image PROPERTIES OUTPUT_NAME "basisu_image_st")
        endif()
        target_link_options(basisu_image PRIVATE -Wl,--initial-memory=268435456 -Wl,--max-memory=3758096384)
        target_compile_options(basisu_image PRIVATE -fno-exceptions -fno-rtti)
    endif()
endif()

# Create the new example executable and link against the static library
if(BASISU_EXAMPLES)
    add_executable(example example/example.cpp)
    target_link_libraries(example PRIVATE basisu_encoder)
    
    add_executable(example_capi example_capi/example_capi.c encoder/basisu_wasm_api.cpp encoder/basisu_wasm_transcoder_api.cpp)
    target_link_libraries(example_capi PRIVATE basisu_encoder)
    
    if (BASISU_USE_SYSTEM_ZSTD)
        add_executable(example_transcoding example_transcoding/example_transcoding.cpp example_transcoding/utils.cpp transcoder/basisu_transcoder.cpp)
        target_link_libraries(example_transcoding PRIVATE basisu_external_zstd)
    else()
        add_executable(example_transcoding example_transcoding/example_transcoding.cpp example_transcoding/utils.cpp zstd/zstddeclib.c transcoder/basisu_transcoder.cpp)
    endif()
endif() 

if (BASISU_BUILD_WASM)
    # Add proper suffix
    set_target_properties(basisu PROPERTIES SUFFIX ".wasm")
    if (BASISU_BUILD_TESTS)
        set_target_properties(basisu_test PROPERTIES SUFFIX ".wasm")
    endif()
    set_target_properties(basisu_pack PROPERTIES SUFFIX ".wasm")
    set_target_properties(basisu_unpack PROPERTIES SUFFIX ".wasm")

    if(BASISU_EXAMPLES)
        set_target_properties(example PROPERTIES SUFFIX ".wasm")
        set_target_properties(example_capi PROPERTIES SUFFIX ".wasm")
        set_target_properties(example_transcoding PROPERTIES SUFFIX ".wasm")
    endif()

    if (BASISU_WASM_THREADING)
        # multithreaded: use "basisu_mt.wasm"
        set_target_properties(basisu PROPERTIES OUTPUT_NAME "basisu_mt")
        if (BASISU_BUILD_TESTS)
            set_target_properties(basisu_test PROPERTIES OUTPUT_NAME "basisu_test_mt")
        endif()
        set_target_properties(basisu_pack PROPERTIES OUTPUT_NAME "basisu_pack_mt")
        set_target_properties(basisu_unpack PROPERTIES OUTPUT_NAME "basisu_unpack_mt")

        if(BASISU_EXAMPLES)
            set_target_properties(example PROPERTIES OUTPUT_NAME "example_mt")
            set_target_properties(example_capi PROPERTIES OUTPUT_NAME "example_capi_mt")
            set_target_properties(example_transcoding PROPERTIES OUTPUT_NAME "example_transcoding_mt")
        endif()

    else()
        # single-threaded: use "basisu_st.wasm"
        set_target_properties(basisu PROPERTIES OUTPUT_NAME "basisu_st")
        if (BASISU_BUILD_TESTS)
            set_target_properties(basisu_test PROPERTIES OUTPUT_NAME "basisu_test_st")
        endif()
        set_target_properties(basisu_pack PROPERTIES OUTPUT_NAME "basisu_pack_st")
        set_target_properties(basisu_unpack PROPERTIES OUTPUT_NAME "basisu_unpack_st")

        if(BASISU_EXAMPLES)
            set_target_properties(example PROPERTIES OUTPUT_NAME "example_st")
            set_target_properties(example_capi PROPERTIES OUTPUT_NAME "example_capi_st")
            set_target_properties(example_transcoding PROPERTIES OUTPUT_NAME "example_transcoding_st")
        endif()

    endif()

    # 256 MB initial, 3.5 GB max - safe defaults for BasisU
    target_link_options(basisu PRIVATE
        -Wl,--initial-memory=268435456
        -Wl,--max-memory=3758096384
    )
    if (BASISU_BUILD_TESTS)
        target_link_options(basisu_test PRIVATE
            -Wl,--initial-memory=268435456
            -Wl,--max-memory=3758096384
        )
    endif()
    target_link_options(basisu_pack PRIVATE
        -Wl,--initial-memory=268435456
        -Wl,--max-memory=3758096384
    )
    target_link_options(basisu_unpack PRIVATE
        -Wl,--initial-memory=268435456
        -Wl,--max-memory=3758096384
    )

    if (BASISU_EXAMPLES)
        target_link_options(example PRIVATE
            -Wl,--initial-memory=268435456
            -Wl,--max-memory=3758096384
        )
        target_link_options(example_capi PRIVATE
            -Wl,--initial-memory=268435456
            -Wl,--max-memory=3758096384
        )
        target_link_options(example_transcoding PRIVATE
            -Wl,--initial-memory=268435456
            -Wl,--max-memory=3758096384
        )
    endif()
endif()

#if (MSVC)
    target_sources(basisu PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/basisu.manifest")
    if (BASISU_BUILD_TESTS)
        target_sources(basisu_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/basisu.manifest")
    endif()
    target_sources(basisu_pack PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/basisu.manifest")
    target_sources(basisu_unpack PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/basisu.manifest")
    if(BASISU_EXAMPLES)
        target_sources(example PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/basisu.manifest")
        target_sources(example_capi PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/basisu.manifest")
        target_sources(example_transcoding PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/basisu.manifest")
    endif()
#endif()

# The encoder library (BASISU_LIB_DEFS above) and every tool are built with Zstd: the encoder requires it.
# (basisu already receives BASISU_LIB_DEFS above.)
if (BASISU_BUILD_TESTS)
    target_compile_definitions(basisu_test PRIVATE BASISD_SUPPORT_KTX2_ZSTD=1)
endif()
target_compile_definitions(basisu_pack PRIVATE BASISD_SUPPORT_KTX2_ZSTD=1)
target_compile_definitions(basisu_unpack PRIVATE BASISD_SUPPORT_KTX2_ZSTD=1)
if(BASISU_EXAMPLES)
    target_compile_definitions(example PRIVATE BASISD_SUPPORT_KTX2_ZSTD=1)
    target_compile_definitions(example_capi PRIVATE BASISD_SUPPORT_KTX2_ZSTD=1)
    target_compile_definitions(example_transcoding PRIVATE BASISD_SUPPORT_KTX2_ZSTD=1)
    if (NOT BASISU_IMAGE_INPUT)
        target_compile_definitions(example_transcoding PRIVATE BASISD_SUPPORT_IMAGE_INPUT=0)
    endif()
    if (NOT BASISU_HDR_IMAGE_INPUT)
        target_compile_definitions(example_transcoding PRIVATE BASISD_SUPPORT_HDR_IMAGE_INPUT=0)
    endif()
endif()

if (NOT MSVC)
    # For Non-Windows builds, let cmake try and find the system OpenCL headers/libs for us.
    # Attach INTERFACE on basisu_encoder_deps so every target linking basisu_encoder or basisu_encoder_core inherits them.
    if (BASISU_OPENCL AND OPENCL_FOUND)
        target_compile_definitions(basisu_encoder_deps INTERFACE BASISU_SUPPORT_OPENCL=1)
        target_include_directories(basisu_encoder_deps INTERFACE ${OpenCL_INCLUDE_DIRS})
        target_link_libraries(basisu_encoder_deps INTERFACE ${OpenCL_LIBRARIES})
    endif()
else()
    # For Windows builds, we use our local copies of the OpenCL import lib and Khronos headers.
    # Attach INTERFACE on basisu_encoder_deps so every target linking basisu_encoder or basisu_encoder_core inherits them.
    if (BASISU_OPENCL)
        target_compile_definitions(basisu_encoder_deps INTERFACE BASISU_SUPPORT_OPENCL=1)
        target_include_directories(basisu_encoder_deps INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/OpenCL")
        if (BASISU_BUILD_X64)
            target_link_libraries(basisu_encoder_deps INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/OpenCL/lib/OpenCL64.lib")
        else()
            target_link_libraries(basisu_encoder_deps INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/OpenCL/lib/OpenCL.lib")
        endif()
    endif()
endif()

# Android Bionic includes pthreads in libc (no separate libpthread); keep explicit pthread everywhere else.
if (ANDROID)
    set(_basisu_pthread_lib "")
else()
    set(_basisu_pthread_lib pthread)
endif()

if (NOT MSVC AND NOT BASISU_BUILD_WASM)
    target_link_libraries(basisu PRIVATE m ${_basisu_pthread_lib})
    if (BASISU_BUILD_TESTS)
        target_link_libraries(basisu_test PRIVATE m ${_basisu_pthread_lib})
    endif()
    target_link_libraries(basisu_pack PRIVATE m ${_basisu_pthread_lib})
    target_link_libraries(basisu_unpack PRIVATE m ${_basisu_pthread_lib})
    if (BASISU_BUILD_IMAGE_TOOL)
        target_link_libraries(basisu_image PRIVATE m ${_basisu_pthread_lib})
    endif()
    if(BASISU_EXAMPLES)
        target_link_libraries(example PRIVATE m ${_basisu_pthread_lib})
        target_link_libraries(example_capi PRIVATE m ${_basisu_pthread_lib})
        target_link_libraries(example_transcoding PRIVATE m ${_basisu_pthread_lib})
    endif()
endif()

if (NOT EMSCRIPTEN)
    # Keep debug info intact for BASISU_SAN builds so ASan/UBSan stack traces remain symbolized in Release builds.
    # Pass -DBASISU_STRIP=OFF for distro/package builds that extract separate debuginfo packages.
    if (UNIX AND NOT BASISU_BUILD_WASM AND NOT BASISU_SAN AND BASISU_STRIP AND NOT _basisu_is_multi_config)
        if (CMAKE_BUILD_TYPE MATCHES "^[Rr][Ee][Ll][Ee][Aa][Ss][Ee]$")
            # Use only CMake's toolchain strip (CMAKE_STRIP); never fall back to an unverified strip on PATH.
            if (CMAKE_STRIP)
                if (APPLE)
                    set(_basisu_strip_flags -X -x)
                else()
                    set(_basisu_strip_flags -g -X -x)
                endif()
                foreach(_basisu_strip_target basisu basisu_pack basisu_unpack)
                    add_custom_command(TARGET ${_basisu_strip_target} POST_BUILD
                        COMMAND "${CMAKE_STRIP}" ${_basisu_strip_flags} "$<TARGET_FILE:${_basisu_strip_target}>"
                        VERBATIM)
                endforeach()
                if (BASISU_BUILD_IMAGE_TOOL)
                    add_custom_command(TARGET basisu_image POST_BUILD
                        COMMAND "${CMAKE_STRIP}" ${_basisu_strip_flags} "$<TARGET_FILE:basisu_image>"
                        VERBATIM)
                endif()
            else()
                message(STATUS "BASISU_STRIP=ON: CMAKE_STRIP not found; skipping post-build strip")
            endif()
        endif()
    endif()
endif()

if (MSVC)
    set_target_properties(basisu PROPERTIES
        RUNTIME_OUTPUT_NAME "basisu"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    )

    if (BASISU_BUILD_TESTS)
        set_target_properties(basisu_test PROPERTIES
            RUNTIME_OUTPUT_NAME "basisu_test"
            RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        )
    endif()

    set_target_properties(basisu_pack PROPERTIES 
        RUNTIME_OUTPUT_NAME "basisu_pack"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    )   

    set_target_properties(basisu_unpack PROPERTIES 
        RUNTIME_OUTPUT_NAME "basisu_unpack"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    )   
    
    if(BASISU_EXAMPLES)
        set_target_properties(example PROPERTIES 
            RUNTIME_OUTPUT_NAME "example"
            RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        )   
    endif()
    
    if(BASISU_EXAMPLES)
        set_target_properties(example_capi PROPERTIES 
            RUNTIME_OUTPUT_NAME "example_capi"
            RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        )   
    endif()
    
    if(BASISU_EXAMPLES)
        set_target_properties(example_transcoding PROPERTIES 
            RUNTIME_OUTPUT_NAME "example_transcoding"
            RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        )   
    endif()
endif()

# ------------------------------------------------------------
# Build WASM WASI executables (single or multi-threaded)
# ------------------------------------------------------------
if (BASISU_BUILD_WASM)
    target_compile_options(basisu_encoder_core PRIVATE -fno-exceptions -fno-rtti)
    target_compile_options(basisu_encoder PRIVATE -fno-exceptions -fno-rtti)
    target_compile_options(basisu        PRIVATE -fno-exceptions -fno-rtti)
    if (BASISU_BUILD_TESTS)
        target_compile_options(basisu_test   PRIVATE -fno-exceptions -fno-rtti)
    endif()
    target_compile_options(basisu_pack   PRIVATE -fno-exceptions -fno-rtti)
    target_compile_options(basisu_unpack PRIVATE -fno-exceptions -fno-rtti)

    if (BASISU_EXAMPLES)
        target_compile_options(example PRIVATE -fno-exceptions -fno-rtti)
        target_compile_options(example_capi PRIVATE -fno-exceptions -fno-rtti)
        target_compile_options(example_transcoding PRIVATE -fno-exceptions -fno-rtti)
    endif()
endif()

# ------------------------------------------------------------
# Build WASM WASI API module (single or multi-threaded)
# ------------------------------------------------------------
if (BASISU_BUILD_WASM)
    set(BASISU_WASM_API_SRC
        ${CMAKE_CURRENT_SOURCE_DIR}/encoder/basisu_wasm_api.cpp
    )

    # Select output name based on threading flag
    if (BASISU_WASM_THREADING)
        set(BASISU_WASM_OUTPUT_NAME "basisu_module_mt")
    else()
        set(BASISU_WASM_OUTPUT_NAME "basisu_module_st")
    endif()

    add_executable(${BASISU_WASM_OUTPUT_NAME} ${BASISU_WASM_API_SRC})
    target_link_libraries(${BASISU_WASM_OUTPUT_NAME} PRIVATE basisu_encoder)
    
    set_target_properties(${BASISU_WASM_OUTPUT_NAME} PROPERTIES SUFFIX ".wasm")

    # Common WASM options
    target_link_options(${BASISU_WASM_OUTPUT_NAME} PRIVATE
        -Wl,--initial-memory=268435456
        -Wl,--max-memory=3758096384
        -Wl,--stack-first
        -Wl,-z,stack-size=8388608
    )

    # Link as a WASI "reactor" (exports _initialize, no _start), not a "command". Workaround: the Python loaders only call the module's exports
    # (never _start), and in a command module the C++ global constructors only run from _start, so every C++ global with a dynamic initializer
    # would silently stay zero. A reactor's host must call _initialize exactly once, before any other export (the Python loaders do).
    # The WASI CLI builds (basisu, examples) are run via _start and stay command modules.
    target_link_options(${BASISU_WASM_OUTPUT_NAME} PRIVATE -mexec-model=reactor)

    target_compile_options(${BASISU_WASM_OUTPUT_NAME} PRIVATE -fno-exceptions -fno-rtti)
    
    set_target_properties(${BASISU_WASM_OUTPUT_NAME} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/python/basisu_py/wasm
    )

    # Threading options
    if (BASISU_WASM_THREADING)
        target_compile_options(${BASISU_WASM_OUTPUT_NAME} PRIVATE
            -pthread
            -matomics
        )
        target_link_options(${BASISU_WASM_OUTPUT_NAME} PRIVATE
            -pthread
            -Wl,--shared-memory
            -Wl,--export-memory
        )
    endif()

endif()

if (BASISU_BUILD_WASM)
    # Select output name based on threading flag
    if (BASISU_WASM_THREADING)
        set(BASISU_TRANSCODER_WASM_OUTPUT_NAME "basisu_transcoder_module_mt")
    else()
        set(BASISU_TRANSCODER_WASM_OUTPUT_NAME "basisu_transcoder_module_st")
    endif()

    add_executable(${BASISU_TRANSCODER_WASM_OUTPUT_NAME} 
        ${CMAKE_CURRENT_SOURCE_DIR}/encoder/basisu_wasm_transcoder_api.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/transcoder/basisu_transcoder.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/zstd/zstddeclib.c)
            
    set_target_properties(${BASISU_TRANSCODER_WASM_OUTPUT_NAME} PROPERTIES SUFFIX ".wasm")

    target_link_options(${BASISU_TRANSCODER_WASM_OUTPUT_NAME} PRIVATE
        -Wl,--initial-memory=16777216
        -Wl,--stack-first
        -Wl,-z,stack-size=4194304
    )

    # WASI reactor, not a command: see the comment at basisu_module_st/_mt above.
    target_link_options(${BASISU_TRANSCODER_WASM_OUTPUT_NAME} PRIVATE -mexec-model=reactor)

    target_compile_options(${BASISU_TRANSCODER_WASM_OUTPUT_NAME} PRIVATE -fno-exceptions -fno-rtti)

    set_target_properties(${BASISU_TRANSCODER_WASM_OUTPUT_NAME} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/python/basisu_py/wasm
    )

    # Threading options, the same as basisu_module_mt's: the transcoder job pool (bt_set_job_pool_threads()) needs a threaded build
    # (_REENTRANT from -pthread, and BASISU_WASI_THREADS=1 set directory-wide above). The wasi-sdk-pthread.cmake toolchain also adds -pthread,
    # but don't depend on that.
    if (BASISU_WASM_THREADING)
        target_compile_options(${BASISU_TRANSCODER_WASM_OUTPUT_NAME} PRIVATE
            -pthread
            -matomics
        )
        # Shared memory must have a maximum size, and without --max-memory wasm-ld uses the initial size (16 MB), so the memory could never
        # grow. The same maximum as basisu_module_mt.
        target_link_options(${BASISU_TRANSCODER_WASM_OUTPUT_NAME} PRIVATE
            -pthread
            -Wl,--shared-memory
            -Wl,--export-memory
            -Wl,--max-memory=3758096384
        )
    endif()
endif()


# ------------------------------------------------------------
# Optional: Build native Python modules (pybind11)
# ------------------------------------------------------------
if (BASISU_BUILD_PYTHON AND NOT BASISU_BUILD_WASM)
    # pybind11 with CMake's FindPython (not the classic FindPythonInterp/FindPythonLibs, removed by policy CMP0148: CMake 3.27+ warns
    # when that policy is set to OLD). -DPYTHON_EXECUTABLE=<python> (build_wheel.py, build_python_win.bat) still selects the interpreter.
    if (DEFINED PYTHON_EXECUTABLE AND NOT DEFINED Python_EXECUTABLE)
        set(Python_EXECUTABLE "${PYTHON_EXECUTABLE}")
    endif()
    set(PYBIND11_FINDPYTHON ON)
    find_package(pybind11 CONFIG REQUIRED)

    message(STATUS "Building pybind11 Python extension: basisu_python")

    pybind11_add_module(basisu_python
        python/basisu_encoder_pybind11.cpp
        encoder/basisu_wasm_api.cpp    
    )
    
    # Ensure PIC ONLY for this target
    set_property(TARGET basisu_python PROPERTY POSITION_INDEPENDENT_CODE ON)

    target_link_libraries(basisu_python PRIVATE basisu_encoder)

    # The job pools call pthread_create: link the threads library explicitly (on glibc < 2.34, e.g. manylinux_2_28, pthread_create is in
    # libpthread.so.0 and would otherwise only resolve if the interpreter happened to load it already).
    find_package(Threads REQUIRED)
    target_link_libraries(basisu_python PRIVATE Threads::Threads)

    # Put basisu_python so into python/basisu_py
    set_target_properties(basisu_python PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/python/basisu_py
        PREFIX ""                      # Required by Python
        OUTPUT_NAME "basisu_python"    # Just to be explicit
    )
    
    if (MSVC)
        set_target_properties(basisu_python PROPERTIES
            LIBRARY_OUTPUT_DIRECTORY_RELEASE       ${CMAKE_CURRENT_SOURCE_DIR}/python/basisu_py
            LIBRARY_OUTPUT_DIRECTORY_DEBUG         ${CMAKE_CURRENT_SOURCE_DIR}/python/basisu_py
            LIBRARY_OUTPUT_DIRECTORY_RELWITHDEBINFO ${CMAKE_CURRENT_SOURCE_DIR}/python/basisu_py
            LIBRARY_OUTPUT_DIRECTORY_MINSIZEREL    ${CMAKE_CURRENT_SOURCE_DIR}/python/basisu_py
            SUFFIX ".pyd"
        )
    endif()

endif()

if (BASISU_BUILD_PYTHON AND NOT BASISU_BUILD_WASM)
    find_package(pybind11 CONFIG REQUIRED)
    
    message(STATUS "Building pybind11 Python extension: basisu_transcoder_python")

    if (BASISU_USE_SYSTEM_ZSTD)
        pybind11_add_module(basisu_transcoder_python
            python/basisu_transcoder_pybind11.cpp
            encoder/basisu_wasm_transcoder_api.cpp
            transcoder/basisu_transcoder.cpp
        )
        target_link_libraries(basisu_transcoder_python PRIVATE basisu_external_zstd)
    else()
        pybind11_add_module(basisu_transcoder_python
            python/basisu_transcoder_pybind11.cpp
            encoder/basisu_wasm_transcoder_api.cpp
            transcoder/basisu_transcoder.cpp
            zstd/zstddeclib.c
        )
    endif()
    
    # Ensure PIC ONLY for this target
    set_property(TARGET basisu_transcoder_python PROPERTY POSITION_INDEPENDENT_CODE ON)

    # The transcoder job pool calls pthread_create (see basisu_python above)
    find_package(Threads REQUIRED)
    target_link_libraries(basisu_transcoder_python PRIVATE Threads::Threads)
        
    set_target_properties(basisu_transcoder_python PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/python/basisu_py
        PREFIX ""
        OUTPUT_NAME "basisu_transcoder_python"
    )
    
    if (MSVC)
        set_target_properties(basisu_transcoder_python PROPERTIES
            LIBRARY_OUTPUT_DIRECTORY_RELEASE       ${CMAKE_CURRENT_SOURCE_DIR}/python/basisu_py
            LIBRARY_OUTPUT_DIRECTORY_DEBUG         ${CMAKE_CURRENT_SOURCE_DIR}/python/basisu_py
            LIBRARY_OUTPUT_DIRECTORY_RELWITHDEBINFO ${CMAKE_CURRENT_SOURCE_DIR}/python/basisu_py
            LIBRARY_OUTPUT_DIRECTORY_MINSIZEREL    ${CMAKE_CURRENT_SOURCE_DIR}/python/basisu_py
            SUFFIX ".pyd"
        )
    endif()
endif()

# ------------------------------------------------------------
# basisu_api_test: the transcoder API regression test tool (api_test/). It links the encoder library and the C API sources, like
# example_capi, but builds its own copies of the transcoder and the transcoder C API (api_test/at_transcoder.cpp, at_capi.cpp: the
# library's sources with an assert hook, api_test/at_assert_hook.h) with the library's definitions (BASISU_LIB_DEFS).
# Not built for WASM. Run: bin/basisu_api_test (quick) or bin/basisu_api_test --full. Like the other tools, a Debug build is named
# basisu_api_testD (see BASISU_DEBUG_D_TARGETS below) and prints "DEBUG build (assertions enabled)" first.
# ------------------------------------------------------------
if (BASISU_BUILD_TESTS AND NOT BASISU_BUILD_WASM AND NOT EMSCRIPTEN)
    add_executable(basisu_api_test api_test/api_test_main.cpp api_test/at_inputs.cpp api_test/at_api.cpp api_test/at_checks.cpp api_test/at_div4.cpp api_test/at_orient.cpp api_test/at_lowlevel.cpp api_test/at_golden.cpp api_test/at_etc1valid.cpp api_test/at_rtenc.cpp
        api_test/at_bc7opaque.cpp api_test/at_astc4x4.cpp api_test/at_astclrdo.cpp api_test/at_ktx2bc.cpp api_test/at_ktx2astchdr.cpp api_test/at_ktx2astchdrwxh.cpp api_test/at_etc1sdef.cpp api_test/at_channels.cpp api_test/at_image.cpp api_test/at_hdrimage.cpp api_test/at_util.cpp api_test/at_metrics.cpp api_test/at_transcoder.cpp api_test/at_capi.cpp api_test/at_kernels_sse.cpp encoder/basisu_wasm_api.cpp "${CMAKE_CURRENT_SOURCE_DIR}/basisu.manifest")
    target_link_libraries(basisu_api_test PRIVATE basisu_encoder_core)

    target_compile_definitions(basisu_api_test PRIVATE ${BASISU_LIB_DEFS})
    # The image transcoder's libjpeg test constants (behavior-only macros, not in the build fingerprint), for every source of the target: group image's
    # task-count mirrors (api_test.h, at_image.cpp) must see the values the test's own transcoder (at_transcoder.cpp) is built with. Mirrored in
    # api_test/basisu_api_test.vcxproj.
    target_compile_definitions(basisu_api_test PRIVATE BASISU_IMAGE_TRANSCODER_MAX_GROUP_BYTES=4096 BASISU_IMAGE_TRANSCODER_STREAM_MIN_BLOCKS_PER_STEP=80 BASISU_IMAGE_TRANSCODER_STREAM_STEPS_PER_THREAD=2 BASISU_IMAGE_TRANSCODER_MAX_STREAM_BYTES=65536 BASISU_BC7E_ENABLE_SELF_TESTS=1)
    target_compile_definitions(basisu_encoder_core PRIVATE BASISU_BC7E_ENABLE_SELF_TESTS=1)

    if (MSVC)
        set_target_properties(basisu_api_test PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
            RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
        )
    else()
        target_link_libraries(basisu_api_test PRIVATE m ${_basisu_pthread_lib})

        # Strict-aliasing guard (GCC/Clang): the tool's own transcoder copy is compiled with -fstrict-aliasing. A source file's options
        # come after the global -fno-strict-aliasing, so this one wins. The libraries keep -fno-strict-aliasing, but users often build
        # basisu_transcoder.cpp in their own projects without it; this way the api_test gate catches type punning in the transcoder
        # that only works with the flag (like the old uint128::get_reversed_bits(), which made gcc -O2 decode ASTC blocks wrongly).
        set_source_files_properties(api_test/at_transcoder.cpp PROPERTIES COMPILE_OPTIONS "-fstrict-aliasing")
    endif()
endif()

# ------------------------------------------------------------
# Debug executables end in "D" (basisuD, basisu_testD, basisu_packD, basisu_unpackD, basisu_api_testD, exampleD, example_capiD,
# example_transcodingD), like the MSVC projects, so a Debug binary never overwrites or is mistaken for a Release one (every Debug build
# also prints "DEBUG build (assertions enabled)" first: encoder/basisu_debug_build.h). DEBUG_POSTFIX is set on each executable target
# (the CMAKE_DEBUG_POSTFIX variable only initializes it for libraries); it applies to single-config generators (CMAKE_BUILD_TYPE=Debug)
# and to the Debug configuration of multi-config ones (Visual Studio, Xcode, Ninja Multi-Config; outside MSVC those write to bin/Debug/,
# as before). Release, RelWithDebInfo and MinSizeRel names are unchanged.
# Libraries keep their names (basisu_encoder, the Python modules: their file names are imported).
# Not applied to WASI builds: the _st/_mt .wasm names (and the Python loaders' basisu_module_*/basisu_transcoder_module_* names) are fixed.
# ------------------------------------------------------------
if (NOT BASISU_BUILD_WASM)
    set(BASISU_DEBUG_D_TARGETS basisu basisu_pack basisu_unpack)
    if (BASISU_BUILD_TESTS)
        list(APPEND BASISU_DEBUG_D_TARGETS basisu_test)
        if (NOT EMSCRIPTEN)
            list(APPEND BASISU_DEBUG_D_TARGETS basisu_api_test)
        endif()
    endif()
    if (BASISU_BUILD_IMAGE_TOOL)
        list(APPEND BASISU_DEBUG_D_TARGETS basisu_image)
    endif()
    if (BASISU_EXAMPLES)
        list(APPEND BASISU_DEBUG_D_TARGETS example example_capi example_transcoding)
    endif()
    set_target_properties(${BASISU_DEBUG_D_TARGETS} PROPERTIES DEBUG_POSTFIX "D")
endif()

# ------------------------------------------------------------
# Install rules for user-facing CLI tools (supports DESTDIR & CMAKE_INSTALL_PREFIX)
# ------------------------------------------------------------
if (BASISU_INSTALL AND NOT BASISU_BUILD_WASM AND NOT EMSCRIPTEN)
    include(GNUInstallDirs)
    set(_basisu_install_tools basisu basisu_pack basisu_unpack)
    if (BASISU_BUILD_IMAGE_TOOL)
        list(APPEND _basisu_install_tools basisu_image)
    endif()
    install(TARGETS ${_basisu_install_tools}
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    )
endif()

# ------------------------------------------------------------
# CTest smoke checks (top-level native builds only)
# ------------------------------------------------------------
if (_basisu_is_top_level AND NOT BASISU_BUILD_WASM AND NOT EMSCRIPTEN AND NOT CMAKE_CROSSCOMPILING AND (NOT DEFINED BUILD_TESTING OR BUILD_TESTING))
    enable_testing()
    add_test(NAME basisu_version
        COMMAND $<TARGET_FILE:basisu> -version)

    # -test_determinism requires strict IEEE-754 little-endian SHA-256 bit-exactness (skip on 32-bit x87 or big-endian).
    set(_basisu_is_x87_32 FALSE)
    if (_basisu_is_x86 AND NOT BASISU_ACTUAL_SSE AND (CMAKE_SIZEOF_VOID_P EQUAL 4 OR _basisu_use_m32))
        set(_basisu_is_x87_32 TRUE)
    endif()
    if (NOT _basisu_is_x87_32 AND NOT CMAKE_CXX_BYTE_ORDER STREQUAL "BIG_ENDIAN")
        add_test(NAME basisu_determinism
            COMMAND $<TARGET_FILE:basisu> -test_determinism)
    endif()

    if (BASISU_BUILD_TESTS)
        add_test(NAME basisu_api_test_quick
            COMMAND $<TARGET_FILE:basisu_api_test> --quick -q
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
endif()
