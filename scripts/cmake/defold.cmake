if(DEFINED DEFOLD_CMAKE_INCLUDED)
  return()
endif()
set(DEFOLD_CMAKE_INCLUDED ON)

message(DEBUG "defold.cmake:")

# Require CMake 4.x in projects that include these modules
if(CMAKE_VERSION VERSION_LESS 4.0)
  message(FATAL_ERROR "Defold CMake scripts require CMake >= 4.0 (found ${CMAKE_VERSION})")
endif()

get_filename_component(DEFOLD_HOME "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

# Keep source extensions in object names. This prevents collisions when a
# target contains C and C++ sources with the same basename.
set(CMAKE_USER_MAKE_RULES_OVERRIDE
  "${CMAKE_CURRENT_LIST_DIR}/object_naming_rules.cmake"
  CACHE FILEPATH "Defold CMake object naming rules" FORCE)

if(TARGET_PLATFORM STREQUAL "x86_64-xbox")
  message(STATUS "TARGET_PLATFORM=x86_64-xbox is an alias for x86_64-xbone")
  set(TARGET_PLATFORM "x86_64-xbone" CACHE STRING "Defold platform tuple" FORCE)
endif()

# Ensure this directory (scripts/cmake) is on CMAKE_MODULE_PATH once
list(FIND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}" _defold_cmake_idx)
if(_defold_cmake_idx EQUAL -1)
  list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/private_repos.cmake")

set(DEFOLD_SDK_ROOT "$ENV{DYNAMO_HOME}" CACHE PATH "Path to Defold SDK (e.g. defold/tmp/dynamo_home)")
if(NOT DEFOLD_SDK_ROOT)
  if(EXISTS "${DEFOLD_HOME}/tmp/dynamo_home")
    set(DEFOLD_SDK_ROOT "${DEFOLD_HOME}/tmp/dynamo_home" CACHE PATH "Path to Defold SDK (tmp/dynamo_home)" FORCE)
  endif()
endif()

#include helper functions (e.g. defold_log)
include(functions)

# Disable RPATH in build and install to avoid embedding search paths
set(CMAKE_SKIP_BUILD_RPATH ON)
set(CMAKE_BUILD_WITH_INSTALL_RPATH OFF)
set(CMAKE_INSTALL_RPATH "")
set(CMAKE_INSTALL_RPATH_USE_LINK_PATH OFF)
if(TARGET_PLATFORM MATCHES "macos|ios")
  set(CMAKE_MACOSX_RPATH OFF)
endif()
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION FALSE)

# Force -std=c++11 (no GNU extensions like gnu++11)
set(CMAKE_CXX_EXTENSIONS OFF)

# Determine which language families we need across the toolchain logic
set(DEFOLD_LANGUAGE_LIST C CXX)
if(TARGET_PLATFORM MATCHES "macos|ios")
  list(APPEND DEFOLD_LANGUAGE_LIST OBJC OBJCXX)
endif()

