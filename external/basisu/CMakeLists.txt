cmake_minimum_required(VERSION 4.0)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../scripts/cmake")
include(defold)

project(basisu LANGUAGES ${DEFOLD_LANGUAGE_LIST})

set(CMAKE_INSTALL_PREFIX "${DEFOLD_SDK_ROOT}/ext" CACHE PATH "External library install prefix" FORCE)
if(DEFOLD_EXTERNAL_INSTALL_PREFIX)
  set(CMAKE_INSTALL_PREFIX "${DEFOLD_EXTERNAL_INSTALL_PREFIX}" CACHE PATH "External library install prefix" FORCE)
endif()
# Patch the build copy so the vendored package stays unmodified.
find_package(Git REQUIRED)
set(BASISU_PACKAGE "${CMAKE_CURRENT_LIST_DIR}/package/basis_universal-3.0")
set(BASISU_SOURCE_DIR "${CMAKE_CURRENT_BINARY_DIR}/patched")
set(BASISU_PATCHES
  "${CMAKE_CURRENT_LIST_DIR}/defold-xuastc-pack-none.patch"
  "${CMAKE_CURRENT_LIST_DIR}/defold-optional-uastc.patch")
file(GLOB_RECURSE BASISU_INPUTS CONFIGURE_DEPENDS RELATIVE "${BASISU_PACKAGE}" "${BASISU_PACKAGE}/*")
set(BASISU_OUTPUTS ${BASISU_INPUTS})
list(TRANSFORM BASISU_INPUTS PREPEND "${BASISU_PACKAGE}/")
list(TRANSFORM BASISU_OUTPUTS PREPEND "${BASISU_SOURCE_DIR}/")
set(BASISU_STAMP "${BASISU_SOURCE_DIR}/patches.stamp")
add_custom_command(OUTPUT "${BASISU_STAMP}"
  BYPRODUCTS ${BASISU_OUTPUTS}
  COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different "${BASISU_PACKAGE}" "${BASISU_SOURCE_DIR}"
  COMMAND "${GIT_EXECUTABLE}" apply --unsafe-paths "--directory=${BASISU_SOURCE_DIR}" ${BASISU_PATCHES}
  COMMAND "${CMAKE_COMMAND}" -E touch "${BASISU_STAMP}"
  DEPENDS ${BASISU_INPUTS} ${BASISU_PATCHES}
  WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/../.."
  COMMENT "Applying Basis Universal patches"
  VERBATIM)
add_custom_target(basisu_patched_sources DEPENDS "${BASISU_STAMP}")

set(BASISU_RUNTIME_SOURCE "${BASISU_SOURCE_DIR}/transcoder/basisu_transcoder.cpp")

set(BASISU_TARGETS basis_transcoder basis_transcoder_xuastc)
foreach(_target IN LISTS BASISU_TARGETS)
  add_library(${_target} STATIC "${BASISU_RUNTIME_SOURCE}")
  # These switches restrict ETC1S conversions. UASTC and XUASTC have their own GPU paths.
  target_compile_definitions(${_target} PRIVATE
    BASISD_SUPPORT_DXT1=0 BASISD_SUPPORT_DXT5A=0
    BASISD_SUPPORT_ATC=0 BASISD_SUPPORT_ASTC=0
    BASISD_SUPPORT_ETC2_EAC_RG11=0 BASISD_SUPPORT_ETC2_EAC_A8=0
    BASISD_SUPPORT_PVRTC1=0 BASISD_SUPPORT_PVRTC2=0
    BASISD_SUPPORT_BC7_MODE5=0 BASISD_SUPPORT_FXT1=0)
endforeach()
if(TARGET_PLATFORM MATCHES "^(wasm-web|wasm_pthread-web)$")
  # Source options follow the inherited platform -O3/-O0 options.
  set_property(SOURCE "${BASISU_RUNTIME_SOURCE}" APPEND PROPERTY COMPILE_OPTIONS
    "$<$<NOT:$<CONFIG:Debug>>:-Oz>")
endif()

