cmake_minimum_required(VERSION 4.0)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../../../scripts/cmake")
include(defold)

set(ENGINE_TEST_ROOT "${CMAKE_CURRENT_LIST_DIR}")
get_filename_component(ENGINE_TEST_ENGINE_ROOT "${ENGINE_TEST_ROOT}/../.." ABSOLUTE)

# Startup uses registered test adapters and a test-owned platform shim.
defold_add_executable(test_engine_graphics
  "${ENGINE_TEST_ROOT}/test_engine_graphics.cpp"
  "${ENGINE_TEST_ENGINE_ROOT}/src/engine_graphics.cpp"
  "${ENGINE_DDF_H}"
  "${DEFOLD_HOME}/engine/graphics/src/graphics.cpp")
target_compile_definitions(test_engine_graphics PRIVATE DM_GRAPHICS_NULL)
target_include_directories(test_engine_graphics PRIVATE
  "${ENGINE_TEST_ENGINE_ROOT}/src"
  "${CMAKE_CURRENT_BINARY_DIR}/../.."
  "${DEFOLD_HOME}/engine/graphics/src")
# engine_private.h also requires the engine DDF and subsystem headers.
add_dependencies(test_engine_graphics engine_ddf_generated)
foreach(_headers_target datastore_sdk_headers gamesys_sdk_headers graphics_sdk_headers platform_sdk_headers)
  if(TARGET ${_headers_target})
    add_dependencies(test_engine_graphics ${_headers_target})
  endif()
endforeach()
defold_target_link_libraries(test_engine_graphics "${TARGET_PLATFORM}"
  testmain graphics_proto ddf dlib image profile_null)
defold_target_link_socket(test_engine_graphics "${TARGET_PLATFORM}" PRIVATE)
defold_register_test_target(test_engine_graphics ON "${ENGINE_TEST_ENGINE_ROOT}")

if(TARGET_PLATFORM STREQUAL HOST_PLATFORM AND TARGET_PLATFORM MATCHES "macos|linux")
  defold_add_executable(test_engine_perfetto
    "${ENGINE_TEST_ROOT}/test_engine_perfetto.cpp"
    "${ENGINE_TEST_ENGINE_ROOT}/src/engine_service_perfetto.cpp")
  target_include_directories(test_engine_perfetto PRIVATE "${DEFOLD_HOME}/engine/dlib/src")
  defold_target_link_libraries(test_engine_perfetto "${TARGET_PLATFORM}" testmain dlib profile_null)
  defold_target_link_socket(test_engine_perfetto "${TARGET_PLATFORM}")
  defold_register_test_target(test_engine_perfetto ON "${ENGINE_TEST_ENGINE_ROOT}")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(Java REQUIRED COMPONENTS Runtime)

_defold_find_wasm_runner(_engine_profiler_js_runner)
if(_engine_profiler_js_runner)
  set(_engine_profiler_js_command
    "${_engine_profiler_js_runner}" "${ENGINE_TEST_ROOT}/test_resource_profiler.js")
  add_custom_target(run_test_resource_profiler_js
    COMMAND ${_engine_profiler_js_command}
    USES_TERMINAL VERBATIM)
  defold_add_to_run_tests(run_test_resource_profiler_js SEQUENTIAL_NAME resource_profiler_js
    COMMAND ${_engine_profiler_js_command})
else()
  message(WARNING "Bun or Node.js not found; run_test_resource_profiler_js is unavailable")
endif()

set(ENGINE_PROFILEREXT_LUA_EXPORTS
  ProfilerExt
  ProfilerBasic
  GraphicsAdapterNull)
set(ENGINE_PROFILEREXT_LUA_EXPORTS_CPP "${CMAKE_CURRENT_BINARY_DIR}/__exported_symbols_test_profilerext_lua.cpp")
defold_create_exported_symbols_file("${ENGINE_PROFILEREXT_LUA_EXPORTS_CPP}" "${ENGINE_PROFILEREXT_LUA_EXPORTS}")