# Normalise optimisation flags for single-config generators. We strip any
# existing -O* flag before applying the desired level to avoid duplicates when
# re-configuring.
function(_defold_set_opt_flag cfg optflag debugflag)
  string(TOUPPER "${cfg}" _CFG_UP)
  foreach(_lang IN LISTS DEFOLD_LANGUAGE_LIST)
    foreach(_suffix "" "_INIT")
      set(_var "CMAKE_${_lang}_FLAGS_${_CFG_UP}${_suffix}")
      if(DEFINED ${_var})
        set(_flags "${${_var}}")
      else()
        set(_flags "")
      endif()
      string(REGEX REPLACE "-O[0-9s]" "" _flags "${_flags}")
      string(REGEX REPLACE "(^| )-g[0-9]?( |$)" " " _flags "${_flags}")
      string(REGEX REPLACE "(^| )/O[0-9a-zA-Z]+( |$)" " " _flags "${_flags}")
      string(REGEX REPLACE "(^| )/Z[7iI]( |$)" " " _flags "${_flags}")
      string(REGEX REPLACE "  +" " " _flags "${_flags}")
      string(STRIP "${_flags}" _flags)
      set(_final_flags "")
      if(NOT "${optflag}" STREQUAL "")
        set(_final_flags "${optflag}")
      endif()
      if(NOT "${debugflag}" STREQUAL "")
        if(_final_flags STREQUAL "")
          set(_final_flags "${debugflag}")
        else()
          set(_final_flags "${_final_flags} ${debugflag}")
        endif()
      endif()
      if("${CMAKE_${_lang}_COMPILER_ID}" STREQUAL "Clang")
        if(_final_flags STREQUAL "")
          set(_final_flags "-fno-omit-frame-pointer")
        else()
          set(_final_flags "${_final_flags} -fno-omit-frame-pointer")
        endif()
      endif()

      if(NOT _flags STREQUAL "")
        if(_final_flags STREQUAL "")
          set(_final_flags "${_flags}")
        else()
          set(_final_flags "${_flags} ${_final_flags}")
        endif()
      endif()

      if(_suffix STREQUAL "")
        set(${_var} "${_final_flags}" CACHE STRING "${_var}" FORCE)
      else()
        set(${_var} "${_final_flags}")
      endif()
    endforeach()
  endforeach()
endfunction()

set(_DEFOLD_MSVC_STYLE_FLAGS OFF)
if(TARGET_PLATFORM MATCHES "(win32|xbone)$")
  set(_DEFOLD_MSVC_STYLE_FLAGS ON)
endif()

if(_DEFOLD_MSVC_STYLE_FLAGS)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded" CACHE STRING "Use static MSVC runtime (/MT)" FORCE)
  _defold_set_opt_flag(Debug "/Od" "")
  _defold_set_opt_flag(Release "/O2" "")
  _defold_set_opt_flag(RelWithDebInfo "/O2" "")
  _defold_set_opt_flag(MinSizeRel "/O1" "")
else()
  set(_DEFOLD_RELWITHDEBINFO_OPT "-O2")
  set(_DEFOLD_DEBUG_FLAG "-g")
  if(TARGET_PLATFORM MATCHES "^(wasm-web|wasm_pthread-web)$")
    set(_DEFOLD_RELWITHDEBINFO_OPT "-O3")
    set(_DEFOLD_DEBUG_FLAG "")
  endif()

  _defold_set_opt_flag(Debug "-O0" "${_DEFOLD_DEBUG_FLAG}")
  _defold_set_opt_flag(Release "-O2" "${_DEFOLD_DEBUG_FLAG}")
  _defold_set_opt_flag(RelWithDebInfo "${_DEFOLD_RELWITHDEBINFO_OPT}" "${_DEFOLD_DEBUG_FLAG}")
  _defold_set_opt_flag(MinSizeRel "-Os" "${_DEFOLD_DEBUG_FLAG}")
endif()

# Prime Release-like flag variables before CMake enables the toolchains so
# /DNDEBUG or -DNDEBUG never sneak into optimised builds. We update both the
# cached values and their *_INIT counterparts; the post-project hook keeps a
# second layer of defence after project() runs.
set(_DEFOLD_OPT_CONFIGS Release RelWithDebInfo MinSizeRel)
foreach(_cfg IN LISTS _DEFOLD_OPT_CONFIGS)
  string(TOUPPER "${_cfg}" _CFG_UP)
  foreach(_lang IN LISTS DEFOLD_LANGUAGE_LIST)
    set(_cache_var "CMAKE_${_lang}_FLAGS_${_CFG_UP}")
    set(_init_var  "CMAKE_${_lang}_FLAGS_${_CFG_UP}_INIT")

    set(_flags "")
    if(DEFINED ${_cache_var})
      set(_flags "${${_cache_var}}")
    elseif(DEFINED ${_init_var})
      set(_flags "${${_init_var}}")
    endif()

    set(${_cache_var} "${_flags}" CACHE STRING "${_cache_var}" FORCE)
    set(${_init_var} "${_flags}")
  endforeach()
