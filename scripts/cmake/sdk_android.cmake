defold_log("sdk_android.cmake:")

# Detect Android NDK toolchain from (in order):
# 1) Explicit CMAKE_TOOLCHAIN_FILE or ANDROID_NDK / CMAKE_ANDROID_NDK
# 2) Packaged NDK under ${DEFOLD_SDK_ROOT}/ext/SDKs
# 3) Local Android SDK (Android Studio) via ANDROID_SDK_ROOT / ANDROID_HOME
# 4) Well-known default SDK locations on host OS

if(CMAKE_TOOLCHAIN_FILE)
    set(_ANDROID_EXPLICIT_TOOLCHAIN "${CMAKE_TOOLCHAIN_FILE}")
elseif(ANDROID_NDK)
    set(_ANDROID_EXPLICIT_TOOLCHAIN "${ANDROID_NDK}/build/cmake/android.toolchain.cmake")
elseif(CMAKE_ANDROID_NDK)
    set(_ANDROID_EXPLICIT_TOOLCHAIN "${CMAKE_ANDROID_NDK}/build/cmake/android.toolchain.cmake")
endif()

# Both CMAKE_TOOLCHAIN_FILE and ANDROID_NDK survive a configure, even when Defold chose them.
set(_previous_auto_toolchain "${DEFOLD_ANDROID_AUTO_TOOLCHAIN}")
# Older caches did not record who selected the NDK. Only these layouts could have been
# discovered, and Defold never wrote CMAKE_ANDROID_NDK to the cache.
if(NOT DEFINED CACHE{DEFOLD_ANDROID_AUTO_TOOLCHAIN} AND DEFINED CACHE{CMAKE_PROJECT_NAME}
        AND ANDROID_NDK AND "$CACHE{CMAKE_ANDROID_NDK}" STREQUAL ""
        AND CMAKE_TOOLCHAIN_FILE MATCHES "/(ext/SDKs/android-ndk-[^/]+|ndk/[^/]+|ndk-bundle)/(build/cmake/)?android[.]toolchain[.]cmake$")
    set(_legacy_toolchain "${CMAKE_TOOLCHAIN_FILE}")
    set(_previous_auto_toolchain "${_legacy_toolchain}")
endif()
if(_ANDROID_EXPLICIT_TOOLCHAIN STREQUAL _previous_auto_toolchain)
    unset(_ANDROID_EXPLICIT_TOOLCHAIN)
endif()

# Check the installed revision before loading the toolchain. A directory can be
# renamed, and an older packaged NDK must not hide a supported local installation.
string(REGEX MATCH "^[0-9]+" _ndk_min_major "${SDK_VERSION_ANDROID_NDK}")
function(_defold_android_select_ndk)
    set(_best_priority 0)
    foreach(_toolchain IN LISTS ARGN)
        get_filename_component(_root "${_toolchain}" DIRECTORY)
        string(REGEX REPLACE "/build/cmake$" "" _root "${_root}")
        set(_properties "${_root}/source.properties")
        set(_revision_line "")
        if(EXISTS "${_properties}")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_properties}")
            file(STRINGS "${_properties}" _revision_line REGEX "^Pkg[.]Revision[ \t]*=" LIMIT_COUNT 1)
        endif()
        if(NOT _revision_line MATCHES "=[ \t]*(([0-9]+)[.][0-9]+[.][0-9]+)")
            set(_ndk_error "Cannot determine the Android NDK revision from ${_properties}." PARENT_SCOPE)
            continue()
        endif()
        set(_revision "${CMAKE_MATCH_1}")
        set(_major "${CMAKE_MATCH_2}")
        if(_major LESS _ndk_min_major)
            set(_ndk_error "Found Android NDK ${_revision} at ${_root}." PARENT_SCOPE)
            continue()
        endif()

        # Prefer the exact pin, then the latest update of that major, then newer NDKs.
        if(_revision STREQUAL SDK_VERSION_ANDROID_NDK_REVISION)
            set(_priority 3)
        elseif(_major EQUAL _ndk_min_major)
            set(_priority 2)
        else()
            set(_priority 1)
        endif()
        if(_priority GREATER _best_priority OR
                (_priority EQUAL _best_priority AND _revision VERSION_GREATER _best_revision))
            set(_best_priority "${_priority}")
            set(_best_revision "${_revision}")
            set(_ANDROID_TOOLCHAIN_FILE "${_toolchain}" PARENT_SCOPE)
            set(_ANDROID_NDK_ROOT "${_root}" PARENT_SCOPE)
        endif()
    endforeach()
