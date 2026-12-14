cmake_minimum_required(VERSION 4.0)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../../../scripts/cmake")
include(defold)

set(FONT_TEST_ROOT "${CMAKE_CURRENT_LIST_DIR}")
set(FONT_ROOT "${FONT_TEST_ROOT}/../..")
set(FONT_SRC_DIR "${FONT_ROOT}/src")
set(FONT_TEST_BUILD_DIR "${FONT_ROOT}/build/src/test")

# Compile the fixture through Bob so tests exercise its glyph metrics and
# monospaced padding, using the same relative paths on host and device runners.
set(_alignment_font "${FONT_TEST_ROOT}/data/font_render/alignment.font")
set(_alignment_fontc "${FONT_TEST_BUILD_DIR}/data/font_render/alignment.fontc")
set(_alignment_bank "${FONT_TEST_BUILD_DIR}/data/font_render/alignment.glyph_bankc")
add_custom_command(OUTPUT "${_alignment_fontc}" "${_alignment_bank}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${FONT_TEST_BUILD_DIR}/data/font_render"
  COMMAND "${Java_JAVA_EXECUTABLE}" --enable-native-access=ALL-UNNAMED
    -Djava.awt.headless=true -cp "${DEFOLD_BOB_LIGHT_JAR}"
    com.dynamo.bob.font.Fontc "${_alignment_font}" "${_alignment_fontc}"
    "${DEFOLD_HOME}/engine/engine/content"
  DEPENDS "${_alignment_font}" "${DEFOLD_BOB_LIGHT_JAR}"
    "${DEFOLD_HOME}/engine/engine/content/builtins/fonts/vera_mo_bd.ttf"
  COMMENT "Compiling font test data"
  VERBATIM)
add_custom_target(font_test_data DEPENDS "${_alignment_bank}")

# Font tests and image generation share fixtures and report outputs, but no devices or ports.
defold_test_run_settings(_font_test_runner _font_test_run_options font)

function(font_configure_test target font_target)
  if(target MATCHES "^test_font_bitmap_gen|^test_font_effects$")
    defold_target_link_libraries(${target} "${TARGET_PLATFORM}" graphics_test)
  endif()
  set(_font_test_data)
  if(target MATCHES "^test_font(_skribidi)?$|^test_font_bitmap_gen")
    add_dependencies(${target} font_test_data)
    set(_font_test_data "build/src/test" "build/src/test")
  endif()
  target_include_directories(${target} PRIVATE
    "${FONT_TEST_ROOT}"
    "${FONT_SRC_DIR}"
    "${DEFOLD_HOME}/engine/dlib/src"
    "${FONT_ROOT}")
  set(_rich_library font_richtext)
  if(target MATCHES "_plain$")
    set(_rich_library font_richtext_null)
  endif()
  defold_target_link_libraries(${target} "${TARGET_PLATFORM}"
    testmain
    dlib
    profile_null
    ${font_target}
    ${_rich_library}
    font_render)
  defold_target_link_socket(${target} "${TARGET_PLATFORM}" PRIVATE)
  set(run ON)
  set(_font_test_build_options)
  if(target MATCHES "^test_font_bitmap_gen")
    # The CLI check and screenshot matrix select the generators they need.
    set(run OFF)
    set(_font_test_build_options EXCLUDE_FROM_BUILD_TESTS)
  elseif(target STREQUAL "test_font_effects" AND WITH_MSAN)
    # The system OpenGL/X11 libraries do not propagate MSan shadow memory.
    set(run OFF)
  elseif(target STREQUAL "test_font_effects" AND DEFINED ENV{GITHUB_ACTIONS} AND NOT TARGET_PLATFORM MATCHES "linux$")
    # Like the font image tests, GPU tests require OpenGL, available only on Linux CI runners.
    set(run OFF)
  endif()
  defold_register_test_target(${target} ${run} "${FONT_ROOT}"
    ${_font_test_build_options}
    RUN_GROUP font
    STAGE_FILES
      "src/test/data" "src/test/data"
      ${_font_test_data})
endfunction()

defold_add_executable(test_font
  "${FONT_TEST_ROOT}/test_font.cpp"
  "${FONT_TEST_ROOT}/test_text_arc.c"
  "${FONT_TEST_ROOT}/test_font_glyphbank.cpp"
  "${FONT_SRC_DIR}/render/glyph_vertex.cpp"
  "${FONT_SRC_DIR}/render/layout_vertex.cpp")
font_configure_test(test_font font)

