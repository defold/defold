# Graphics context restore tests in Chromium (Playwright). They bundle the project with bob-light
# and dmengine of this build, and have run targets of their own, so run_tests doesn't need a browser.
#   run_test_graphics_restore_browser        every test, on WebGL 2, WebGL 1 and, with WITH_WEBGPU, WebGPU
#   run_test_graphics_restore_browser_smoke  the @smoke test on WebGL 2

find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(Java REQUIRED COMPONENTS Runtime)
find_program(_graphics_restore_node NAMES node nodejs)
if(NOT _graphics_restore_node)
  set(_graphics_restore_node node)
endif()

set(_graphics_restore_root "${CMAKE_CURRENT_LIST_DIR}")
set(_graphics_restore_out "${CMAKE_CURRENT_BINARY_DIR}")
file(GLOB_RECURSE _graphics_restore_sources CONFIGURE_DEPENDS
  "${_graphics_restore_root}/project/*"
  "${_graphics_restore_root}/settings/*")

set(_graphics_restore_variants webgl2 webgl1)
if(WITH_WEBGPU)
  list(APPEND _graphics_restore_variants webgpu)
endif()

foreach(_variant IN LISTS _graphics_restore_variants)
  set(_index "${_graphics_restore_out}/${_variant}/bundle/graphics_restore/index.html")
  add_custom_command(
    OUTPUT "${_index}"
    COMMAND "${CMAKE_COMMAND}" -E env "DM_JAVA_RUNTIME_FLAGS=${DEFOLD_JAVA_RUNTIME_FLAGS}"
      "${Python3_EXECUTABLE}" "${_graphics_restore_root}/build_bundle.py"
      --bob-light "${ENGINE_BOB_LIGHT}"
      --engine "$<TARGET_FILE:dmengine>"
      --variant ${_variant}
      --output "${_graphics_restore_out}/${_variant}"
      --java "${Java_JAVA_EXECUTABLE}"
    DEPENDS dmengine "${ENGINE_BOB_LIGHT}" "${_graphics_restore_root}/build_bundle.py" ${_graphics_restore_sources}
    COMMENT "Bundling the graphics restore test project (${_variant})"
    VERBATIM)
  add_custom_target(graphics_restore_browser_bundle_${_variant} DEPENDS "${_index}")
  if(TARGET bob_light)
    add_dependencies(graphics_restore_browser_bundle_${_variant} bob_light)
  endif()
endforeach()

set(_graphics_restore_projects)
set(_graphics_restore_bundles)
foreach(_variant IN LISTS _graphics_restore_variants)
  list(APPEND _graphics_restore_projects "--project=${_variant}")
  list(APPEND _graphics_restore_bundles graphics_restore_browser_bundle_${_variant})
endforeach()
set(_graphics_restore_playwright
  "${CMAKE_COMMAND}" -E env "DEFOLD_GRAPHICS_RESTORE_BUNDLES=${_graphics_restore_out}"
  "${_graphics_restore_node}" "${_graphics_restore_root}/node_modules/@playwright/test/cli.js" test)

add_custom_target(run_test_graphics_restore_browser
  COMMAND ${_graphics_restore_playwright} ${_graphics_restore_projects}
  WORKING_DIRECTORY "${_graphics_restore_root}"
  DEPENDS ${_graphics_restore_bundles}
  USES_TERMINAL
  VERBATIM)

add_custom_target(run_test_graphics_restore_browser_smoke
  COMMAND ${_graphics_restore_playwright} --project=webgl2 --grep @smoke
  WORKING_DIRECTORY "${_graphics_restore_root}"
  DEPENDS graphics_restore_browser_bundle_webgl2
  USES_TERMINAL
  VERBATIM)