endfunction()

if(_ANDROID_EXPLICIT_TOOLCHAIN)
    if(NOT EXISTS "${_ANDROID_EXPLICIT_TOOLCHAIN}")
        message(FATAL_ERROR "sdk_android: Android toolchain not found: ${_ANDROID_EXPLICIT_TOOLCHAIN}")
    endif()
    _defold_android_select_ndk("${_ANDROID_EXPLICIT_TOOLCHAIN}")
else()
    # The preflight uses script mode, where CONFIGURE_DEPENDS is unavailable.
    get_property(_android_cmake_role GLOBAL PROPERTY CMAKE_ROLE)
    if(_android_cmake_role STREQUAL "PROJECT")
        set(_ndk_glob_options CONFIGURE_DEPENDS)
    endif()

    if(DEFINED DEFOLD_SDK_ROOT)
        set(_sdks_dir "${DEFOLD_SDK_ROOT}/ext/SDKs")
        file(GLOB _toolchains ${_ndk_glob_options}
            "${_sdks_dir}/android-ndk-*/build/cmake/android.toolchain.cmake"
            "${_sdks_dir}/android-ndk-*/android.toolchain.cmake")
        _defold_android_select_ndk(${_toolchains})
    endif()

    set(_sdk_paths "$ENV{ANDROID_SDK_ROOT}" "$ENV{ANDROID_HOME}")
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
        list(APPEND _sdk_paths "$ENV{HOME}/Library/Android/sdk")
    elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
        list(APPEND _sdk_paths "$ENV{HOME}/Android/Sdk")
    elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
        list(APPEND _sdk_paths "$ENV{LOCALAPPDATA}/Android/Sdk" "$ENV{APPDATA}/Android/Sdk")
    endif()
    list(REMOVE_DUPLICATES _sdk_paths)
    foreach(_sdk_path IN LISTS _sdk_paths)
        if(_ANDROID_TOOLCHAIN_FILE)
            break()
        endif()
        if(NOT _sdk_path)
            continue()
        endif()
        file(GLOB _toolchains ${_ndk_glob_options}
            "${_sdk_path}/ndk/*/build/cmake/android.toolchain.cmake"
            "${_sdk_path}/ndk/*/android.toolchain.cmake"
            "${_sdk_path}/ndk-bundle/build/cmake/android.toolchain.cmake"
            "${_sdk_path}/ndk-bundle/android.toolchain.cmake")
        _defold_android_select_ndk(${_toolchains})
    endforeach()

    # A standalone NDK supplied to an older build can be outside every discovery location.
    if(NOT _ANDROID_TOOLCHAIN_FILE AND _legacy_toolchain AND EXISTS "${_legacy_toolchain}")
        _defold_android_select_ndk("${_legacy_toolchain}")
    endif()
endif()

if(EXISTS "${_ANDROID_TOOLCHAIN_FILE}")
    # CMake also caches the compiler and ABI when project() enables the languages.
    if(_previous_auto_toolchain AND NOT _ANDROID_TOOLCHAIN_FILE STREQUAL _previous_auto_toolchain)
        message(FATAL_ERROR
            "The Android NDK toolchain for this build directory changed from\n"
            "  ${_previous_auto_toolchain}\nto\n  ${_ANDROID_TOOLCHAIN_FILE}\n"
            "Rerun the original CMake configure command with --fresh, including any explicit NDK options.")
    endif()
    if(NOT DEFINED CACHE{DEFOLD_ANDROID_AUTO_TOOLCHAIN} AND NOT _legacy_toolchain)
        set(_auto_toolchain "")
        if(NOT _ANDROID_EXPLICIT_TOOLCHAIN)
            set(_auto_toolchain "${_ANDROID_TOOLCHAIN_FILE}")
        endif()
        set(DEFOLD_ANDROID_AUTO_TOOLCHAIN "${_auto_toolchain}" CACHE INTERNAL
            "Android NDK toolchain selected by Defold (empty for explicit overrides)")
    endif()

    defold_log("sdk_android: Using Android NDK: ${_ANDROID_NDK_ROOT}")
    defold_log("sdk_android: Toolchain file: ${_ANDROID_TOOLCHAIN_FILE}")

    if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
        set(CMAKE_TOOLCHAIN_FILE "${_ANDROID_TOOLCHAIN_FILE}" CACHE FILEPATH "Android NDK toolchain file" FORCE)
    endif()
    set(ANDROID_NDK "${_ANDROID_NDK_ROOT}" CACHE PATH "Android NDK root" FORCE)