defold_add_executable(test_profilerext_lua
  "${ENGINE_TEST_ROOT}/test_profilerext_lua.cpp"
  "${ENGINE_PROFILEREXT_LUA_EXPORTS_CPP}")
target_include_directories(test_profilerext_lua PRIVATE
  "${ENGINE_TEST_ROOT}"
  "${ENGINE_TEST_ENGINE_ROOT}/src"
  "${ENGINE_TEST_ENGINE_ROOT}/proto")
defold_target_link_libraries(test_profilerext_lua "${TARGET_PLATFORM}"
  testmain
  resource
  ddf
  font
  graphics_null
  image
  graphics_transcoder_null
  platform_null
  render
  script
  extension
  dlib
  zip
  mbedtls
  profile
  profilerext
  lua)
defold_target_link_lua(test_profilerext_lua "${TARGET_PLATFORM}")
defold_target_link_socket(test_profilerext_lua "${TARGET_PLATFORM}")
defold_target_link_app(test_profilerext_lua "${TARGET_PLATFORM}")
if(TARGET_PLATFORM MATCHES "win32")
  target_link_libraries(test_profilerext_lua PRIVATE Psapi.lib)
endif()

defold_register_test_target(test_profilerext_lua ON "${ENGINE_TEST_ENGINE_ROOT}")

set(ENGINE_TEST_RUNTIME_ROOT "${ENGINE_TEST_ENGINE_ROOT}/build/src/test")
set(ENGINE_TEST_CONTENT_ROOT "build/src/test/build/default")
set(ENGINE_TEST_CONTENT_STAMP "${ENGINE_TEST_RUNTIME_ROOT}/.cmake/test_content.stamp")
set(ENGINE_TEST_CONTENT_SCRIPT "${ENGINE_TEST_ROOT}/build_cmake_test_content.py")
set(ENGINE_TEST_CONTENT_SETTINGS
  "cross_script_messaging.ini"
  "datastore.ini"
  "debugger.ini"
  "issue-12703.ini"
  "physics/box3d_body_transform.ini"
  "render_script.ini"
  "resource_mutation.ini"
  "script_modules.ini"
  "sound_device_failure.ini"
  "camera_acquire_input_focus.ini"
  "input_observer.ini"
  "service/runtime.ini"
  "text_input.ini")

# Keep the batching helper out of the shipped Bob JAR and the staged project.
set(ENGINE_TEST_BOB_BATCH_SOURCE "${ENGINE_TEST_ENGINE_ROOT}/scripts/BobTestContent.java")
set(ENGINE_TEST_BOB_BATCH_CLASSES "${CMAKE_CURRENT_BINARY_DIR}/bob-test-content")
set(ENGINE_TEST_BOB_BATCH_CLASS "${ENGINE_TEST_BOB_BATCH_CLASSES}/BobTestContent.class")
add_custom_command(
  OUTPUT "${ENGINE_TEST_BOB_BATCH_CLASS}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${ENGINE_TEST_BOB_BATCH_CLASSES}"
  COMMAND "${DEFOLD_JAVAC_EXECUTABLE}" -encoding UTF-8
    -classpath "${ENGINE_BOB_ENGINE_JAR}" -d "${ENGINE_TEST_BOB_BATCH_CLASSES}"
    "${ENGINE_TEST_BOB_BATCH_SOURCE}"
  DEPENDS "${ENGINE_TEST_BOB_BATCH_SOURCE}" "${ENGINE_BOB_ENGINE_JAR}"
  COMMENT "Compiling engine test content runner"
  VERBATIM)
add_custom_target(engine_test_content_runner DEPENDS "${ENGINE_TEST_BOB_BATCH_CLASS}")
add_dependencies(engine_test_content_runner engine_bob_engine_jar)

