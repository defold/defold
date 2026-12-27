cmake_minimum_required(VERSION 4.0)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../scripts/cmake")
include(defold)

project(defold_font LANGUAGES ${DEFOLD_LANGUAGE_LIST})

add_compile_definitions(DLIB_LOG_DOMAIN="FONT")

set(FONT_ROOT "${CMAKE_CURRENT_LIST_DIR}")
set(FONT_SRC_DIR "${FONT_ROOT}/src")
set(FONT_PROTO_ROOT "${FONT_ROOT}/proto")
set(FONT_GLYPHBANK_PROTO "${FONT_PROTO_ROOT}/font/glyphbank_ddf.proto")
set(FONT_GLYPHBANK_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/font")
set(FONT_GLYPHBANK_PROTO_CC "${FONT_GLYPHBANK_GEN_DIR}/glyphbank_ddf.cpp")
set(FONT_GLYPHBANK_PROTO_H "${FONT_GLYPHBANK_GEN_DIR}/glyphbank_ddf.h")
set(FONT_GLYPHBANK_PROTO_PY_DIR "${CMAKE_CURRENT_BINARY_DIR}/python/font")
set(FONT_GLYPHBANK_PROTO_PY "${FONT_GLYPHBANK_PROTO_PY_DIR}/glyphbank_ddf_pb2.py")
set(FONT_GLYPHBANK_PROTO_PY_INIT "${FONT_GLYPHBANK_PROTO_PY_DIR}/__init__.py")
set(FONT_GLYPHBANK_BPROTO "${FONT_GLYPHBANK_GEN_DIR}/glyphbank_ddf.bproto")
set(FONT_RENDER_SRC_DIR "${FONT_SRC_DIR}/render")
set(FONTC_SRC_DIR "${FONT_SRC_DIR}/fontc")
set(FONT_HARFBUZZ_SRC_DIR "${FONT_SRC_DIR}/harfbuzz")
set(FONT_TRUETYPE_SRC_DIR "${FONT_SRC_DIR}/truetype")
set(FONT_PUBLIC_HEADERS
  "${FONT_SRC_DIR}/font.h"
  "${FONT_SRC_DIR}/font_vector_slug.h"
  "${FONT_SRC_DIR}/font_vector_paint.hpp"
  "${FONT_SRC_DIR}/fontgen.h"
  "${FONT_SRC_DIR}/font_glyphbank.h"
  "${FONT_SRC_DIR}/fontcollection.h"
  "${FONT_SRC_DIR}/markup.h"
  "${FONT_SRC_DIR}/font_effect.h"
  "${FONT_SRC_DIR}/text_layout.h"
  "${FONT_SRC_DIR}/text_curve.hpp")
set(FONT_RENDER_PUBLIC_HEADERS
  "${FONT_RENDER_SRC_DIR}/font_render.h")
set(FONT_INTERNAL_HEADERS
  "${FONT_RENDER_SRC_DIR}/glyph_gen.h")
set(FONT_RENDER_VERTEX_HEADERS
  "${FONT_RENDER_SRC_DIR}/glyph_vertex.h"
  "${FONT_RENDER_SRC_DIR}/layout_vertex.h"
  "${FONT_RENDER_SRC_DIR}/text_arc.h")
set(FONT_DEPENDENCIES dlib)
set(FONT_RENDER_DEPENDENCIES
  dlib
  graphics)
set(FONT_SKRIBIDI_DEPENDENCIES
  dlib
  harfbuzz
  sheenbidi
  unibreak
  skribidi)
file(GLOB_RECURSE FONT_DMSDK_HEADERS CONFIGURE_DEPENDS
  "${FONT_SRC_DIR}/dmsdk/*.h"
  "${FONT_SRC_DIR}/dmsdk/*.hpp")

if(TARGET ddf)
  defold_protoc_gen_cpp("${FONT_GLYPHBANK_PROTO_CC}" "${FONT_GLYPHBANK_PROTO}" INCLUDES "${FONT_PROTO_ROOT}")
  defold_protoc_gen_py("${FONT_GLYPHBANK_PROTO_PY}" "${FONT_GLYPHBANK_PROTO}" PYTHON_ROOT "${CMAKE_CURRENT_BINARY_DIR}/python" INCLUDES "${FONT_PROTO_ROOT}")
  defold_protoc_gen_bproto("${FONT_GLYPHBANK_BPROTO}" "${FONT_GLYPHBANK_PROTO}" INCLUDES "${FONT_PROTO_ROOT}")
  add_custom_target(font_glyphbank_ddf_sources DEPENDS "${FONT_GLYPHBANK_PROTO_CC}" "${FONT_GLYPHBANK_PROTO_H}")
  add_custom_target(font_glyphbank_ddf_header)
  add_dependencies(font_glyphbank_ddf_header font_glyphbank_ddf_sources)
  add_custom_target(font_glyphbank_ddf_py ALL DEPENDS "${FONT_GLYPHBANK_PROTO_PY}" "${FONT_GLYPHBANK_PROTO_PY_INIT}")
  add_custom_target(font_glyphbank_ddf_bproto ALL DEPENDS "${FONT_GLYPHBANK_BPROTO}")
endif()

file(GLOB FONT_SOURCES CONFIGURE_DEPENDS "${FONT_SRC_DIR}/*.cpp")
list(FILTER FONT_SOURCES EXCLUDE REGEX "/fontgen(_.*)?\\.cpp$")
list(FILTER FONT_SOURCES EXCLUDE REGEX "/markup(_null)?\\.cpp$")
list(FILTER FONT_SOURCES EXCLUDE REGEX "/text_layout_markup\\.cpp$")
list(APPEND FONT_SOURCES
  "${FONT_TRUETYPE_SRC_DIR}/font_truetype.cpp"
  "${FONT_TRUETYPE_SRC_DIR}/font_colr.cpp"
  "${FONT_RENDER_SRC_DIR}/text_arc.cpp"
  "${FONT_RENDER_SRC_DIR}/glyph_gen.cpp")
set(FONT_LIBRARY_SOURCES ${FONT_SOURCES})
set(FONT_LIBRARY_DEPENDENCIES ${FONT_DEPENDENCIES})
if(TARGET ddf)
  list(APPEND FONT_LIBRARY_SOURCES "${FONT_GLYPHBANK_PROTO_CC}")
  list(APPEND FONT_LIBRARY_DEPENDENCIES ddf)
endif()

set(FONT_GLYPH_VERTEX_SOURCE "${FONT_RENDER_SRC_DIR}/glyph_vertex.cpp")
set(FONT_LAYOUT_VERTEX_SOURCE "${FONT_RENDER_SRC_DIR}/layout_vertex.cpp")
set(FONT_RENDER_SOURCES
  "${FONT_RENDER_SRC_DIR}/font_render.cpp"
  "${FONT_RENDER_SRC_DIR}/font_effect.cpp"
  "${FONT_GLYPH_VERTEX_SOURCE}"
  "${FONT_LAYOUT_VERTEX_SOURCE}")
set(FONT_RICHTEXT_SOURCES
  "${FONT_SRC_DIR}/markup.cpp"
  "${FONT_SRC_DIR}/text_layout_markup.cpp")

defold_add_library(font STATIC ${FONT_LIBRARY_SOURCES})
target_include_directories(font PUBLIC "${FONT_SRC_DIR}" "${FONT_RENDER_SRC_DIR}" "${FONT_ROOT}")
target_compile_definitions(font PRIVATE "DLIB_LOG_DOMAIN=\"FONT\"")
if(TARGET ddf)
  target_include_directories(font PUBLIC "${CMAKE_CURRENT_BINARY_DIR}")
  add_dependencies(font font_glyphbank_ddf_sources font_glyphbank_ddf_py font_glyphbank_ddf_bproto)
endif()
defold_target_link_libraries(font "${TARGET_PLATFORM}" SCOPE PUBLIC ${FONT_LIBRARY_DEPENDENCIES})

set(FONT_SKRIBIDI_SOURCES ${FONT_SOURCES})
list(APPEND FONT_SKRIBIDI_SOURCES
  "${FONT_HARFBUZZ_SRC_DIR}/font_harfbuzz.cpp")
set(FONT_SKRIBIDI_LIBRARY_SOURCES ${FONT_SKRIBIDI_SOURCES})
set(FONT_SKRIBIDI_LIBRARY_DEPENDENCIES ${FONT_SKRIBIDI_DEPENDENCIES})
if(TARGET ddf)
  list(APPEND FONT_SKRIBIDI_LIBRARY_SOURCES "${FONT_GLYPHBANK_PROTO_CC}")
  list(APPEND FONT_SKRIBIDI_LIBRARY_DEPENDENCIES ddf)
endif()
defold_add_library(font_skribidi STATIC ${FONT_SKRIBIDI_LIBRARY_SOURCES})
target_include_directories(font_skribidi PUBLIC "${FONT_SRC_DIR}" "${FONT_RENDER_SRC_DIR}" "${FONT_ROOT}")
target_compile_definitions(font_skribidi PRIVATE
  "DLIB_LOG_DOMAIN=\"FONT\""
  FONT_USE_HARFBUZZ
  FONT_USE_SKRIBIDI)
if(TARGET ddf)
  target_include_directories(font_skribidi PUBLIC "${CMAKE_CURRENT_BINARY_DIR}")
  add_dependencies(font_skribidi font_glyphbank_ddf_sources font_glyphbank_ddf_py font_glyphbank_ddf_bproto)
endif()
defold_target_link_libraries(font_skribidi "${TARGET_PLATFORM}" SCOPE PUBLIC ${FONT_SKRIBIDI_LIBRARY_DEPENDENCIES})
set_target_properties(font_skribidi PROPERTIES DEFOLD_SDK_HEADERS_TARGET font_sdk_headers)

# The SDK loaders belong to the selected generator so the layout libraries
# can also be used independently for compiled glyph banks.
set(FONT_LOAD_SOURCES
  "${FONT_SRC_DIR}/fontgen_load.cpp"
  "${FONT_SRC_DIR}/fontgen_ttf.cpp")
defold_add_library(font_gen STATIC
  ${FONT_LOAD_SOURCES}
  "${FONT_SRC_DIR}/fontgen.cpp"
  "${FONT_SRC_DIR}/fontgen_res_ttf.cpp")
target_include_directories(font_gen PUBLIC "${FONT_SRC_DIR}" "${FONT_RENDER_SRC_DIR}" "${FONT_ROOT}/../gamesys/src")
target_compile_definitions(font_gen PRIVATE "DLIB_LOG_DOMAIN=\"FONT\"")
defold_target_link_libraries(font_gen "${TARGET_PLATFORM}" SCOPE PUBLIC dlib extension font resource)
set_target_properties(font_gen PROPERTIES DEFOLD_SDK_HEADERS_TARGET font_sdk_headers)

defold_add_library(font_gen_null STATIC
  "${FONT_SRC_DIR}/fontgen_load.cpp"
  "${FONT_SRC_DIR}/fontgen_null.cpp")
target_include_directories(font_gen_null PUBLIC "${FONT_SRC_DIR}" "${FONT_ROOT}/../gamesys/src")
target_compile_definitions(font_gen_null PRIVATE "DLIB_LOG_DOMAIN=\"FONT\"")
defold_target_link_libraries(font_gen_null "${TARGET_PLATFORM}" SCOPE PUBLIC dlib extension)
set_target_properties(font_gen_null PROPERTIES DEFOLD_SDK_HEADERS_TARGET font_sdk_headers)

defold_add_library(font_richtext STATIC ${FONT_RICHTEXT_SOURCES})
target_include_directories(font_richtext PUBLIC "${FONT_SRC_DIR}" "${FONT_ROOT}")
target_compile_definitions(font_richtext PRIVATE "DLIB_LOG_DOMAIN=\"FONT\"")
defold_target_link_libraries(font_richtext "${TARGET_PLATFORM}" SCOPE PUBLIC ${FONT_DEPENDENCIES})
set_target_properties(font_richtext PROPERTIES DEFOLD_SDK_HEADERS_TARGET font_sdk_headers)

defold_add_library(font_richtext_null STATIC "${FONT_SRC_DIR}/markup_null.cpp")
target_include_directories(font_richtext_null PUBLIC "${FONT_SRC_DIR}" "${FONT_ROOT}")
target_compile_definitions(font_richtext_null PRIVATE "DLIB_LOG_DOMAIN=\"FONT\"")
defold_target_link_libraries(font_richtext_null "${TARGET_PLATFORM}" SCOPE PUBLIC ${FONT_DEPENDENCIES})
set_target_properties(font_richtext_null PROPERTIES DEFOLD_SDK_HEADERS_TARGET font_sdk_headers)

if(NOT DEFOLD_ENGINE_LIB_SET STREQUAL "host")
  defold_add_library(font_render STATIC ${FONT_RENDER_SOURCES})
  target_include_directories(font_render PUBLIC "${FONT_SRC_DIR}" "${FONT_RENDER_SRC_DIR}" "${FONT_ROOT}")
  target_compile_definitions(font_render PRIVATE "DLIB_LOG_DOMAIN=\"FONT\"")
  if(TARGET graphics_proto_header)
    add_dependencies(font_render graphics_proto_header)
  endif()
  defold_target_link_libraries(font_render "${TARGET_PLATFORM}" SCOPE PUBLIC ${FONT_RENDER_DEPENDENCIES})
endif()

set(FONT_RENDERER_IS_DESKTOP OFF)
if(TARGET_PLATFORM MATCHES "^(x86_64|arm64)-(macos|linux)$|^x86_64-win32$")
  set(FONT_RENDERER_IS_DESKTOP ON)
endif()

if(FONT_RENDERER_IS_DESKTOP)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)

  defold_add_library(font_skribidi_noasan STATIC ${FONT_SKRIBIDI_SOURCES})
  target_include_directories(font_skribidi_noasan PUBLIC "${FONT_SRC_DIR}" "${FONT_RENDER_SRC_DIR}" "${FONT_ROOT}")
  target_compile_definitions(font_skribidi_noasan PRIVATE
    "DLIB_LOG_DOMAIN=\"FONT\""
    FONT_USE_HARFBUZZ
    FONT_USE_SKRIBIDI)
  defold_target_link_libraries(font_skribidi_noasan "${TARGET_PLATFORM}" SCOPE PUBLIC
    dlib_noasan
    harfbuzz
    sheenbidi
    unibreak
    skribidi)
  set_target_properties(font_skribidi_noasan PROPERTIES DEFOLD_SDK_HEADERS_TARGET font_sdk_headers)

  add_library(fontc_shared SHARED
    "${FONTC_SRC_DIR}/fontc.cpp"
    ${FONT_LOAD_SOURCES}
    "${FONT_GLYPH_VERTEX_SOURCE}"
    "${FONT_LAYOUT_VERTEX_SOURCE}"
    ${FONT_RICHTEXT_SOURCES})
  defold_target_skip_sanitizer(fontc_shared)
  target_include_directories(fontc_shared PRIVATE "${FONT_SRC_DIR}" "${FONT_RENDER_SRC_DIR}" "${FONTC_SRC_DIR}")
  target_compile_definitions(fontc_shared PRIVATE
    FONT_USE_HARFBUZZ
    FONT_USE_SKRIBIDI)
  defold_target_link_libraries(fontc_shared "${TARGET_PLATFORM}" font_skribidi_noasan image_noasan profile_null_noasan)
  defold_codesign_target(fontc_shared "../engine/darwin/entitlements-macos-debug.plist")

  set(FONT_RENDERER_JAR "${CMAKE_CURRENT_BINARY_DIR}/fontrenderer.jar")
  set(FONT_RENDERER_CLASSES_DIR "${CMAKE_CURRENT_BINARY_DIR}/font-renderer-classes")
  set(FONT_RENDERER_JAVA_ROOT "${FONT_SRC_DIR}/java")
  set(FONT_RENDERER_GENERATED_JAVA_ROOT "${FONT_RENDERER_JAVA_ROOT}")
  set(FONT_RENDERER_GENERATED_JAVA_PACKAGE "${FONT_RENDERER_GENERATED_JAVA_ROOT}/com/dynamo/bob/font/generated")
  set(FONT_RENDERER_BINDINGS_MANIFEST "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/bindings.json")
  set(FONT_RENDERER_BINDING_GENERATOR "${FONT_ROOT}/scripts/generate_font_renderer_bindings.py")
  set(DEFOLD_JEXTRACT_EXECUTABLE "jextract" CACHE FILEPATH "Java 25 jextract executable")
  set(FONT_RENDERER_GENERATED_JAVA
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontRendererFFM.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontRendererSymbols.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontcArc.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontcGlyph.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontcGlyphBankGlyph.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontcGlyphMetrics.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontcImage.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontcLayout.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontcMarkupAttribute.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontcMarkupData.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontcMarkupError.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontcMarkupNode.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontcMarkupSpan.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontcMarkupString.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontcStyle.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontcStyleData.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontcStyleEffect.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontcParams.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontcProperties.java"
    "${FONT_RENDERER_GENERATED_JAVA_PACKAGE}/FontcTexture.java")
  set(FONT_RENDERER_JAVA
    "${FONT_RENDERER_JAVA_ROOT}/com/dynamo/bob/font/BMFont.java"
    "${FONT_RENDERER_JAVA_ROOT}/com/dynamo/bob/font/FontRenderer.java"
    ${FONT_RENDERER_GENERATED_JAVA})
  add_custom_target(generate_font_renderer_ffm
    COMMAND "${Python3_EXECUTABLE}" "${FONT_RENDERER_BINDING_GENERATOR}"
            --jextract "${DEFOLD_JEXTRACT_EXECUTABLE}"
            --header "${FONTC_SRC_DIR}/fontc.h"
            --include-dir "${FONT_ROOT}/../dlib/src"
            --output "${FONT_RENDERER_GENERATED_JAVA_ROOT}"
    DEPENDS "${FONTC_SRC_DIR}/fontc.h" "${FONT_RENDERER_BINDING_GENERATOR}"
    COMMENT "Generating Java 25 FFM bindings for fontc.h")
  # Generated bindings are committed. Normal builds only verify their manifest
  # hashes so jextract is needed solely when regenerating them explicitly.
  set(FONT_RENDERER_BINDINGS_STAMP "${CMAKE_CURRENT_BINARY_DIR}/font-renderer-bindings.stamp")
  add_custom_command(
    OUTPUT "${FONT_RENDERER_BINDINGS_STAMP}"
    COMMAND "${Python3_EXECUTABLE}" "${FONT_RENDERER_BINDING_GENERATOR}"
            --check
            --header "${FONTC_SRC_DIR}/fontc.h"
            --include-dir "${FONT_ROOT}/../dlib/src"
            --output "${FONT_RENDERER_GENERATED_JAVA_ROOT}"
    COMMAND "${CMAKE_COMMAND}" -E touch "${FONT_RENDERER_BINDINGS_STAMP}"
    DEPENDS "${FONTC_SRC_DIR}/fontc.h" "${FONT_RENDERER_BINDING_GENERATOR}"
            "${FONT_RENDERER_BINDINGS_MANIFEST}" ${FONT_RENDERER_GENERATED_JAVA}
    COMMENT "Verifying Java 25 FFM bindings for fontc.h")
  add_custom_target(verify_font_renderer_ffm DEPENDS "${FONT_RENDERER_BINDINGS_STAMP}")
  add_custom_command(
    OUTPUT "${FONT_RENDERER_JAR}"
    COMMAND "${CMAKE_COMMAND}" -E remove_directory "${FONT_RENDERER_CLASSES_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${FONT_RENDERER_CLASSES_DIR}"
    COMMAND "${DEFOLD_JAVAC_EXECUTABLE}" -g --release 25 -Xlint:-options
            -d "${FONT_RENDERER_CLASSES_DIR}" ${FONT_RENDERER_JAVA}
    COMMAND "${Java_JAR_EXECUTABLE}" cf "${FONT_RENDERER_JAR}" -C "${FONT_RENDERER_CLASSES_DIR}" .
    DEPENDS "${FONT_RENDERER_JAVA}"
    COMMENT "Packaging fontrenderer.jar")
  add_custom_target(font_renderer_jar ALL DEPENDS "${FONT_RENDERER_JAR}")
  add_dependencies(font_renderer_jar verify_font_renderer_ffm)

  defold_install_targets(TARGETS fontc_shared
          LIBRARY DESTINATION lib/${TARGET_PLATFORM}
          RUNTIME DESTINATION lib/${TARGET_PLATFORM})
  install(FILES "${FONT_RENDERER_JAR}" DESTINATION share/java)
