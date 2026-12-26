cmake_minimum_required(VERSION 4.0)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../scripts/cmake")
include(defold)

project(defold_dlib LANGUAGES ${DEFOLD_LANGUAGE_LIST})

set(DLIB_ROOT "${CMAKE_CURRENT_LIST_DIR}")
set(DLIB_SRC_DIR "${DLIB_ROOT}/src")
set(DLIB_CORE_DIR "${DLIB_SRC_DIR}/dlib")
set(DLIB_MBEDTLS_DIR "${DLIB_SRC_DIR}/mbedtls")
set(DLIB_DEPENDENCIES zip mbedtls lz4)
set(DLIB_NOASAN_DEPENDENCIES zip_noasan mbedtls_noasan lz4)
set(DLIB_SHARED_DEPENDENCIES profile_null_noasan mbedtls_noasan zip_noasan lz4)

defold_import_external(lz4 "${DEFOLD_SDK_ROOT}/ext/lib/${TARGET_PLATFORM}/liblz4${CMAKE_STATIC_LIBRARY_SUFFIX}")

file(GLOB_RECURSE DLIB_DMSDK_HEADERS CONFIGURE_DEPENDS
  "${DLIB_SRC_DIR}/dmsdk/*.h"
  "${DLIB_SRC_DIR}/dmsdk/*.hpp")

function(dlib_append_unique out_var)
  set(_values ${${out_var}})
  foreach(_value IN LISTS ARGN)
    if(_value AND NOT _value IN_LIST _values)
      list(APPEND _values "${_value}")
    endif()
  endforeach()
  set(${out_var} "${_values}" PARENT_SCOPE)
endfunction()

function(dlib_remove_matching in_out_var)
  set(_sources ${${in_out_var}})
  foreach(_pattern IN LISTS ARGN)
    list(FILTER _sources EXCLUDE REGEX "${_pattern}")
  endforeach()
  set(${in_out_var} "${_sources}" PARENT_SCOPE)
endfunction()

function(dlib_target_os out_var)
  if(TARGET_PLATFORM MATCHES "win32$")
    set(_target_os "win32")
  elseif(TARGET_PLATFORM MATCHES "macos$")
    set(_target_os "macos")
  elseif(TARGET_PLATFORM MATCHES "ios$")
    set(_target_os "ios")
  elseif(TARGET_PLATFORM MATCHES "android$")
    set(_target_os "android")
  elseif(TARGET_PLATFORM MATCHES "linux$")
    set(_target_os "linux")
  elseif(TARGET_PLATFORM MATCHES "web$")
    set(_target_os "web")
  elseif(TARGET_PLATFORM MATCHES "nx64$")
    set(_target_os "nx64")
  elseif(TARGET_PLATFORM MATCHES "ps5$")
    set(_target_os "ps5")
  elseif(TARGET_PLATFORM MATCHES "ps4$")
    set(_target_os "ps4")
  elseif(TARGET_PLATFORM MATCHES "xbone$")
    set(_target_os "xbone")
  else()
    set(_target_os "${TARGET_PLATFORM_OS}")
  endif()
  set(${out_var} "${_target_os}" PARENT_SCOPE)
endfunction()

