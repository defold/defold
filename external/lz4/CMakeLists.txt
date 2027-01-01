cmake_minimum_required(VERSION 4.0)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../scripts/cmake")
include(defold)

project(lz4 VERSION 1.12.0 LANGUAGES C)

set(CMAKE_INSTALL_PREFIX "${DEFOLD_SDK_ROOT}/ext" CACHE PATH "External library install prefix" FORCE)
if(DEFOLD_EXTERNAL_INSTALL_PREFIX)
  set(CMAKE_INSTALL_PREFIX "${DEFOLD_EXTERNAL_INSTALL_PREFIX}" CACHE PATH "External library install prefix" FORCE)
endif()

add_library(lz4 STATIC src/lz4.c src/lz4hc.c)
# Use the toolchain visibility instead of LZ4's default exports.
# dlib_shared provides the exported interface used by desktop tooling.
target_compile_definitions(lz4 PRIVATE LZ4LIB_VISIBILITY=)
if(NOT MSVC_CL)
  target_compile_options(lz4 PRIVATE -ffunction-sections -fdata-sections)
endif()
target_link_libraries(lz4 PRIVATE defold_sdk)
set_target_properties(lz4 PROPERTIES PREFIX "lib")

install(TARGETS lz4 ARCHIVE DESTINATION "lib/${TARGET_PLATFORM}")
install(FILES src/lz4.h src/lz4hc.h DESTINATION include/lz4)
install(FILES LICENSE DESTINATION share/licenses/lz4)