defold_add_executable(test_font_skribidi
  "${FONT_TEST_ROOT}/test_font.cpp"
  "${FONT_TEST_ROOT}/test_text_arc.c"
  "${FONT_TEST_ROOT}/test_font_glyphbank.cpp"
  "${FONT_SRC_DIR}/render/glyph_vertex.cpp"
  "${FONT_SRC_DIR}/render/layout_vertex.cpp")
target_compile_definitions(test_font_skribidi PRIVATE FONT_USE_HARFBUZZ FONT_USE_SKRIBIDI)
font_configure_test(test_font_skribidi font_skribidi)

# All image configurations compile the same tests. No engine or project target.
if(FONT_RENDERER_IS_DESKTOP AND NOT CMAKE_CROSSCOMPILING)
  _defold_find_python(_font_report_python)
  set(_font_image_generators
    test_font_bitmap_gen
    test_font_bitmap_gen_skribidi
    test_font_bitmap_gen_plain
    test_font_bitmap_gen_skribidi_plain)
  foreach(target IN LISTS _font_image_generators)
    defold_add_executable(${target} "${FONT_TEST_ROOT}/test_font_bitmap_gen.cpp"
      "${FONT_SRC_DIR}/render/glyph_vertex.cpp" "${FONT_SRC_DIR}/render/layout_vertex.cpp")
    if(MSVC)
      # Generated cases contain Arabic UTF-8 literals in both source and runtime text.
      target_compile_options(${target} PRIVATE /utf-8)
    endif()
    if(target MATCHES "_plain$")
      target_compile_definitions(${target} PRIVATE FONT_IMAGE_RICH_NULL)
    endif()
    if(target MATCHES "_skribidi")
      target_compile_definitions(${target} PRIVATE FONT_USE_HARFBUZZ FONT_USE_SKRIBIDI)
      font_configure_test(${target} font_skribidi)
    else()
      font_configure_test(${target} font)
    endif()
  endforeach()
  set(_font_python_command "${CMAKE_COMMAND}" -E env
    "FONT_BITMAP_GENERATOR=$<TARGET_FILE:test_font_bitmap_gen>"
    "${_font_report_python}" "${FONT_TEST_ROOT}/test_font_images.py")
  add_custom_target(run_test_font_images_python
    COMMAND ${_font_test_runner} ${_font_python_command}
    DEPENDS test_font_bitmap_gen
    WORKING_DIRECTORY "${FONT_ROOT}"
    ${_font_test_run_options} COMMENT "Testing font image reporting and generator options")
  defold_register_sequential_test_command(font_images_python COMMAND ${_font_python_command}
    DEPENDS test_font_bitmap_gen)
  set(_font_image_command "${CMAKE_COMMAND}" "-DFONT_ROOT=${FONT_ROOT}" "-DPYTHON=${_font_report_python}"
    "-DLEGACY_RICH=$<TARGET_FILE:test_font_bitmap_gen>" "-DFULL_RICH=$<TARGET_FILE:test_font_bitmap_gen_skribidi>"
    "-DLEGACY_PLAIN=$<TARGET_FILE:test_font_bitmap_gen_plain>" "-DFULL_PLAIN=$<TARGET_FILE:test_font_bitmap_gen_skribidi_plain>"
    -P "${FONT_TEST_ROOT}/run_font_images.cmake")
  add_custom_target(generate_font_test_images COMMAND ${_font_test_runner} ${_font_image_command}
    DEPENDS run_test_font_images_python ${_font_image_generators}
    ${_font_test_run_options} COMMENT "Rendering the font-library image matrix")
  # The main CI workflow delegates the image matrix to ARM64. Keep the
  # generator/reporting unit tests and all other native font tests on x86.
  set(_font_run_image_tests ON)
  if(WITH_MSAN OR "$ENV{DEFOLD_SKIP_FONT_IMAGE_TESTS}" STREQUAL "1")
    set(_font_run_image_tests OFF)
  endif()
  # Keep the manual target available on every desktop. GitHub CI runs the
  # automatic screenshot comparisons only on native Linux engine builds.
  if(NOT DEFINED ENV{GITHUB_ACTIONS} OR TARGET_PLATFORM MATCHES "linux$")
    if(_font_run_image_tests)
      add_dependencies(build_tests ${_font_image_generators})
    else()
      add_dependencies(build_tests test_font_bitmap_gen)
    endif()
    if(NOT CMAKE_GENERATOR STREQUAL "Xcode")
      if(NOT TARGET run_tests)
        add_custom_target(run_tests)
      endif()
      # Start the long image matrix early, keeping its generator/report checks first.
      # Both commands retain the font lock so their shared fixtures stay serialized.
      defold_add_to_run_tests(run_test_font_images_python RUN_GROUP font RUN_PRIORITY 1
        COMMAND ${_font_python_command}
        WORKING_DIRECTORY "${FONT_ROOT}"
        DEPENDS test_font_bitmap_gen)
      if(_font_run_image_tests)
        defold_add_to_run_tests(generate_font_test_images RUN_GROUP font RUN_PRIORITY 1
          COMMAND ${_font_image_command}
          DEPENDS ${_font_image_generators})
      endif()
    endif()
    if(_font_run_image_tests)
      defold_register_sequential_test_command(font_images COMMAND ${_font_image_command}
        DEPENDS ${_font_image_generators})
    endif()
  endif()
  if(WITH_MSAN)
    message(STATUS "MSan GPU font tests require instrumented OpenGL/X11 libraries; manual image targets remain available")
  elseif(NOT _font_run_image_tests)
    message(STATUS "Automatic font image matrix disabled by DEFOLD_SKIP_FONT_IMAGE_TESTS; manual image target remains available")
  endif()