else()
    if(NOT _ndk_error)
        set(_ndk_error "No Android NDK toolchain found in packaged or local Android SDKs.")
    endif()
    message(FATAL_ERROR "${_ndk_error} "
        "Defold requires Android NDK r${_ndk_min_major} or newer. "
        "Install it with sdkmanager \"ndk;${SDK_VERSION_ANDROID_NDK_REVISION}\" or select a supported NDK.")
endif()


set(_ANDROID_JAR_CANDIDATES)
if(DEFINED DEFOLD_SDK_ROOT)
    file(GLOB _PACKAGED_ANDROID_JARS
        "${DEFOLD_SDK_ROOT}/ext/SDKs/android-sdk-*/platforms/android-${SDK_VERSION_ANDROID_PLATFORM}/android.jar")
    list(APPEND _ANDROID_JAR_CANDIDATES
        "${DEFOLD_SDK_ROOT}/ext/SDKs/android-sdk/platforms/android-${SDK_VERSION_ANDROID_PLATFORM}/android.jar"
        "${DEFOLD_SDK_ROOT}/ext/share/java/android.jar"
        ${_PACKAGED_ANDROID_JARS})
endif()

function(_defold_android_sdk_add_jar SDK_PATH)
    if(NOT EXISTS "${SDK_PATH}" OR NOT DEFINED SDK_VERSION_ANDROID_PLATFORM)
        return()
    endif()

    set(_jar "${SDK_PATH}/platforms/android-${SDK_VERSION_ANDROID_PLATFORM}/android.jar")
    if(EXISTS "${_jar}")
        list(APPEND _ANDROID_JAR_CANDIDATES "${_jar}")
    endif()
    set(_ANDROID_JAR_CANDIDATES "${_ANDROID_JAR_CANDIDATES}" PARENT_SCOPE)
endfunction()

if(DEFINED ENV{ANDROID_SDK_ROOT})
    _defold_android_sdk_add_jar("$ENV{ANDROID_SDK_ROOT}")
elseif(DEFINED ENV{ANDROID_HOME})
    _defold_android_sdk_add_jar("$ENV{ANDROID_HOME}")
endif()

if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    _defold_android_sdk_add_jar("$ENV{HOME}/Library/Android/sdk")
elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    _defold_android_sdk_add_jar("$ENV{HOME}/Android/Sdk")
elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
    if(DEFINED ENV{LOCALAPPDATA})
        _defold_android_sdk_add_jar("$ENV{LOCALAPPDATA}/Android/Sdk")
    endif()
    if(DEFINED ENV{APPDATA})
        _defold_android_sdk_add_jar("$ENV{APPDATA}/Android/Sdk")
    endif()
endif()

foreach(_jar IN LISTS _ANDROID_JAR_CANDIDATES)
    if(EXISTS "${_jar}")
        set(DEFOLD_ANDROID_JAR "${_jar}" CACHE FILEPATH "Android platform android.jar" FORCE)
        break()
    endif()
endforeach()

if(NOT DEFOLD_ANDROID_JAR)
    message(FATAL_ERROR "sdk_android: Failed to find android.jar for Android API ${SDK_VERSION_ANDROID_PLATFORM}")
endif()

defold_log("DEFOLD_ANDROID_JAR: ${DEFOLD_ANDROID_JAR}")

set(_ANDROID_D8_CANDIDATES)
function(_defold_android_sdk_add_d8 SDK_PATH)
    if(NOT EXISTS "${SDK_PATH}")
        return()
    endif()

    find_program(_pinned_d8 NAMES d8 d8.bat d8.cmd d8.exe
        PATHS "${SDK_PATH}/build-tools/${SDK_VERSION_ANDROID_BUILD_TOOLS}"
        NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH NO_CACHE)
    if(_pinned_d8)
        list(APPEND _ANDROID_PINNED_D8 "${_pinned_d8}")
        set(_ANDROID_PINNED_D8 "${_ANDROID_PINNED_D8}" PARENT_SCOPE)
        return()
    endif()
    file(GLOB _d8_tools
        "${SDK_PATH}/build-tools/*/d8"
        "${SDK_PATH}/build-tools/*/d8.bat"
        "${SDK_PATH}/build-tools/*/d8.cmd"
        "${SDK_PATH}/build-tools/*/d8.exe"
        "${SDK_PATH}/cmdline-tools/*/bin/d8"
        "${SDK_PATH}/cmdline-tools/*/bin/d8.bat"
        "${SDK_PATH}/cmdline-tools/*/bin/d8.cmd"
        "${SDK_PATH}/cmdline-tools/*/bin/d8.exe")
    list(APPEND _ANDROID_D8_CANDIDATES ${_d8_tools})
    set(_ANDROID_D8_CANDIDATES "${_ANDROID_D8_CANDIDATES}" PARENT_SCOPE)
