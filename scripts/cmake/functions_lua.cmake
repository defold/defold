defold_log("functions_lua.cmake:")

include(functions_libs)

# Link the correct Lua implementation for the given platform.
# Web builds use Lua by default; WITH_LUAJIT selects the Wasm interpreter.
# Other platforms use LuaJIT, except MemorySanitizer builds.
#
# Usage:
#   defold_target_link_lua(<target> <platform> [SCOPE <PRIVATE|PUBLIC|INTERFACE>])

function(defold_target_link_lua target platform)
  set(options)
  set(oneValueArgs SCOPE)
  set(multiValueArgs)
  cmake_parse_arguments(DLUA "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})
  if(NOT DLUA_SCOPE)
    set(DLUA_SCOPE PRIVATE)
  endif()

  if(NOT target OR NOT platform)
    message(FATAL_ERROR "defold_target_link_lua: target and platform are required")
  endif()

  defold_target_link_libraries(${target} ${platform} SCOPE ${DLUA_SCOPE} lua)
endfunction()
