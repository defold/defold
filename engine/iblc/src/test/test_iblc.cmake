execute_process(
  COMMAND "${IBLC_TOOL}" --version
  RESULT_VARIABLE result OUTPUT_VARIABLE version ERROR_VARIABLE error
  OUTPUT_STRIP_TRAILING_WHITESPACE TIMEOUT 30)
if(NOT result STREQUAL "0" OR NOT version STREQUAL "iblc ${IBLC_VERSION}")
  message(FATAL_ERROR "iblc_standalone --version failed (${result}): ${version}\n${error}")
endif()

if(CMAKE_HOST_WIN32)
  set(classpath "${IBLC_JAR};${IBLC_TEST_CLASSES_DIR}")
else()
  set(classpath "${IBLC_JAR}:${IBLC_TEST_CLASSES_DIR}")
endif()
get_filename_component(library_dir "${IBLC_LIBRARY}" DIRECTORY)
foreach(library_option IN ITEMS "-Diblc.library=${IBLC_LIBRARY}" "-Djava.library.path=${library_dir}")
  execute_process(
    COMMAND "${IBLC_JAVA}" "${library_option}" -cp "${classpath}" IblcSmokeTest "${IBLC_VERSION}"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error
    TIMEOUT 30)
  if(NOT result STREQUAL "0")
    message(FATAL_ERROR "IBLC JNI smoke test failed (${result}, ${library_option}): ${output}\n${error}")
  endif()
endforeach()
message(STATUS "IBLC native and JNI smoke tests passed")