endif()

defold_install_targets(TARGETS font font_skribidi font_gen font_gen_null font_richtext font_richtext_null
        ARCHIVE DESTINATION lib/${TARGET_PLATFORM}
        LIBRARY DESTINATION lib/${TARGET_PLATFORM}
        RUNTIME DESTINATION bin/${TARGET_PLATFORM})
if(TARGET font_render)
  defold_install_targets(TARGETS font_render
          ARCHIVE DESTINATION lib/${TARGET_PLATFORM}
          LIBRARY DESTINATION lib/${TARGET_PLATFORM}
          RUNTIME DESTINATION bin/${TARGET_PLATFORM})
endif()

defold_add_sdk_headers_target(font_public_sdk_headers
  DESTINATION include/font
  SOURCE_ROOT "${FONT_SRC_DIR}"
  FILES ${FONT_PUBLIC_HEADERS}
  DEPENDS font)
defold_add_sdk_headers_target(font_internal_sdk_headers
  DESTINATION include/font/internal
  SOURCE_ROOT "${FONT_RENDER_SRC_DIR}"
  FILES ${FONT_INTERNAL_HEADERS}
  DEPENDS font)
defold_add_sdk_headers_target(font_dmsdk_sdk_headers
  DESTINATION sdk/include/dmsdk
  SOURCE_ROOT "${FONT_SRC_DIR}/dmsdk"
  FILES ${FONT_DMSDK_HEADERS}
  DEPENDS font)