function(dlib_select_feature out_selected out_all feature_base)
  set(options)
  set(oneValueArgs)
  set(multiValueArgs EXTRA_TAGS PREFERRED_TAGS)
  cmake_parse_arguments(DFEAT "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

  defold_select_feature_sources(_selected _all
    BASE_DIR "${DLIB_SRC_DIR}"
    FEATURE "${feature_base}"
    PLATFORM "${TARGET_PLATFORM}"
    PRIVATE_ROOT "${DEFOLD_PRIVATE_REPO_ROOT}"
    EXTRA_TAGS ${DFEAT_EXTRA_TAGS}
    PREFERRED_TAGS ${DFEAT_PREFERRED_TAGS})
  set(${out_selected} "${_selected}" PARENT_SCOPE)
  set(${out_all} "${_all}" PARENT_SCOPE)
endfunction()

dlib_target_os(DLIB_TARGET_OS)
defold_feature_enabled(mbedtls DLIB_USE_MBEDTLS)

set(DLIB_ZLIB_DEFINES ZLIB_CONST)
if(NOT TARGET_PLATFORM MATCHES "win32$")
  list(APPEND DLIB_ZLIB_DEFINES Z_HAVE_UNISTD_H HAVE_HIDDEN)
endif()

set(DLIB_EXTRA_DEFINES
  ${DLIB_ZLIB_DEFINES}
  MINIZ_NO_TIME
  ZIP_ENABLE_INFLATE=1
  ZIP_ENABLE_DEFLATE=0
  ZIP_HAVE_SYMLINK=0)
if(NOT TARGET_PLATFORM MATCHES "win32$")
  list(APPEND DLIB_EXTRA_DEFINES CONFIG_USE_DEV_URANDOM)
endif()

set(DLIB_MBEDTLS_DEFINES
  MBEDTLS_THREADING_ALT
  MBEDTLS_THREADING_C
  DM_MBEDTLS_DISABLE_ASM
  "MBEDTLS_USER_CONFIG_FILE=\"mbedtls_user_config.h\""
  "TF_PSA_CRYPTO_USER_CONFIG_FILE=\"tf_psa_crypto_user_config.h\"")
if(TARGET_PLATFORM STREQUAL "wasm-web")
  list(APPEND DLIB_MBEDTLS_DEFINES DM_MBEDTLS_CRYPTO_ONLY)
elseif(NOT DLIB_TARGET_OS MATCHES "^(macos|ios|web)$")
  list(APPEND DLIB_MBEDTLS_DEFINES DM_MBEDTLS_TLS_CLIENT_ONLY)
endif()
if(CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo|MinSizeRel)$")
  list(APPEND DLIB_MBEDTLS_DEFINES DM_MBEDTLS_ERROR_STRERROR_DUMMY)
else()
  list(APPEND DLIB_MBEDTLS_DEFINES DM_MBEDTLS_ERROR_C)
endif()

set(DLIB_PUBLIC_INCLUDE_DIRS
  "${DLIB_SRC_DIR}"
  "${DLIB_MBEDTLS_DIR}/defold"
  "${DLIB_MBEDTLS_DIR}"
  "${DLIB_MBEDTLS_DIR}/include"
  "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/include"
  "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/drivers/builtin/include")

set(DLIB_MBEDTLS_INCLUDE_DIRS
  ${DLIB_PUBLIC_INCLUDE_DIRS}
  "${DLIB_MBEDTLS_DIR}/library"
  "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/core"
  "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/dispatch"
  "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/drivers/builtin/src"
  "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/drivers/everest/include"
  "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/drivers/p256-m"
  "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/drivers/pqcp/include"
  "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/extras"
  "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/platform"
  "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/utilities")

file(GLOB DLIB_BASE_SOURCES CONFIGURE_DEPENDS
     "${DLIB_CORE_DIR}/*.cpp"
     "${DLIB_CORE_DIR}/http/*.cpp"
     "${DLIB_CORE_DIR}/simd/simd.cpp"
     "${DLIB_SRC_DIR}/zlib/*.c")

set(DLIB_FEATURE_SOURCES)
set(DLIB_FEATURE_FILES)
foreach(_feature IN ITEMS
    dlib/condition_variable
    dlib/crypt
    dlib/file_descriptor
    dlib/log
    dlib/mutex
    dlib/socket
    dlib/spinlock
    dlib/sslsocket
    dlib/sys
    dlib/time
    dlib/thread
    dlib/zip)
  set(_extra_tags)
  set(_preferred_tags)
  if(_feature STREQUAL "dlib/crypt")
    if(DLIB_USE_MBEDTLS AND DLIB_TARGET_OS MATCHES "^(macos|ios)$")
      set(_preferred_tags mbedtls)
    elseif(DLIB_TARGET_OS MATCHES "^(macos|ios)$")
      set(_extra_tags)
    else()
      set(_extra_tags mbedtls)
    endif()
  elseif(_feature STREQUAL "dlib/sslsocket")
    if(DLIB_USE_MBEDTLS AND DLIB_TARGET_OS MATCHES "^(macos|ios)$")
      set(_preferred_tags mbedtls)
    elseif(NOT DLIB_TARGET_OS MATCHES "^(macos|ios|web)$")
      set(_extra_tags mbedtls)
    endif()
  elseif(_feature STREQUAL "dlib/sys")
    if(DLIB_TARGET_OS MATCHES "^(android|linux|macos|ios|web|nx64)$")
      set(_extra_tags posix)
    endif()
  elseif(_feature STREQUAL "dlib/spinlock")
    if(DLIB_TARGET_OS MATCHES "^(win32|web)$")
      set(_preferred_tags atomic)
    elseif(DLIB_TARGET_OS STREQUAL "linux")
      set(_preferred_tags posix)
    elseif(DLIB_TARGET_OS MATCHES "^(nx64|ps4|ps5|xbone)$")
      set(_preferred_tags ${DLIB_TARGET_OS})
    endif()
  endif()
  dlib_select_feature(_selected _all "${_feature}" EXTRA_TAGS ${_extra_tags} PREFERRED_TAGS ${_preferred_tags})
  dlib_append_unique(DLIB_FEATURE_SOURCES ${_selected})
  dlib_append_unique(DLIB_FEATURE_FILES ${_all})
endforeach()

set(DLIB_SOURCES ${DLIB_BASE_SOURCES})
foreach(_feature_file IN LISTS DLIB_FEATURE_FILES)
  list(REMOVE_ITEM DLIB_SOURCES "${_feature_file}")
endforeach()
dlib_append_unique(DLIB_SOURCES ${DLIB_FEATURE_SOURCES})
dlib_remove_matching(DLIB_SOURCES "/image\\.cpp$" "/image_null\\.cpp$")
dlib_remove_matching(DLIB_SOURCES "_null\\.cpp$")
if(TARGET_PLATFORM MATCHES "web$")
  dlib_remove_matching(DLIB_SOURCES "/http_cache\\.cpp$" "/http_cache_verify\\.cpp$" "/configfile_http\\.cpp$" "/http_service\\.cpp$")
  list(APPEND DLIB_SOURCES
    "${DLIB_CORE_DIR}/http_cache_null.cpp"
    "${DLIB_CORE_DIR}/configfile_http_null.cpp"
    "${DLIB_CORE_DIR}/http/http_service_null.cpp")
endif()

file(GLOB DLIB_ZIP_SOURCES CONFIGURE_DEPENDS "${DLIB_SRC_DIR}/zip/*.c")
defold_add_library(zip STATIC ${DLIB_ZIP_SOURCES})
target_include_directories(zip PUBLIC "${DLIB_SRC_DIR}" "${DLIB_SRC_DIR}/zip")
target_compile_definitions(zip PUBLIC ${DLIB_EXTRA_DEFINES})

defold_add_library(zip_noasan STATIC ${DLIB_ZIP_SOURCES})
target_include_directories(zip_noasan PUBLIC "${DLIB_SRC_DIR}" "${DLIB_SRC_DIR}/zip")
target_compile_definitions(zip_noasan PUBLIC ${DLIB_EXTRA_DEFINES})

if(TARGET_PLATFORM STREQUAL "wasm-web")
  set(DLIB_MBEDTLS_SOURCES
    "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/drivers/builtin/src/md5.c"
    "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/drivers/builtin/src/sha1.c"
    "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/drivers/builtin/src/sha256.c"
    "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/drivers/builtin/src/sha512.c"
    "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/extras/md.c"
    "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/platform/platform.c"
    "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/platform/platform_util.c"
    "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/utilities/base64.c"
    "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/utilities/constant_time.c")
else()
  file(GLOB_RECURSE DLIB_MBEDTLS_SOURCES CONFIGURE_DEPENDS
       "${DLIB_MBEDTLS_DIR}/library/*.c"
       "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/core/*.c"
       "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/drivers/builtin/src/*.c"
       "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/extras/*.c"
       "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/platform/*.c"
       "${DLIB_MBEDTLS_DIR}/tf-psa-crypto/utilities/*.c")
endif()

if(DM_MBEDTLS_CUSTOM_NET)
  dlib_remove_matching(DLIB_MBEDTLS_SOURCES "/net_sockets\\.c$")
endif()

# Share objects between the engine and host tool archives when both use the same flags.
function(dlib_add_static_variants target out_targets)
  set(_sources ${ARGN})
  set(_targets ${target} ${target}_noasan)
  if(NOT _DEFOLD_ACTIVE_SANITIZER)
    set(_archive_source "")
    if(CMAKE_GENERATOR STREQUAL "Xcode")
      # Xcode needs a Sources build phase on each final target to run the archiver.
      list(POP_FRONT _sources _archive_source)
    endif()
    defold_add_library(${target}_objects OBJECT ${_sources})
    list(APPEND _targets ${target}_objects)
    set(_sources ${_archive_source} $<TARGET_OBJECTS:${target}_objects>)
  endif()
  defold_add_library(${target} STATIC ${_sources})
  defold_add_library(${target}_noasan STATIC ${_sources})
  set(${out_targets} ${_targets} PARENT_SCOPE)
endfunction()

dlib_add_static_variants(mbedtls _mbedtls_targets ${DLIB_MBEDTLS_SOURCES})
set_target_properties(mbedtls PROPERTIES OUTPUT_NAME dmbedtls)
set_target_properties(mbedtls_noasan PROPERTIES OUTPUT_NAME dmbedtls_noasan)
foreach(_mbedtls_target IN LISTS _mbedtls_targets)
  target_include_directories(${_mbedtls_target} PUBLIC ${DLIB_MBEDTLS_INCLUDE_DIRS})
  target_compile_definitions(${_mbedtls_target} PUBLIC ${DLIB_MBEDTLS_DEFINES})
endforeach()

# Keep the LZ4 wrapper's compression and decompression independently removable.
if(NOT MSVC_CL)
  set_source_files_properties("${DLIB_CORE_DIR}/lz4.cpp" PROPERTIES
    COMPILE_OPTIONS "-ffunction-sections;-fdata-sections")
endif()

dlib_add_static_variants(dlib _dlib_targets ${DLIB_SOURCES})
if(TARGET dlib_objects)
  defold_target_link_libraries(dlib_objects "${TARGET_PLATFORM}" ${DLIB_DEPENDENCIES})
endif()
defold_target_link_libraries(dlib "${TARGET_PLATFORM}" SCOPE PUBLIC ${DLIB_DEPENDENCIES})
defold_target_link_libraries(dlib_noasan "${TARGET_PLATFORM}" SCOPE PUBLIC ${DLIB_NOASAN_DEPENDENCIES})
set_target_properties(dlib_noasan PROPERTIES DEFOLD_SDK_HEADERS_TARGET dlib_sdk_headers)

foreach(_dlib_target IN LISTS _dlib_targets)
  target_include_directories(${_dlib_target} PUBLIC ${DLIB_PUBLIC_INCLUDE_DIRS})
  target_compile_definitions(${_dlib_target}
    PUBLIC ${DLIB_EXTRA_DEFINES} ${DLIB_MBEDTLS_DEFINES}
    PRIVATE "DLIB_LOG_DOMAIN=\"DLIB\"")
  defold_target_link_socket(${_dlib_target} "${TARGET_PLATFORM}" SCOPE PUBLIC)
endforeach()
if(TARGET_PLATFORM MATCHES "^(arm64-macos|x86_64-macos|arm64-ios|arm64_sim-ios)$")
  foreach(_dlib_target IN ITEMS dlib dlib_noasan)
    target_link_options(${_dlib_target} PUBLIC "-Wl,-framework,CFNetwork" "-Wl,-framework,Security")
  endforeach()
endif()

defold_add_library(image STATIC "${DLIB_CORE_DIR}/image.cpp")
target_include_directories(image PUBLIC "${DLIB_SRC_DIR}")
target_compile_definitions(image
  PUBLIC ${DLIB_EXTRA_DEFINES}
  PRIVATE "DLIB_LOG_DOMAIN=\"DLIB\"")

defold_add_library(image_noasan STATIC "${DLIB_CORE_DIR}/image.cpp")
target_include_directories(image_noasan PUBLIC "${DLIB_SRC_DIR}")
target_compile_definitions(image_noasan
  PUBLIC ${DLIB_EXTRA_DEFINES}
  PRIVATE "DLIB_LOG_DOMAIN=\"DLIB\"")
set_target_properties(image_noasan PROPERTIES DEFOLD_SDK_HEADERS_TARGET dlib_sdk_headers)

defold_add_library(image_null STATIC "${DLIB_CORE_DIR}/image_null.cpp")
target_include_directories(image_null PUBLIC "${DLIB_SRC_DIR}")
target_compile_definitions(image_null PUBLIC ${DLIB_EXTRA_DEFINES})
set_target_properties(image_null PROPERTIES DEFOLD_SDK_HEADERS_TARGET dlib_sdk_headers)

defold_add_library(image_null_noasan STATIC "${DLIB_CORE_DIR}/image_null.cpp")
target_include_directories(image_null_noasan PUBLIC "${DLIB_SRC_DIR}")
target_compile_definitions(image_null_noasan PUBLIC ${DLIB_EXTRA_DEFINES})
set_target_properties(image_null_noasan PROPERTIES DEFOLD_SDK_HEADERS_TARGET dlib_sdk_headers)

defold_add_library(profile_null STATIC "${DLIB_CORE_DIR}/profile/profile_null.cpp")
target_include_directories(profile_null PUBLIC "${DLIB_SRC_DIR}" "${DLIB_CORE_DIR}/profile")
target_compile_definitions(profile_null PUBLIC ${DLIB_EXTRA_DEFINES})

defold_add_library(profile_null_noasan STATIC "${DLIB_CORE_DIR}/profile/profile_null.cpp")
target_include_directories(profile_null_noasan PUBLIC "${DLIB_SRC_DIR}" "${DLIB_CORE_DIR}/profile")
target_compile_definitions(profile_null_noasan PUBLIC ${DLIB_EXTRA_DEFINES})
set_target_properties(profile_null_noasan PROPERTIES DEFOLD_SDK_HEADERS_TARGET dlib_sdk_headers)

defold_add_library(profile STATIC "${DLIB_CORE_DIR}/profile/profile.cpp")
target_include_directories(profile PUBLIC "${DLIB_SRC_DIR}" "${DLIB_CORE_DIR}/profile")
target_compile_definitions(profile
  PUBLIC ${DLIB_EXTRA_DEFINES}
  PRIVATE "DLIB_LOG_DOMAIN=\"DLIB\"")

defold_add_library(profile_noasan STATIC "${DLIB_CORE_DIR}/profile/profile.cpp")
target_include_directories(profile_noasan PUBLIC "${DLIB_SRC_DIR}" "${DLIB_CORE_DIR}/profile")
target_compile_definitions(profile_noasan
  PUBLIC ${DLIB_EXTRA_DEFINES}
  PRIVATE "DLIB_LOG_DOMAIN=\"DLIB\"")
set_target_properties(profile_noasan PROPERTIES DEFOLD_SDK_HEADERS_TARGET dlib_sdk_headers)

if(TARGET_PLATFORM MATCHES "^(x86_64-linux|arm64-linux|x86_64-win32|x86_64-macos|arm64-macos)$")
  defold_add_library(dlib_shared SHARED ${DLIB_SOURCES})
  defold_target_skip_sanitizer(dlib_shared)
  target_include_directories(dlib_shared PUBLIC ${DLIB_PUBLIC_INCLUDE_DIRS})
  target_compile_definitions(dlib_shared
    PUBLIC ${DLIB_EXTRA_DEFINES} ${DLIB_MBEDTLS_DEFINES}
    PRIVATE DM_DLIB_SHARED "DLIB_LOG_DOMAIN=\"DLIB\"")
  defold_target_link_libraries(dlib_shared "${TARGET_PLATFORM}" ${DLIB_SHARED_DEPENDENCIES})
  set_target_properties(dlib_shared PROPERTIES DEFOLD_SDK_HEADERS_TARGET dlib_sdk_headers)
  defold_target_link_socket(dlib_shared "${TARGET_PLATFORM}" PRIVATE)
  if(TARGET_PLATFORM MATCHES "macos$")
    foreach(_fw IN ITEMS CFNetwork Security)
      target_link_options(dlib_shared PRIVATE "-Wl,-framework,${_fw}")
    endforeach()
  endif()
  defold_codesign_target(dlib_shared "../engine/darwin/entitlements-macos-debug.plist")

  if(NOT TARGET_PLATFORM MATCHES "win32$")
    defold_add_library(dlib_memprofile SHARED "${DLIB_CORE_DIR}/memprofile.cpp")
    target_include_directories(dlib_memprofile PUBLIC "${DLIB_SRC_DIR}")
    target_compile_definitions(dlib_memprofile PRIVATE DM_LIBMEMPROFILE)
    if(TARGET_PLATFORM MATCHES "linux$")
      target_link_libraries(dlib_memprofile PRIVATE dl)
    endif()
  endif()
endif()

if(WITH_MEMORY_SCOPES AND BUILD_TESTS AND NOT TARGET dlib_memprofile)
  # Targets without a preloadable library use the same hooks as profilerext.
  defold_add_library(dlib_memprofile STATIC "${DLIB_CORE_DIR}/memprofile.cpp")
  target_include_directories(dlib_memprofile PRIVATE "${DLIB_SRC_DIR}")
  target_compile_definitions(dlib_memprofile PRIVATE DM_LIBMEMPROFILE DM_EMBEDDED_MEMPROFILE)
  target_link_options(dlib_memprofile INTERFACE ${DEFOLD_MEMORY_LINK_FLAGS})
endif()

set(DLIB_INSTALL_TARGETS
  dlib dlib_noasan zip zip_noasan mbedtls mbedtls_noasan
  image image_noasan image_null image_null_noasan
  profile profile_noasan profile_null profile_null_noasan)
if(TARGET dlib_shared)
  list(APPEND DLIB_INSTALL_TARGETS dlib_shared)
endif()
if(TARGET dlib_memprofile AND TARGET_PLATFORM MATCHES "-(linux|macos)$")
  list(APPEND DLIB_INSTALL_TARGETS dlib_memprofile)
endif()

defold_install_targets(TARGETS ${DLIB_INSTALL_TARGETS}
        ARCHIVE DESTINATION lib/${TARGET_PLATFORM}
        LIBRARY DESTINATION lib/${TARGET_PLATFORM}
        RUNTIME DESTINATION lib/${TARGET_PLATFORM})
if(WITH_MEMORY_SCOPES AND TARGET_PLATFORM MATCHES "macos$")
  set_target_properties(dlib_memprofile PROPERTIES INSTALL_NAME_DIR "@rpath")
endif()

set(DLIB_PUBLIC_HEADERS
  "${DLIB_CORE_DIR}/align.h"
  "${DLIB_CORE_DIR}/array.h"
  "${DLIB_CORE_DIR}/atomic.h"
  "${DLIB_CORE_DIR}/buffer.h"
  "${DLIB_CORE_DIR}/condition_variable.h"
  "${DLIB_CORE_DIR}/configfile.h"
  "${DLIB_CORE_DIR}/context_registry.h"
  "${DLIB_CORE_DIR}/crypt.h"
  "${DLIB_CORE_DIR}/dalloca.h"
  "${DLIB_CORE_DIR}/dlib.h"
  "${DLIB_CORE_DIR}/double_linked_list.h"
  "${DLIB_CORE_DIR}/dstrings.h"
  "${DLIB_CORE_DIR}/easing.h"
  "${DLIB_CORE_DIR}/endian.h"
  "${DLIB_CORE_DIR}/endian.hpp"
  "${DLIB_CORE_DIR}/hash.h"
  "${DLIB_CORE_DIR}/hashtable.h"
  "${DLIB_CORE_DIR}/http_cache_verify.h"
  "${DLIB_CORE_DIR}/image.h"
  "${DLIB_CORE_DIR}/index_pool.h"
  "${DLIB_CORE_DIR}/inline.h"
  "${DLIB_CORE_DIR}/jobsystem.h"
  "${DLIB_CORE_DIR}/log.h"
  "${DLIB_CORE_DIR}/lz4.h"
  "${DLIB_CORE_DIR}/math.h"
  "${DLIB_CORE_DIR}/memory.h"
  "${DLIB_CORE_DIR}/memprofile.h"
  "${DLIB_CORE_DIR}/message.h"
  "${DLIB_CORE_DIR}/mdns.h"
  "${DLIB_CORE_DIR}/mutex.h"
  "${DLIB_CORE_DIR}/object_pool.h"
  "${DLIB_CORE_DIR}/opaque_handle_container.h"
  "${DLIB_CORE_DIR}/path.h"
  "${DLIB_CORE_DIR}/platform.h"
  "${DLIB_CORE_DIR}/poolallocator.h"
  "${DLIB_CORE_DIR}/pprint.h"
  "${DLIB_CORE_DIR}/profile/profile.h"
  "${DLIB_CORE_DIR}/safe_windows.h"
  "${DLIB_CORE_DIR}/set.h"
  "${DLIB_CORE_DIR}/shared_library.h"
  "${DLIB_CORE_DIR}/socket.h"
  "${DLIB_CORE_DIR}/sslsocket.h"
  "${DLIB_CORE_DIR}/spinlock.h"
  "${DLIB_CORE_DIR}/static_assert.h"
  "${DLIB_CORE_DIR}/stringpool.h"
  "${DLIB_CORE_DIR}/sys.h"
  "${DLIB_CORE_DIR}/template.h"
  "${DLIB_CORE_DIR}/thread.h"
  "${DLIB_CORE_DIR}/time.h"
  "${DLIB_CORE_DIR}/transform.h"
  "${DLIB_CORE_DIR}/trig_lookup.h"
  "${DLIB_CORE_DIR}/uri.h"
  "${DLIB_CORE_DIR}/utf8.h"
  "${DLIB_CORE_DIR}/vmath.h"
  "${DLIB_CORE_DIR}/webserver.h"
  "${DLIB_CORE_DIR}/zlib.h"
  "${DLIB_CORE_DIR}/zip.h"
  "${DLIB_CORE_DIR}/testutil.h")

set(DLIB_HTTP_PUBLIC_HEADERS
  "${DLIB_CORE_DIR}/http/http_cache.h"
  "${DLIB_CORE_DIR}/http/http_client.h"
  "${DLIB_CORE_DIR}/http/http_service.h"
  "${DLIB_CORE_DIR}/http/http_server.h")

defold_add_sdk_headers_target(dlib_public_sdk_headers
  DESTINATION include/dlib
  FILES ${DLIB_PUBLIC_HEADERS}
  DEPENDS dlib)

defold_add_sdk_headers_target(dlib_http_sdk_headers
  DESTINATION include/dlib/http
  FILES ${DLIB_HTTP_PUBLIC_HEADERS}
  DEPENDS dlib)

defold_add_sdk_headers_target(dlib_profile_sdk_headers
  DESTINATION include/dlib/profile
  FILES "${DLIB_CORE_DIR}/profile/profile.h"
  DEPENDS dlib)

set(DLIB_SIMD_SDK_HEADERS
  "${DLIB_CORE_DIR}/simd/simd.h"
  "${DLIB_CORE_DIR}/simd/simd_neon.h"
  "${DLIB_CORE_DIR}/simd/simd_scalar.h"
  "${DLIB_CORE_DIR}/simd/simd_sse3.h"
  "${DLIB_CORE_DIR}/simd/simd_wasm.h")
defold_add_sdk_headers_target(dlib_simd_sdk_headers
  DESTINATION include/dlib/simd
  FILES ${DLIB_SIMD_SDK_HEADERS}
  DEPENDS dlib)

set(DLIB_SDK_HEADER_TARGETS
  dlib_public_sdk_headers
  dlib_http_sdk_headers
  dlib_profile_sdk_headers
  dlib_simd_sdk_headers
  dlib_dmsdk_sdk_headers)
defold_add_sdk_headers_target(dlib_dmsdk_sdk_headers
  DESTINATION sdk/include/dmsdk
  SOURCE_ROOT "${DLIB_SRC_DIR}/dmsdk"
  FILES ${DLIB_DMSDK_HEADERS}
  DEPENDS dlib)

add_custom_target(dlib_sdk_headers
  DEPENDS ${DLIB_SDK_HEADER_TARGETS})

install(FILES ${DLIB_PUBLIC_HEADERS} DESTINATION include/dlib)
install(FILES ${DLIB_HTTP_PUBLIC_HEADERS} DESTINATION include/dlib/http)
install(FILES ${DLIB_SIMD_SDK_HEADERS} DESTINATION include/dlib/simd)

install(FILES "${DLIB_CORE_DIR}/profile/profile.h" DESTINATION include/dlib/profile)
install(DIRECTORY "${DLIB_SRC_DIR}/stb/" DESTINATION ext/include/stb FILES_MATCHING PATTERN "*.h")
install(DIRECTORY "${DLIB_SRC_DIR}/jc/" DESTINATION ext/include/jc FILES_MATCHING PATTERN "*.h")
install(FILES "${DLIB_SRC_DIR}/python/dlib/__init__.py" DESTINATION lib/python/dlib)
install(FILES "${DLIB_CORE_DIR}/memprofile.py" DESTINATION lib/python)
install(PROGRAMS "${DLIB_ROOT}/bin/memprofile.sh" DESTINATION bin)
install(DIRECTORY "${DLIB_SRC_DIR}/cs/dmsdk/" DESTINATION sdk/cs/dmsdk FILES_MATCHING PATTERN "*.cs")
if(TARGET_PLATFORM MATCHES "web$")
  defold_install_js_library("${DLIB_CORE_DIR}/js/library_sys.js")
  foreach(_dlib_target IN ITEMS dlib dlib_noasan)
    defold_target_link_libraries_web(${_dlib_target} "${TARGET_PLATFORM}" SCOPE INTERFACE library_sys.js)
    set_property(TARGET ${_dlib_target} APPEND PROPERTY INTERFACE_LINK_DEPENDS "${DEFOLD_LIB_DIR}/js/library_sys.js")
  endforeach()
endif()

set(DLIB_JAVA_BUILD_DIR "${CMAKE_CURRENT_BINARY_DIR}/java_classes")
set(DLIB_JAR "${CMAKE_CURRENT_BINARY_DIR}/dlib.jar")
add_custom_command(
  OUTPUT "${DLIB_JAR}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${DLIB_JAVA_BUILD_DIR}"
  COMMAND "${DEFOLD_JAVAC_EXECUTABLE}" -g --release 8 -Xlint:-options -d "${DLIB_JAVA_BUILD_DIR}" "${DLIB_SRC_DIR}/java/com/dynamo/crypt/Crypt.java"
  COMMAND "${Java_JAR_EXECUTABLE}" cf "${DLIB_JAR}" -C "${DLIB_JAVA_BUILD_DIR}" .
  DEPENDS "${DLIB_SRC_DIR}/java/com/dynamo/crypt/Crypt.java"
  VERBATIM)
add_custom_target(dlib_java ALL DEPENDS "${DLIB_JAR}")
install(FILES "${DLIB_JAR}" DESTINATION share/java)

if(BUILD_TESTS)
  add_subdirectory(src/test)
endif()
