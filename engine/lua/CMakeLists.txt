cmake_minimum_required(VERSION 4.0)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../scripts/cmake")
include(defold)

project(defold_lua LANGUAGES ${DEFOLD_LANGUAGE_LIST})

set(LUA_ROOT "${CMAKE_CURRENT_LIST_DIR}")
set(LUA_SRC_DIR "${LUA_ROOT}/src")
set(LUA_CORE_DIR "${LUA_SRC_DIR}/lua")
file(GLOB_RECURSE LUA_DMSDK_HEADERS CONFIGURE_DEPENDS
  "${LUA_SRC_DIR}/dmsdk/*.h"
  "${LUA_SRC_DIR}/dmsdk/*.hpp")

set(LUA_DEFINES LUA_ANSI DM_LUA_USE_LUA51)
if(TARGET_PLATFORM MATCHES "arm64-ios|arm64_sim-ios")
  list(APPEND LUA_DEFINES LUA_NO_SYSTEM)
endif()

set(LUA_CORE_SOURCES
  "${LUA_CORE_DIR}/lapi.c"
  "${LUA_CORE_DIR}/lcode.c"
  "${LUA_CORE_DIR}/ldebug.c"
  "${LUA_CORE_DIR}/ldo.c"
  "${LUA_CORE_DIR}/ldump.c"
  "${LUA_CORE_DIR}/lfunc.c"
  "${LUA_CORE_DIR}/lgc.c"
  "${LUA_CORE_DIR}/llex.c"
  "${LUA_CORE_DIR}/lmem.c"
  "${LUA_CORE_DIR}/lobject.c"
  "${LUA_CORE_DIR}/lopcodes.c"
  "${LUA_CORE_DIR}/lparser.c"
  "${LUA_CORE_DIR}/lstate.c"
  "${LUA_CORE_DIR}/lstring.c"
  "${LUA_CORE_DIR}/ltable.c"
  "${LUA_CORE_DIR}/ltm.c"
  "${LUA_CORE_DIR}/lundump.c"
  "${LUA_CORE_DIR}/lvm.c"
  "${LUA_CORE_DIR}/lzio.c"
  "${LUA_CORE_DIR}/lauxlib.c")
set(LUA_LIB_SOURCES
  ${LUA_CORE_SOURCES}
  "${LUA_CORE_DIR}/lbaselib.c"
  "${LUA_CORE_DIR}/ldblib.c"
  "${LUA_CORE_DIR}/liolib.c"
  "${LUA_CORE_DIR}/lmathlib.c"
  "${LUA_CORE_DIR}/loslib.c"
  "${LUA_CORE_DIR}/ltablib.c"
  "${LUA_CORE_DIR}/lstrlib.c"
  "${LUA_CORE_DIR}/loadlib.c"
  "${LUA_CORE_DIR}/linit.c")

defold_add_library(lua STATIC ${LUA_LIB_SOURCES})
target_include_directories(lua PUBLIC "${LUA_CORE_DIR}" "${LUA_SRC_DIR}")
target_compile_definitions(lua PUBLIC ${LUA_DEFINES})

if(TARGET_PLATFORM MATCHES "linux|android|web")
  target_link_libraries(lua PUBLIC m)
endif()