endforeach()

# Arrange for a post-project hook that scrubs /DNDEBUG/-DNDEBUG from the
# optimised configuration flags after CMake has enabled the language
# toolchains. This keeps asserts enabled in Release/RelWithDebInfo/MinSizeRel
# builds.
if(NOT DEFINED CMAKE_PROJECT_INCLUDE)
  set(CMAKE_PROJECT_INCLUDE "")
endif()
# TOP_LEVEL_INCLUDES runs before language initialization, when the default
# compiler flags do not exist yet. Use the hook at the end of project().
list(APPEND CMAKE_PROJECT_INCLUDE "${DEFOLD_CMAKE_DIR}/defold_post_project.cmake")

defold_log("DEFOLD_HOME: ${DEFOLD_HOME}")
defold_log("DEFOLD_SDK_ROOT: ${DEFOLD_SDK_ROOT}")

if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

# Align try_compile configuration with active build configuration
if(CMAKE_CONFIGURATION_TYPES)
  if(NOT CMAKE_TRY_COMPILE_CONFIGURATION)
    if("RelWithDebInfo" IN_LIST CMAKE_CONFIGURATION_TYPES)
      set(CMAKE_TRY_COMPILE_CONFIGURATION RelWithDebInfo)
    elseif("Release" IN_LIST CMAKE_CONFIGURATION_TYPES)
      set(CMAKE_TRY_COMPILE_CONFIGURATION Release)
    else()
      list(GET CMAKE_CONFIGURATION_TYPES 0 _DEFOLD_FIRST_CFG)
      set(CMAKE_TRY_COMPILE_CONFIGURATION "${_DEFOLD_FIRST_CFG}")
    endif()
  endif()
else()
  if(CMAKE_BUILD_TYPE)
    set(CMAKE_TRY_COMPILE_CONFIGURATION "${CMAKE_BUILD_TYPE}")
  endif()
endif()

# Ensure the INTERFACE target exists early so platform modules can attach options
if(NOT TARGET defold_sdk)
  add_library(defold_sdk INTERFACE)
endif()

# Resolve test selection before checking test-only tool dependencies.
include(features)

# verify our list of tools (e.g. java, ninja etc)
include(tools)

# platform specific includes, lib paths, defines etc...
include(platform)

defold_get_private_repo_root(DEFOLD_PRIVATE_REPO_ROOT "${TARGET_PLATFORM}")
set(DEFOLD_BUILD_HOME "${DEFOLD_HOME}" CACHE PATH "Root for generated build directories")

if(CMAKE_CONFIGURATION_TYPES)
  set(_DEFOLD_BUILD_TYPE_DISPLAY "multi-config")
else()
  set(_DEFOLD_BUILD_TYPE_DISPLAY "${CMAKE_BUILD_TYPE}")
endif()
message(STATUS "Defold CMake settings: CMAKE_GENERATOR=${CMAKE_GENERATOR}, TARGET_PLATFORM=${TARGET_PLATFORM}, CMAKE_BUILD_TYPE=${_DEFOLD_BUILD_TYPE_DISPLAY}, BUILD_TESTS=${BUILD_TESTS}")
unset(_DEFOLD_BUILD_TYPE_DISPLAY)
defold_log("DEFOLD_BUILD_HOME: ${DEFOLD_BUILD_HOME}")

# Prefer colored diagnostics from compilers that support it
set(CMAKE_COLOR_DIAGNOSTICS ON)

# Export compilation database for tooling (clangd, IDEs) when requested.
option(CMAKE_EXPORT_COMPILE_COMMANDS "Export compilation database" OFF)

