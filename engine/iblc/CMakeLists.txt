cmake_minimum_required(VERSION 4.0)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../scripts/cmake")
include(defold)

project(defold_iblc LANGUAGES ${DEFOLD_LANGUAGE_LIST})

add_compile_definitions(DLIB_LOG_DOMAIN="IBLC")

if(NOT TARGET_PLATFORM MATCHES "^(x86_64|arm64)-(macos|linux)$|^x86_64-win32$")
  return()
endif()

set(IBLC_ROOT "${CMAKE_CURRENT_LIST_DIR}")
set(IBLC_SRC_DIR "${IBLC_ROOT}/src")
set(IBLC_CORE_SOURCES "${IBLC_SRC_DIR}/iblc.cpp")

find_package(JNI REQUIRED)

file(READ "${DEFOLD_HOME}/VERSION" IBLC_VERSION)
string(STRIP "${IBLC_VERSION}" IBLC_VERSION)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${DEFOLD_HOME}/VERSION")

defold_get_graphics_symbols(IBLC_GRAPHICS_SYMBOLS "${TARGET_PLATFORM}")
set(IBLC_ADAPTER_DECLARATIONS "")
set(IBLC_ADAPTER_REGISTRATIONS "")
foreach(_symbol IN LISTS IBLC_GRAPHICS_SYMBOLS)
  string(APPEND IBLC_ADAPTER_DECLARATIONS "extern \"C\" void ${_symbol}();\n")
  string(APPEND IBLC_ADAPTER_REGISTRATIONS "        ${_symbol}();\n")
endforeach()
configure_file("${IBLC_SRC_DIR}/iblc_adapters.cpp.in" "${CMAKE_CURRENT_BINARY_DIR}/iblc_adapters.cpp" @ONLY)

defold_add_library(iblc STATIC ${IBLC_CORE_SOURCES}
  "${IBLC_SRC_DIR}/iblc_host.cpp" "${IBLC_SRC_DIR}/iblc_image.cpp"
  "${IBLC_SRC_DIR}/iblc_program.cpp" "${IBLC_SRC_DIR}/iblc_bake.cpp" "${IBLC_SRC_DIR}/iblc_sh.cpp" "${CMAKE_CURRENT_BINARY_DIR}/iblc_adapters.cpp")
target_include_directories(iblc PUBLIC "${IBLC_SRC_DIR}")
target_compile_definitions(iblc PRIVATE IBLC_VERSION="${IBLC_VERSION}")
defold_target_link_graphics(iblc "${TARGET_PLATFORM}" SCOPE PUBLIC)
defold_target_link_platform(iblc "${TARGET_PLATFORM}" SCOPE PUBLIC)
defold_target_link_libraries(iblc "${TARGET_PLATFORM}" SCOPE PUBLIC ddf dlib image profile_null)
defold_target_link_socket(iblc "${TARGET_PLATFORM}" SCOPE PUBLIC)
if(TARGET_PLATFORM MATCHES "macos$")
  target_link_libraries(iblc PUBLIC "-framework IOKit")
elseif(TARGET_PLATFORM MATCHES "linux$")
  find_package(Threads REQUIRED)
  target_link_libraries(iblc PUBLIC Threads::Threads dl)
endif()

