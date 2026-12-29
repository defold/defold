if(NOT TARGET_PLATFORM STREQUAL HOST_PLATFORM)
  return()
endif()

# Link the HID consumers before hid_null in both headless tests. Otherwise MSVC
# can resolve their calls from native HID and pull in a second window backend.
set(_CAPTURE_TEST_LIBS gamesys gameobject input hid_null)

if(TARGET test_record_script)
  target_compile_definitions(test_record_script PRIVATE DM_TEST_SCREENSHOT)
  defold_target_link_libraries(test_record_script "${TARGET_PLATFORM}" screenshot_script ${_CAPTURE_TEST_LIBS})
  target_sources(test_record_script PRIVATE screenshot_test_graphics.cpp)
  target_include_directories(test_record_script PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
endif()

# Give the test host control of the encoder thread at shutdown. The production
# capture code and PNG encoder still run, including the platform-specific join.
defold_add_executable(screenshot_test_host screenshot_test_host.cpp screenshot_test_graphics.cpp ../screenshot/screenshot.cpp)
set_source_files_properties(../screenshot/screenshot.cpp PROPERTIES COMPILE_DEFINITIONS "dmThread=dmScreenshotTestThread;DM_SCREENSHOT_TEST")
target_include_directories(screenshot_test_host PRIVATE "${DEFOLD_HOME}/engine/gamesys/src" "${FPNG_DIR}")
target_compile_definitions(screenshot_test_host PRIVATE DLIB_LOG_DOMAIN="SCREENSHOT_TEST")
# Match Exclude Image for the host and its transitive dependencies.
set_property(TARGET screenshot_test_host PROPERTY DEFOLD_USE_IMAGE_NULL ON)
# The ScriptLibContext constructor pulls in the gamesys script registrations on Windows and Linux.
defold_target_link_libraries(screenshot_test_host "${TARGET_PLATFORM}"
  screenshot_script screenshot_service screenshot ${_CAPTURE_TEST_LIBS} gamesys_model_null gamesys_rig_null
  physics_null font_gen graphics_transcoder_null
  script resource extension ddf graphics_null platform_null image_null zip mbedtls dlib profile_null)
defold_target_link_lua(screenshot_test_host "${TARGET_PLATFORM}")
defold_target_link_socket(screenshot_test_host "${TARGET_PLATFORM}")
defold_target_link_app(screenshot_test_host "${TARGET_PLATFORM}")
if(WITH_MEMORY_SCOPES)
  target_link_libraries(screenshot_test_host PRIVATE dlib_memprofile)
endif()
set_target_properties(screenshot_test_host PROPERTIES EXCLUDE_FROM_ALL TRUE)
add_dependencies(build_tests screenshot_test_host)
_defold_find_python(screenshot_python)
set(command "${screenshot_python}" "${CMAKE_CURRENT_SOURCE_DIR}/test_screenshot.py" "$<TARGET_FILE:screenshot_test_host>")
add_test(NAME screenshot COMMAND ${command})
set_tests_properties(screenshot PROPERTIES TIMEOUT 60)
defold_test_run_settings(runner run_options screenshot)
add_custom_target(run_test_screenshot COMMAND ${runner} ${command} DEPENDS screenshot_test_host VERBATIM ${run_options})
defold_register_sequential_test_command(screenshot COMMAND ${command} DEPENDS screenshot_test_host)
if(NOT CMAKE_GENERATOR STREQUAL "Xcode")
  defold_add_to_run_tests(run_test_screenshot RUN_GROUP screenshot COMMAND ${command} DEPENDS screenshot_test_host)
endif()
