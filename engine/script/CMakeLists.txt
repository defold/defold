cmake_minimum_required(VERSION 4.0)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../scripts/cmake")
include(defold)

project(defold_script LANGUAGES ${DEFOLD_LANGUAGE_LIST})

add_compile_definitions(DLIB_LOG_DOMAIN="SCRIPT")

set(SCRIPT_ROOT "${CMAKE_CURRENT_LIST_DIR}")
set(SCRIPT_SRC_DIR "${SCRIPT_ROOT}/src")
set(SCRIPT_PROTO_ROOT "${SCRIPT_SRC_DIR}")
set(SCRIPT_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/script")
set(SCRIPT_PROTO_PY_DIR "${CMAKE_CURRENT_BINARY_DIR}/python/script")
set(SCRIPT_DEPENDENCIES
  ddf
  dlib
  font
  zip
  mbedtls
  resource
  extension
  $<$<TARGET_EXISTS:graphics_proto>:graphics_proto>)

set(SCRIPT_PROTO_FILES
  "${SCRIPT_SRC_DIR}/script/ddf_script.proto"
  "${SCRIPT_SRC_DIR}/script/lua_source_ddf.proto"
  "${SCRIPT_SRC_DIR}/script/script_doc_ddf.proto"
  "${SCRIPT_SRC_DIR}/script/sys_ddf.proto")
set(SCRIPT_PUBLIC_HEADERS
  "${SCRIPT_SRC_DIR}/script_extension.h"
  "${SCRIPT_SRC_DIR}/script.h"
  "${SCRIPT_SRC_DIR}/script_instance.h"
  "${SCRIPT_SRC_DIR}/text_curve.hpp")
file(GLOB_RECURSE SCRIPT_DMSDK_HEADERS CONFIGURE_DEPENDS
  "${SCRIPT_SRC_DIR}/dmsdk/*.h"
  "${SCRIPT_SRC_DIR}/dmsdk/*.hpp")

set(SCRIPT_PROTO_CC)
set(SCRIPT_PROTO_HEADERS)
set(SCRIPT_PROTO_PY)
set(SCRIPT_BPROTO)
foreach(_proto IN LISTS SCRIPT_PROTO_FILES)
  get_filename_component(_base "${_proto}" NAME_WE)
  set(_cc "${SCRIPT_GEN_DIR}/${_base}.cpp")
  set(_h "${SCRIPT_GEN_DIR}/${_base}.h")
  set(_py "${SCRIPT_PROTO_PY_DIR}/${_base}_pb2.py")
  set(_bproto "${SCRIPT_GEN_DIR}/${_base}.bproto")
  defold_protoc_gen_cpp("${_cc}" "${_proto}" INCLUDES "${SCRIPT_PROTO_ROOT}")
  defold_protoc_gen_py("${_py}" "${_proto}" PYTHON_ROOT "${CMAKE_CURRENT_BINARY_DIR}/python" INCLUDES "${SCRIPT_PROTO_ROOT}")
  defold_protoc_gen_bproto("${_bproto}" "${_proto}" INCLUDES "${SCRIPT_PROTO_ROOT}")
  list(APPEND SCRIPT_PROTO_CC "${_cc}")
  list(APPEND SCRIPT_PROTO_HEADERS "${_h}")
  list(APPEND SCRIPT_PROTO_PY "${_py}")
  list(APPEND SCRIPT_BPROTO "${_bproto}")
endforeach()
set(SCRIPT_PROTO_PY_INIT "${SCRIPT_PROTO_PY_DIR}/__init__.py")
add_custom_target(script_proto_headers DEPENDS ${SCRIPT_PROTO_CC} ${SCRIPT_PROTO_HEADERS})
add_custom_target(script_proto_py DEPENDS ${SCRIPT_PROTO_PY} "${SCRIPT_PROTO_PY_INIT}")
add_custom_target(script_bproto DEPENDS ${SCRIPT_BPROTO})
add_custom_target(script_package_proto_files
  DEPENDS script_proto_py script_bproto)

file(GLOB SCRIPT_TOP_SOURCES CONFIGURE_DEPENDS "${SCRIPT_SRC_DIR}/*.cpp")
set(SCRIPT_SOURCES ${SCRIPT_TOP_SOURCES} ${SCRIPT_PROTO_CC})

if(TARGET_PLATFORM MATCHES "web$")
  list(FILTER SCRIPT_SOURCES EXCLUDE REGEX "/script_html5\\.cpp$")
  list(FILTER SCRIPT_SOURCES EXCLUDE REGEX "/http_service\\.cpp$")
else()
  list(FILTER SCRIPT_SOURCES EXCLUDE REGEX "/script_html5_js\\.cpp$")
  list(FILTER SCRIPT_SOURCES EXCLUDE REGEX "/http_service_null\\.cpp$")
endif()

file(GLOB SCRIPT_LUASOCKET_SOURCES CONFIGURE_DEPENDS "${SCRIPT_SRC_DIR}/luasocket/*.c")

if(TARGET_PLATFORM MATCHES "x86_64-ps[45]$")
  set(SCRIPT_LUASOCKET_SOURCES)
else()
  list(FILTER SCRIPT_LUASOCKET_SOURCES EXCLUDE REGEX "/mime\\.c$")
  list(FILTER SCRIPT_LUASOCKET_SOURCES EXCLUDE REGEX "/serial\\.c$")
  list(FILTER SCRIPT_LUASOCKET_SOURCES EXCLUDE REGEX "/unix\\.c$")

  if(TARGET_PLATFORM MATCHES "web$")
    foreach(_luasocket_source IN ITEMS luasocket.c tcp.c udp.c select.c inet.c buffer.c options.c io.c usocket.c auxiliar.c)
      list(FILTER SCRIPT_LUASOCKET_SOURCES EXCLUDE REGEX "/${_luasocket_source}$")
    endforeach()
  else()
    list(FILTER SCRIPT_LUASOCKET_SOURCES EXCLUDE REGEX "/luasocket_html5\\.c$")
  endif()

  if(TARGET_PLATFORM_OS STREQUAL "win32" OR TARGET_PLATFORM STREQUAL "x86_64-xbone")
    list(FILTER SCRIPT_LUASOCKET_SOURCES EXCLUDE REGEX "/usocket\\.c$")
  else()
    list(FILTER SCRIPT_LUASOCKET_SOURCES EXCLUDE REGEX "/wsocket\\.c$")
  endif()
endif()

list(APPEND SCRIPT_SOURCES ${SCRIPT_LUASOCKET_SOURCES})

defold_add_library(script STATIC ${SCRIPT_SOURCES})
target_include_directories(script PUBLIC
  "${SCRIPT_SRC_DIR}"
  "${SCRIPT_SRC_DIR}/script"
  "${SCRIPT_GEN_DIR}"
  "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(script PRIVATE
  "DLIB_LOG_DOMAIN=\"SCRIPT\""
  "LUASOCKET_API=")
if(WITH_ASAN AND TARGET_PLATFORM_OS STREQUAL "android")
  # The NDK's static unwinder bypasses ASAN's runtime interceptor.
  target_compile_definitions(script PRIVATE DM_ASAN_WRAP_UNWIND)
  target_link_options(script INTERFACE "LINKER:--wrap=_Unwind_RaiseException")
endif()
if(TARGET graphics_proto)
  add_dependencies(script graphics_proto_header)
endif()
add_dependencies(script
  script_proto_headers
  script_package_proto_files
  font_sdk_headers
  graphics_sdk_headers)
defold_target_link_libraries(script "${TARGET_PLATFORM}" SCOPE PUBLIC
  ${SCRIPT_DEPENDENCIES})
defold_target_link_lua(script "${TARGET_PLATFORM}" SCOPE PUBLIC)
defold_target_link_socket(script "${TARGET_PLATFORM}" PUBLIC)

# Only vanilla Lua needs standalone BitOp. LuaJIT provides its own luaopen_bit.
get_target_property(_script_libraries script LINK_LIBRARIES)
if("lua" IN_LIST _script_libraries)
  target_sources(script PRIVATE "${SCRIPT_SRC_DIR}/bitop/bitop.c")
endif()

defold_install_targets(TARGETS script
        ARCHIVE DESTINATION lib/${TARGET_PLATFORM}
        LIBRARY DESTINATION lib/${TARGET_PLATFORM}
        RUNTIME DESTINATION bin/${TARGET_PLATFORM})

defold_add_sdk_headers_target(script_public_sdk_headers
  DESTINATION include/script
  SOURCE_ROOT "${SCRIPT_SRC_DIR}"
  FILES ${SCRIPT_PUBLIC_HEADERS}
  DEPENDS script)
defold_add_sdk_headers_target(script_generated_sdk_headers
  DESTINATION include/script
  SOURCE_ROOT "${SCRIPT_GEN_DIR}"
  FILES ${SCRIPT_PROTO_HEADERS}
  DEPENDS script)
defold_add_sdk_headers_target(script_dmsdk_sdk_headers
  DESTINATION sdk/include/dmsdk
  SOURCE_ROOT "${SCRIPT_SRC_DIR}/dmsdk"
  FILES ${SCRIPT_DMSDK_HEADERS}
  DEPENDS script)
set(SCRIPT_SDK_HEADER_TARGETS
  script_public_sdk_headers
  script_generated_sdk_headers
  script_dmsdk_sdk_headers
  ddf_sdk_headers
  dlib_sdk_headers
  lua_sdk_headers
  graphics_sdk_headers
  resource_sdk_headers
  extension_sdk_headers)
add_custom_target(script_sdk_headers
  DEPENDS ${SCRIPT_SDK_HEADER_TARGETS})

install(FILES
  "${SCRIPT_SRC_DIR}/script_extension.h"
  "${SCRIPT_SRC_DIR}/script.h"
  "${SCRIPT_SRC_DIR}/script_instance.h"
  "${SCRIPT_SRC_DIR}/text_curve.hpp"
  ${SCRIPT_PROTO_HEADERS}
  DESTINATION include/script)
install(DIRECTORY "${SCRIPT_SRC_DIR}/dmsdk/" DESTINATION sdk/include/dmsdk FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp")
install(FILES
  "${SCRIPT_SRC_DIR}/script/ddf_script.proto"
  "${SCRIPT_SRC_DIR}/script/sys_ddf.proto"
  "${SCRIPT_SRC_DIR}/script/lua_source_ddf.proto"
  DESTINATION share/proto/script)
install(FILES ${SCRIPT_BPROTO} DESTINATION share/proto/script)
install(FILES "${SCRIPT_PROTO_PY_INIT}" ${SCRIPT_PROTO_PY} DESTINATION lib/python/script)
install(FILES "${SCRIPT_PROTO_PY_DIR}/script_doc_ddf_pb2.py" DESTINATION lib/python)
install(FILES "${SCRIPT_ROOT}/test_script_server.py" DESTINATION lib/python)
if(TARGET_PLATFORM MATCHES "web$")
  defold_install_js_library("${SCRIPT_ROOT}/lib/js/library_script.js")
endif()

if(BUILD_TESTS)
  add_subdirectory(src/test)
endif()
