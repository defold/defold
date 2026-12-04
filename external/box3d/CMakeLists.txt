# The upstream runtime is C17. Build it independently of the samples and tools.
set(BOX3D_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Box3D/src")
file(GLOB BOX3D_SOURCES CONFIGURE_DEPENDS "${BOX3D_SOURCE_DIR}/*.c")

find_package(Git REQUIRED)
set(BOX3D_PATCHED_DIR "${CMAKE_CURRENT_BINARY_DIR}/patched")
set(BOX3D_MANIFOLD "${BOX3D_PATCHED_DIR}/src/convex_manifold_wide.inl")
add_custom_command(OUTPUT "${BOX3D_MANIFOLD}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${BOX3D_PATCHED_DIR}/src"
  COMMAND "${CMAKE_COMMAND}" -E copy "${BOX3D_SOURCE_DIR}/convex_manifold_wide.inl" "${BOX3D_MANIFOLD}"
  COMMAND "${GIT_EXECUTABLE}" apply --unsafe-paths
    "--directory=${BOX3D_PATCHED_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/defold-prism.patch"
  DEPENDS "${BOX3D_SOURCE_DIR}/convex_manifold_wide.inl" "${CMAKE_CURRENT_SOURCE_DIR}/defold-prism.patch"
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../.."
  COMMENT "Applying the Box3D prism patch"
  VERBATIM)
# Both web archives compile the same patched source with different flags.
add_custom_target(box3d_prism_source DEPENDS "${BOX3D_MANIFOLD}")
# Both kernel widths include the patched file by name from their own directory.
foreach(kernel IN ITEMS wide4.c wide8.c)
  configure_file("${BOX3D_SOURCE_DIR}/${kernel}" "${BOX3D_PATCHED_DIR}/src/${kernel}" COPYONLY)
  list(REMOVE_ITEM BOX3D_SOURCES "${BOX3D_SOURCE_DIR}/${kernel}")
  list(APPEND BOX3D_SOURCES "${BOX3D_PATCHED_DIR}/src/${kernel}")
endforeach()

if(CMAKE_C_COMPILER_ID STREQUAL "MSVC" AND TARGET_PLATFORM MATCHES "^x86(_64)?-")
  set_source_files_properties("${BOX3D_PATCHED_DIR}/src/wide8.c" PROPERTIES COMPILE_OPTIONS /arch:AVX2)
endif()

set(BOX3D_TARGETS box3d)
if(TARGET_PLATFORM MATCHES "^(wasm|wasm_pthread)-web$")
  list(APPEND BOX3D_TARGETS box3d_nosimd)
endif()

foreach(target IN LISTS BOX3D_TARGETS)
  add_library(${target} STATIC ${BOX3D_SOURCES})
  add_dependencies(${target} box3d_prism_source)
  target_compile_features(${target} PRIVATE c_std_17)
  target_include_directories(${target} PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Box3D/include" PRIVATE "${BOX3D_SOURCE_DIR}")
  target_link_libraries(${target} PRIVATE defold_sdk)
  if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    if(CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
      target_compile_options(${target} PRIVATE /clang:-ffp-contract=off)
    else()
      target_compile_options(${target} PRIVATE -ffp-contract=off)
    endif()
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
