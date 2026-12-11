cmake_minimum_required(VERSION 4.0)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../scripts/cmake")
include(defold)
project(defold_screenshot LANGUAGES ${DEFOLD_LANGUAGE_LIST})

defold_feature_disabled(screenshot SCREENSHOT_DISABLED)
if(SCREENSHOT_DISABLED OR NOT TARGET_PLATFORM MATCHES "(macos|linux|win32)$")
  return()
endif()

include("${DEFOLD_HOME}/engine/texc/src/texc_resize.cmake")

set(FPNG_DIR "${DEFOLD_HOME}/external/fpng")
defold_add_library(screenshot STATIC
  src/screenshot/screenshot.cpp src/screenshot/screenshot_extension.cpp
  "${FPNG_DIR}/fpng.cpp" ${TEXC_RESIZE_OBJECTS})
target_include_directories(screenshot PRIVATE "${FPNG_DIR}" "${TEXC_RESIZE_DIR}")
set_source_files_properties("${FPNG_DIR}/fpng.cpp" PROPERTIES
  COMPILE_DEFINITIONS "FPNG_NO_SSE=1"
  COMPILE_OPTIONS "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-fno-strict-aliasing>")
defold_target_link_libraries(screenshot "${TARGET_PLATFORM}" SCOPE PUBLIC extension dlib)
if(TARGET graphics_sdk_headers)
  add_dependencies(screenshot graphics_sdk_headers)
endif()

defold_add_library(screenshot_script STATIC src/screenshot/screenshot_script.cpp)
defold_target_link_libraries(screenshot_script "${TARGET_PLATFORM}" SCOPE PUBLIC screenshot script gamesys)
defold_target_link_lua(screenshot_script "${TARGET_PLATFORM}" SCOPE PUBLIC)

defold_add_library(screenshot_service STATIC src/screenshot/screenshot_service.cpp)
target_include_directories(screenshot_service PRIVATE "${DEFOLD_HOME}/engine/gamesys/src")
defold_target_link_libraries(screenshot_service "${TARGET_PLATFORM}" SCOPE PUBLIC screenshot resource dlib)

foreach(target screenshot screenshot_script screenshot_service)
  target_compile_definitions(${target} PRIVATE DLIB_LOG_DOMAIN="SCREENSHOT")
endforeach()
defold_install_targets(TARGETS screenshot screenshot_script screenshot_service
  ARCHIVE DESTINATION lib/${TARGET_PLATFORM})

if(BUILD_TESTS)
  add_subdirectory(src/test)
endif()