set(FONT_SDK_HEADER_TARGETS
  font_public_sdk_headers
  font_internal_sdk_headers
  font_dmsdk_sdk_headers
  dlib_sdk_headers)
if(TARGET ddf)
  defold_add_sdk_headers_target(font_generated_sdk_headers
    DESTINATION include/font
    SOURCE_ROOT "${FONT_GLYPHBANK_GEN_DIR}"
    FILES "${FONT_GLYPHBANK_PROTO_H}"
    DEPENDS font_glyphbank_ddf_header)
  list(APPEND FONT_SDK_HEADER_TARGETS
    font_generated_sdk_headers
    ddf_sdk_headers)
endif()
if(TARGET font_render)
  defold_add_sdk_headers_target(font_render_sdk_headers
    DESTINATION include/font
    SOURCE_ROOT "${FONT_RENDER_SRC_DIR}"
    FILES ${FONT_RENDER_PUBLIC_HEADERS}
    DEPENDS font_render)
  defold_add_sdk_headers_target(font_render_vertex_sdk_headers
    DESTINATION include/font/render
    SOURCE_ROOT "${FONT_RENDER_SRC_DIR}"
    FILES ${FONT_RENDER_VERTEX_HEADERS}
    DEPENDS font_render)
  list(APPEND FONT_SDK_HEADER_TARGETS
    font_render_sdk_headers
    font_render_vertex_sdk_headers
    graphics_sdk_headers)
