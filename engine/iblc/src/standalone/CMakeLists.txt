defold_add_executable(iblc_standalone "${CMAKE_CURRENT_LIST_DIR}/iblc_standalone.cpp" "${CMAKE_CURRENT_LIST_DIR}/iblc_preview.cpp")
defold_target_link_libraries(iblc_standalone "${TARGET_PLATFORM}" iblc)

if(COMMAND iblc_add_shaders)
  iblc_add_shaders(iblc_standalone "${CMAKE_CURRENT_LIST_DIR}/shaders" preview)
endif()