if(TARGET_PLATFORM MATCHES "^(x86_64-linux|arm64-linux|x86_64-win32|x86_64-macos|arm64-macos)$")
  # Follow upstream's encoder sources without its optional PNG writer or command-line tools.
  set(BASISU_ENCODER_SOURCES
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
    encoder/3rdparty/android_astc_decomp.cpp
    zstd/zstd.c)
  list(TRANSFORM BASISU_ENCODER_SOURCES PREPEND "${BASISU_SOURCE_DIR}/")
  add_library(basis_encoder STATIC ${BASISU_ENCODER_SOURCES} "${BASISU_RUNTIME_SOURCE}")
  if(WITH_MSAN)
    # Request stdint in the first inlined zstd_deps.h. The amalgamation skips
    # its later MSan request, leaving intptr_t undefined on some systems.
    set_property(SOURCE "${BASISU_SOURCE_DIR}/zstd/zstd.c" APPEND PROPERTY
      COMPILE_DEFINITIONS ZSTD_DEPS_NEED_STDINT=)
  endif()
  target_compile_definitions(basis_encoder PRIVATE
    BASISU_SUPPORT_OPENCL=0 BASISU_SUPPORT_FPNG=0 BASISU_SUPPORT_AVX2=0 MINIZ_NO_STDIO)

  if(NOT MSVC AND TARGET_PLATFORM MATCHES "^(x86_64-win32|x86_64-macos)$")
    target_compile_options(basis_encoder PRIVATE -msse4.1)
  endif()
  list(APPEND BASISU_TARGETS basis_encoder)
endif()

foreach(_target IN LISTS BASISU_TARGETS)
  add_dependencies(${_target} basisu_patched_sources)
  defold_configure_basisu(${_target} PRIVATE "${TARGET_PLATFORM}")
  target_compile_features(${_target} PRIVATE cxx_std_17)
  target_include_directories(${_target} PRIVATE "${BASISU_SOURCE_DIR}")
  # Keep Defold's CRT/STL settings in Debug too: defining _DEBUG here would
  # select MSVC's debug STL while consumers still use the release CRT (/MT).
  target_compile_definitions(${_target} PRIVATE
    $<$<NOT:$<CONFIG:Debug>>:NDEBUG>)
  set_target_properties(${_target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
  if(NOT MSVC)
    target_compile_options(${_target} PRIVATE -fno-strict-aliasing -ffp-contract=off)
  endif()
endforeach()

defold_install_targets(TARGETS ${BASISU_TARGETS}
  ARCHIVE DESTINATION "lib/${TARGET_PLATFORM}")

# Retire dlib's generated archives after installing their replacements. Otherwise
# Waf and SDK consumers can find the old version first in SDK/lib.
if(NOT WITH_MSAN)
  foreach(_target IN ITEMS basis_transcoder basis_encoder basis_encoder_noasan)
    install(CODE "file(REMOVE \"\$ENV{DESTDIR}${DEFOLD_SDK_ROOT}/lib/${TARGET_PLATFORM}/${CMAKE_STATIC_LIBRARY_PREFIX}${_target}${CMAKE_STATIC_LIBRARY_SUFFIX}\")")
    if(TARGET_PLATFORM MATCHES "win32$")
      install(CODE "file(REMOVE \"\$ENV{DESTDIR}${DEFOLD_SDK_ROOT}/lib/${TARGET_PLATFORM}/lib${_target}.lib\")")
    endif()
  endforeach()

  # The uninstrumented encoder is shared by tools and editor JNI.
  install(CODE "file(REMOVE \"\$ENV{DESTDIR}${DEFOLD_SDK_ROOT}/ext/lib/${TARGET_PLATFORM}/${CMAKE_STATIC_LIBRARY_PREFIX}basis_encoder_noasan${CMAKE_STATIC_LIBRARY_SUFFIX}\")")
endif()

install(DIRECTORY "${BASISU_SOURCE_DIR}/encoder"
                  "${BASISU_SOURCE_DIR}/transcoder"
                  "${BASISU_SOURCE_DIR}/zstd"
  DESTINATION include/basis
  FILES_MATCHING PATTERN "*.h" PATTERN "*.inl" PATTERN "*.inc" PATTERN "*.hh")
install(FILES "${BASISU_SOURCE_DIR}/LICENSE" "${BASISU_SOURCE_DIR}/NOTICE"
  DESTINATION share/licenses/basisu)
install(DIRECTORY "${BASISU_SOURCE_DIR}/LICENSES/" DESTINATION share/licenses/basisu)
