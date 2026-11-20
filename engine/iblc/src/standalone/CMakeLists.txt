defold_add_executable(iblc_standalone "${CMAKE_CURRENT_LIST_DIR}/iblc_standalone.cpp")
defold_target_link_libraries(iblc_standalone "${TARGET_PLATFORM}" iblc)
