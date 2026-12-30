# Minimum CMake version and project
cmake_minimum_required(VERSION 4.0)

# Early toolchain/SDK detection (for standalone configure)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../scripts/cmake")
include(defold)

project(defold_gamesys LANGUAGES C CXX)

# Log domain for this module
add_compile_definitions(DLIB_LOG_DOMAIN="GAMESYS")

set(GS_ROOT "${CMAKE_CURRENT_LIST_DIR}")
set(GS_SRC_DIR "${GS_ROOT}/src/gamesys")
set(GS_DMSDK_SRC_DIR "${GS_ROOT}/src")
if(TARGET_PLATFORM MATCHES "^(x86_64|arm64)-(macos|linux)$|^x86_64-win32$")
  add_subdirectory(src/gamesys/jni)
endif()
set(GS_PROTO_DIR "${GS_ROOT}/proto/gamesys")
set(GS_DLIB_PROTO_ROOT "${GS_ROOT}/../dlib/proto")
set(GS_GENERATED_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
set(GAMESYS_DEPENDENCIES
    extension
    ddf
    dlib
    font
    gameobject
    input
    render
    resource
    script
    sound
    $<$<TARGET_EXISTS:graphics_proto>:graphics_proto>)
set(GAMESYS_GUI_DEPENDENCIES
    ddf
    dlib
    font
    gameobject
    gui
    input
    particle
    render
    resource
    script
    $<$<TARGET_EXISTS:graphics_proto>:graphics_proto>)
set(GAMESYS_PARTICLE_DEPENDENCIES
    ddf
    dlib
    gameobject
    particle
    render
    resource
    script
    $<$<TARGET_EXISTS:graphics_proto>:graphics_proto>)
set(GAMESYS_MODEL_DEPENDENCIES
    gameobject
    gui
    input
    particle
    render
    resource
    rig
    script
    $<$<TARGET_EXISTS:graphics_proto>:graphics_proto>)
set(GAMESYS_MODEL_NULL_DEPENDENCIES
    gameobject
    render
    resource
    script
    $<$<TARGET_EXISTS:graphics_proto>:graphics_proto>)
set(GAMESYS_RIG_DEPENDENCIES
    resource
    rig)
set(GAMESYS_RIG_NULL_DEPENDENCIES
    resource
    rig
    $<$<TARGET_EXISTS:graphics_proto>:graphics_proto>)
set(SCRIPT_BOX2D_DEPENDENCIES
    gameobject
    gui
    input
    script
    $<$<TARGET_EXISTS:graphics_proto>:graphics_proto>)
set(SCRIPT_BULLET3D_DEPENDENCIES
    gameobject
    gui
    input
    script
    $<$<TARGET_EXISTS:graphics_proto>:graphics_proto>)

# ========= Protobuf (DDF) =========
# Mirror wscript: include all proto files under proto/gamesys except model_ddf.proto
file(GLOB _ALL_PROTO_FILES "${GS_PROTO_DIR}/*.proto")
set(GS_PROTO_FILES)
foreach(_pf IN LISTS _ALL_PROTO_FILES)
  if(NOT _pf MATCHES "/model_ddf\\.proto$")
    list(APPEND GS_PROTO_FILES "${_pf}")
  endif()
endforeach()

set(GS_PROTO_CC)
set(GS_PROTO_HEADERS)
foreach(_pf IN LISTS GS_PROTO_FILES)
  get_filename_component(_base "${_pf}" NAME_WE)
  set(_out_cc "${CMAKE_CURRENT_BINARY_DIR}/gamesys/${_base}.pb.cc")
  set(_out_h "${CMAKE_CURRENT_BINARY_DIR}/gamesys/${_base}.h")
  defold_protoc_gen_cpp("${_out_cc}" "${_pf}" INCLUDES "${GS_ROOT}/proto" "${DEFOLD_SDK_ROOT}/share/proto")
  list(APPEND GS_PROTO_CC "${_out_cc}")
  list(APPEND GS_PROTO_HEADERS "${_out_h}")
endforeach()

set(GS_HTTP_PROTO "${GS_DLIB_PROTO_ROOT}/dlib/http_ddf.proto")
set(GS_HTTP_PROTO_CC "${CMAKE_CURRENT_BINARY_DIR}/dlib/http_ddf.pb.cc")
set(GS_HTTP_PROTO_HEADER "${CMAKE_CURRENT_BINARY_DIR}/dlib/http_ddf.h")
defold_protoc_gen_cpp("${GS_HTTP_PROTO_CC}" "${GS_HTTP_PROTO}" INCLUDES "${GS_DLIB_PROTO_ROOT}" "${DEFOLD_SDK_ROOT}/share/proto")
list(APPEND GS_PROTO_CC "${GS_HTTP_PROTO_CC}")

add_custom_target(gamesys_proto_cpp DEPENDS ${GS_PROTO_CC} ${GS_PROTO_HEADERS} "${GS_HTTP_PROTO_HEADER}")
add_custom_target(gamesys_proto_headers)
add_dependencies(gamesys_proto_headers gamesys_proto_cpp)

# Generate Python protobuf modules required by content tooling
set(GS_PROTO_PY_DIR "${CMAKE_CURRENT_BINARY_DIR}/proto/gamesys")
file(MAKE_DIRECTORY "${GS_PROTO_PY_DIR}")
set(GS_PROTO_PY)
defold_protoc_gen_py("${GS_PROTO_PY_DIR}/physics_ddf_pb2.py" "${GS_PROTO_DIR}/physics_ddf.proto" INCLUDES "${GS_ROOT}/proto" "${DEFOLD_SDK_ROOT}/share/proto")
defold_protoc_gen_py("${GS_PROTO_PY_DIR}/gamesys_ddf_pb2.py" "${GS_PROTO_DIR}/gamesys_ddf.proto" INCLUDES "${GS_ROOT}/proto" "${DEFOLD_SDK_ROOT}/share/proto")
defold_protoc_gen_py("${GS_PROTO_PY_DIR}/collectionproxy_ddf_pb2.py" "${GS_PROTO_DIR}/collectionproxy_ddf.proto" INCLUDES "${GS_ROOT}/proto" "${DEFOLD_SDK_ROOT}/share/proto")
defold_protoc_gen_py("${GS_PROTO_PY_DIR}/gui_ddf_pb2.py" "${GS_PROTO_DIR}/gui_ddf.proto" INCLUDES "${GS_ROOT}/proto" "${DEFOLD_SDK_ROOT}/share/proto")
defold_protoc_gen_py("${GS_PROTO_PY_DIR}/tile_ddf_pb2.py" "${GS_PROTO_DIR}/tile_ddf.proto" INCLUDES "${GS_ROOT}/proto" "${DEFOLD_SDK_ROOT}/share/proto")
defold_protoc_gen_py("${GS_PROTO_PY_DIR}/label_ddf_pb2.py" "${GS_PROTO_DIR}/label_ddf.proto" INCLUDES "${GS_ROOT}/proto" "${DEFOLD_SDK_ROOT}/share/proto")
defold_protoc_gen_py("${GS_PROTO_PY_DIR}/camera_ddf_pb2.py" "${GS_PROTO_DIR}/camera_ddf.proto" INCLUDES "${GS_ROOT}/proto" "${DEFOLD_SDK_ROOT}/share/proto")
defold_protoc_gen_py("${GS_PROTO_PY_DIR}/sprite_ddf_pb2.py" "${GS_PROTO_DIR}/sprite_ddf.proto" INCLUDES "${GS_ROOT}/proto" "${DEFOLD_SDK_ROOT}/share/proto")
defold_protoc_gen_py("${GS_PROTO_PY_DIR}/texture_set_ddf_pb2.py" "${GS_PROTO_DIR}/texture_set_ddf.proto" INCLUDES "${GS_ROOT}/proto" "${DEFOLD_SDK_ROOT}/share/proto")
defold_protoc_gen_py("${GS_PROTO_PY_DIR}/sound_ddf_pb2.py" "${GS_PROTO_DIR}/sound_ddf.proto" INCLUDES "${GS_ROOT}/proto" "${DEFOLD_SDK_ROOT}/share/proto")
defold_protoc_gen_py("${GS_PROTO_PY_DIR}/mesh_ddf_pb2.py" "${GS_PROTO_DIR}/mesh_ddf.proto" INCLUDES "${GS_ROOT}/proto" "${DEFOLD_SDK_ROOT}/share/proto")
defold_protoc_gen_py("${GS_PROTO_PY_DIR}/atlas_ddf_pb2.py" "${GS_PROTO_DIR}/atlas_ddf.proto" INCLUDES "${GS_ROOT}/proto" "${DEFOLD_SDK_ROOT}/share/proto")
defold_protoc_gen_py("${GS_PROTO_PY_DIR}/buffer_ddf_pb2.py" "${GS_PROTO_DIR}/buffer_ddf.proto" INCLUDES "${GS_ROOT}/proto" "${DEFOLD_SDK_ROOT}/share/proto")
defold_protoc_gen_py("${GS_PROTO_PY_DIR}/data_ddf_pb2.py" "${GS_PROTO_DIR}/data_ddf.proto" INCLUDES "${GS_ROOT}/proto" "${DEFOLD_SDK_ROOT}/share/proto")
defold_protoc_gen_py("${GS_PROTO_PY_DIR}/model_ddf_pb2.py" "${GS_PROTO_DIR}/model_ddf.proto" INCLUDES "${GS_ROOT}/proto" "${DEFOLD_SDK_ROOT}/share/proto")
list(APPEND GS_PROTO_PY
  "${GS_PROTO_PY_DIR}/physics_ddf_pb2.py"
  "${GS_PROTO_PY_DIR}/gamesys_ddf_pb2.py"
  "${GS_PROTO_PY_DIR}/collectionproxy_ddf_pb2.py"
  "${GS_PROTO_PY_DIR}/gui_ddf_pb2.py"
  "${GS_PROTO_PY_DIR}/tile_ddf_pb2.py"
  "${GS_PROTO_PY_DIR}/label_ddf_pb2.py"
  "${GS_PROTO_PY_DIR}/camera_ddf_pb2.py"
  "${GS_PROTO_PY_DIR}/sprite_ddf_pb2.py"
  "${GS_PROTO_PY_DIR}/texture_set_ddf_pb2.py"
  "${GS_PROTO_PY_DIR}/sound_ddf_pb2.py"
  "${GS_PROTO_PY_DIR}/mesh_ddf_pb2.py"
  "${GS_PROTO_PY_DIR}/atlas_ddf_pb2.py"
  "${GS_PROTO_PY_DIR}/buffer_ddf_pb2.py"
  "${GS_PROTO_PY_DIR}/data_ddf_pb2.py"
  "${GS_PROTO_PY_DIR}/model_ddf_pb2.py"
)

add_custom_target(gamesys_proto_py ALL DEPENDS ${GS_PROTO_PY})

set(GAMESYS_PROTO_PY_DIR "${GS_PROTO_PY_DIR}" CACHE INTERNAL "Generated gamesys python protobuf modules")

# ========= gamesys (main) =========

# Mirror ant_glob patterns from wscript:
#   ['*.cpp', 'resources/**/*.cpp', 'components/**/*.cpp', 'scripts/*.cpp']
file(GLOB GS_TOP_LEVEL CONFIGURE_DEPENDS
    "${GS_SRC_DIR}/*.cpp"
    "${GS_SRC_DIR}/scripts/*.cpp")
file(GLOB_RECURSE GS_RESOURCES "${GS_SRC_DIR}/resources/*.cpp")
file(GLOB_RECURSE GS_COMPONENTS CONFIGURE_DEPENDS "${GS_SRC_DIR}/components/*.cpp")
set(GS_SOURCES ${GS_TOP_LEVEL} ${GS_RESOURCES} ${GS_COMPONENTS})

# Exclude model/rig sources (built as separate libs) using explicit paths for reliability
# Apply remove_from_node_list() exclusions by basename
list(FILTER GS_SOURCES EXCLUDE REGEX "/comp_model\\.cpp$")
list(FILTER GS_SOURCES EXCLUDE REGEX "/comp_model_pbr\\.cpp$")
list(FILTER GS_SOURCES EXCLUDE REGEX "/comp_model_null\\.cpp$")
list(FILTER GS_SOURCES EXCLUDE REGEX "/comp_gui\\.cpp$")
list(FILTER GS_SOURCES EXCLUDE REGEX "/comp_gui_render\\.cpp$")
list(FILTER GS_SOURCES EXCLUDE REGEX "/res_model\\.cpp$")
list(FILTER GS_SOURCES EXCLUDE REGEX "/res_model_null\\.cpp$")
list(FILTER GS_SOURCES EXCLUDE REGEX "/res_gui\\.cpp$")
list(FILTER GS_SOURCES EXCLUDE REGEX "/res_gui_script\\.cpp$")
list(FILTER GS_SOURCES EXCLUDE REGEX "/comp_particlefx\\.cpp$")
list(FILTER GS_SOURCES EXCLUDE REGEX "/res_particlefx\\.cpp$")
list(FILTER GS_SOURCES EXCLUDE REGEX "/script_particlefx\\.cpp$")
list(FILTER GS_SOURCES EXCLUDE REGEX "/res_rig_scene\\.cpp$")
list(FILTER GS_SOURCES EXCLUDE REGEX "/res_rig_scene_null\\.cpp$")
list(FILTER GS_SOURCES EXCLUDE REGEX "/script_model\\.cpp$")

# Mirror waf include patterns: do not include Box2D script sources in the
# main gamesys library. They are built as separate libraries below
# (script_box2d, script_box2d_defold). The waf wscript uses 'scripts/*.cpp'
# (non-recursive), so scripts/box2d/*.cpp are not part of gamesys.
list(FILTER GS_SOURCES EXCLUDE REGEX "/scripts/(box2d|box3d)/")

# Choose platform-specific window script
if (TARGET_PLATFORM MATCHES "arm64-ios|arm64_sim-ios")
    list(APPEND GS_SOURCES "${GS_SRC_DIR}/scripts/window/script_window_ios.mm")
elseif (TARGET_PLATFORM MATCHES "armv7-android|arm64-android|x86_64-android")
    list(APPEND GS_SOURCES "${GS_SRC_DIR}/scripts/window/script_window_android.cpp")
else()
    list(APPEND GS_SOURCES "${GS_SRC_DIR}/scripts/window/script_window_null.cpp")
endif()

# HTTP implementation: JS vs native
if (TARGET_PLATFORM MATCHES "^(js-web|wasm-web|wasm_pthread-web)$")
    list(FILTER GS_SOURCES EXCLUDE REGEX "/scripts/script_http\\.cpp$")
else()
    list(FILTER GS_SOURCES EXCLUDE REGEX "/scripts/script_http_js\\.cpp$")
endif()

defold_add_library(gamesys STATIC ${GS_SOURCES} ${GS_PROTO_CC})
target_include_directories(gamesys PUBLIC
    "${GS_SRC_DIR}"
    "${GS_DMSDK_SRC_DIR}"
    "${GS_ROOT}/src"
    "${GS_ROOT}/proto"
    "${CMAKE_CURRENT_BINARY_DIR}")
foreach(_gamesys_dependency IN ITEMS
    gamesys_proto_headers
    font_glyphbank_ddf_header
    graphics_proto_header
    input_proto_headers
    particle_proto_headers
    render_proto_headers)
  if(TARGET ${_gamesys_dependency})
    add_dependencies(gamesys ${_gamesys_dependency})
  endif()
endforeach()
defold_target_link_libraries(gamesys "${TARGET_PLATFORM}" SCOPE PUBLIC ${GAMESYS_DEPENDENCIES})

# ========= gamesys_gui =========
defold_add_library(gamesys_gui STATIC
    "${GS_SRC_DIR}/resources/res_gui.cpp"
    "${GS_SRC_DIR}/resources/res_gui_script.cpp"
    "${GS_SRC_DIR}/components/comp_gui.cpp"
    "${GS_SRC_DIR}/components/comp_gui_render.cpp")
target_include_directories(gamesys_gui PUBLIC "${GS_SRC_DIR}" "${GS_DMSDK_SRC_DIR}" "${GS_ROOT}/proto" "${CMAKE_CURRENT_BINARY_DIR}")
foreach(_gamesys_gui_dependency IN ITEMS
    gamesys_proto_headers
    graphics_proto_header
    input_proto_headers
    particle_proto_headers
    render_proto_headers)
  if(TARGET ${_gamesys_gui_dependency})
    add_dependencies(gamesys_gui ${_gamesys_gui_dependency})
  endif()
endforeach()
defold_target_link_libraries(gamesys_gui "${TARGET_PLATFORM}" SCOPE PUBLIC ${GAMESYS_GUI_DEPENDENCIES})
set_target_properties(gamesys_gui PROPERTIES DEFOLD_SDK_HEADERS_TARGET gamesys_sdk_headers)

# ========= gamesys_particle =========
defold_add_library(gamesys_particle STATIC
    "${GS_SRC_DIR}/resources/res_particlefx.cpp"
    "${GS_SRC_DIR}/components/comp_particlefx.cpp"
    "${GS_SRC_DIR}/scripts/script_particlefx.cpp")
target_include_directories(gamesys_particle PUBLIC "${GS_SRC_DIR}" "${GS_DMSDK_SRC_DIR}" "${GS_ROOT}/proto" "${CMAKE_CURRENT_BINARY_DIR}")
foreach(_gamesys_particle_dependency IN ITEMS
    gamesys_proto_headers
    graphics_proto_header
    particle_proto_headers
    render_proto_headers)
  if(TARGET ${_gamesys_particle_dependency})
    add_dependencies(gamesys_particle ${_gamesys_particle_dependency})
  endif()
endforeach()
defold_target_link_libraries(gamesys_particle "${TARGET_PLATFORM}" SCOPE PUBLIC ${GAMESYS_PARTICLE_DEPENDENCIES})
set_target_properties(gamesys_particle PROPERTIES DEFOLD_SDK_HEADERS_TARGET gamesys_sdk_headers)

# ========= gamesys_model =========
set(GS_MODEL_PROTO "${GS_PROTO_DIR}/model_ddf.proto")
set(GS_MODEL_CC "${CMAKE_CURRENT_BINARY_DIR}/gamesys/model_ddf.pb.cc")
set(GS_MODEL_HEADER "${CMAKE_CURRENT_BINARY_DIR}/gamesys/model_ddf.h")
defold_protoc_gen_cpp("${GS_MODEL_CC}" "${GS_MODEL_PROTO}" INCLUDES "${GS_ROOT}/proto" "${DEFOLD_SDK_ROOT}/share/proto")
add_custom_target(gamesys_model_proto_headers DEPENDS "${GS_MODEL_HEADER}")

defold_add_library(gamesys_model STATIC
    "${GS_SRC_DIR}/resources/res_model.cpp"
    "${GS_SRC_DIR}/components/comp_model.cpp"
    "${GS_SRC_DIR}/components/comp_model_pbr.cpp"
    "${GS_SRC_DIR}/scripts/script_model.cpp"
    "${GS_MODEL_CC}")
target_include_directories(gamesys_model PUBLIC "${GS_SRC_DIR}" "${GS_DMSDK_SRC_DIR}" "${GS_ROOT}/proto" "${CMAKE_CURRENT_BINARY_DIR}")
foreach(_gamesys_model_dependency IN ITEMS
    gameobject_proto_headers
    gamesys_proto_headers
    gamesys_model_proto_headers
    graphics_proto_header
    input_proto_headers
    particle_proto_headers
    render_proto_headers
    rig_proto_headers)
  if(TARGET ${_gamesys_model_dependency})
    add_dependencies(gamesys_model ${_gamesys_model_dependency})
  endif()
endforeach()
defold_target_link_libraries(gamesys_model "${TARGET_PLATFORM}" SCOPE PUBLIC ${GAMESYS_MODEL_DEPENDENCIES})
set_target_properties(gamesys_model PROPERTIES DEFOLD_SDK_HEADERS_TARGET gamesys_sdk_headers)

defold_add_library(gamesys_model_null STATIC
    "${GS_SRC_DIR}/resources/res_model_null.cpp"
    "${GS_SRC_DIR}/components/comp_model_null.cpp")
target_include_directories(gamesys_model_null PUBLIC "${GS_SRC_DIR}" "${GS_DMSDK_SRC_DIR}")
if(TARGET graphics_proto_header)
    add_dependencies(gamesys_model_null graphics_proto_header)
endif()
if(TARGET render_proto_headers)
    add_dependencies(gamesys_model_null render_proto_headers)
endif()
defold_target_link_libraries(gamesys_model_null "${TARGET_PLATFORM}" SCOPE PUBLIC ${GAMESYS_MODEL_NULL_DEPENDENCIES})
set_target_properties(gamesys_model_null PROPERTIES DEFOLD_SDK_HEADERS_TARGET gamesys_sdk_headers)

# ========= gamesys_rig =========
defold_add_library(gamesys_rig STATIC "${GS_SRC_DIR}/resources/res_rig_scene.cpp")
target_include_directories(gamesys_rig PUBLIC "${GS_SRC_DIR}" "${GS_DMSDK_SRC_DIR}")
defold_target_link_libraries(gamesys_rig "${TARGET_PLATFORM}" SCOPE PUBLIC ${GAMESYS_RIG_DEPENDENCIES})
set_target_properties(gamesys_rig PROPERTIES DEFOLD_SDK_HEADERS_TARGET gamesys_sdk_headers)

defold_add_library(gamesys_rig_null STATIC "${GS_SRC_DIR}/resources/res_rig_scene_null.cpp")
target_include_directories(gamesys_rig_null PUBLIC "${GS_SRC_DIR}" "${GS_DMSDK_SRC_DIR}")
if(TARGET graphics_proto_header)
    add_dependencies(gamesys_rig_null graphics_proto_header)
endif()
defold_target_link_libraries(gamesys_rig_null "${TARGET_PLATFORM}" SCOPE PUBLIC ${GAMESYS_RIG_NULL_DEPENDENCIES})
set_target_properties(gamesys_rig_null PROPERTIES DEFOLD_SDK_HEADERS_TARGET gamesys_sdk_headers)

# ========= script_box2d =========
defold_add_library(script_box2d STATIC
    "${GS_SRC_DIR}/scripts/box2d/script_box2d.cpp"
    "${GS_SRC_DIR}/scripts/box2d/v3/script_box2d_body_v3.cpp"
    "${GS_SRC_DIR}/scripts/box2d/v3/script_box2d_chain_v3.cpp"
    "${GS_SRC_DIR}/scripts/box2d/v3/script_box2d_joint_v3.cpp"
    "${GS_SRC_DIR}/scripts/box2d/v3/script_box2d_shape_v3.cpp"
    "${GS_SRC_DIR}/scripts/box2d/v3/script_box2d_world_v3.cpp")
# Default to the Defold-provided Box2D headers
target_include_directories(script_box2d PUBLIC
    "${GS_SRC_DIR}"
    "${GS_DMSDK_SRC_DIR}"
    "${DEFOLD_EXT_INCLUDE_DIR}/box2d"
    "${CMAKE_CURRENT_BINARY_DIR}")
add_dependencies(script_box2d gamesys_proto_headers)
if(TARGET graphics_proto_header)
    add_dependencies(script_box2d graphics_proto_header)
endif()
if(TARGET particle_proto_headers)
    add_dependencies(script_box2d particle_proto_headers)
endif()
if(TARGET input_proto_headers)
    add_dependencies(script_box2d input_proto_headers)
endif()
defold_target_link_libraries(script_box2d "${TARGET_PLATFORM}" SCOPE PUBLIC ${SCRIPT_BOX2D_DEPENDENCIES})
set_target_properties(script_box2d PROPERTIES DEFOLD_SDK_HEADERS_TARGET gamesys_sdk_headers)


defold_add_library(script_box2d_defold STATIC
    "${GS_SRC_DIR}/scripts/box2d/script_box2d.cpp"
    "${GS_SRC_DIR}/scripts/box2d/v2/script_box2d_body_v2.cpp"
    "${GS_SRC_DIR}/scripts/box2d/v2/script_box2d_fixture_v2.cpp"
    "${GS_SRC_DIR}/scripts/box2d/v2/script_box2d_joint_v2.cpp"
    "${GS_SRC_DIR}/scripts/box2d/v2/script_box2d_shape_v2.cpp"
    "${GS_SRC_DIR}/scripts/box2d/v2/script_box2d_world_v2.cpp")
target_include_directories(script_box2d_defold PUBLIC
    "${GS_SRC_DIR}"
    "${GS_DMSDK_SRC_DIR}"
    "${DEFOLD_EXT_INCLUDE_DIR}/box2d_defold"
    "${CMAKE_CURRENT_BINARY_DIR}")
add_dependencies(script_box2d_defold gamesys_proto_headers)
if(TARGET graphics_proto_header)
    add_dependencies(script_box2d_defold graphics_proto_header)
endif()
if(TARGET particle_proto_headers)
    add_dependencies(script_box2d_defold particle_proto_headers)
endif()
if(TARGET input_proto_headers)
    add_dependencies(script_box2d_defold input_proto_headers)
endif()
defold_target_link_libraries(script_box2d_defold "${TARGET_PLATFORM}" SCOPE PUBLIC ${SCRIPT_BOX2D_DEPENDENCIES})
set_target_properties(script_box2d_defold PROPERTIES DEFOLD_SDK_HEADERS_TARGET gamesys_sdk_headers)

# ========= script_box3d =========
defold_add_library(script_box3d STATIC
    "${GS_SRC_DIR}/scripts/box3d/script_box3d.cpp"
    "${GS_SRC_DIR}/scripts/box3d/script_box3d_body.cpp"
    "${GS_SRC_DIR}/scripts/box3d/script_box3d_world.cpp")
target_include_directories(script_box3d PRIVATE "${GS_SRC_DIR}" "${GS_SRC_ROOT}")
defold_get_box3d_library(SCRIPT_BOX3D_LIB)
defold_target_link_libraries(script_box3d "${TARGET_PLATFORM}" SCOPE PUBLIC ${SCRIPT_BOX2D_DEPENDENCIES} ${SCRIPT_BOX3D_LIB})
set_target_properties(script_box3d PROPERTIES DEFOLD_SDK_HEADERS_TARGET gamesys_sdk_headers)

# ========= script_bullet3d =========
defold_add_library(script_bullet3d STATIC
    "${GS_SRC_DIR}/scripts/bullet3d/script_bullet3d.cpp"
    "${GS_SRC_DIR}/scripts/bullet3d/script_bullet3d_collision_object.cpp"
    "${GS_SRC_DIR}/scripts/bullet3d/script_bullet3d_constraint.cpp"
    "${GS_SRC_DIR}/scripts/bullet3d/script_bullet3d_rigid_body.cpp"
    "${GS_SRC_DIR}/scripts/bullet3d/script_bullet3d_shape.cpp"
    "${GS_SRC_DIR}/scripts/bullet3d/script_bullet3d_world.cpp")
target_include_directories(script_bullet3d PUBLIC
    "${GS_SRC_DIR}"
    "${GS_DMSDK_SRC_DIR}"
    "${CMAKE_CURRENT_BINARY_DIR}")
add_dependencies(script_bullet3d gamesys_proto_headers)
if(TARGET graphics_proto_header)
    add_dependencies(script_bullet3d graphics_proto_header)
endif()
if(TARGET particle_proto_headers)
    add_dependencies(script_bullet3d particle_proto_headers)
endif()
if(TARGET input_proto_headers)
    add_dependencies(script_bullet3d input_proto_headers)
endif()
defold_target_link_libraries(script_bullet3d "${TARGET_PLATFORM}" SCOPE PUBLIC ${SCRIPT_BULLET3D_DEPENDENCIES})
defold_target_link_bullet3d(script_bullet3d "${TARGET_PLATFORM}" SCOPE PUBLIC)
set_target_properties(script_bullet3d PROPERTIES DEFOLD_SDK_HEADERS_TARGET gamesys_sdk_headers)

foreach(_target IN ITEMS gamesys gamesys_gui gamesys_particle gamesys_model gamesys_model_null gamesys_rig gamesys_rig_null script_box2d script_box2d_defold script_bullet3d script_box3d)
    add_dependencies(${_target} gamesys_proto_cpp)
    target_include_directories(${_target} PUBLIC "${GS_GENERATED_INCLUDE_DIR}")
endforeach()

# ========= Android Java (optional) =========
if (TARGET_PLATFORM MATCHES "armv7-android|arm64-android|x86_64-android")
    find_package(Java 21 COMPONENTS Development QUIET)
    if(Java_JAVAC_EXECUTABLE AND Java_JAR_EXECUTABLE)
        file(GLOB_RECURSE GS_JAVA_SRC "${GS_ROOT}/src/java/*.java")
        set(GS_JAR "${CMAKE_CURRENT_BINARY_DIR}/gamesys_android.jar")
        add_custom_command(OUTPUT "${GS_JAR}"
            COMMAND "${Java_JAVAC_EXECUTABLE}" -g --release 8 -Xlint:-options -classpath "${DEFOLD_ANDROID_JAR}" -d "${CMAKE_CURRENT_BINARY_DIR}/java" ${GS_JAVA_SRC}
            COMMAND "${Java_JAR_EXECUTABLE}" cf "${GS_JAR}" -C "${CMAKE_CURRENT_BINARY_DIR}/java" .
            DEPENDS ${GS_JAVA_SRC}
            VERBATIM)
        add_custom_target(gamesys_android_jar ALL DEPENDS "${GS_JAR}")
        install(FILES "${GS_JAR}" DESTINATION share/java)
    endif()
endif()

# ========= Install =========
defold_install_targets(TARGETS gamesys gamesys_gui gamesys_particle gamesys_model gamesys_model_null gamesys_rig gamesys_rig_null script_box2d script_box2d_defold script_bullet3d script_box3d
        ARCHIVE DESTINATION lib/${TARGET_PLATFORM}
        LIBRARY DESTINATION lib/${TARGET_PLATFORM}
        RUNTIME DESTINATION bin/${TARGET_PLATFORM})

set(GAMESYS_PUBLIC_HEADERS
    "${GS_SRC_DIR}/gamesys.h"
    "${GS_SRC_DIR}/components/comp_gui.h")
file(GLOB_RECURSE GAMESYS_DMSDK_HEADERS CONFIGURE_DEPENDS
    "${GS_ROOT}/src/dmsdk/*.h"
    "${GS_ROOT}/src/dmsdk/*.hpp")
defold_add_sdk_headers_target(gamesys_public_sdk_headers
    DESTINATION include/gamesys
    SOURCE_ROOT "${GS_SRC_DIR}"
    FILES ${GAMESYS_PUBLIC_HEADERS}
    DEPENDS gamesys)
defold_add_sdk_headers_target(gamesys_generated_sdk_headers
    DESTINATION include/gamesys
    SOURCE_ROOT "${CMAKE_CURRENT_BINARY_DIR}/gamesys"
    FILES ${GS_PROTO_HEADERS} "${GS_MODEL_HEADER}"
    DEPENDS gamesys gamesys_model)
defold_add_sdk_headers_target(gamesys_dmsdk_sdk_headers
    DESTINATION sdk/include/dmsdk
    SOURCE_ROOT "${GS_ROOT}/src/dmsdk"
    FILES ${GAMESYS_DMSDK_HEADERS}
    DEPENDS gamesys)
set(GAMESYS_SDK_HEADER_TARGETS
    gamesys_public_sdk_headers
    gamesys_generated_sdk_headers
    gamesys_dmsdk_sdk_headers)
list(APPEND GAMESYS_SDK_HEADER_TARGETS
    ddf_sdk_headers
    dlib_sdk_headers
    extension_sdk_headers
    font_sdk_headers
    gameobject_sdk_headers
    graphics_sdk_headers
    gui_sdk_headers
    input_sdk_headers
    physics_sdk_headers
    lua_sdk_headers
    particle_sdk_headers
    render_sdk_headers
    resource_sdk_headers
    rig_sdk_headers
    script_sdk_headers
    sound_sdk_headers)
add_custom_target(gamesys_sdk_headers
    DEPENDS ${GAMESYS_SDK_HEADER_TARGETS})

install(FILES "${GS_SRC_DIR}/gamesys.h" DESTINATION include/gamesys)
install(FILES "${GS_SRC_DIR}/components/comp_gui.h" DESTINATION include/gamesys/components)
install(FILES ${GS_PROTO_HEADERS} "${GS_MODEL_HEADER}" DESTINATION include/gamesys)
install(FILES "${GS_HTTP_PROTO_HEADER}" DESTINATION include/dlib)
install(FILES "${GS_HTTP_PROTO}" DESTINATION share/proto/dlib)
install(DIRECTORY "${GS_ROOT}/src/dmsdk/"
        DESTINATION sdk/include/dmsdk
        FILES_MATCHING
        PATTERN "*.h"
        PATTERN "*.hpp")
install(FILES ${_ALL_PROTO_FILES} DESTINATION share/proto/gamesys)
install(FILES ${GS_PROTO_PY} DESTINATION lib/python)

# ========= Tests =========
if(BUILD_TESTS)
  add_subdirectory(src/gamesys/test)
endif()
