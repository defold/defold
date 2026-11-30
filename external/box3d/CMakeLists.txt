# The upstream runtime is C17. Build it independently of the samples and tools.
set(BOX3D_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Box3D/src")
file(GLOB BOX3D_SOURCES CONFIGURE_DEPENDS "${BOX3D_SOURCE_DIR}/*.c")

find_package(Git REQUIRED)
set(BOX3D_PATCHED_DIR "${CMAKE_CURRENT_BINARY_DIR}/patched")
set(BOX3D_MANIFOLD "${BOX3D_PATCHED_DIR}/src/convex_manifold.c")
add_custom_command(OUTPUT "${BOX3D_MANIFOLD}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${BOX3D_PATCHED_DIR}/src"
  COMMAND "${CMAKE_COMMAND}" -E copy "${BOX3D_SOURCE_DIR}/convex_manifold.c" "${BOX3D_MANIFOLD}"
  COMMAND "${GIT_EXECUTABLE}" apply --unsafe-paths
    "--directory=${BOX3D_PATCHED_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/defold-prism.patch"
  DEPENDS "${BOX3D_SOURCE_DIR}/convex_manifold.c" "${CMAKE_CURRENT_SOURCE_DIR}/defold-prism.patch"
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../.."
  COMMENT "Applying the Box3D prism patch"
  VERBATIM)
# Both web archives compile the same patched source with different flags.
add_custom_target(box3d_prism_source DEPENDS "${BOX3D_MANIFOLD}")
list(REMOVE_ITEM BOX3D_SOURCES "${BOX3D_SOURCE_DIR}/convex_manifold.c")

set(BOX3D_TARGETS box3d)
if(TARGET_PLATFORM MATCHES "^(wasm|wasm_pthread)-web$")
  list(APPEND BOX3D_TARGETS box3d_nosimd)
endif()

foreach(target IN LISTS BOX3D_TARGETS)
  add_library(${target} STATIC ${BOX3D_SOURCES} "${BOX3D_MANIFOLD}")
  add_dependencies(${target} box3d_prism_source)
  target_compile_features(${target} PRIVATE c_std_17)
  target_include_directories(${target} PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Box3D/include" PRIVATE "${BOX3D_SOURCE_DIR}")
  target_link_libraries(${target} PRIVATE defold_sdk)
  if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU" AND NOT MSVC)
    target_compile_options(${target} PRIVATE -ffp-contract=off)
  endif()
  if(TARGET_PLATFORM MATCHES "win32$")
    set_target_properties(${target} PROPERTIES PREFIX "lib")
  endif()
endforeach()

if(TARGET box3d_nosimd)
  # Emscripten maps Box3D's four-lane SSE2 intrinsics to WebAssembly SIMD.
  target_compile_options(box3d PRIVATE -msimd128 -msse2)
  target_compile_definitions(box3d_nosimd PRIVATE BOX3D_DISABLE_SIMD)
  target_compile_options(box3d_nosimd PRIVATE -mno-simd128)
endif()

install(TARGETS ${BOX3D_TARGETS} ARCHIVE DESTINATION "lib/${TARGET_PLATFORM}")
install(DIRECTORY Box3D/include/box3d DESTINATION include)
