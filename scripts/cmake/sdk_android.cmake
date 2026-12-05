defold_log("sdk_android.cmake:")

# Detect Android NDK toolchain from (in order):
# 1) Explicit CMAKE_TOOLCHAIN_FILE or ANDROID_NDK / CMAKE_ANDROID_NDK
# 2) Packaged NDK under ${DEFOLD_SDK_ROOT}/ext/SDKs
# 3) Local Android SDK (Android Studio) via ANDROID_SDK_ROOT / ANDROID_HOME
# 4) Well-known default SDK locations on host OS

set(_ANDROID_TOOLCHAINS "")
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
if(_ANDROID_EXPLICIT_TOOLCHAIN)
    if(NOT EXISTS "${_ANDROID_EXPLICIT_TOOLCHAIN}")
        message(FATAL_ERROR "sdk_android: Android toolchain not found: ${_ANDROID_EXPLICIT_TOOLCHAIN}")
    endif()
    list(APPEND _ANDROID_TOOLCHAINS "${_ANDROID_EXPLICIT_TOOLCHAIN}")
endif()

# Only generated builds need to reconfigure when the pinned NDK is installed.
# The SDK preflight runs this lookup in CMake script mode.
get_property(_android_cmake_role GLOBAL PROPERTY CMAKE_ROLE)
if(_android_cmake_role STREQUAL "PROJECT")
    set(_ndk_glob_options CONFIGURE_DEPENDS)
endif()

# Packaged NDK under DEFOLD_SDK_ROOT
if(NOT _ANDROID_TOOLCHAINS AND DEFINED DEFOLD_SDK_ROOT)
    set(_SDKS_DIR "${DEFOLD_SDK_ROOT}/ext/SDKs")
    file(GLOB _pinned_toolchain ${_ndk_glob_options}
        "${_SDKS_DIR}/android-ndk-r${SDK_VERSION_ANDROID_NDK}/build/cmake/android.toolchain.cmake")
    if(_pinned_toolchain)
        list(APPEND _ANDROID_TOOLCHAINS "${_pinned_toolchain}")
    elseif(EXISTS "${_SDKS_DIR}")
        set(_NDK_TOOLCHAIN_CANDIDATES
            "${_SDKS_DIR}/android-ndk-*/build/cmake/android.toolchain.cmake"
            "${_SDKS_DIR}/android-ndk-*/android.toolchain.cmake"
        )
        foreach(_pat IN LISTS _NDK_TOOLCHAIN_CANDIDATES)
            file(GLOB _matches ${_pat})
            if(_matches)
                list(APPEND _ANDROID_TOOLCHAINS ${_matches})
            endif()
        endforeach()
        if(NOT _ANDROID_TOOLCHAINS)
            message(DEBUG "sdk_android: No packaged Android NDK toolchain found in ${_SDKS_DIR}")
        endif()
    else()
        message(DEBUG "sdk_android: SDKs directory not found: ${_SDKS_DIR}")
    endif()
elseif(NOT DEFINED DEFOLD_SDK_ROOT)
    message(DEBUG "sdk_android: DEFOLD_SDK_ROOT not set; skipping packaged NDK detection")
endif()

# Helper: add toolchains from an Android SDK path
function(_defold_android_sdk_add_toolchains SDK_PATH)
    if(NOT SDK_PATH)
        return()
    endif()
    file(GLOB _pinned_toolchain ${_ndk_glob_options}
        "${SDK_PATH}/ndk/${SDK_VERSION_ANDROID_NDK_REVISION}/build/cmake/android.toolchain.cmake")
    if(_pinned_toolchain)
        set(_ANDROID_TOOLCHAINS "${_pinned_toolchain}" PARENT_SCOPE)
        return()
    endif()
    file(GLOB _ndk_roots
        "${SDK_PATH}/ndk/*"
        "${SDK_PATH}/ndk-bundle"
    )
    foreach(_ndk IN LISTS _ndk_roots)
        if(EXISTS "${_ndk}/build/cmake/android.toolchain.cmake")
            list(APPEND _ANDROID_TOOLCHAINS "${_ndk}/build/cmake/android.toolchain.cmake")
        elseif(EXISTS "${_ndk}/android.toolchain.cmake")
            list(APPEND _ANDROID_TOOLCHAINS "${_ndk}/android.toolchain.cmake")
        endif()
    endforeach()
    set(_ANDROID_TOOLCHAINS "${_ANDROID_TOOLCHAINS}" PARENT_SCOPE)
