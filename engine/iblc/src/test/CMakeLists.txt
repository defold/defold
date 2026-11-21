set(IBLC_TEST_CLASSES_DIR "${CMAKE_CURRENT_BINARY_DIR}/classes")
set(IBLC_TEST_CLASS "${IBLC_TEST_CLASSES_DIR}/IblcSmokeTest.class")
add_custom_command(
  OUTPUT "${IBLC_TEST_CLASS}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${IBLC_TEST_CLASSES_DIR}"
  COMMAND "${DEFOLD_JAVAC_EXECUTABLE}" -g --release 8 -Xlint:-options
          -cp "${IBLC_JAR}" -d "${IBLC_TEST_CLASSES_DIR}"
          "${CMAKE_CURRENT_LIST_DIR}/IblcSmokeTest.java"
  DEPENDS iblc_jar "${IBLC_JAR}" "${CMAKE_CURRENT_LIST_DIR}/IblcSmokeTest.java"
  VERBATIM)
add_custom_target(test_iblc_java DEPENDS "${IBLC_TEST_CLASS}")
add_dependencies(build_tests test_iblc_java iblc_shared iblc_standalone)

set(_iblc_smoke_test "${CMAKE_COMMAND}"
  "-DIBLC_TOOL=$<TARGET_FILE:iblc_standalone>"
  "-DIBLC_LIBRARY=$<TARGET_FILE:iblc_shared>"
  "-DIBLC_JAR=${IBLC_JAR}"
  "-DIBLC_TEST_CLASSES_DIR=${IBLC_TEST_CLASSES_DIR}"
  "-DIBLC_JAVA=${Java_JAVA_EXECUTABLE}"
  "-DIBLC_VERSION=${IBLC_VERSION}"
  -P "${CMAKE_CURRENT_LIST_DIR}/test_iblc.cmake")

# Verifies native linkage and JNI loading from the packaged JAR with both library lookup modes.
add_custom_target(run_test_iblc
  COMMAND ${_iblc_smoke_test}
  DEPENDS test_iblc_java iblc_shared iblc_standalone
  VERBATIM)
if(NOT TARGET run_tests)
  add_custom_target(run_tests)
endif()
defold_add_to_run_tests(run_test_iblc
  COMMAND ${_iblc_smoke_test} DEPENDS test_iblc_java iblc_shared iblc_standalone)
defold_register_sequential_test_command(iblc
  COMMAND ${_iblc_smoke_test} DEPENDS test_iblc_java iblc_shared iblc_standalone)

defold_add_executable(test_iblc_host "${CMAKE_CURRENT_LIST_DIR}/test_iblc_host.cpp")
defold_target_link_libraries(test_iblc_host "${TARGET_PLATFORM}" iblc)
# Verifies graphics ownership, thread affinity and context recreation on a real desktop backend.
defold_register_test_target(test_iblc_host ON RUN_GROUP graphics)

if(TARGET_PLATFORM MATCHES "macos$" OR WITH_VULKAN)
  defold_add_executable(test_iblc_read_pixels "${CMAKE_CURRENT_LIST_DIR}/test_iblc_read_pixels.cpp")
  target_include_directories(test_iblc_read_pixels PRIVATE "${DEFOLD_HOME}/engine/graphics/src/test")
  defold_target_link_libraries(test_iblc_read_pixels "${TARGET_PLATFORM}" iblc)
  # Verifies lossless HDR readback, cube faces, crops, MSAA and legacy byte readback on a real GPU.
  defold_register_test_target(test_iblc_read_pixels ON RUN_GROUP graphics)
endif()