# Common paths
set(DEFOLD_INCLUDE_DIR "${DEFOLD_SDK_ROOT}/include")
set(DEFOLD_PUBLIC_EXT_INCLUDE_DIR "${DEFOLD_SDK_ROOT}/ext/include")
set(DEFOLD_PUBLIC_EXT_PLATFORM_INCLUDE_DIR "${DEFOLD_SDK_ROOT}/ext/include/${TARGET_PLATFORM}")
set(DEFOLD_EXT_INCLUDE_DIR "${DEFOLD_PUBLIC_EXT_INCLUDE_DIR}")
set(DEFOLD_EXT_PLATFORM_INCLUDE_DIR "${DEFOLD_PUBLIC_EXT_PLATFORM_INCLUDE_DIR}")
set(DEFOLD_DMSDK_INCLUDE_DIR "${DEFOLD_SDK_ROOT}/sdk/include")

file(GLOB _DEFOLD_ENGINE_SOURCE_ROOTS CONFIGURE_DEPENDS "${DEFOLD_HOME}/engine/*/src")
if(DEFOLD_PRIVATE_REPO_ROOT)
  file(GLOB _DEFOLD_PRIVATE_ENGINE_SOURCE_ROOTS CONFIGURE_DEPENDS "${DEFOLD_PRIVATE_REPO_ROOT}/engine/*/src")
  # Keep public roots first so stale private copies do not shadow shared APIs.
  list(APPEND _DEFOLD_ENGINE_SOURCE_ROOTS ${_DEFOLD_PRIVATE_ENGINE_SOURCE_ROOTS})
endif()
set(DEFOLD_ENGINE_SOURCE_INCLUDE_DIRS)
foreach(_DEFOLD_ENGINE_SOURCE_ROOT IN LISTS _DEFOLD_ENGINE_SOURCE_ROOTS)
  if(IS_DIRECTORY "${_DEFOLD_ENGINE_SOURCE_ROOT}")
    list(APPEND DEFOLD_ENGINE_SOURCE_INCLUDE_DIRS "${_DEFOLD_ENGINE_SOURCE_ROOT}")
  endif()
endforeach()
list(REMOVE_DUPLICATES DEFOLD_ENGINE_SOURCE_INCLUDE_DIRS)

file(GLOB _DEFOLD_DMSDK_DIRS CONFIGURE_DEPENDS "${DEFOLD_HOME}/engine/*/src/dmsdk")

file(GLOB _DEFOLD_PROTO_SOURCE_ROOTS CONFIGURE_DEPENDS
  "${DEFOLD_HOME}/engine/*/src"
  "${DEFOLD_HOME}/engine/*/proto")
if(DEFOLD_PRIVATE_REPO_ROOT)
  file(GLOB _DEFOLD_PRIVATE_PROTO_SOURCE_ROOTS CONFIGURE_DEPENDS
    "${DEFOLD_PRIVATE_REPO_ROOT}/engine/*/src"
    "${DEFOLD_PRIVATE_REPO_ROOT}/engine/*/proto")
  list(PREPEND _DEFOLD_PROTO_SOURCE_ROOTS ${_DEFOLD_PRIVATE_PROTO_SOURCE_ROOTS})
endif()
set(DEFOLD_PROTO_SOURCE_INCLUDE_DIRS)
foreach(_DEFOLD_PROTO_SOURCE_ROOT IN LISTS _DEFOLD_PROTO_SOURCE_ROOTS)
  if(IS_DIRECTORY "${_DEFOLD_PROTO_SOURCE_ROOT}")
    list(APPEND DEFOLD_PROTO_SOURCE_INCLUDE_DIRS "${_DEFOLD_PROTO_SOURCE_ROOT}")
  endif()
endforeach()
list(REMOVE_DUPLICATES DEFOLD_PROTO_SOURCE_INCLUDE_DIRS)

set(DEFOLD_LIB_DIR "${DEFOLD_SDK_ROOT}/lib/${TARGET_PLATFORM}")
set(DEFOLD_PUBLIC_EXT_LIB_DIR "${DEFOLD_SDK_ROOT}/ext/lib/${TARGET_PLATFORM}")
set(DEFOLD_EXT_LIB_DIR "${DEFOLD_PUBLIC_EXT_LIB_DIR}")
if(WITH_MSAN)
  # Package configs (notably Protobuf and Abseil) contain absolute archive paths.
  set(DEFOLD_EXT_LIB_DIR "${DEFOLD_MSAN_PREFIX}/lib/${TARGET_PLATFORM}")