if(TARGET_PLATFORM MATCHES "^(x86_64-linux|arm64-linux|x86_64-win32|x86_64-macos|arm64-macos)$")
  set(LUA_ASAN_SOURCE)
  if(WITH_ASAN)
    set(LUA_ASAN_SOURCE "${LUA_SRC_DIR}/lua_asan.cpp")
  endif()

  defold_add_executable(lua_bin "${LUA_CORE_DIR}/lua.c" ${LUA_ASAN_SOURCE})
  set_target_properties(lua_bin PROPERTIES OUTPUT_NAME lua)
  target_include_directories(lua_bin PRIVATE "${LUA_CORE_DIR}" "${LUA_SRC_DIR}")
  target_compile_definitions(lua_bin PRIVATE ${LUA_DEFINES})
  target_link_libraries(lua_bin PRIVATE lua)

  # Compile only the Lua core required by the standalone compiler, with its own size settings.
  defold_add_executable(luac "${LUA_CORE_DIR}/luac.c" "${LUA_CORE_DIR}/print.c" ${LUA_CORE_SOURCES})
  target_include_directories(luac PRIVATE "${LUA_CORE_DIR}" "${LUA_SRC_DIR}")
  target_compile_definitions(luac PRIVATE ${LUA_DEFINES})
  defold_target_skip_sanitizer(luac)
  set_target_properties(luac PROPERTIES DEFOLD_NO_DEBUG_INFO ON
    MSVC_DEBUG_INFORMATION_FORMAT "" MSVC_RUNTIME_CHECKS "")
  include(CheckIPOSupported)
  check_ipo_supported(RESULT LUA_COMPILER_IPO_SUPPORTED LANGUAGES C)
  if(LUA_COMPILER_IPO_SUPPORTED)
    set_property(TARGET luac PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
  endif()
  # Apply these options after the configuration's optimization flags from defold_sdk.
  add_library(luac_size_options INTERFACE)
  target_link_libraries(luac PRIVATE luac_size_options)
  if(MSVC)
    target_compile_options(luac_size_options INTERFACE /O1 /Gy /Gw)
    target_link_options(luac PRIVATE /DEBUG:NONE /OPT:REF /OPT:ICF /INCREMENTAL:NO)
  else()
    target_compile_options(luac_size_options INTERFACE -Oz -ffunction-sections -fdata-sections)
    target_link_options(luac PRIVATE -Oz)
    if(TARGET_PLATFORM MATCHES "macos$")
      target_link_options(luac PRIVATE "LINKER:-dead_strip_dylibs,-no_exported_symbols,-S,-x")
    else()
      target_link_options(luac PRIVATE "LINKER:--strip-all")
    endif()
  endif()

  if(TARGET_PLATFORM MATCHES "arm64-linux|x86_64-linux")
    target_link_libraries(lua_bin PRIVATE dl)
    target_link_libraries(luac PRIVATE m)
  endif()
endif()

defold_install_targets(TARGETS lua
        ARCHIVE DESTINATION lib/${TARGET_PLATFORM}
        LIBRARY DESTINATION lib/${TARGET_PLATFORM}
        RUNTIME DESTINATION bin/${TARGET_PLATFORM})

if(TARGET lua_bin)
  defold_install_targets(TARGETS lua_bin
          ARCHIVE DESTINATION lib/${TARGET_PLATFORM}
          LIBRARY DESTINATION lib/${TARGET_PLATFORM}
          RUNTIME DESTINATION bin/${TARGET_PLATFORM})
endif()

if(TARGET luac)
  defold_install_targets(TARGETS luac
          ARCHIVE DESTINATION lib/${TARGET_PLATFORM}
          LIBRARY DESTINATION lib/${TARGET_PLATFORM}
          RUNTIME DESTINATION bin/${TARGET_PLATFORM})
endif()

set(LUA_PUBLIC_HEADERS
  "${LUA_CORE_DIR}/lua.h"
  "${LUA_CORE_DIR}/lauxlib.h"
  "${LUA_CORE_DIR}/lualib.h"
  "${LUA_CORE_DIR}/luaconf.h")

install(FILES ${LUA_PUBLIC_HEADERS} DESTINATION include/lua)

defold_add_sdk_headers_target(lua_public_sdk_headers
  DESTINATION include/lua
  FILES ${LUA_PUBLIC_HEADERS}
  DEPENDS lua)
defold_add_sdk_headers_target(lua_dmsdk_sdk_headers
  DESTINATION sdk/include/dmsdk
  SOURCE_ROOT "${LUA_SRC_DIR}/dmsdk"
  FILES ${LUA_DMSDK_HEADERS}
  DEPENDS lua)
add_custom_target(lua_sdk_headers
  DEPENDS lua_public_sdk_headers lua_dmsdk_sdk_headers)

file(GLOB_RECURSE LUA_CSHARP_SDK_FILES CONFIGURE_DEPENDS
     RELATIVE "${LUA_SRC_DIR}/cs/dmsdk"
     "${LUA_SRC_DIR}/cs/dmsdk/*.cs")
foreach(_lua_cs_file IN LISTS LUA_CSHARP_SDK_FILES)
  get_filename_component(_lua_cs_dir "${_lua_cs_file}" DIRECTORY)
  if(_lua_cs_dir)
    install(FILES "${LUA_SRC_DIR}/cs/dmsdk/${_lua_cs_file}" DESTINATION "sdk/cs/dmsdk/${_lua_cs_dir}")
  else()
    install(FILES "${LUA_SRC_DIR}/cs/dmsdk/${_lua_cs_file}" DESTINATION sdk/cs/dmsdk)
  endif()
endforeach()
install(DIRECTORY "${LUA_SRC_DIR}/dmsdk/" DESTINATION sdk/include/dmsdk FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp")

if(BUILD_TESTS)
  add_subdirectory(src/test)
endif()
