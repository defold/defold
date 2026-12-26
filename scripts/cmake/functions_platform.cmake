defold_log("functions_platform.cmake:")

set(DEFOLD_LINUX_WINDOW_LIBRARIES dl pthread)
set(DEFOLD_WIN32_WINDOW_LIBRARIES user32 gdi32 opengl32 imm32 dinput8 dxguid cfgmgr32 shell32)
set(DEFOLD_COCOA_WINDOW_FRAMEWORKS "-framework AppKit" "-framework CoreGraphics" "-framework IOKit" "-framework QuartzCore")
set(DEFOLD_IOS_WINDOW_FRAMEWORKS "-framework UIKit" "-framework QuartzCore" "-framework OpenGLES"
    "-framework CoreVideo" "-framework CoreGraphics" "-framework CoreMotion")

# The macOS window backend and graphics adapter must use the same Vulkan implementation.
function(defold_get_macos_vulkan_libraries out)
    if(WITH_VULKAN_VALIDATION)
        set(loader vulkan)
    else()
        set(loader MoltenVK)
    endif()
    set(${out} ${loader} "-framework Metal" "-framework IOSurface" PARENT_SCOPE)
endfunction()

# Put the installed archive's dependencies after libraries selected by the client,
# so an explicit profiler takes precedence over the null profiler.
function(defold_target_link_installed_window_dependencies target platform scope)
    set(dependencies "defold_installed_window_${platform}")
    if(NOT TARGET ${dependencies})
        add_library(${dependencies} INTERFACE)
        target_link_libraries(${dependencies} INTERFACE dlib profile_null ${ARGN})
        # Installed dlib reaches its TLS backend through the HTTP client.
        # In-tree dlib already exports its selected TLS implementation.
        include(features)
        defold_feature_enabled(mbedtls use_mbedtls)
        if(NOT platform MATCHES "-(macos|ios)$" OR use_mbedtls)
            target_link_libraries(${dependencies} INTERFACE "$<$<NOT:$<TARGET_EXISTS:dlib>>:dmbedtls>")
        endif()
        defold_target_link_socket(${dependencies} "${platform}" SCOPE INTERFACE)
    endif()
    target_link_libraries(${target} ${scope} ${dependencies})
endfunction()

# Link the correct platform library for a target and platform tuple.
#
# Usage:
#   include(functions_platform)
#   defold_target_link_platform(<target> <platform> [SCOPE <PRIVATE|PUBLIC|INTERFACE>])
#
# Selection rules:
# - A private platform may explicitly select its platform library
# - Web targets -> platform
# - Desktop targets (macOS, Linux, Win32):
#     - If WITH_VULKAN=ON
#       -> platform_vulkan
#     - Else -> platform
# - Other targets -> platform