endif()

set(_DEFOLD_ENGINE_LIBS
  testmain
  dlib
  datastore
  jni
  texc
  modelc
  shaderc
  ddf
  platform
  graphics
  font
  particle
  lua
  hid
  input
  physics
  resource
  extension
  script
  debugger
  render
  rig
  gameobject
  gui
  sound
  liveupdate
  crash
  gamesys
  tools
  record
  screenshot
  profiler
  engine
  sdk)
foreach(_DEFOLD_ENGINE_LIB IN LISTS _DEFOLD_ENGINE_LIBS)
  string(TOUPPER "${_DEFOLD_ENGINE_LIB}" _DEFOLD_ENGINE_LIB_UPPER)
  set("DEFOLD_${_DEFOLD_ENGINE_LIB_UPPER}_BINARY_DIR" "${DEFOLD_BUILD_HOME}/engine/${_DEFOLD_ENGINE_LIB}/build/${TARGET_PLATFORM}" CACHE INTERNAL "Binary directory for engine/${_DEFOLD_ENGINE_LIB}")
endforeach()
unset(_DEFOLD_ENGINE_LIB)
unset(_DEFOLD_ENGINE_LIB_UPPER)
unset(_DEFOLD_ENGINE_LIBS)

set(_DEFOLD_PLATFORM_INCLUDE_DIRS)
set(_DEFOLD_PLATFORM_LIB_DIRS)
list(APPEND _DEFOLD_PLATFORM_INCLUDE_DIRS "${DEFOLD_EXT_PLATFORM_INCLUDE_DIR}")
# Keep system shared libraries and JNI dependencies available. MSan adds its
# instrumented directory separately, gated on the consuming target.
list(APPEND _DEFOLD_PLATFORM_LIB_DIRS "${DEFOLD_LIB_DIR}" "${DEFOLD_PUBLIC_EXT_LIB_DIR}")
list(REMOVE_DUPLICATES _DEFOLD_PLATFORM_INCLUDE_DIRS)
list(REMOVE_DUPLICATES _DEFOLD_PLATFORM_LIB_DIRS)

if(NOT EXISTS "${DEFOLD_SDK_ROOT}")
  message(FATAL_ERROR "Missing folder ${DEFOLD_SDK_ROOT}")
endif()

# Attach SDK include/lib search paths to defold_sdk INTERFACE
# Core include dirs (non-system)
foreach(_DEFOLD_ENGINE_SOURCE_INCLUDE_DIR IN LISTS DEFOLD_ENGINE_SOURCE_INCLUDE_DIRS)
  target_include_directories(defold_sdk INTERFACE
    "$<BUILD_INTERFACE:${_DEFOLD_ENGINE_SOURCE_INCLUDE_DIR}>")
endforeach()
target_include_directories(defold_sdk INTERFACE
  "$<BUILD_INTERFACE:${DEFOLD_INCLUDE_DIR}>"
  "$<BUILD_INTERFACE:${DEFOLD_DMSDK_INCLUDE_DIR}>"
  "$<INSTALL_INTERFACE:include>"
  "$<INSTALL_INTERFACE:sdk/include>")
# External/platform include dirs as SYSTEM to reduce warnings. Keep the
# platform-specific directories first so target overrides take precedence over
# common package headers (the same order used by the legacy build setup).
foreach(_DEFOLD_PLATFORM_INCLUDE_DIR IN LISTS _DEFOLD_PLATFORM_INCLUDE_DIRS)
  target_include_directories(defold_sdk SYSTEM INTERFACE
    "$<BUILD_INTERFACE:${_DEFOLD_PLATFORM_INCLUDE_DIR}>")