set(ENGINE_TEST_CLASSPATH "${ENGINE_TEST_BOB_BATCH_CLASSES}" "${ENGINE_BOB_ENGINE_JAR}")
if(ENGINE_BOB_PLUGIN_JARS)
  list(APPEND ENGINE_TEST_CLASSPATH ${ENGINE_BOB_PLUGIN_JARS})
endif()
if(TARGET shaderc_jar)
  set(ENGINE_SHADERC_JAR "${DEFOLD_SHADERC_BINARY_DIR}/shaderc.jar")
elseif(EXISTS "${DEFOLD_SDK_ROOT}/share/java/shaderc.jar")
  set(ENGINE_SHADERC_JAR "${DEFOLD_SDK_ROOT}/share/java/shaderc.jar")
endif()
if(ENGINE_SHADERC_JAR)
  list(APPEND ENGINE_TEST_CLASSPATH "${ENGINE_SHADERC_JAR}")
endif()

set(ENGINE_TEST_CONTENT_SETTINGS_ARGS)
if(WITH_MSAN)
  list(APPEND ENGINE_TEST_CONTENT_SETTINGS_ARGS --use-uncompressed-lua-source)
endif()
foreach(_engine_test_setting IN LISTS ENGINE_TEST_CONTENT_SETTINGS)
  list(APPEND ENGINE_TEST_CONTENT_SETTINGS_ARGS --settings "${_engine_test_setting}")
endforeach()
set(ENGINE_TEST_CLASSPATH_ARGS)
foreach(_engine_test_classpath_entry IN LISTS ENGINE_TEST_CLASSPATH)
  list(APPEND ENGINE_TEST_CLASSPATH_ARGS --classpath "${_engine_test_classpath_entry}")
endforeach()

file(GLOB_RECURSE ENGINE_TEST_CONTENT_SOURCES CONFIGURE_DEPENDS LIST_DIRECTORIES false
  "${ENGINE_TEST_ROOT}/*")
list(FILTER ENGINE_TEST_CONTENT_SOURCES EXCLUDE REGEX "/build/")
list(FILTER ENGINE_TEST_CONTENT_SOURCES EXCLUDE REGEX "/__pycache__/")
list(FILTER ENGINE_TEST_CONTENT_SOURCES EXCLUDE REGEX "/CMakeLists\\.txt$")
list(FILTER ENGINE_TEST_CONTENT_SOURCES EXCLUDE REGEX "\\.(cpp|h)$")

add_custom_command(
  OUTPUT "${ENGINE_TEST_CONTENT_STAMP}"
  COMMAND "${CMAKE_COMMAND}" -E env "DM_JAVA_RUNTIME_FLAGS=${DEFOLD_JAVA_RUNTIME_FLAGS}"
    "${Python3_EXECUTABLE}" "${ENGINE_TEST_CONTENT_SCRIPT}"
    --source-root "${ENGINE_TEST_ROOT}"
    --stage-root "${ENGINE_TEST_RUNTIME_ROOT}"
    --stamp "${ENGINE_TEST_CONTENT_STAMP}"
    --platform "${TARGET_PLATFORM}"
    ${ENGINE_SHADER_OUTPUT_ARGS}
    --java "${Java_JAVA_EXECUTABLE}"
    --builtins-root "${ENGINE_BUILTINS_COMPILED_DIR}"
    ${ENGINE_TEST_CLASSPATH_ARGS}
    ${ENGINE_TEST_CONTENT_SETTINGS_ARGS}
  DEPENDS
    "${ENGINE_TEST_CONTENT_SCRIPT}"
    "${ENGINE_TEST_BOB_BATCH_CLASS}"
    "${ENGINE_BOB_ENGINE_JAR}"
    "${ENGINE_BUILTINS_STAMP}"
    ${ENGINE_BOB_PLUGIN_JARS}
    ${ENGINE_SHADERC_JAR}
    ${ENGINE_TEST_CONTENT_SOURCES}
  WORKING_DIRECTORY "${ENGINE_TEST_ENGINE_ROOT}"
  COMMENT "Building engine test content"
  VERBATIM)