function(defold_target_link_platform target platform)
    set(options)
    set(oneValueArgs SCOPE)
    set(multiValueArgs)
    cmake_parse_arguments(DPL "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})
    if(NOT DPL_SCOPE)
        set(DPL_SCOPE PRIVATE)
    endif()

    if(NOT platform)
        message(FATAL_ERROR "functions_platform: platform argument is required")
    endif()

    if(DEFOLD_PLATFORM_WINDOW_LIBRARY)
        set(_plat_lib "${DEFOLD_PLATFORM_WINDOW_LIBRARY}")
    elseif(WITH_VULKAN AND (platform MATCHES "^(arm64|x86_64)-(macos|linux)$" OR platform STREQUAL "x86_64-win32"))
        set(_plat_lib platform_vulkan)
    elseif(platform MATCHES "android$" AND WITH_VULKAN AND NOT WITH_OPENGL)
        set(_plat_lib platform_vulkan)
    else()
        set(_plat_lib platform)
    endif()

    # Prefer linking to a CMake target if it exists
    target_link_libraries(${target} ${DPL_SCOPE} ${_plat_lib})

    if(NOT TARGET "${_plat_lib}")
        # Installed archives do not carry the CMake target's link requirements.
        if(platform MATCHES "^(arm64|x86_64)-macos$" AND _plat_lib MATCHES "^platform(_vulkan)?$")
            defold_target_link_installed_window_dependencies(${target} "${platform}" ${DPL_SCOPE}
                c++ "-framework Security" ${DEFOLD_COCOA_WINDOW_FRAMEWORKS})
            if(_plat_lib STREQUAL "platform_vulkan")
                defold_get_macos_vulkan_libraries(vulkan_libraries)
                target_link_libraries(${target} ${DPL_SCOPE} ${vulkan_libraries})
            endif()
        elseif(platform MATCHES "-ios$" AND _plat_lib STREQUAL "platform")
            defold_target_link_installed_window_dependencies(${target} "${platform}" ${DPL_SCOPE}
                c++ objc "-framework Foundation" "-framework Security" ${DEFOLD_IOS_WINDOW_FRAMEWORKS})
        elseif(platform MATCHES "-android$" AND _plat_lib MATCHES "^platform(_vulkan)?$")
            defold_target_link_installed_window_dependencies(${target} "${platform}" ${DPL_SCOPE}
                c++_static c++abi android log dl m)
            if(_plat_lib STREQUAL "platform")
                target_link_libraries(${target} ${DPL_SCOPE} EGL GLESv1_CM GLESv2)
            endif()
        elseif(platform STREQUAL "x86_64-win32" AND _plat_lib MATCHES "^platform(_vulkan)?$")
            defold_target_link_installed_window_dependencies(${target} "${platform}" ${DPL_SCOPE}
                ${DEFOLD_WIN32_WINDOW_LIBRARIES})
        elseif(platform MATCHES "-linux$" AND _plat_lib MATCHES "^platform(_vulkan)?$")
            defold_target_link_installed_window_dependencies(${target} "${platform}" ${DPL_SCOPE}
                stdc++ m ${DEFOLD_LINUX_WINDOW_LIBRARIES})
        elseif(platform MATCHES "-web$" AND _plat_lib STREQUAL "platform")
            defold_target_link_installed_window_dependencies(${target} "${platform}" ${DPL_SCOPE} c++)
            defold_target_link_libraries_web(${target} "${platform}" SCOPE ${DPL_SCOPE} library_platform.js library_sys.js)
        endif()
    endif()
endfunction()


# Adds socket-related system libraries per platform (mirrors waf_dynamo.py LIB_PLATFORM_SOCKET).
# Usage:
#   defold_target_link_socket(<target> <platform> [SCOPE <PRIVATE|PUBLIC|INTERFACE>])
function(defold_target_link_socket target platform)
    set(options)
    set(oneValueArgs SCOPE)
    set(multiValueArgs)
    cmake_parse_arguments(DPLS "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})
    if(NOT DPLS_SCOPE)
        set(DPLS_SCOPE PRIVATE)
    endif()

    if(NOT platform)
        message(FATAL_ERROR "functions_platform: platform argument is required for defold_target_link_socket")
    endif()

    # Derive OS from tuple (e.g., x86_64-win32 -> win32)
    string(REGEX REPLACE "^[^-]+-" "" _PLAT_OS "${platform}")

    set(_socket_libs)

    if(_PLAT_OS STREQUAL "win32")
        # Based on waf_dynamo.py: WS2_32 Iphlpapi AdvAPI32 Bcrypt.lib
        list(APPEND _socket_libs WS2_32.lib Iphlpapi.lib AdvAPI32.lib Bcrypt.lib)
    elseif(_PLAT_OS STREQUAL "xbone")
        # Based on waf_dynamo_vendor.py: LIB_SOCKET and LINKFLAGS_DLIB.
        list(APPEND _socket_libs Ws2_32.lib Iphlpapi.lib Bcrypt.lib)
    else()
        # Other platforms do not require additional socket libs in waf
    endif()

    if(DEFOLD_PLATFORM_SOCKET_LIBS)
        list(APPEND _socket_libs ${DEFOLD_PLATFORM_SOCKET_LIBS})
    endif()

    if(_socket_libs)
        target_link_libraries(${target} ${DPLS_SCOPE} ${_socket_libs})
    endif()
endfunction()