endfunction()

# Local Android SDK via env vars
if(NOT _ANDROID_TOOLCHAINS)
    if(DEFINED ENV{ANDROID_SDK_ROOT})
        _defold_android_sdk_add_toolchains("$ENV{ANDROID_SDK_ROOT}")
    elseif(DEFINED ENV{ANDROID_HOME})
        _defold_android_sdk_add_toolchains("$ENV{ANDROID_HOME}")
    endif()
endif()

# Well-known default SDK roots
if(NOT _ANDROID_TOOLCHAINS)
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
        _defold_android_sdk_add_toolchains("$ENV{HOME}/Library/Android/sdk")
    elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
        _defold_android_sdk_add_toolchains("$ENV{HOME}/Android/Sdk")
    elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
        if(DEFINED ENV{LOCALAPPDATA})
            _defold_android_sdk_add_toolchains("$ENV{LOCALAPPDATA}/Android/Sdk")
        endif()
        if(DEFINED ENV{APPDATA})
            _defold_android_sdk_add_toolchains("$ENV{APPDATA}/Android/Sdk")
        endif()
    endif()
endif()

# Pick the most recent toolchain file
if(_ANDROID_TOOLCHAINS)
    list(SORT _ANDROID_TOOLCHAINS COMPARE NATURAL)
    list(REVERSE _ANDROID_TOOLCHAINS)
    list(GET _ANDROID_TOOLCHAINS 0 _ANDROID_TOOLCHAIN_FILE)
elseif(_legacy_toolchain AND EXISTS "${_legacy_toolchain}")
    # A standalone NDK supplied to an older build can be outside every discovery location.
    set(_ANDROID_TOOLCHAIN_FILE "${_legacy_toolchain}")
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

    get_filename_component(_toolchain_dir "${_ANDROID_TOOLCHAIN_FILE}" DIRECTORY)
    # Typical path: <ndk_root>/build/cmake/android.toolchain.cmake
    # NDK root is either parent (android.toolchain.cmake in root) or grandparent (build/cmake/...)
    get_filename_component(_ndk_parent "${_toolchain_dir}" DIRECTORY)
    if(EXISTS "${_ndk_parent}/source.properties")
        set(_ANDROID_NDK_ROOT "${_ndk_parent}")
    else()
        get_filename_component(_ndk_grandparent "${_ndk_parent}" DIRECTORY)
        set(_ANDROID_NDK_ROOT "${_ndk_grandparent}")
    endif()

    if(_SDKS_DIR AND _ANDROID_TOOLCHAIN_FILE MATCHES "^${_SDKS_DIR}.*")
    defold_log("sdk_android: Using packaged Android NDK: ${_ANDROID_NDK_ROOT}")
    else()
    defold_log("sdk_android: Using local Android SDK NDK: ${_ANDROID_NDK_ROOT}")
    endif()
    defold_log("sdk_android: Toolchain file: ${_ANDROID_TOOLCHAIN_FILE}")

    if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
        set(CMAKE_TOOLCHAIN_FILE "${_ANDROID_TOOLCHAIN_FILE}" CACHE FILEPATH "Android NDK toolchain file" FORCE)
    endif()
    set(ANDROID_NDK "${_ANDROID_NDK_ROOT}" CACHE PATH "Android NDK root" FORCE)
else()
    message(FATAL_ERROR "sdk_android: Failed to find android.toolchain.cmake in packaged or local Android SDKs")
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