endif()

defold_add_executable(test_markup "${FONT_TEST_ROOT}/test_markup.cpp")
font_configure_test(test_markup font)

defold_add_executable(test_markup_null "${FONT_TEST_ROOT}/test_markup_null.cpp")
target_include_directories(test_markup_null PRIVATE
  "${FONT_TEST_ROOT}"
  "${FONT_SRC_DIR}"
  "${FONT_ROOT}")
defold_target_link_libraries(test_markup_null "${TARGET_PLATFORM}"
  testmain
  dlib
  profile_null
  font
  font_richtext_null)
defold_target_link_socket(test_markup_null "${TARGET_PLATFORM}" PRIVATE)
defold_register_test_target(test_markup_null ON "${FONT_ROOT}"
  RUN_GROUP font
  STAGE_FILES
    "src/test/data" "src/test/data")

if(FONT_RENDERER_IS_DESKTOP)
  defold_add_executable(test_fontc_markup_api "${FONT_TEST_ROOT}/test_fontc_markup_api.cpp")
  target_include_directories(test_fontc_markup_api PRIVATE "${FONTC_SRC_DIR}")
  defold_target_link_libraries(test_fontc_markup_api "${TARGET_PLATFORM}"
    testmain
    dlib
    profile_null)
  if(WITH_MSAN)
    # Exercise the API with instrumented code; the JVM's shared library must
    # keep its ordinary runtime and cannot supply MSan shadow memory.
    get_target_property(_fontc_sources fontc_shared SOURCES)
    target_sources(test_fontc_markup_api PRIVATE ${_fontc_sources})
    target_include_directories(test_fontc_markup_api PRIVATE "${FONT_SRC_DIR}" "${FONT_RENDER_SRC_DIR}")
    target_compile_definitions(test_fontc_markup_api PRIVATE FONT_USE_HARFBUZZ FONT_USE_SKRIBIDI)
    defold_target_link_libraries(test_fontc_markup_api "${TARGET_PLATFORM}" font_skribidi image)
  else()
    target_link_libraries(test_fontc_markup_api PRIVATE fontc_shared)
    set_target_properties(test_fontc_markup_api PROPERTIES
      BUILD_WITH_INSTALL_RPATH ON
      INSTALL_RPATH "$<TARGET_FILE_DIR:fontc_shared>")
  endif()
  defold_target_link_socket(test_fontc_markup_api "${TARGET_PLATFORM}" PRIVATE)
  defold_register_test_target(test_fontc_markup_api ON "${CMAKE_CURRENT_BINARY_DIR}/../.." RUN_GROUP font)
endif()

defold_add_executable(benchmark_text_layout EXCLUDE_FROM_ALL
  "${FONT_TEST_ROOT}/benchmark_text_layout.cpp"
  "${FONT_SRC_DIR}/render/glyph_vertex.cpp"
  "${FONT_SRC_DIR}/render/layout_vertex.cpp")
target_include_directories(benchmark_text_layout PRIVATE
  "${FONT_TEST_ROOT}"
  "${FONT_SRC_DIR}"
  "${FONT_ROOT}")
target_compile_definitions(benchmark_text_layout PRIVATE
  FONT_BENCHMARK_MARKUP
  FONT_BENCHMARK_TAGS
  FONT_BENCHMARK_BUILD_LABEL="markup"
  FONT_USE_HARFBUZZ
  FONT_USE_SKRIBIDI)
defold_target_link_libraries(benchmark_text_layout "${TARGET_PLATFORM}"
  dlib
  profile_null
  font_skribidi
  font_richtext)
defold_target_link_socket(benchmark_text_layout "${TARGET_PLATFORM}" PRIVATE)

