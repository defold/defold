cmake_minimum_required(VERSION 4.0)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../../../scripts/cmake")
include(defold)

set(PROFILER_TEST_ROOT "${CMAKE_CURRENT_LIST_DIR}")
get_filename_component(PROFILER_ROOT "${PROFILER_TEST_ROOT}/../.." ABSOLUTE)
set(PROFILER_SRC_DIR "${PROFILER_ROOT}/src")

defold_add_executable(test_profilerext_null "${PROFILER_TEST_ROOT}/test_profilerext_null.cpp")
target_include_directories(test_profilerext_null PRIVATE "${PROFILER_SRC_DIR}")
if(TARGET script)
  target_link_libraries(test_profilerext_null PRIVATE script)
endif()
if(TARGET graphics_proto_header)
  add_dependencies(test_profilerext_null graphics_proto_header)
endif()
defold_target_link_libraries(test_profilerext_null "${TARGET_PLATFORM}"
  testmain
  dlib
  profile_null
  profilerext_null)
defold_register_test_target(test_profilerext_null ON "${PROFILER_ROOT}")

set(PROFILER_RENDER_EXPORTS GraphicsAdapterNull)
set(PROFILER_RENDER_EXPORT_FILE "${CMAKE_CURRENT_BINARY_DIR}/profiler_render_exported_symbols.cpp")
defold_create_exported_symbols_file("${PROFILER_RENDER_EXPORT_FILE}" "${PROFILER_RENDER_EXPORTS}")

defold_add_executable(test_profilerext_render
  "${PROFILER_TEST_ROOT}/test_profilerext_render.cpp"
  "${PROFILER_RENDER_EXPORT_FILE}")
target_include_directories(test_profilerext_render PRIVATE "${PROFILER_SRC_DIR}")
defold_target_link_libraries(test_profilerext_render "${TARGET_PLATFORM}"
  testmain
  dlib
  zip
  mbedtls
  ddf
  script
  extension
  resource
  profile_null
  platform_null
  lua
  graphics_null
  image
  graphics_proto
  font
  render
  profilerext)
defold_target_link_socket(test_profilerext_render "${TARGET_PLATFORM}" PRIVATE)
defold_target_link_app(test_profilerext_render "${TARGET_PLATFORM}" SCOPE PRIVATE)
defold_target_link_libraries_web(test_profilerext_render "${TARGET_PLATFORM}"
  library_sys.js
  library_script.js
  library_render.js)
if(TARGET_PLATFORM MATCHES "arm64-linux|x86_64-linux")
  find_package(Threads REQUIRED)
  target_link_libraries(test_profilerext_render PRIVATE Threads::Threads dl)
endif()
defold_register_test_target(test_profilerext_render ON "${PROFILER_ROOT}")

if(NOT TARGET_PLATFORM MATCHES "^(wasm-web|wasm_pthread-web|arm64-nx64|x86_64-ps4|x86_64-ps5|x86_64-xbone)$")
  defold_add_executable(test_profiler_basic
    "${PROFILER_TEST_ROOT}/test_profiler_basic.cpp"
    "${PROFILER_SRC_DIR}/profiler_report.cpp")
  target_include_directories(test_profiler_basic PRIVATE "${PROFILER_SRC_DIR}")
  defold_target_link_libraries(test_profiler_basic "${TARGET_PLATFORM}"
    testmain
    dlib
    zip
    mbedtls
    extension
    profile)
  defold_target_link_socket(test_profiler_basic "${TARGET_PLATFORM}" PRIVATE)
  defold_target_link_app(test_profiler_basic "${TARGET_PLATFORM}" SCOPE PRIVATE)
  if(TARGET_PLATFORM MATCHES "arm64-linux|x86_64-linux")
    find_package(Threads REQUIRED)
    target_link_libraries(test_profiler_basic PRIVATE Threads::Threads dl)
  endif()
  defold_register_test_target(test_profiler_basic ON "${PROFILER_ROOT}")
endif()

# These tests capture native stdout using POSIX file descriptors.
if(TARGET_PLATFORM MATCHES "macos|linux")
  defold_add_executable(test_profiler_report "${PROFILER_TEST_ROOT}/test_profiler_report.cpp")
  target_include_directories(test_profiler_report PRIVATE "${PROFILER_SRC_DIR}")
  defold_target_link_libraries(test_profiler_report "${TARGET_PLATFORM}" testmain dlib zip mbedtls profile_null)
  defold_target_link_socket(test_profiler_report "${TARGET_PLATFORM}" PRIVATE)
  defold_target_link_app(test_profiler_report "${TARGET_PLATFORM}" SCOPE PRIVATE)
  if(TARGET_PLATFORM MATCHES "arm64-linux|x86_64-linux")
    find_package(Threads REQUIRED)
    target_link_libraries(test_profiler_report PRIVATE Threads::Threads dl)
  endif()
  defold_register_test_target(test_profiler_report ON "${PROFILER_ROOT}")
endif()

if(TARGET profiler_remotery)
  defold_add_executable(test_profiler_remotery "${PROFILER_TEST_ROOT}/test_profiler_remotery.cpp")
  target_include_directories(test_profiler_remotery PRIVATE "${PROFILER_SRC_DIR}")
  defold_target_link_libraries(test_profiler_remotery "${TARGET_PLATFORM}"
    testmain
    dlib
    zip
    mbedtls
    extension
    profile
    profiler_remotery)
  defold_target_link_socket(test_profiler_remotery "${TARGET_PLATFORM}" PRIVATE)
  defold_target_link_app(test_profiler_remotery "${TARGET_PLATFORM}" SCOPE PRIVATE)
  if(TARGET_PLATFORM MATCHES "arm64-linux|x86_64-linux")
    find_package(Threads REQUIRED)
    target_link_libraries(test_profiler_remotery PRIVATE Threads::Threads m)
  endif()
  defold_register_test_target(test_profiler_remotery ON "${PROFILER_ROOT}")
endif()

if(TARGET_PLATFORM MATCHES "^(wasm-web|wasm_pthread-web)$")
  _defold_find_wasm_runner(_profiler_js_test_runner)
  if(_profiler_js_test_runner)
    add_custom_target(run_test_profiler_js
      COMMAND "${_profiler_js_test_runner}" "${PROFILER_TEST_ROOT}/test_profiler_js.cjs"
      USES_TERMINAL)
    if(TARGET run_tests)
      add_dependencies(run_tests run_test_profiler_js)
    endif()
  else()
    message(WARNING "Bun or Node.js not found; run_test_profiler_js is unavailable")
  endif()
endif()
