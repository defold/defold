cmake_minimum_required(VERSION 4.0)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../../../scripts/cmake")
include(defold)

set(GUI_TEST_ROOT "${CMAKE_CURRENT_LIST_DIR}")
get_filename_component(GUI_ROOT "${GUI_TEST_ROOT}/../.." ABSOLUTE)
set(GUI_SRC_DIR "${GUI_ROOT}/src")
set(GUI_TEST_RUNTIME_DIR "${GUI_ROOT}/build/src/test")
set(GUI_TEST_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}")

set(GUI_TEST_PROTO "${GUI_TEST_ROOT}/test_gui_ddf.proto")
set(GUI_TEST_PROTO_CC "${GUI_TEST_GEN_DIR}/test_gui_ddf.cpp")
defold_protoc_gen_cpp("${GUI_TEST_PROTO_CC}" "${GUI_TEST_PROTO}"
  INCLUDES "${GUI_TEST_ROOT}" "${DEFOLD_SDK_ROOT}/share/proto")

set(GUI_TEST_BUG352_CPP "${GUI_TEST_GEN_DIR}/bug352.lua.embed.cpp")
set(GUI_TEST_BUG352_H "${GUI_TEST_GEN_DIR}/bug352.lua.embed.h")
defold_embed_to_header(
  INPUT "${GUI_TEST_ROOT}/bug352.lua"
  OUTPUT_HEADER "${GUI_TEST_BUG352_H}"
  OUTPUT_CPP "${GUI_TEST_BUG352_CPP}"
  SYMBOL "BUG352_LUA")

defold_add_library(gui_test_generated OBJECT
  "${GUI_TEST_PROTO_CC}"
  "${GUI_TEST_BUG352_CPP}")
target_include_directories(gui_test_generated PRIVATE
  "${GUI_TEST_ROOT}"
  "${GUI_SRC_DIR}"
  "${GUI_TEST_GEN_DIR}")

set(GUI_TEST_PARTICLE_PROTO "${DEFOLD_HOME}/engine/particle/proto/particle/particle_ddf.proto")
set(GUI_TEST_PARTICLEFX_OUTPUTS)
foreach(_particlefx IN ITEMS once.particlefx once_three_emitters.particlefx)
  get_filename_component(_base "${_particlefx}" NAME_WE)
  set(_out "${GUI_TEST_RUNTIME_DIR}/${_base}.particlefxc")
  defold_protoc_encode(
    "${_out}"
    "${GUI_TEST_ROOT}/${_particlefx}"
    "${GUI_TEST_PARTICLE_PROTO}"
    "dmParticleDDF.ParticleFX"
    INCLUDES "${DEFOLD_HOME}/engine/particle/proto/particle" "${DEFOLD_HOME}/engine/particle/proto")
  list(APPEND GUI_TEST_PARTICLEFX_OUTPUTS "${_out}")
endforeach()
add_custom_target(gui_test_data DEPENDS ${GUI_TEST_PARTICLEFX_OUTPUTS})

set(GUI_TEST_LIBS
  testmain
  ddf
  dlib
  zip
  mbedtls
  profile_null
  platform_null
  graphics_null
  image
  graphics_proto
  extension
  resource
  rig
  hid_null
  lua
  script
  gameobject)

function(gui_configure_test target gui_lib particle_lib run_test)
  set(_gui_test_libs ${GUI_TEST_LIBS})
  # The particle-null smoke test has no TLS-backed resource fixtures.
  if(ARGC GREATER 4 AND ARGV4)
    list(REMOVE_ITEM _gui_test_libs mbedtls)
  endif()
  target_include_directories(${target} PRIVATE
    "${GUI_TEST_ROOT}"
    "${GUI_SRC_DIR}"
    "${GUI_TEST_GEN_DIR}")
  defold_target_link_libraries(${target} "${TARGET_PLATFORM}"
    ${_gui_test_libs}
    font
    ${gui_lib}
    ${particle_lib})
  defold_target_link_socket(${target} "${TARGET_PLATFORM}" PRIVATE)
  defold_target_link_app(${target} "${TARGET_PLATFORM}" SCOPE PRIVATE)
  defold_target_link_glfw(${target} "${TARGET_PLATFORM}" PRIVATE)
  defold_target_link_libraries_web(${target} "${TARGET_PLATFORM}"
    library_sys.js
    library_script.js)
  if(TARGET_PLATFORM MATCHES "arm64-linux|x86_64-linux")
    find_package(Threads REQUIRED)
    target_link_libraries(${target} PRIVATE Threads::Threads dl)
  endif()
  defold_register_test_target(${target} ${run_test} "${GUI_ROOT}"
    STAGE_FILES
      "build/src/test" "build/src/test")
  add_dependencies(${target} gui_test_data)
  if(TARGET prepare_${target})
    add_dependencies(prepare_${target} gui_test_data)
  endif()
  if(TARGET run_${target})
    add_dependencies(run_${target} gui_test_data)
  endif()
endfunction()

defold_add_executable(test_gui
  "${GUI_TEST_ROOT}/test_gui.cpp"
  $<TARGET_OBJECTS:gui_test_generated>)
add_dependencies(test_gui gui_test_generated)
gui_configure_test(test_gui gui particle ON)

defold_add_executable(test_gui_script "${GUI_TEST_ROOT}/test_gui_script.cpp")
gui_configure_test(test_gui_script gui particle ON)

defold_add_executable(test_gui_clipping "${GUI_TEST_ROOT}/test_gui_clipping.cpp")
gui_configure_test(test_gui_clipping gui particle ON)

defold_add_executable(test_gui_particle_null "${GUI_TEST_ROOT}/test_gui_particle_null.cpp")
gui_configure_test(test_gui_particle_null gui particle_null ON TRUE)

defold_add_executable(test_gui_null
  "${GUI_TEST_ROOT}/test_gui.cpp"
  $<TARGET_OBJECTS:gui_test_generated>)
add_dependencies(test_gui_null gui_test_generated)
gui_configure_test(test_gui_null gui_null particle OFF)

if(WITH_MEMORY_SCOPES)
  # Both targets compile the allocation tests in test_gui.cpp.
  target_link_libraries(test_gui PRIVATE dlib_memprofile)
  target_link_libraries(test_gui_null PRIVATE dlib_memprofile)
endif()

defold_add_executable(test_gui_script_null "${GUI_TEST_ROOT}/test_gui_script.cpp")
gui_configure_test(test_gui_script_null gui_null particle OFF)

defold_add_executable(test_gui_clipping_null "${GUI_TEST_ROOT}/test_gui_clipping.cpp")
gui_configure_test(test_gui_clipping_null gui_null particle OFF)