defold_add_executable(benchmark_text_layout_null EXCLUDE_FROM_ALL
  "${FONT_TEST_ROOT}/benchmark_text_layout.cpp"
  "${FONT_SRC_DIR}/render/glyph_vertex.cpp"
  "${FONT_SRC_DIR}/render/layout_vertex.cpp")
target_include_directories(benchmark_text_layout_null PRIVATE
  "${FONT_TEST_ROOT}"
  "${FONT_SRC_DIR}"
  "${FONT_ROOT}")
target_compile_definitions(benchmark_text_layout_null PRIVATE
  FONT_BENCHMARK_MARKUP
  FONT_BENCHMARK_NULL
  FONT_BENCHMARK_BUILD_LABEL="null_richtext"
  FONT_USE_HARFBUZZ
  FONT_USE_SKRIBIDI)
defold_target_link_libraries(benchmark_text_layout_null "${TARGET_PLATFORM}"
  dlib
  profile_null
  font_skribidi
  font_richtext_null)
defold_target_link_socket(benchmark_text_layout_null "${TARGET_PLATFORM}" PRIVATE)

defold_add_executable(test_font_truetype
  "${FONT_TEST_ROOT}/test_font_truetype.cpp")
font_configure_test(test_font_truetype font_skribidi)

defold_add_executable(test_font_colr "${FONT_TEST_ROOT}/test_font_colr.cpp")
font_configure_test(test_font_colr font)

if(FONT_RENDERER_IS_DESKTOP AND TARGET_PLATFORM STREQUAL HOST_PLATFORM)
  set(FONT_RENDERER_TEST_JAVA "${FONT_SRC_DIR}/java/test/com/dynamo/bob/font/FontRendererTest.java")
  set(FONT_RENDERER_TEST_CLASSES_DIR "${CMAKE_CURRENT_BINARY_DIR}/font-renderer-test-classes")
  set(FONT_RENDERER_TEST_JAR "${CMAKE_CURRENT_BINARY_DIR}/font-renderer-tests.jar")
  set(FONT_RENDERER_TEST_JUNIT "${DEFOLD_SDK_ROOT}/ext/share/java/junit-4.6.jar")
  if(TARGET_PLATFORM MATCHES "win32$")
    set(FONT_RENDERER_TEST_CLASSPATH_SEPARATOR "\\;")
  else()
    set(FONT_RENDERER_TEST_CLASSPATH_SEPARATOR ":")
  endif()
  set(FONT_RENDERER_TEST_CLASSPATH
    "${FONT_RENDERER_TEST_JAR}${FONT_RENDERER_TEST_CLASSPATH_SEPARATOR}${FONT_RENDERER_JAR}${FONT_RENDERER_TEST_CLASSPATH_SEPARATOR}${FONT_RENDERER_TEST_JUNIT}")
  add_custom_command(
    OUTPUT "${FONT_RENDERER_TEST_JAR}"
    COMMAND "${CMAKE_COMMAND}" -E remove_directory "${FONT_RENDERER_TEST_CLASSES_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${FONT_RENDERER_TEST_CLASSES_DIR}"
    COMMAND "${DEFOLD_JAVAC_EXECUTABLE}" -g --release 25 -Xlint:-options
            -classpath "${FONT_RENDERER_JAR}${FONT_RENDERER_TEST_CLASSPATH_SEPARATOR}${FONT_RENDERER_TEST_JUNIT}"
            -d "${FONT_RENDERER_TEST_CLASSES_DIR}" "${FONT_RENDERER_TEST_JAVA}"
    COMMAND "${Java_JAR_EXECUTABLE}" cfe "${FONT_RENDERER_TEST_JAR}"
            com.dynamo.bob.font.FontRendererTest
            -C "${FONT_RENDERER_TEST_CLASSES_DIR}" .
            -C "${FONT_TEST_ROOT}/data" NotoSans-Regular.ttf
            -C "${FONT_TEST_ROOT}/data" NotoSansArabic-Regular.ttf
            -C "${FONT_TEST_ROOT}/data" SourceCodePro-Regular.otf
            -C "${FONT_TEST_ROOT}/data" vector_atlas_stress.ttf
    DEPENDS font_renderer_jar
            "${FONT_RENDERER_TEST_JAVA}"
            "${FONT_TEST_ROOT}/data/NotoSans-Regular.ttf"
            "${FONT_TEST_ROOT}/data/NotoSansArabic-Regular.ttf"
            "${FONT_TEST_ROOT}/data/SourceCodePro-Regular.otf"
            "${FONT_TEST_ROOT}/data/vector_atlas_stress.ttf"
    COMMENT "Packaging font-renderer-tests.jar")
  add_custom_target(test_font_renderer_java_jar DEPENDS "${FONT_RENDERER_TEST_JAR}")
  add_dependencies(test_font_renderer_java_jar fontc_shared font_renderer_jar)
  add_dependencies(build_tests test_font_renderer_java_jar)
  set(_font_java_command "${Java_JAVA_EXECUTABLE}"
    --enable-native-access=ALL-UNNAMED
    "-Djava.library.path=$<TARGET_FILE_DIR:fontc_shared>"
    -classpath "${FONT_RENDERER_TEST_CLASSPATH}"
    com.dynamo.bob.font.FontRendererTest)
  add_custom_target(run_test_font_renderer_java
    COMMAND ${_font_test_runner} ${_font_java_command}
    DEPENDS test_font_renderer_java_jar fontc_shared
    WORKING_DIRECTORY "${FONT_ROOT}"
    ${_font_test_run_options}
    COMMENT "Running font-renderer Java tests")
  defold_add_to_run_tests(run_test_font_renderer_java RUN_GROUP font
    COMMAND ${_font_java_command}
    WORKING_DIRECTORY "${FONT_ROOT}"
    DEPENDS test_font_renderer_java_jar fontc_shared)