# Compile the canonical GLSL sources at build time; the executable needs no shader tools.
if("GraphicsAdapterMetal" IN_LIST IBLC_GRAPHICS_SYMBOLS OR "GraphicsAdapterVulkan" IN_LIST IBLC_GRAPHICS_SYMBOLS)
  set(IBLC_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")
  target_include_directories(iblc PRIVATE "${IBLC_GENERATED_DIR}")
  target_compile_definitions(iblc PRIVATE IBLC_HAS_SHADERS)
  find_program(IBLC_GLSLANG NAMES glslang glslangValidator
    HINTS "${DEFOLD_SDK_ROOT}/ext/bin/${HOST_PLATFORM}" REQUIRED)
  if("GraphicsAdapterMetal" IN_LIST IBLC_GRAPHICS_SYMBOLS)
    target_compile_definitions(iblc PRIVATE IBLC_HAS_METAL_SHADERS)
    if(TARGET shaderc_standalone AND NOT CMAKE_CROSSCOMPILING)
      set(_iblc_shaderc "$<TARGET_FILE:shaderc_standalone>")
      set(_iblc_shaderc_dependency shaderc_standalone)
    else()
      find_program(IBLC_SHADERC NAMES shaderc_standalone
        HINTS "${DEFOLD_SDK_ROOT}/bin/${HOST_PLATFORM}" REQUIRED)
      set(_iblc_shaderc "${IBLC_SHADERC}")
      set(_iblc_shaderc_dependency "${IBLC_SHADERC}")
    endif()
  endif()
  function(iblc_add_shaders target shader_dir shader_name)
    target_include_directories(${target} PRIVATE "${IBLC_GENERATED_DIR}")
    target_compile_definitions(${target} PRIVATE IBLC_HAS_SHADERS)
    if("GraphicsAdapterMetal" IN_LIST IBLC_GRAPHICS_SYMBOLS)
      target_compile_definitions(${target} PRIVATE IBLC_HAS_METAL_SHADERS)
    endif()
    file(GLOB _includes CONFIGURE_DEPENDS "${shader_dir}/*.glsl" "${IBLC_SRC_DIR}/shaders/*.glsl")
    foreach(_stage IN ITEMS vert frag)
      set(_source "${shader_dir}/${shader_name}.${_stage}")
      set(_spirv "${IBLC_GENERATED_DIR}/${shader_name}.${_stage}.spv")
      add_custom_command(OUTPUT "${_spirv}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${IBLC_GENERATED_DIR}"
        COMMAND "${IBLC_GLSLANG}" -V -S "${_stage}" "${_source}" -o "${_spirv}"
        DEPENDS "${_source}" ${_includes} "${IBLC_GLSLANG}" VERBATIM)
      set(_formats spv)
      if("GraphicsAdapterMetal" IN_LIST IBLC_GRAPHICS_SYMBOLS)
        set(_msl "${IBLC_GENERATED_DIR}/${shader_name}.${_stage}.msl")
        add_custom_command(OUTPUT "${_msl}"
          COMMAND "${_iblc_shaderc}" "${_spirv}" --language msl --version 22 --stage "${_stage}" --out "${_msl}"
          DEPENDS "${_spirv}" ${_iblc_shaderc_dependency} VERBATIM)
        _defold_find_python(_iblc_python)
        set(_bindings "${IBLC_GENERATED_DIR}/${shader_name}.${_stage}.bindings.h")
        add_custom_command(OUTPUT "${_bindings}"
          COMMAND "${_iblc_python}" "${IBLC_SRC_DIR}/shaders/msl_bindings.py" "${_msl}" "${_bindings}" "iblc_${shader_name}_${_stage}_bindings"
          DEPENDS "${_msl}" "${IBLC_SRC_DIR}/shaders/msl_bindings.py" VERBATIM)
        target_sources(${target} PRIVATE "${_bindings}")
        list(APPEND _formats msl)
      endif()
      foreach(_format IN LISTS _formats)
        set(_asset "${IBLC_GENERATED_DIR}/${shader_name}.${_stage}.${_format}")
        defold_embed_to_header(INPUT "${_asset}"
          OUTPUT_HEADER "${_asset}.h" OUTPUT_CPP "${_asset}.cpp"
          SYMBOL "iblc_${shader_name}_${_stage}_${_format}" OUT_HEADER_VAR _header OUT_CPP_VAR _cpp)
        target_sources(${target} PRIVATE "${_header}" "${_cpp}")
      endforeach()
    endforeach()
  endfunction()
  iblc_add_shaders(iblc "${IBLC_SRC_DIR}/shaders" environment)
  iblc_add_shaders(iblc "${IBLC_SRC_DIR}/shaders" filter)
  iblc_add_shaders(iblc "${IBLC_SRC_DIR}/shaders" brdf)
  iblc_add_shaders(iblc "${IBLC_SRC_DIR}/shaders" source_cube)
  iblc_add_shaders(iblc "${IBLC_SRC_DIR}/shaders" source_mip)
endif()

# Reuse the core and embedded shader sources, with sanitizer-free GPU dependencies.
# Only the two baking backends are registered in the JVM library.
set(IBLC_ADAPTER_DECLARATIONS "")
set(IBLC_ADAPTER_REGISTRATIONS "")
foreach(_symbol IN LISTS IBLC_GRAPHICS_SYMBOLS)
  if(_symbol MATCHES "^GraphicsAdapter(Metal|Vulkan)$")
    string(APPEND IBLC_ADAPTER_DECLARATIONS "extern \"C\" void ${_symbol}();\n")
    string(APPEND IBLC_ADAPTER_REGISTRATIONS "        ${_symbol}();\n")
  endif()
endforeach()
configure_file("${IBLC_SRC_DIR}/iblc_adapters.cpp.in" "${CMAKE_CURRENT_BINARY_DIR}/iblc_jni_adapters.cpp" @ONLY)
get_target_property(_iblc_shared_sources iblc SOURCES)
list(REMOVE_ITEM _iblc_shared_sources "${CMAKE_CURRENT_BINARY_DIR}/iblc_adapters.cpp")
defold_add_library(iblc_shared SHARED ${_iblc_shared_sources}
  "${CMAKE_CURRENT_BINARY_DIR}/iblc_jni_adapters.cpp" "${IBLC_SRC_DIR}/iblc_jni.cpp")
defold_target_skip_sanitizer(iblc_shared)
target_include_directories(iblc_shared PRIVATE "${IBLC_SRC_DIR}" ${JNI_INCLUDE_DIRS} "${IBLC_GENERATED_DIR}")
get_target_property(_iblc_definitions iblc COMPILE_DEFINITIONS)
target_compile_definitions(iblc_shared PRIVATE ${_iblc_definitions})
defold_target_link_libraries(iblc_shared "${TARGET_PLATFORM}"
  ddf_noasan dlib_noasan image_noasan profile_null_noasan graphics_transcoder_null_noasan)
defold_target_link_glfw(iblc_shared "${TARGET_PLATFORM}")
defold_target_link_socket(iblc_shared "${TARGET_PLATFORM}")
if(TARGET_PLATFORM MATCHES "macos$")
  target_sources(iblc_shared PRIVATE "${IBLC_SRC_DIR}/iblc_jni_macos.mm")
  defold_target_link_libraries(iblc_shared "${TARGET_PLATFORM}" graphics_metal_noasan platform_noasan)
  target_link_libraries(iblc_shared PRIVATE "-framework Cocoa" "-framework Metal" "-framework IOSurface" "-framework QuartzCore" "-framework IOKit")
else()
  defold_target_link_libraries(iblc_shared "${TARGET_PLATFORM}" platform_noasan)
endif()
if("GraphicsAdapterVulkan" IN_LIST IBLC_GRAPHICS_SYMBOLS)
  defold_target_link_libraries(iblc_shared "${TARGET_PLATFORM}" graphics_vulkan_noasan platform_vulkan_noasan)
  if(TARGET_PLATFORM MATCHES "macos$")
    if(WITH_VULKAN_VALIDATION)
      defold_target_link_libraries(iblc_shared "${TARGET_PLATFORM}" vulkan)
    else()
      defold_target_link_libraries(iblc_shared "${TARGET_PLATFORM}" MoltenVK)
    endif()
  elseif(TARGET_PLATFORM MATCHES "linux$")
    target_link_libraries(iblc_shared PRIVATE X11-xcb)
  elseif(TARGET_PLATFORM MATCHES "win32$")
    target_link_libraries(iblc_shared PRIVATE vulkan-1.lib)
  endif()
endif()
if(TARGET_PLATFORM MATCHES "linux$")
  target_link_libraries(iblc_shared PRIVATE Threads::Threads dl)
endif()
defold_codesign_target(iblc_shared "../engine/darwin/entitlements-macos-debug.plist")

set(IBLC_JAR "${CMAKE_CURRENT_BINARY_DIR}/iblc.jar")
set(IBLC_CLASSES_DIR "${CMAKE_CURRENT_BINARY_DIR}/classes")
set(IBLC_JAVA_SOURCE "${IBLC_SRC_DIR}/java/com/dynamo/bob/pipeline/IblcJni.java")
add_custom_command(
  OUTPUT "${IBLC_JAR}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${IBLC_CLASSES_DIR}"
  COMMAND "${DEFOLD_JAVAC_EXECUTABLE}" -g --release 8 -Xlint:-options
          -d "${IBLC_CLASSES_DIR}" "${IBLC_JAVA_SOURCE}"
  COMMAND "${Java_JAR_EXECUTABLE}" cf "${IBLC_JAR}" -C "${IBLC_CLASSES_DIR}" .
  DEPENDS "${IBLC_JAVA_SOURCE}"
  COMMENT "Packaging iblc.jar"
  VERBATIM)
add_custom_target(iblc_jar ALL DEPENDS "${IBLC_JAR}")

add_subdirectory(src/standalone)

defold_install_targets(TARGETS iblc iblc_shared
  ARCHIVE DESTINATION lib/${TARGET_PLATFORM}
  LIBRARY DESTINATION lib/${TARGET_PLATFORM}
  RUNTIME DESTINATION lib/${TARGET_PLATFORM})
defold_install_targets(TARGETS iblc_standalone
  RUNTIME DESTINATION bin/${TARGET_PLATFORM})
defold_add_sdk_headers_target(iblc_sdk_headers
  DESTINATION include/iblc
  FILES "${IBLC_SRC_DIR}/iblc.h"
  DEPENDS iblc)
install(FILES "${IBLC_SRC_DIR}/iblc.h" DESTINATION include/iblc)
install(FILES "${IBLC_JAR}" DESTINATION share/java)

if(BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)
  add_subdirectory(src/test)
endif()
