if(CMAKE_HOST_WIN32)
  set(classpath "${IBLC_JAR};${IBLC_TEST_CLASSES_DIR}")
else()
  set(classpath "${IBLC_JAR}:${IBLC_TEST_CLASSES_DIR}")
endif()
if(DEFINED ENV{IBLC_TEST_BACKEND})
  set(backend "$ENV{IBLC_TEST_BACKEND}")
elseif(CMAKE_HOST_APPLE)
  set(backend metal)
else()
  set(backend vulkan)
endif()

set(jni_flags -Xcheck:jni)
function(run_jni_bake)
  execute_process(
    COMMAND "${IBLC_JAVA}" ${jni_flags} ${ARGN} "-Diblc.library=${IBLC_LIBRARY}"
      -cp "${classpath}" ${test_class} "${backend}" ${test_args}
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error TIMEOUT 90)
  if(NOT result STREQUAL "0" OR "${output}\n${error}" MATCHES "WARNING.*JNI|FATAL ERROR|WARNING in native method")
    message(FATAL_ERROR "IBL JNI bake test failed (${result}): ${output}\n${error}")
  endif()
  message(STATUS "${output}")
endfunction()

if(IBLC_TEST_JAVAFX_MODULE_PATH)
  # JavaFX's own native window/shutdown methods produce CheckJNI warnings on macOS.
  # The ordinary JNI suite above is independent of JavaFX and runs with strict checks.
  set(jni_flags)
  set(test_class IblcJavaFxTest)
  run_jni_bake(--module-path "${IBLC_TEST_JAVAFX_MODULE_PATH}" --add-modules javafx.graphics)
  return()
endif()

# Default Java launcher: synchronous calls from Java main and worker threads.
set(test_class IblcBakeTest)
run_jni_bake()
set(test_args low-memory)
run_jni_bake(-XX:MaxDirectMemorySize=1m)
if(CMAKE_HOST_APPLE)
  # Also exercise the native-main-thread fast path without dispatching to itself.
  set(test_args first-thread)
  run_jni_bake(-XstartOnFirstThread)
endif()