endif()

if(TARGET_PLATFORM MATCHES "^(arm64-macos|x86_64-macos|x86_64-linux|x86_64-win32)$")
  set(FONTVIEWER_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/fontviewer_generated")
  set(FONTVIEWER_ENGLISH_FONT_HEADER "${FONTVIEWER_GENERATED_DIR}/NotoSans-Regular.ttf.embed.h")
  set(FONTVIEWER_ENGLISH_FONT_CPP "${FONTVIEWER_GENERATED_DIR}/NotoSans-Regular.ttf.embed.cpp")
  set(FONTVIEWER_ARABIC_FONT_HEADER "${FONTVIEWER_GENERATED_DIR}/NotoSansArabic-Regular.ttf.embed.h")
  set(FONTVIEWER_ARABIC_FONT_CPP "${FONTVIEWER_GENERATED_DIR}/NotoSansArabic-Regular.ttf.embed.cpp")
  set(FONTVIEWER_VERTEX_SHADER_HEADER "${FONTVIEWER_GENERATED_DIR}/font-df.vp.embed.h")
  set(FONTVIEWER_VERTEX_SHADER_CPP "${FONTVIEWER_GENERATED_DIR}/font-df.vp.embed.cpp")
  set(FONTVIEWER_FRAGMENT_SHADER_HEADER "${FONTVIEWER_GENERATED_DIR}/font-df.fp.embed.h")
  set(FONTVIEWER_FRAGMENT_SHADER_CPP "${FONTVIEWER_GENERATED_DIR}/font-df.fp.embed.cpp")
  defold_embed_to_header(
    INPUT "${FONT_TEST_ROOT}/data/NotoSans-Regular.ttf"
    OUTPUT_HEADER "${FONTVIEWER_ENGLISH_FONT_HEADER}"
    OUTPUT_CPP "${FONTVIEWER_ENGLISH_FONT_CPP}"
    SYMBOL FONTVIEWER_NOTO_SANS WORD_ARRAY)
  defold_embed_to_header(
    INPUT "${FONT_TEST_ROOT}/data/NotoSansArabic-Regular.ttf"
    OUTPUT_HEADER "${FONTVIEWER_ARABIC_FONT_HEADER}"
    OUTPUT_CPP "${FONTVIEWER_ARABIC_FONT_CPP}"
    SYMBOL FONTVIEWER_NOTO_SANS_ARABIC WORD_ARRAY)
  # Standalone viewers bypass Bob's shader include preprocessor.
  set(_font_effect_shader "${FONT_ROOT}/content/builtins/fonts/font-effect.glsl")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_font_effect_shader}")
  file(READ "${_font_effect_shader}" _font_effect_source)
  foreach(_font_shader_base IN ITEMS
      "${FONT_TEST_ROOT}/fontviewer/fontviewer_vector_font"
      "${FONT_ROOT}/content/builtins/fonts/font-df"
      "${DEFOLD_HOME}/engine/engine/content/builtins/fonts/font")
    get_filename_component(_font_shader_name "${_font_shader_base}" NAME)
    foreach(stage IN ITEMS vp fp)
      set(_font_shader "${_font_shader_base}.${stage}")
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_font_shader}")
      file(READ "${_font_shader}" _font_source)
      string(REPLACE "#include \"/builtins/fonts/font-effect.glsl\"" "${_font_effect_source}" _font_source "${_font_source}")
      file(GENERATE OUTPUT "${FONTVIEWER_GENERATED_DIR}/${_font_shader_name}.${stage}" CONTENT "${_font_source}")
    endforeach()
  endforeach()
  defold_embed_to_header(
    INPUT "${FONTVIEWER_GENERATED_DIR}/font-df.vp"
    OUTPUT_HEADER "${FONTVIEWER_VERTEX_SHADER_HEADER}"
    OUTPUT_CPP "${FONTVIEWER_VERTEX_SHADER_CPP}"
    SYMBOL FONTVIEWER_FONT_DF_VP)
  defold_embed_to_header(
    INPUT "${FONTVIEWER_GENERATED_DIR}/font-df.fp"
    OUTPUT_HEADER "${FONTVIEWER_FRAGMENT_SHADER_HEADER}"
    OUTPUT_CPP "${FONTVIEWER_FRAGMENT_SHADER_CPP}"
    SYMBOL FONTVIEWER_FONT_DF_FP)
  set(_fontviewer_render_sources)
  foreach(_entry IN ITEMS
      "${FONT_TEST_ROOT}/data/NotoEmoji-Regular.ttf|FONTVIEWER_NOTO_EMOJI"
      "${FONTVIEWER_GENERATED_DIR}/font.vp|FONTVIEWER_FONT_BITMAP_VP"
      "${FONTVIEWER_GENERATED_DIR}/font.fp|FONTVIEWER_FONT_BITMAP_FP"
      "${FONT_TEST_ROOT}/data/NotoColorEmoji-Regular.ttf|FONTVIEWER_NOTO_COLOR_EMOJI"
      "${FONTVIEWER_GENERATED_DIR}/fontviewer_vector_font.vp|FONTVIEWER_VECTOR_VP"
      "${FONTVIEWER_GENERATED_DIR}/fontviewer_vector_font.fp|FONTVIEWER_VECTOR_FP"
      "${FONT_ROOT}/content/builtins/fonts/font-vector-slug.glsl|FONTVIEWER_SLUG"
      "${FONT_ROOT}/content/builtins/fonts/font-vector-paint.glsl|FONTVIEWER_PAINT")
    string(REPLACE "|" ";" _parts "${_entry}")
    list(GET _parts 0 _input)
    list(GET _parts 1 _symbol)
    get_filename_component(_name "${_input}" NAME)
    set(_embed_options)
    if(_name MATCHES "\\.ttf$")
      # Keep the complete fonts in the standalone executable without compiling
      # millions of individual byte initializers.
      set(_embed_options WORD_ARRAY)
    endif()
    defold_embed_to_header(INPUT "${_input}"
      OUTPUT_HEADER "${FONTVIEWER_GENERATED_DIR}/${_name}.embed.h"
      OUTPUT_CPP "${FONTVIEWER_GENERATED_DIR}/${_name}.embed.cpp"
      SYMBOL ${_symbol} ${_embed_options})
    list(APPEND _fontviewer_render_sources "${FONTVIEWER_GENERATED_DIR}/${_name}.embed.cpp")
  endforeach()
  defold_create_exported_symbols_file(
    "${FONTVIEWER_GENERATED_DIR}/__exported_symbols_fontviewer.cpp"
    "GraphicsAdapterOpenGL")
  defold_add_executable(fontviewer EXCLUDE_FROM_ALL
    "${FONT_TEST_ROOT}/fontviewer/fontviewer.cpp"
    "${FONT_TEST_ROOT}/fontviewer/fontviewer_nuklear.cpp"
    "${FONT_TEST_ROOT}/fontviewer/fontviewer_input.cpp"
    "${FONTVIEWER_GENERATED_DIR}/__exported_symbols_fontviewer.cpp"
    "${FONTVIEWER_ENGLISH_FONT_CPP}"
    "${FONTVIEWER_ARABIC_FONT_CPP}"
    "${FONTVIEWER_VERTEX_SHADER_CPP}"
    "${FONTVIEWER_FRAGMENT_SHADER_CPP}"
    "${FONT_TEST_ROOT}/fontviewer/fontviewer_vector_font.cpp"
    ${_fontviewer_render_sources})
  set_target_properties(fontviewer PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
  target_include_directories(fontviewer PRIVATE
    "${FONT_SRC_DIR}"
    "${FONT_RENDER_SRC_DIR}"
    "${FONT_ROOT}"
    "${FONTVIEWER_GENERATED_DIR}")
  target_compile_definitions(fontviewer PRIVATE FONT_USE_HARFBUZZ FONT_USE_SKRIBIDI)
  defold_target_link_libraries(fontviewer "${TARGET_PLATFORM}"
    testmain
    ddf
    dlib
    profile_null
    font_skribidi
    font_richtext
    font_render
    graphics_test)
  set(WITH_OPENGL ON)
  defold_target_link_graphics(fontviewer "${TARGET_PLATFORM}" SCOPE PRIVATE)
  defold_target_link_platform(fontviewer "${TARGET_PLATFORM}" SCOPE PRIVATE)
  defold_target_link_socket(fontviewer "${TARGET_PLATFORM}" PRIVATE)
  if(TARGET_PLATFORM MATCHES "^(arm64-macos|x86_64-macos)$")
    target_sources(fontviewer PRIVATE "${FONT_TEST_ROOT}/fontviewer/fontviewer_cocoa.mm")
  else()
    target_sources(fontviewer PRIVATE "${FONT_TEST_ROOT}/fontviewer/fontviewer_glfw.cpp")
  endif()
  if(TARGET_PLATFORM MATCHES "x86_64-linux")
    find_package(Threads REQUIRED)
    target_link_libraries(fontviewer PRIVATE Threads::Threads dl)
  endif()
  if(NOT CMAKE_CROSSCOMPILING)
    set(_fontviewer_test_command "${CMAKE_COMMAND}" -E env "PYTHONPATH=${DEFOLD_SDK_ROOT}/ext/lib/python" "${_font_report_python}" "${FONT_TEST_ROOT}/test_fontviewer_color.py" "$<TARGET_FILE:fontviewer>")
    add_custom_target(run_test_fontviewer_color
      COMMAND ${_font_test_runner} ${_fontviewer_test_command}
      DEPENDS fontviewer
      WORKING_DIRECTORY "${FONT_ROOT}"
      ${_font_test_run_options})
    # Match the existing font graphics tests: local desktops and Linux CI
    # with its configured display. MSan also needs instrumented system X11
    # and OpenGL libraries; keep this GPU test available as a manual target.
    if(NOT WITH_MSAN AND (NOT DEFINED ENV{GITHUB_ACTIONS} OR TARGET_PLATFORM MATCHES "linux$"))
      add_dependencies(build_tests fontviewer)
      if(NOT CMAKE_GENERATOR STREQUAL "Xcode")
        defold_add_to_run_tests(run_test_fontviewer_color RUN_GROUP font
          COMMAND ${_fontviewer_test_command} WORKING_DIRECTORY "${FONT_ROOT}" DEPENDS fontviewer)
      endif()
      defold_register_sequential_test_command(fontviewer_color COMMAND ${_fontviewer_test_command}
        DEPENDS fontviewer)
    endif()
  endif()
endif()

defold_add_executable(test_font_gen "${FONT_TEST_ROOT}/test_font_gen.cpp")
target_include_directories(test_font_gen PRIVATE "${FONT_SRC_DIR}" "${FONT_ROOT}")
defold_target_link_libraries(test_font_gen "${TARGET_PLATFORM}"
  testmain
  dlib
  profile_null
  font_gen
  font)
defold_target_link_socket(test_font_gen "${TARGET_PLATFORM}" PRIVATE)
defold_register_test_target(test_font_gen ON "${FONT_ROOT}")

defold_add_executable(test_font_gen_null "${FONT_TEST_ROOT}/test_font_gen_null.cpp")
target_include_directories(test_font_gen_null PRIVATE "${FONT_SRC_DIR}" "${FONT_ROOT}")
defold_target_link_libraries(test_font_gen_null "${TARGET_PLATFORM}"
  testmain
  dlib
  profile_null
  font_gen_null
  font)
defold_target_link_socket(test_font_gen_null "${TARGET_PLATFORM}" PRIVATE)
defold_register_test_target(test_font_gen_null ON "${FONT_ROOT}")

defold_add_executable(test_font_vector "${FONT_TEST_ROOT}/test_font_vector.cpp")
font_configure_test(test_font_vector font)

defold_add_executable(test_font_vector_skribidi "${FONT_TEST_ROOT}/test_font_vector.cpp")
font_configure_test(test_font_vector_skribidi font_skribidi)

if(FONT_RENDERER_IS_DESKTOP AND NOT CMAKE_CROSSCOMPILING)
  set(_font_image_generated "${CMAKE_CURRENT_BINARY_DIR}/font_image_generated")
  file(MAKE_DIRECTORY "${_font_image_generated}")
  add_custom_command(OUTPUT "${_font_image_generated}/font_image_cases.inc"
    COMMAND "${_font_report_python}" "${FONT_TEST_ROOT}/make_report.py" --generate-cases "${_font_image_generated}/font_image_cases.inc"
    DEPENDS "${FONT_TEST_ROOT}/make_report.py" "${FONT_TEST_ROOT}/data/font_render/lorem.json" "${FONT_TEST_ROOT}/data/font_render/capture_geometry.json")
  add_custom_target(font_image_cases DEPENDS "${_font_image_generated}/font_image_cases.inc")
  defold_create_exported_symbols_file("${_font_image_generated}/exports.cpp" "GraphicsAdapterOpenGL")
  defold_add_executable(test_font_effects "${FONT_TEST_ROOT}/test_font_effects.cpp")
  font_configure_test(test_font_effects font)
  foreach(target IN ITEMS test_font_effects ${_font_image_generators})
    add_dependencies(${target} font_image_cases)
    target_sources(${target} PRIVATE "${_font_image_generated}/exports.cpp")
    target_include_directories(${target} PRIVATE "${_font_image_generated}")
    set(WITH_OPENGL ON)
    defold_target_link_graphics(${target} "${TARGET_PLATFORM}" SCOPE PRIVATE)
    if(TARGET_PLATFORM STREQUAL "arm64-linux")
      # The platform helper selects GLES, but these tests export the desktop OpenGL adapter.
      defold_target_link_opengl(${target} "${TARGET_PLATFORM}" SCOPE PRIVATE)
    endif()
    defold_target_link_platform(${target} "${TARGET_PLATFORM}" SCOPE PRIVATE)
    if(TARGET_PLATFORM MATCHES "macos$")
      target_link_libraries(${target} PRIVATE "-framework IOKit")
    endif()
  endforeach()

  if(TARGET_PLATFORM STREQUAL "x86_64-win32" AND TARGET graphics_dx12)
    # Compile the Win32 adapter with WARP only for this test executable. The
    # engine and other graphics tests keep their normal hardware selection.
    target_sources(test_font_bitmap_gen PRIVATE "${DEFOLD_HOME}/engine/graphics/src/dx12/graphics_dx12_win32.cpp")
    set(_font_shaders "${FONT_ROOT}/content/builtins/fonts")
    set(_font_vector_program "${_font_image_generated}/font-vector.spc")
    add_custom_command(OUTPUT "${_font_vector_program}"
      COMMAND "${CMAKE_COMMAND}" -E env "DYNAMO_HOME=${DEFOLD_SDK_ROOT}"
        "${DEFOLD_JAVA_EXECUTABLE}" -cp "${DEFOLD_BOB_LIGHT_JAR}" com.dynamo.bob.pipeline.ShaderProgramBuilder --platform-only
        "${_font_shaders}/font-vector.vp" "${_font_shaders}/font-vector.fp"
        "${_font_vector_program}" "${TARGET_PLATFORM}" "${FONT_ROOT}/content"
      DEPENDS "${DEFOLD_BOB_LIGHT_JAR}" "${_font_shaders}/font-vector.vp" "${_font_shaders}/font-vector.fp"
        "${_font_shaders}/font-vector-slug.glsl" "${_font_shaders}/font-vector-paint.glsl" "${_font_shaders}/font-effect.glsl"
      COMMENT "Compiling the vector font shader for DirectX 12"
      VERBATIM)
    # Only WARP runs need the compiled shader. OpenGL reads GLSL sources directly.
    add_custom_target(font_dx12_test_data DEPENDS "${_font_vector_program}")
    set(_font_dx12_dependencies test_font_bitmap_gen font_dx12_test_data)
    target_compile_definitions(test_font_bitmap_gen PRIVATE DM_TEST_DX12_WARP DM_TEST_FONT_VECTOR_SHADER="${_font_vector_program}")
    if(DEFOLD_RUN_DX12_TESTS)
      add_dependencies(build_tests ${_font_dx12_dependencies})
    endif()
    foreach(_case IN ITEMS ttf_vector_multi_effects ttf_vector_bank_multi_effects)
      set(_target "run_test_font_dx12_${_case}")
      set(_command "$<TARGET_FILE:test_font_bitmap_gen>" --dx12-warp --case "${_case}" --output "${_font_image_generated}/dx12")
      add_custom_target(${_target} COMMAND ${_font_test_runner} ${_command}
        DEPENDS ${_font_dx12_dependencies} WORKING_DIRECTORY "${FONT_ROOT}" ${_font_test_run_options} VERBATIM)
      if(DEFOLD_RUN_DX12_TESTS)
        defold_add_to_run_tests(${_target} RUN_GROUP font SEQUENTIAL_NAME "${_target}"
          COMMAND ${_command} WORKING_DIRECTORY "${FONT_ROOT}" DEPENDS ${_font_dx12_dependencies})
      endif()
    endforeach()
  endif()
endif()