add_custom_target(engine_test_content DEPENDS "${ENGINE_TEST_CONTENT_STAMP}")
add_dependencies(engine_test_content engine_bob_engine_jar)
add_dependencies(engine_test_content engine_test_content_runner)
add_dependencies(engine_test_content engine_builtins)
if(TARGET shaderc_jar)
  add_dependencies(engine_test_content shaderc_jar)
endif()

set(_test_content_batch_command "${CMAKE_COMMAND}" -E env
  "DM_JAVA_RUNTIME_FLAGS=${DEFOLD_JAVA_RUNTIME_FLAGS}"
  "${Python3_EXECUTABLE}" "${ENGINE_TEST_ENGINE_ROOT}/scripts/test_bob_test_content.py"
  --java "${Java_JAVA_EXECUTABLE}" --platform "${HOST_PLATFORM}"
  ${ENGINE_TEST_CLASSPATH_ARGS})
add_custom_target(run_test_engine_test_content
  COMMAND ${_test_content_batch_command}
  DEPENDS engine_test_content
  VERBATIM)
# The runner uses only temporary projects and its own native-tool directory.
defold_add_to_run_tests(run_test_engine_test_content RUN_GROUP bob_test_content SEQUENTIAL_NAME engine_test_content
  COMMAND ${_test_content_batch_command}
  DEPENDS engine_test_content)

if(DEFOLD_WITH_BOX3D AND TARGET_PLATFORM STREQUAL HOST_PLATFORM)
  set(_box3d_content "${ENGINE_TEST_RUNTIME_ROOT}/build/default")
  # Exercise the same clamped scale in the simulation and the Lua body API.
  set(_box3d_transform_command "$<TARGET_FILE:dmengine_headless>"
    "--config=resource.uri=${_box3d_content}"
    --config=bootstrap.main_collection=/physics/box3d_body_transform.collectionc
    --config=physics.type=3D --config=physics.scale=0.005 --config=physics.use_fixed_timestep=1
    "${_box3d_content}/game.projectc")
  add_custom_target(run_test_box3d_body_transform COMMAND ${_box3d_transform_command}
    DEPENDS dmengine_headless engine_test_content VERBATIM)
  defold_add_to_run_tests(run_test_box3d_body_transform SEQUENTIAL_NAME box3d_body_transform
    COMMAND ${_box3d_transform_command} DEPENDS dmengine_headless engine_test_content)
endif()

