set(_wayland_generated "${CMAKE_CURRENT_LIST_DIR}/wayland_protocols")
file(GLOB _wayland_protocol_sources CONFIGURE_DEPENDS "${_wayland_generated}/*-protocol.c")
# Build the protocol metadata once. Both window libraries use these private symbols.
add_library(platform_wayland_protocols OBJECT ${_wayland_protocol_sources})
set_target_properties(platform_wayland_protocols PROPERTIES POSITION_INDEPENDENT_CODE ON)