endforeach()
target_include_directories(defold_sdk SYSTEM INTERFACE
  "$<INSTALL_INTERFACE:ext/include/${TARGET_PLATFORM}>"
  "$<BUILD_INTERFACE:${DEFOLD_EXT_INCLUDE_DIR}>"
  "$<INSTALL_INTERFACE:ext/include>")
# Library search directories
foreach(_DEFOLD_PLATFORM_LIB_DIR IN LISTS _DEFOLD_PLATFORM_LIB_DIRS)
  target_link_directories(defold_sdk INTERFACE
    "$<BUILD_INTERFACE:${_DEFOLD_PLATFORM_LIB_DIR}>")
endforeach()
target_link_directories(defold_sdk INTERFACE
  "$<INSTALL_INTERFACE:lib/${TARGET_PLATFORM}>"
  "$<INSTALL_INTERFACE:ext/lib/${TARGET_PLATFORM}>")

# Enable IPO/LTO when supported
include(CheckIPOSupported)
check_ipo_supported(RESULT _DEFOLD_IPO_OK OUTPUT _DEFOLD_IPO_MSG)
if(_DEFOLD_IPO_OK)
  # Prefer IPO on Release-like configs for targets created after this point
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO ON)
  # Enable IPO on the defold_sdk usage target so consumers default to IPO
  # (actual effect applies to real targets compiled/linked)
  set_property(TARGET defold_sdk PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
else()
  defold_log("IPO not enabled: ${_DEFOLD_IPO_MSG}")
endif()

# Apply defold_sdk to all targets in this directory and below
link_libraries(defold_sdk)

# Install into DEFOLD_SDK_ROOT
set(CMAKE_INSTALL_PREFIX "${DEFOLD_SDK_ROOT}" CACHE PATH "Install prefix" FORCE)
defold_log("Install prefix set to DEFOLD_SDK_ROOT: ${CMAKE_INSTALL_PREFIX}")

install(CODE [[
  file(REMOVE_RECURSE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/sdk/include/dmsdk/vectormath")
]] COMPONENT defold_sdk_headers)

# Install compatibility headers even when only a subset of libraries is built.
set(DEFOLD_DMSDK_HEADER_NAMES)
set(DEFOLD_DMSDK_HEADER_SOURCES)
foreach(_DEFOLD_DMSDK_DIR IN LISTS _DEFOLD_DMSDK_DIRS)
  file(GLOB_RECURSE _DEFOLD_DMSDK_HEADERS CONFIGURE_DEPENDS
       RELATIVE "${_DEFOLD_DMSDK_DIR}"
       "${_DEFOLD_DMSDK_DIR}/*.h"
       "${_DEFOLD_DMSDK_DIR}/*.hpp")
  foreach(_DEFOLD_DMSDK_HEADER IN LISTS _DEFOLD_DMSDK_HEADERS)
    list(APPEND DEFOLD_DMSDK_HEADER_NAMES "${_DEFOLD_DMSDK_HEADER}")
    list(APPEND DEFOLD_DMSDK_HEADER_SOURCES "${_DEFOLD_DMSDK_DIR}/${_DEFOLD_DMSDK_HEADER}")
    get_filename_component(_DEFOLD_DMSDK_HEADER_DIR "${_DEFOLD_DMSDK_HEADER}" DIRECTORY)
    if(_DEFOLD_DMSDK_HEADER_DIR)
      install(FILES "${_DEFOLD_DMSDK_DIR}/${_DEFOLD_DMSDK_HEADER}"
              DESTINATION "sdk/include/dmsdk/${_DEFOLD_DMSDK_HEADER_DIR}"
              COMPONENT defold_sdk_headers)
    else()
      install(FILES "${_DEFOLD_DMSDK_DIR}/${_DEFOLD_DMSDK_HEADER}"
              DESTINATION sdk/include/dmsdk
              COMPONENT defold_sdk_headers)
    endif()
  endforeach()
endforeach()