if(TARGET_PLATFORM STREQUAL HOST_PLATFORM)
  # Exercise the software mixer without registering a device. The regular headless
  # engine links sound_null, which always accepts new voices.
  block()
    list(REMOVE_ITEM ENGINE_NULL_GRAPHICS_EXECUTABLE_DEPENDENCIES sound_null)
    list(APPEND ENGINE_NULL_GRAPHICS_EXECUTABLE_DEPENDENCIES sound decoder_wav)
    set(_sound_exports "${CMAKE_CURRENT_BINARY_DIR}/__exported_symbols_sound_device_failure.cpp")
    defold_create_exported_symbols_file("${_sound_exports}" "${ENGINE_HEADLESS_SYMBOLS};AudioDecoderWav")
    engine_add_binary(test_sound_device_failure ${ENGINE_MAIN_SOURCES} "${_sound_exports}")
    engine_configure_executable(test_sound_device_failure headless engine engine_service null "${ENGINE_PROFILE_LIBS}" "${ENGINE_PROFILE_SYMBOLS}")
    set(_sound_command "${CMAKE_COMMAND}"
      "-DENGINE=$<TARGET_FILE:test_sound_device_failure>"
      "-DCONTENT_ROOT=${ENGINE_TEST_RUNTIME_ROOT}/build/default"
      -P "${ENGINE_TEST_ROOT}/test_sound_device_failure.cmake")
    add_custom_target(run_test_sound_device_failure COMMAND ${_sound_command}
      DEPENDS test_sound_device_failure engine_test_content VERBATIM)
    add_dependencies(build_tests test_sound_device_failure engine_test_content)
    defold_add_to_run_tests(run_test_sound_device_failure SEQUENTIAL_NAME sound_device_failure
      COMMAND ${_sound_command} DEPENDS test_sound_device_failure engine_test_content)
  endblock()

  foreach(_engine_variant IN ITEMS dmengine dmengine_release)
    set(_script_modules_command
      "${CMAKE_COMMAND}"
      "-DENGINE=$<TARGET_FILE:${_engine_variant}>"
      "-DCONTENT_ROOT=${ENGINE_TEST_RUNTIME_ROOT}/build/default"
      "-DSUPPORTS_COMPUTE=${DEFOLD_PLATFORM_SUPPORTS_COMPUTE}"
      "-DWITH_ASAN=${WITH_ASAN}"
      -P "${ENGINE_TEST_ROOT}/test_script_modules.cmake")
    defold_test_run_settings(_script_modules_runner _script_modules_options shared)
    # Verify Lua module registration in the shipped engine variants (#13681).
    add_custom_target(run_test_script_modules_${_engine_variant}
      COMMAND ${_script_modules_runner} ${_script_modules_command}
      DEPENDS ${_engine_variant} engine_test_content
      ${_script_modules_options} VERBATIM)
    add_dependencies(build_tests ${_engine_variant} engine_test_content)
    # Match the other GPU tests: local desktops and Linux CI with a display.
    if(NOT WITH_MSAN AND (NOT DEFINED ENV{GITHUB_ACTIONS} OR TARGET_PLATFORM MATCHES "linux$"))
      defold_add_to_run_tests(run_test_script_modules_${_engine_variant} SEQUENTIAL_NAME script_modules_${_engine_variant}
        COMMAND ${_script_modules_command}
        DEPENDS ${_engine_variant} engine_test_content)
    endif()
  endforeach()
endif()

if(TARGET debugger AND TARGET_PLATFORM STREQUAL HOST_PLATFORM)
  set(ENGINE_DAP_RELEASE_CHECK_COMMAND
    "${CMAKE_COMMAND}"
    "-DRELEASE_ENGINE=$<TARGET_FILE:dmengine_release>"
    "-DDEBUG_ENGINE=$<TARGET_FILE:dmengine_headless>"
    -P "${DEFOLD_HOME}/engine/debugger/src/test/verify_release.cmake")
  # Check the linked release engine for DAP leaks, with the headless engine
  # proving that the same check detects the implementation and registration.
  add_custom_target(test_debugger_release
    COMMAND ${ENGINE_DAP_RELEASE_CHECK_COMMAND}
    DEPENDS dmengine_release dmengine_headless VERBATIM)
  # Include release exclusion in the repository's sequential test run.
  defold_register_sequential_test_command(test_debugger_release
    COMMAND ${ENGINE_DAP_RELEASE_CHECK_COMMAND}
    DEPENDS dmengine_release dmengine_headless)

  # Exercise custom GUI and native physics userdata as well as the headless APIs.
  block()
    if(DEFOLD_WITH_BOX3D)
      # The inspection fixture creates and inspects Bullet shapes and constraints.
      set(DEFOLD_WITH_BOX3D OFF)
      list(REMOVE_ITEM ENGINE_HEADLESS_SYMBOLS ScriptBox3DExt)
      defold_get_gamesys_libraries(ENGINE_GAMESYS_LIBS)
      defold_get_physics_libraries(ENGINE_PHYSICS_LIBS)
    endif()
    set(ENGINE_DAP_EXPORTS_CPP "${CMAKE_CURRENT_BINARY_DIR}/__exported_symbols_dap_debuggee_instances.cpp")
    defold_create_exported_symbols_file("${ENGINE_DAP_EXPORTS_CPP}" "${ENGINE_HEADLESS_SYMBOLS};ScriptBox2DExt;ScriptBullet3DExt;DAPGuiNode")
    engine_add_binary(dap_debuggee_instances ${ENGINE_MAIN_SOURCES} "${ENGINE_DAP_EXPORTS_CPP}" "${CMAKE_CURRENT_LIST_DIR}/debugger/test_debugger_gui.cpp")
    engine_configure_executable(dap_debuggee_instances headless engine engine_service null "${ENGINE_PROFILE_LIBS}" "${ENGINE_PROFILE_SYMBOLS}")
  endblock()
  set_target_properties(dap_debuggee_instances PROPERTIES EXCLUDE_FROM_ALL TRUE)
  set(ENGINE_DAP_TEST_COMMAND
    "${Python3_EXECUTABLE}" "${DEFOLD_HOME}/engine/debugger/src/test/test_dap.py"
    --engine "$<TARGET_FILE:dap_debuggee_instances>"
    --engine-content "${ENGINE_TEST_RUNTIME_ROOT}/build/default"
    EngineDAPTests)
  add_custom_target(test_debugger_dap_instances
    COMMAND ${ENGINE_DAP_TEST_COMMAND}
    DEPENDS dap_debuggee_instances engine_test_content
    USES_TERMINAL VERBATIM)
  defold_register_sequential_test_command(test_debugger_dap_instances
    COMMAND ${ENGINE_DAP_TEST_COMMAND}
    DEPENDS dap_debuggee_instances engine_test_content)
