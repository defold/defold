cmake_minimum_required(VERSION 4.0)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../../../scripts/cmake")
include(defold)

set(SDK_TEST_ROOT "${CMAKE_CURRENT_LIST_DIR}")
get_filename_component(SDK_ROOT "${SDK_TEST_ROOT}/../.." ABSOLUTE)
set(SDK_SRC_DIR "${SDK_ROOT}/src")
set(SDK_INSTALLED_INCLUDE_DIR "${DEFOLD_SDK_ROOT}/sdk/include")
set(SDK_GENERATED_TEST_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${SDK_GENERATED_TEST_DIR}")

set(SDK_GENERATED_HEADER_TARGETS
  ddf_generated_sources
  gameobject_proto_headers
  gamesys_proto_headers
  gamesys_model_proto_headers
  graphics_proto_header
  input_proto_headers
  particle_proto_headers
  render_proto_headers
  rig_proto_headers
  script_proto_headers)

set(SDK_EXTRA_INCLUDE_DIR)
foreach(_sdk_header_generator IN LISTS SDK_GENERATED_HEADER_TARGETS)
  if(NOT TARGET ${_sdk_header_generator})
    set(SDK_EXTRA_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/extra")
    break()
  endif()
endforeach()
set(SDK_HEADER_TEST_DEPENDENCIES ${SDK_GENERATED_HEADER_TARGETS})
if(SDK_EXTRA_INCLUDE_DIR)
  set(SDK_TEST_INCLUDE_DIR "${SDK_INSTALLED_INCLUDE_DIR}")
  list(APPEND SDK_HEADER_TEST_DEPENDENCIES
    dlib_sdk_headers engine_sdk_headers extension_sdk_headers graphics_sdk_headers
    hid_sdk_headers lua_sdk_headers script_sdk_headers sound_sdk_headers)
  # Partial builds need installed headers when their generators are unavailable.
  # Keep the fallback filtered to catch private includes in SDK headers, and
  # avoid watching installed DDF headers during full engine builds.
  file(GLOB_RECURSE SDK_EXTRA_HEADERS CONFIGURE_DEPENDS
    "${DEFOLD_INCLUDE_DIR}/*ddf*.h"
    "${DEFOLD_INCLUDE_DIR}/res_*.h")
  foreach(_extra_header IN LISTS SDK_EXTRA_HEADERS)
    file(RELATIVE_PATH _extra_relative "${DEFOLD_INCLUDE_DIR}" "${_extra_header}")
    get_filename_component(_extra_relative_dir "${SDK_EXTRA_INCLUDE_DIR}/${_extra_relative}" DIRECTORY)
    file(MAKE_DIRECTORY "${_extra_relative_dir}")
    configure_file("${_extra_header}" "${SDK_EXTRA_INCLUDE_DIR}/${_extra_relative}" COPYONLY)
  endforeach()
  file(GLOB_RECURSE _sdk_header_candidates CONFIGURE_DEPENDS
    RELATIVE "${SDK_INSTALLED_INCLUDE_DIR}/dmsdk"
    "${SDK_INSTALLED_INCLUDE_DIR}/dmsdk/*.h"
    "${SDK_INSTALLED_INCLUDE_DIR}/dmsdk/*.hpp")
else()
  # Use the source headers registered for installation. Watching the live SDK would
  # reconfigure Ninja whenever Bob's dependencies or the engine are installed.
  set(_sdk_header_candidates ${DEFOLD_DMSDK_HEADER_NAMES})
  # Vectormath is supplied by install_ext. Expose that package without letting
  # old engine headers in the installed SDK satisfy an include in a full build.
  set(_sdk_vectormath_dir "${SDK_INSTALLED_INCLUDE_DIR}/dmsdk/vectormath")
  file(GLOB_RECURSE _sdk_package_files CONFIGURE_DEPENDS RELATIVE "${SDK_INSTALLED_INCLUDE_DIR}/dmsdk"
    "${_sdk_vectormath_dir}/*")
  list(TRANSFORM _sdk_package_files PREPEND "${SDK_INSTALLED_INCLUDE_DIR}/dmsdk/" OUTPUT_VARIABLE _sdk_package_sources)
  set(_sdk_stage_files ${_sdk_header_candidates} ${_sdk_package_files})
  set(_sdk_stage_sources ${DEFOLD_DMSDK_HEADER_SOURCES} ${_sdk_package_sources})
  # A removed header must invalidate consumers even if every surviving header keeps its timestamp.
  string(SHA256 _sdk_manifest_hash "${_sdk_stage_files}")
  string(SUBSTRING "${_sdk_manifest_hash}" 0 16 _sdk_manifest_id)
  set(_sdk_stage_script "${CMAKE_CURRENT_BINARY_DIR}/stage_test_headers.cmake")
  configure_file(stage_test_headers.cmake.in "${_sdk_stage_script}" @ONLY)
  set(_sdk_stage_root "${CMAKE_CURRENT_BINARY_DIR}/sdk-headers/$<IF:$<BOOL:$<CONFIG>>,$<CONFIG>,default>")
  set(SDK_TEST_HEADER_STAGE "${_sdk_stage_root}/${_sdk_manifest_id}")
  set(SDK_TEST_INCLUDE_DIR "${SDK_TEST_HEADER_STAGE}/sdk/include")
  set(_sdk_header_stamp "${SDK_TEST_HEADER_STAGE}/headers.stamp")
  list(TRANSFORM _sdk_stage_files PREPEND "${SDK_TEST_INCLUDE_DIR}/dmsdk/" OUTPUT_VARIABLE _sdk_staged_headers)
  # Unchanged copies keep their timestamps. Make needs a primary output that records completion.
  add_custom_command(
    OUTPUT "${_sdk_header_stamp}" ${_sdk_staged_headers}
    COMMAND "${CMAKE_COMMAND}" "-DSTAGE_ROOT=${_sdk_stage_root}" -P "${_sdk_stage_script}"
    COMMAND "${CMAKE_COMMAND}" -E touch "${_sdk_header_stamp}"
    DEPENDS ${_sdk_stage_sources} "${_sdk_stage_script}"
    COMMENT "Staging public headers for SDK tests"
    VERBATIM)
  add_custom_target(sdk_test_headers DEPENDS "${_sdk_header_stamp}")
  list(APPEND SDK_HEADER_TEST_DEPENDENCIES sdk_test_headers)
endif()

function(sdk_write_if_different path content)
  if(EXISTS "${path}")
    file(READ "${path}" _sdk_existing_content)
    if(_sdk_existing_content STREQUAL content)
      return()
    endif()
  endif()
  file(WRITE "${path}" "${content}")
endfunction()

function(sdk_apply_header_test_settings target)
  set_property(TARGET ${target} PROPERTY LINK_LIBRARIES "")
  target_include_directories(${target} BEFORE PRIVATE "${SDK_TEST_INCLUDE_DIR}")
  target_include_directories(${target} PRIVATE
    "${SDK_SRC_DIR}"
    # Prefer headers generated by this build over installed fallback copies.
    "${DEFOLD_HOME}/engine/ddf/src"
    "${DEFOLD_DDF_BINARY_DIR}"
    "${DEFOLD_GAMEOBJECT_BINARY_DIR}"
    "${DEFOLD_GAMEOBJECT_BINARY_DIR}/src/proto"
    "${DEFOLD_GAMESYS_BINARY_DIR}"
    "${DEFOLD_GRAPHICS_BINARY_DIR}"
    "${DEFOLD_INPUT_BINARY_DIR}"
    "${DEFOLD_PARTICLE_BINARY_DIR}"
    "${DEFOLD_RENDER_BINARY_DIR}"
    "${DEFOLD_RIG_BINARY_DIR}"
    "${DEFOLD_SCRIPT_BINARY_DIR}"
    "${DEFOLD_EXT_INCLUDE_DIR}"
    "${DEFOLD_EXT_PLATFORM_INCLUDE_DIR}")
  if(SDK_EXTRA_INCLUDE_DIR)
    target_include_directories(${target} PRIVATE "${SDK_EXTRA_INCLUDE_DIR}")
  endif()
  target_compile_definitions(${target} PRIVATE
    __STDC_LIMIT_MACROS
    DDF_EXPOSE_DESCRIPTORS
    GOOGLE_PROTOBUF_NO_RTTI
    DM_USE_CMAKE
    DLIB_LOG_DOMAIN=\"SDK\")
  if(WITH_MEMORY_SCOPES)
    target_compile_definitions(${target} PRIVATE DM_MEMORY_SCOPES)
  endif()
  if(TARGET_PLATFORM MATCHES "^arm64|^x86_64")
    target_compile_definitions(${target} PRIVATE DM_PLATFORM_64BIT)
  else()
    target_compile_definitions(${target} PRIVATE DM_PLATFORM_32BIT)
  endif()
  if(TARGET_PLATFORM MATCHES "macos")
    target_compile_definitions(${target} PRIVATE DM_PLATFORM_MACOS DM_HOSTFS=\"\")
    if(TARGET_PLATFORM MATCHES "^arm64-")
      set(_sdk_test_arch arm64)
    else()
      set(_sdk_test_arch x86_64)
    endif()
    target_compile_options(${target} PRIVATE
      -mmacosx-version-min=${SDK_VERSION_MACOSX_MIN}
      -target ${_sdk_test_arch}-apple-darwin19)
  elseif(TARGET_PLATFORM MATCHES "ios")
    target_compile_definitions(${target} PRIVATE DM_PLATFORM_IOS DM_NO_SYSTEM_FUNCTION DM_HOSTFS=\"\")
  elseif(TARGET_PLATFORM MATCHES "android")
    target_compile_definitions(${target} PRIVATE ANDROID DM_HOSTFS=\"\")
    set(_sdk_android_ndk "${ANDROID_NDK}")
    if(NOT _sdk_android_ndk AND DEFINED CMAKE_ANDROID_NDK)
      set(_sdk_android_ndk "${CMAKE_ANDROID_NDK}")
    endif()
    if(_sdk_android_ndk)
      target_include_directories(${target} SYSTEM PRIVATE
        "${_sdk_android_ndk}/sources/android/native_app_glue"
        "${_sdk_android_ndk}/sources/android/cpufeatures")
    endif()
  elseif(TARGET_PLATFORM MATCHES "web")
    target_compile_definitions(${target} PRIVATE DM_PLATFORM_HTML5 DM_NO_SYSTEM_FUNCTION DM_HOSTFS=\"/node_vfs/\")
    if(TARGET_PLATFORM STREQUAL "wasm_pthread-web")
      target_compile_options(${target} PRIVATE -pthread)
    endif()
  elseif(TARGET_PLATFORM MATCHES "linux")
    target_compile_definitions(${target} PRIVATE DM_PLATFORM_LINUX DM_HOSTFS=\"\")
  elseif(TARGET_PLATFORM MATCHES "win32")
    target_compile_definitions(${target} PRIVATE
      DM_PLATFORM_WINDOWS
      WIN32
      _WIN32
      DM_HOSTFS=\"\"
      WINVER=0x0600
      _WIN32_WINNT=0x0600
      NOMINMAX
      _CRT_SECURE_NO_WARNINGS
      UNICODE
      _UNICODE)
    target_compile_options(${target} PRIVATE /FIdmsdk/dlib/safe_windows.h)
  elseif(TARGET_PLATFORM MATCHES "x86_64-xbone")
    target_compile_definitions(${target} PRIVATE
      DM_PLATFORM_VENDOR
      DM_PLATFORM_WINDOWS
      DM_NO_SYSTEM_FUNCTION
      DM_IPV6_UNSUPPORTED
      DM_PROTOBUF_USE_MACHINE_ENDIAN_H
      USE_PROTOBUF_LITTLE_ENDIAN
      DM_MBEDTLS_NO_SIGNAL_H
      DM_MBEDTLS_CUSTOM_RAND
      DM_HAS_NO_GETENV
      DM_LUASOCKET_UNSUPPORTED
      LUA_NO_SYSTEM
      LUA_NO_TMPFILE
      LUA_NO_TMPNAM
      LUA_NO_GETENV
      DM_HAVE_KEYBOARD_SUPPORT=0
      DM_GRAPHICS_NULL_SHADER_LANGUAGE=LANGUAGE_GLSL_SM430
      ATG_ENABLE_TELEMETRY
      _ATL_NO_DEFAULT_LIBS
      __WRL_NO_DEFAULT_LIB__
      __WRL_CLASSIC_COM_STRICT__
      WINAPI_FAMILY=WINAPI_FAMILY_GAMES
      _GAMING_XBOX
      _GAMING_XBOX_XBOXONE
      WIN32_LEAN_AND_MEAN
      NOMINMAX
      _CRT_SECURE_NO_WARNINGS
      UNICODE
      _UNICODE
      _HAS_EXCEPTIONS=0
      DM_SOUND_DSP_IMPL=SSE
      DM_HOSTFS=\"G:\")
    target_compile_options(${target} PRIVATE /FIdmsdk/dlib/safe_windows.h)
  endif()
  if(COMMAND defold_apply_platform_sdk_header_test_settings)
    defold_apply_platform_sdk_header_test_settings(${target})
  endif()
  foreach(_sdk_header_dependency IN LISTS SDK_HEADER_TEST_DEPENDENCIES)
    if(TARGET ${_sdk_header_dependency})
      add_dependencies(${target} ${_sdk_header_dependency})
    endif()
  endforeach()
  set_target_properties(${target} PROPERTIES EXCLUDE_FROM_ALL TRUE)
endfunction()

add_library(test_sdk_lib STATIC EXCLUDE_FROM_ALL "${SDK_TEST_ROOT}/test_sdk_lib.cpp")
sdk_apply_header_test_settings(test_sdk_lib)

set(_sdk_exports TestSdk)
defold_create_exported_symbols_file("${CMAKE_CURRENT_BINARY_DIR}/__exported_symbols.cpp" "${_sdk_exports}")

defold_add_executable(test_sdk
  EXCLUDE_FROM_ALL
  "${SDK_TEST_ROOT}/test_sdk.cpp"
  "${CMAKE_CURRENT_BINARY_DIR}/__exported_symbols.cpp")
target_include_directories(test_sdk PRIVATE
  "${SDK_TEST_ROOT}"
  "${SDK_SRC_DIR}")
defold_target_link_libraries(test_sdk "${TARGET_PLATFORM}"
  testmain
  extension
  dlib
  lua
  profile_null
  test_sdk_lib)
defold_target_link_socket(test_sdk "${TARGET_PLATFORM}" PRIVATE)
if(TARGET_PLATFORM MATCHES "macos|ios")
  target_link_options(test_sdk PRIVATE "-Wl,-u,_dmExportedSymbols")
elseif(TARGET_PLATFORM MATCHES "linux|android|web")
  target_link_options(test_sdk PRIVATE "-Wl,-u,dmExportedSymbols")
elseif(TARGET_PLATFORM MATCHES "win32")
  target_link_options(test_sdk PRIVATE "/INCLUDE:dmExportedSymbols")
endif()
if(TARGET_PLATFORM MATCHES "arm64-linux|x86_64-linux")
  find_package(Threads REQUIRED)
  target_link_libraries(test_sdk PRIVATE Threads::Threads dl)
endif()
defold_register_test_target(test_sdk ON "${SDK_ROOT}")

set(_sdk_exclude_dirs vectormath external lua)
set(_sdk_exclude_files sdk.h)
set(_sdk_exclude_endings
  _gen.hpp
  _posix.h
  _win32.h
  _mach.h
  _android.h
  _pthread.h
  _vendor.h
  _nx64.h
  _ps4.h
  _ps5.h)
set(_sdk_c_includes
  extension.h
  configfile.h
  deprecated.h
  memprofile.h
  resource.h)

file(READ "${SDK_TEST_ROOT}/test_include.cpp" _sdk_include_cpp_template)
file(READ "${SDK_TEST_ROOT}/test_include.c" _sdk_include_c_template)

set(_sdk_include_cpp_sources)
set(_sdk_include_c_sources)
foreach(_sdk_header IN LISTS _sdk_header_candidates)
  get_filename_component(_sdk_header_name "${_sdk_header}" NAME)
  if(_sdk_header_name IN_LIST _sdk_exclude_files)
    continue()
  endif()

  set(_sdk_skip OFF)
  foreach(_sdk_exclude_dir IN LISTS _sdk_exclude_dirs)
    if(_sdk_header MATCHES "(^|/)${_sdk_exclude_dir}(/|$)")
      set(_sdk_skip ON)
    endif()
  endforeach()
  foreach(_sdk_exclude_ending IN LISTS _sdk_exclude_endings)
    if(_sdk_header MATCHES "${_sdk_exclude_ending}$")
      set(_sdk_skip ON)
    endif()
  endforeach()
  if(_sdk_skip)
    continue()
  endif()

  string(MAKE_C_IDENTIFIER "${_sdk_header}" _sdk_header_id)
  set(_sdk_include_path "dmsdk/${_sdk_header}")
  set(_sdk_cpp_source "${SDK_GENERATED_TEST_DIR}/test_include_${_sdk_header_id}.cpp")
  string(REPLACE "{custom_include}" "${_sdk_include_path}" _sdk_cpp_content "${_sdk_include_cpp_template}")
  sdk_write_if_different("${_sdk_cpp_source}" "${_sdk_cpp_content}")
  list(APPEND _sdk_include_cpp_sources "${_sdk_cpp_source}")

  if(_sdk_header_name IN_LIST _sdk_c_includes)
    set(_sdk_c_source "${SDK_GENERATED_TEST_DIR}/test_include_${_sdk_header_id}.c")
    string(REPLACE "{custom_include}" "${_sdk_include_path}" _sdk_c_content "${_sdk_include_c_template}")
    sdk_write_if_different("${_sdk_c_source}" "${_sdk_c_content}")
    list(APPEND _sdk_include_c_sources "${_sdk_c_source}")
  endif()
endforeach()

if(_sdk_include_cpp_sources)
  add_library(test_sdk_includes_cpp STATIC EXCLUDE_FROM_ALL ${_sdk_include_cpp_sources})
  if("hid/hid.h" IN_LIST _sdk_header_candidates)
    target_sources(test_sdk_includes_cpp PRIVATE "${SDK_TEST_ROOT}/test_hid_keyboard.cpp")
  endif()
  sdk_apply_header_test_settings(test_sdk_includes_cpp)
  add_dependencies(build_tests test_sdk_includes_cpp)
endif()

if(_sdk_include_c_sources)
  add_library(test_sdk_includes_c STATIC EXCLUDE_FROM_ALL ${_sdk_include_c_sources})
  sdk_apply_header_test_settings(test_sdk_includes_c)
  add_dependencies(build_tests test_sdk_includes_c)
endif()
