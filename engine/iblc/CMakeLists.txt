cmake_minimum_required(VERSION 4.0)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../scripts/cmake")
include(defold)

project(defold_iblc LANGUAGES ${DEFOLD_LANGUAGE_LIST})

if(NOT TARGET_PLATFORM MATCHES "^(x86_64|arm64)-(macos|linux)$|^x86_64-win32$")
  return()
endif()

set(IBLC_ROOT "${CMAKE_CURRENT_LIST_DIR}")
set(IBLC_SRC_DIR "${IBLC_ROOT}/src")
set(IBLC_CORE_SOURCES "${IBLC_SRC_DIR}/iblc.cpp")

find_package(JNI REQUIRED)

file(READ "${DEFOLD_HOME}/VERSION" IBLC_VERSION)
string(STRIP "${IBLC_VERSION}" IBLC_VERSION)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${DEFOLD_HOME}/VERSION")

defold_add_library(iblc STATIC ${IBLC_CORE_SOURCES})
target_include_directories(iblc PUBLIC "${IBLC_SRC_DIR}")
target_compile_definitions(iblc PRIVATE IBLC_VERSION="${IBLC_VERSION}")

# Compile the core separately so the JVM does not load sanitizer-instrumented code.
defold_add_library(iblc_shared SHARED ${IBLC_CORE_SOURCES} "${IBLC_SRC_DIR}/iblc_jni.cpp")
defold_target_skip_sanitizer(iblc_shared)
target_include_directories(iblc_shared PRIVATE "${IBLC_SRC_DIR}" ${JNI_INCLUDE_DIRS})
target_compile_definitions(iblc_shared PRIVATE IBLC_VERSION="${IBLC_VERSION}")
defold_codesign_target(iblc_shared "../engine/darwin/entitlements-macos-debug.plist")

set(IBLC_JAR "${CMAKE_CURRENT_BINARY_DIR}/iblc.jar")
set(IBLC_CLASSES_DIR "${CMAKE_CURRENT_BINARY_DIR}/classes")
set(IBLC_JAVA_SOURCE "${IBLC_SRC_DIR}/java/com/dynamo/bob/pipeline/IblcJni.java")
add_custom_command(
  OUTPUT "${IBLC_JAR}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${IBLC_CLASSES_DIR}"
  COMMAND "${DEFOLD_JAVAC_EXECUTABLE}" -g --release 8 -Xlint:-options
          -d "${IBLC_CLASSES_DIR}" "${IBLC_JAVA_SOURCE}"
  COMMAND "${Java_JAR_EXECUTABLE}" cf "${IBLC_JAR}" -C "${IBLC_CLASSES_DIR}" .
  DEPENDS "${IBLC_JAVA_SOURCE}"
  COMMENT "Packaging iblc.jar"
  VERBATIM)
add_custom_target(iblc_jar ALL DEPENDS "${IBLC_JAR}")

add_subdirectory(src/standalone)

defold_install_targets(TARGETS iblc iblc_shared
  ARCHIVE DESTINATION lib/${TARGET_PLATFORM}
  LIBRARY DESTINATION lib/${TARGET_PLATFORM}
  RUNTIME DESTINATION lib/${TARGET_PLATFORM})
defold_install_targets(TARGETS iblc_standalone
  RUNTIME DESTINATION bin/${TARGET_PLATFORM})
defold_add_sdk_headers_target(iblc_sdk_headers
  DESTINATION include/iblc
  FILES "${IBLC_SRC_DIR}/iblc.h"
  DEPENDS iblc)
install(FILES "${IBLC_SRC_DIR}/iblc.h" DESTINATION include/iblc)
install(FILES "${IBLC_JAR}" DESTINATION share/java)

if(BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)
  add_subdirectory(src/test)
endif()