endif()
add_custom_target(font_sdk_headers
  DEPENDS ${FONT_SDK_HEADER_TARGETS})

install(FILES
  "${FONT_SRC_DIR}/font.h"
  "${FONT_SRC_DIR}/fontgen.h"
  "${FONT_SRC_DIR}/font_glyphbank.h"
  "${FONT_SRC_DIR}/fontcollection.h"
  "${FONT_SRC_DIR}/markup.h"
  "${FONT_SRC_DIR}/font_effect.h"
  "${FONT_SRC_DIR}/text_layout.h"
  "${FONT_SRC_DIR}/text_curve.hpp"
  DESTINATION include/font)
install(FILES ${FONT_RENDER_PUBLIC_HEADERS} DESTINATION include/font)
install(FILES ${FONT_INTERNAL_HEADERS} DESTINATION include/font/internal)
install(FILES ${FONT_RENDER_VERTEX_HEADERS} DESTINATION include/font/render)
install(DIRECTORY "${FONT_SRC_DIR}/dmsdk/" DESTINATION sdk/include/dmsdk FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp")
if(TARGET ddf)
  install(FILES "${FONT_GLYPHBANK_PROTO_H}" DESTINATION include/font)
  install(FILES "${FONT_GLYPHBANK_PROTO}" DESTINATION share/proto/font)
  install(FILES "${FONT_GLYPHBANK_BPROTO}" DESTINATION share/proto/font)
  install(FILES "${FONT_GLYPHBANK_PROTO_PY_INIT}" "${FONT_GLYPHBANK_PROTO_PY}" DESTINATION lib/python/font)
endif()

if(BUILD_TESTS)
  add_subdirectory(src/test)
endif()