endfunction()

if(DEFINED DEFOLD_SDK_ROOT)
    _defold_android_sdk_add_d8("${DEFOLD_SDK_ROOT}/ext/SDKs/android-sdk")
endif()
if(DEFINED ENV{ANDROID_SDK_ROOT})
    _defold_android_sdk_add_d8("$ENV{ANDROID_SDK_ROOT}")
endif()
if(DEFINED ENV{ANDROID_HOME})
    _defold_android_sdk_add_d8("$ENV{ANDROID_HOME}")
endif()

if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    _defold_android_sdk_add_d8("$ENV{HOME}/Library/Android/sdk")
elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    _defold_android_sdk_add_d8("$ENV{HOME}/Android/Sdk")
elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
    if(DEFINED ENV{LOCALAPPDATA})
        _defold_android_sdk_add_d8("$ENV{LOCALAPPDATA}/Android/Sdk")
    endif()
    if(DEFINED ENV{APPDATA})
        _defold_android_sdk_add_d8("$ENV{APPDATA}/Android/Sdk")
    endif()
endif()

if(_ANDROID_PINNED_D8)
    list(GET _ANDROID_PINNED_D8 0 DEFOLD_ANDROID_D8)
elseif(_ANDROID_D8_CANDIDATES)
    list(SORT _ANDROID_D8_CANDIDATES COMPARE NATURAL)
    list(REVERSE _ANDROID_D8_CANDIDATES)
    list(GET _ANDROID_D8_CANDIDATES 0 DEFOLD_ANDROID_D8)
else()
    find_program(DEFOLD_ANDROID_D8 NAMES d8 d8.bat d8.cmd)
endif()

if(NOT DEFOLD_ANDROID_D8)
    message(FATAL_ERROR "sdk_android: Failed to find d8 in Android SDK build-tools")
endif()
set(DEFOLD_ANDROID_D8 "${DEFOLD_ANDROID_D8}" CACHE FILEPATH "Android d8 executable" FORCE)
defold_log("DEFOLD_ANDROID_D8: ${DEFOLD_ANDROID_D8}")

set(ANDROID_NATIVE_API_LEVEL ${SDK_VERSION_ANDROID_API_LEVEL} CACHE STRING "Android API Level" FORCE)
if(TARGET_PLATFORM MATCHES "arm64-android")
    set(ANDROID_ABI "arm64-v8a" CACHE STRING "Android ABI" FORCE)
    set(ANDROID_TOOLCHAIN "aarch64-linux-android${ANDROID_NATIVE_API_LEVEL}-clang" CACHE STRING "Android Toolchain" FORCE)

elseif(TARGET_PLATFORM MATCHES "x86_64-android")
    set(ANDROID_ABI "x86_64" CACHE STRING "Android ABI" FORCE)
    set(ANDROID_TOOLCHAIN "x86_64-linux-android${ANDROID_NATIVE_API_LEVEL}-clang" CACHE STRING "Android Toolchain" FORCE)

else()
    set(ANDROID_ABI "armeabi-v7a" CACHE STRING "Android ABI" FORCE)
    # Use the canonical Clang triplet for 32-bit ARM
    set(ANDROID_TOOLCHAIN "armv7a-linux-androideabi${ANDROID_NATIVE_API_LEVEL}-clang" CACHE STRING "Android Toolchain" FORCE)
    # Match the Waf build. The Android CMake toolchain defaults armeabi-v7a to Thumb mode,
    # but Defold's armv7 flags have historically built ARM mode code.
    set(ANDROID_ARM_MODE "arm" CACHE STRING "Android ARM instruction mode" FORCE)
    set(CMAKE_ANDROID_ARM_MODE TRUE CACHE BOOL "Use ARM mode for armeabi-v7a" FORCE)

endif()

defold_log("ANDROID_ABI: ${ANDROID_ABI}")
defold_log("ANDROID_NATIVE_API_LEVEL: ${ANDROID_NATIVE_API_LEVEL}")
defold_log("ANDROID_TOOLCHAIN: ${ANDROID_TOOLCHAIN}")

# the NDK toolchain uses cmake 3.6
set(CMAKE_WARN_DEPRECATED OFF CACHE BOOL "" FORCE)
include(${CMAKE_TOOLCHAIN_FILE})