endif()

set(ENGINE_TEST_SYMBOLS
  EnginePlatform
  ProfilerExt
  GraphicsAdapterNull
  ScriptModelExt
  ScriptLibParticleFX
  ScriptLibTileMap
  ${ENGINE_RESOURCE_SYMBOLS}
  ${ENGINE_COMPONENT_SYMBOLS})
set(ENGINE_TEST_EXPORTS_CPP "${CMAKE_CURRENT_BINARY_DIR}/__exported_symbols_test_engine.cpp")
defold_create_exported_symbols_file("${ENGINE_TEST_EXPORTS_CPP}" "${ENGINE_TEST_SYMBOLS}")

defold_add_executable(test_engine
  "${ENGINE_TEST_ROOT}/test_engine.cpp"
  "${ENGINE_TEST_ROOT}/test_engine_service.cpp"
  "${ENGINE_TEST_EXPORTS_CPP}")
if(NOT DEFOLD_MSVC_IDE_SOLUTION)
  add_dependencies(test_engine engine_test_content)
endif()
add_dependencies(test_engine
  ddf_proto_py
  engine_proto_py
  gameobject_proto_py
  script_proto_py)
target_include_directories(test_engine PRIVATE
  "${ENGINE_TEST_ROOT}"
  "${ENGINE_SRC_DIR}"
  "${ENGINE_ROOT}"
  "${ENGINE_PROTO_DIR}"
  "${DEFOLD_HOME}/engine/dlib/src"
  "${DEFOLD_HOME}/engine/platform/src/service"
  "${DEFOLD_HOME}/engine/resource/src"
  "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(test_engine PRIVATE CONTENT_ROOT="${ENGINE_TEST_CONTENT_ROOT}")
defold_target_link_libraries(test_engine "${TARGET_PLATFORM}" testmain resource_test graphics_test)
engine_configure_executable(test_engine test engine engine_service null "profile_null;profilerext_null" "ProfilerExt")
defold_test_run_on_pthread(test_engine)
defold_register_test_target(test_engine ON "${ENGINE_TEST_ENGINE_ROOT}"
  STAGE_FILES
    "build/src/test" "build/src/test")
if(DEFOLD_MSVC_IDE_SOLUTION)
  add_dependencies(build_tests engine_test_content)
  add_dependencies(run_test_engine engine_test_content)
endif()

# Keep the C framework separate from the C++ jc_test runner.
defold_add_executable(test_engine_api
  "${ENGINE_TEST_ROOT}/test_engine_api.c"
  "${ENGINE_TEST_ROOT}/test_engine_api.cpp"
  "${ENGINE_TEST_EXPORTS_CPP}")
target_compile_features(test_engine_api PRIVATE c_std_11)
target_compile_definitions(test_engine_api PRIVATE CONTENT_ROOT="${ENGINE_TEST_CONTENT_ROOT}")
if(NOT DEFOLD_MSVC_IDE_SOLUTION)
  add_dependencies(test_engine_api engine_test_content)
endif()
add_dependencies(test_engine_api
  ddf_proto_py
  engine_proto_py
  gameobject_proto_py
  script_proto_py)
defold_target_link_libraries(test_engine_api "${TARGET_PLATFORM}" testmain)
engine_configure_executable(test_engine_api test engine engine_service null "profile_null;profilerext_null" "ProfilerExt")
defold_register_test_target(test_engine_api ON "${ENGINE_TEST_ENGINE_ROOT}"
  STAGE_FILES
    "build/src/test" "build/src/test")
if(DEFOLD_MSVC_IDE_SOLUTION)
  add_dependencies(run_test_engine_api engine_test_content)
endif()

# Exercise normal exit and reboot with the regular profiler and null graphics.
set(PROFILE_REPORT_EXPORTS "${CMAKE_CURRENT_BINARY_DIR}/profile_report_exported_symbols.cpp")
defold_create_exported_symbols_file("${PROFILE_REPORT_EXPORTS}" "${ENGINE_TEST_SYMBOLS};ProfilerBasic")
defold_add_executable(test_profile_report
  "${ENGINE_TEST_ROOT}/test_profile_report.cpp"
  "${PROFILE_REPORT_EXPORTS}")
add_dependencies(test_profile_report engine_test_content)
target_include_directories(test_profile_report PRIVATE "${ENGINE_SRC_DIR}" "${ENGINE_PROTO_DIR}")
target_compile_definitions(test_profile_report PRIVATE CONTENT_ROOT="${ENGINE_TEST_CONTENT_ROOT}")
defold_target_link_libraries(test_profile_report "${TARGET_PLATFORM}" testmain)
engine_configure_executable(test_profile_report test engine engine_service null "profile;profilerext" "ProfilerExt;ProfilerBasic")
defold_register_test_target(test_profile_report ON "${ENGINE_TEST_ENGINE_ROOT}"
  STAGE_FILES
    "build/src/test" "build/src/test")

# Model a release app manifest that explicitly includes the profiler libraries and symbols.
set(PROFILE_REPORT_RELEASE_SYMBOLS ${ENGINE_TEST_SYMBOLS} ProfilerBasic)
list(REMOVE_ITEM PROFILE_REPORT_RELEASE_SYMBOLS EnginePlatform)
set(PROFILE_REPORT_RELEASE_EXPORTS "${CMAKE_CURRENT_BINARY_DIR}/profile_report_release_exported_symbols.cpp")
defold_create_exported_symbols_file("${PROFILE_REPORT_RELEASE_EXPORTS}" "${PROFILE_REPORT_RELEASE_SYMBOLS}")
defold_add_executable(test_profile_report_release
  "${ENGINE_TEST_ROOT}/test_profile_report.cpp"
  "${PROFILE_REPORT_RELEASE_EXPORTS}")
add_dependencies(test_profile_report_release engine_test_content)
target_compile_definitions(test_profile_report_release PRIVATE CONTENT_ROOT="${ENGINE_TEST_CONTENT_ROOT}")
defold_target_link_libraries(test_profile_report_release "${TARGET_PLATFORM}" testmain)
engine_configure_executable(test_profile_report_release release engine_release engine_service_null null "profile;profilerext" "ProfilerExt;ProfilerBasic")
defold_register_test_target(test_profile_report_release ON "${ENGINE_TEST_ENGINE_ROOT}"
  STAGE_FILES
    "build/src/test" "build/src/test")
