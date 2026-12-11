# Both texc and screenshot can be configured independently. Embed the resize
# objects in each archive so Extender needs no additional library.
include(simd)

set(TEXC_RESIZE_DIR "${CMAKE_CURRENT_LIST_DIR}")
set(TEXC_SIMD_VARIANTS)
set(TEXC_SIMD_DEFINES)
if(TARGET_PLATFORM MATCHES "^x86_64-")
  set(TEXC_SIMD_VARIANTS sse3 sse42 avx2 avx512)
elseif(TARGET_PLATFORM MATCHES "^arm64-")
  set(TEXC_SIMD_VARIANTS neon)
endif()
foreach(_variant IN LISTS TEXC_SIMD_VARIANTS)
  string(TOUPPER "${_variant}" _isa)
  list(APPEND TEXC_SIMD_DEFINES DM_TEXC_HAS_${_isa})
endforeach()

# Keep the baseline dispatcher and separately compiled ISAs isolated.
function(texc_disable_lto target)
  set_target_properties(${target} PROPERTIES
    INTERPROCEDURAL_OPTIMIZATION FALSE
    INTERPROCEDURAL_OPTIMIZATION_RELEASE FALSE
    INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO FALSE)
endfunction()

# Reuse the same objects for the JNI library unless the engine is instrumented.
function(texc_add_objects group target variant)
  string(TOUPPER "${variant}" _isa)
  if(variant STREQUAL "scalar")
    set(_isa SSE2)
  elseif(variant STREQUAL "sse42")
    set(_isa SSE4.2)
  endif()

  set(_shared_target ${target})
  set(_targets ${target})
  if(WITH_ASAN OR WITH_HWASAN OR WITH_MSAN OR WITH_UBSAN OR WITH_TSAN)
    set(_shared_target ${target}_noasan)
    list(APPEND _targets ${_shared_target})
  endif()
  if(NOT TARGET ${target})
    foreach(_kernel_target IN LISTS _targets)
      add_library(${_kernel_target} OBJECT EXCLUDE_FROM_ALL ${ARGN})
      target_link_libraries(${_kernel_target} PRIVATE defold_sdk)
      target_include_directories(${_kernel_target} PRIVATE "${DEFOLD_HOME}/engine/dlib/src")
      set_target_properties(${_kernel_target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
      texc_disable_lto(${_kernel_target})
      defold_target_simd_x86_isa(${_kernel_target} "${_isa}")
      if(variant STREQUAL "scalar")
        target_compile_definitions(${_kernel_target} PRIVATE ${TEXC_SIMD_DEFINES})
      endif()
    endforeach()
    if(NOT "${_shared_target}" STREQUAL "${target}")
      defold_target_skip_sanitizer(${_shared_target})
    endif()
  endif()
  set(${group}_OBJECTS ${${group}_OBJECTS} $<TARGET_OBJECTS:${target}> PARENT_SCOPE)
  set(${group}_SHARED_OBJECTS ${${group}_SHARED_OBJECTS} $<TARGET_OBJECTS:${_shared_target}> PARENT_SCOPE)
endfunction()

set(TEXC_RESIZE_OBJECTS)
set(TEXC_RESIZE_SHARED_OBJECTS)
texc_add_objects(TEXC_RESIZE texc_resize scalar
  "${TEXC_RESIZE_DIR}/texc_resize.cpp" "${TEXC_RESIZE_DIR}/texc_resize_scalar.cpp")
foreach(_variant IN LISTS TEXC_SIMD_VARIANTS)
  texc_add_objects(TEXC_RESIZE texc_resize_${_variant} "${_variant}" "${TEXC_RESIZE_DIR}/texc_simd_resize.cpp")
endforeach()
