#!/usr/bin/env python
"""
The idea is to be able to use locally installed tools if wanted, or rely on prebuilt packages
The order of priority is:
* Packages in tmp/dynamo_home
* Local packages on the host machine
"""

import os
import sys
import log
import run
import re
import platform
import json
import shutil
import subprocess
from collections import defaultdict
from pathlib import Path

DYNAMO_HOME=os.environ.get('DYNAMO_HOME', os.path.join(os.getcwd(), 'tmp', 'dynamo_home'))

SDK_ROOT=os.path.join(DYNAMO_HOME, 'ext', 'SDKs')

## **********************************************************************************************
# Editor

# If you update editor JDK version, don't forget to update it here too:
# - /editor/bundle-resources/config at "launcher.jdk" key
# - /editor/src/clj/editor/updater.clj, `protected-dirs` let binding
# ci/cache_key.py reads this constant. If its name or assignment structure
# changes, check and update that script as needed.
VERSION_EDITOR_JDK="25.0.4.1+1"

## **********************************************************************************************
# Darwin

# A list of minimum versions here: https://developer.apple.com/support/xcode/

VERSION_XCODE="27.1" # Also used to name the packaged toolchain
VERSION_XCODE_CLANG="21.0.0"
VERSION_MACOSX="27.0"
VERSION_IPHONEOS="27.1"
VERSION_IPHONESIMULATOR="27.1"
MACOS_ASAN_PATH="usr/lib/clang/%s/lib/darwin/libclang_rt.asan_osx_dynamic.dylib"

# NOTE: Minimum iOS-version is also specified in Info.plist-files
# (MinimumOSVersion and perhaps DTPlatformVersion)
VERSION_IPHONEOS_MIN="15.0"
# Xcode 27.1 Deployment Targets changed https://developer.apple.com/xcode/system-requirements
VERSION_MACOSX_MIN="12.0"

# Xcode 27.1 ships Swift 6.4 but retains the swift-6.2 runtime library directory.
SWIFT_VERSION="6.2"

VERSION_LINUX_CLANG="20.1.8"
## **********************************************************************************************
# Android

ANDROID_NDK_VERSION = '30'  # The packaged NDK major is also the minimum for local builds.
ANDROID_NDK_REVISION = '30.0.16248370'
# SDK Manager platform, including the minor release. The app target is an integer in meta.properties.
ANDROID_SDK_PLATFORM = '37.2'
ANDROID_PACKAGE = f'android-{ANDROID_SDK_PLATFORM}'
ANDROID_BUILD_TOOLS_VERSION = '37.0.0'
ANDROID_NDK_API_VERSION = '21' # Android 5.0

## **********************************************************************************************
# Win32

# The version we have prepackaged
# ci/cache_key.py reads these version constants. If their names or assignment
# structure changes, check and update that script as needed.
VERSION_WINDOWS_SDK="10.0.28000.0"
VISUAL_STUDIO_VERSION="2026"
VERSION_WINDOWS_MSVC="14.51.36231"
PACKAGES_WIN32_TOOLCHAIN=f"Microsoft-Visual-Studio-{VISUAL_STUDIO_VERSION}-{VERSION_WINDOWS_MSVC}"
PACKAGES_WIN32_SDK=f"WindowsKits-{VERSION_WINDOWS_SDK}"

## **********************************************************************************************
# Emscripten

EMSCRIPTEN_VERSION_STR  =  "4.0.6"
EMSCRIPTEN_SDK          = f"sdk-{EMSCRIPTEN_VERSION_STR}-64bit"
PACKAGES_EMSCRIPTEN_SDK = f"emsdk-{EMSCRIPTEN_VERSION_STR}"

## **********************************************************************************************
## used by build.py

PACKAGES_IOS_SDK="iPhoneOS%s.sdk" % VERSION_IPHONEOS
PACKAGES_IOS_SIMULATOR_SDK="iPhoneSimulator%s.sdk" % VERSION_IPHONESIMULATOR
PACKAGES_MACOS_SDK="MacOSX%s.sdk" % VERSION_MACOSX
PACKAGES_XCODE_TOOLCHAIN="XcodeDefault%s.xctoolchain" % VERSION_XCODE

## **********************************************************************************************

# The "pattern" is the path relative to the tmp/dynamo/ext/SDKs/ folder

defold_info = defaultdict(defaultdict)
defold_info['xcode']['version'] = VERSION_XCODE
defold_info['xcode']['pattern'] = PACKAGES_XCODE_TOOLCHAIN
defold_info['xcode-clang']['version'] = VERSION_XCODE_CLANG
defold_info['arm64-ios']['version'] = VERSION_IPHONEOS
defold_info['arm64-ios']['pattern'] = PACKAGES_IOS_SDK
defold_info['arm64_sim-ios']['version'] = VERSION_IPHONESIMULATOR
defold_info['arm64_sim-ios']['pattern'] = PACKAGES_IOS_SIMULATOR_SDK
defold_info['x86_64-macos']['version'] = VERSION_MACOSX
defold_info['x86_64-macos']['pattern'] = PACKAGES_MACOS_SDK
defold_info['arm64-macos']['version'] = VERSION_MACOSX
defold_info['arm64-macos']['pattern'] = PACKAGES_MACOS_SDK

defold_info['x86_64-win32']['version'] = VERSION_WINDOWS_SDK
defold_info['x86_64-win32']['pattern'] = "Win32/%s" % PACKAGES_WIN32_TOOLCHAIN

defold_info['win10sdk']['version'] = VERSION_WINDOWS_SDK
defold_info['win10sdk']['pattern'] = "Win32/%s" % PACKAGES_WIN32_SDK

## **********************************************************************************************

def log_verbose(verbose, msg):
    if verbose:
        log.log(msg)

def _get_latest_version_from_folders(path, replace_patterns=[]):
    dirs = [x for x in os.listdir(path)]
    return _get_latest_version_from_list(dirs, replace_patterns)

def _parse_folder_version(s, replace_patterns=[]):
    for pattern, replace in replace_patterns:
        s = s.replace(pattern, replace)
    # handle -ext to fix Android versions like android-34-ext12
    if '-ext' in s:
        s = re.sub(r'-ext\d+$', '', s)
    # skip anything that isn't a plain numeric version, e.g. the preview platforms
    # 'android-37.2-beta2' or named releases like 'android-Baklava'
    if not re.match(r'^\d+(\.\d+)*$', s):
        return None
    return tuple(int(token) for token in s.split('.'))

def _sort_versions(entries, replace_patterns=[]):
    versions = [(_parse_folder_version(x, replace_patterns), x) for x in entries]
    versions = [x for x in versions if x[0] is not None]
    return [x[1] for x in sorted(versions, reverse=True)]

def _get_latest_version_from_list(entries, replace_patterns=[]):
    entries = _sort_versions(entries, replace_patterns)
    if len(entries) == 0:
        return None
    return entries[0]

def _get_version_major_prefix(version):
    match = re.match(r'^(\d+)', version)
    if match:
        return match.group(1)
    return version

def _sort_version_strings(values):
    return _sort_versions(values)

def _get_host_exe_suffix():
    if sys.platform == 'win32':
        return '.exe'
    return ''

class SDKException(Exception):
    pass

## **********************************************************************************************
## DARWIN


def _convert_darwin_platform(platform):
    if platform in ('x86_64-macos','arm64-macos'):
        return 'macosx'
    if platform in ('arm64-ios',):
        return 'iphoneos'
    if platform in ('arm64_sim-ios',):
        return 'iphonesimulator'
    return 'unknown'

def _get_xcode_local_path():
    return run.shell_command('xcode-select -print-path')

# "xcode-select -print-path" will give you "/Applications/Xcode.app/Contents/Developer"
def get_local_darwin_toolchain_path():
    default_path = '%s/Toolchains/XcodeDefault.xctoolchain' % _get_xcode_local_path()
    if os.path.exists(default_path):
        return default_path
    return '/Library/Developer/CommandLineTools'

def get_local_darwin_toolchain_version():
    if not os.path.exists('/usr/bin/xcodebuild'):
        return VERSION_XCODE
    # Xcode 14.2
    # Build version 14C18
    xcode_version_full = run.shell_command('/usr/bin/xcodebuild -version')
    xcode_version_lines = xcode_version_full.split("\n")
    xcode_version = xcode_version_lines[0].split()[1].strip()
    return xcode_version

def get_local_darwin_clang_version():
    # Apple clang version 14.0.0 (clang-1400.0.29.202)
    # Target: x86_64-apple-darwin22.3.0
    version_full = run.shell_command('clang --version')
    version_lines = version_full.split("\n")
    version = version_lines[0].split()[3].strip()
    return version

def get_local_darwin_sdk_path(platform):
    return run.shell_command('xcrun -f --sdk %s --show-sdk-path' % _convert_darwin_platform(platform)).strip()

def get_local_darwin_sdk_version(platform):
    return run.shell_command('xcrun -f --sdk %s --show-sdk-platform-version' % _convert_darwin_platform(platform)).strip()


## **********************************************************************************************
## Android

def get_android_sdk_path(root):
    path = os.path.join(root, "android-sdk")
    if not os.path.exists(path):
        raise SDKException(f"Path {path} not found")
    return path

def _select_android_ndk(paths, root):
    # Match sdk_android.cmake, including renamed installations and side-by-side updates.
    minimum = int(_get_version_major_prefix(ANDROID_NDK_VERSION))
    candidates = []
    reason = f"No Android NDK found in {root}."
    for path in paths:
        if not path.is_dir():
            continue
        properties = path / 'source.properties'
        try:
            contents = properties.read_text(encoding='utf-8')
        except OSError as error:
            reason = f"Cannot read {properties}: {error.strerror}."
            continue
        match = re.search(r'^Pkg\.Revision\s*=\s*(\d+\.\d+\.\d+)', contents, re.MULTILINE)
        if not match:
            reason = f"Cannot determine the Android NDK revision from {properties}."
            continue
        revision = match.group(1)
        version = _parse_folder_version(revision)
        candidates.append((revision == ANDROID_NDK_REVISION, version[0] == minimum, version, path))

    if candidates:
        _, _, version, path = max(candidates)
        if version[0] >= minimum:
            return str(path)
        reason = f"Found Android NDK {'.'.join(map(str, version))} at {path}."
    raise SDKException(f'{reason} Defold requires Android NDK r{minimum} or newer. '
                       f'Install it with sdkmanager "ndk;{ANDROID_NDK_REVISION}" or select a supported NDK.')

def get_android_ndk_path(root):
    return _select_android_ndk(Path(root).glob('android-ndk-*'), root)

def get_android_build_tools_path(root):
    sdkfolder = get_android_sdk_path(root)
    path = os.path.join(sdkfolder, "build-tools", ANDROID_BUILD_TOOLS_VERSION)
    if not os.path.exists(path):
        raise SDKException(f"Path {path} not found")
    return path

def get_android_jar_path(root):
    sdkfolder = get_android_sdk_path(root)
    path = os.path.join(sdkfolder, 'platforms', ANDROID_PACKAGE, 'android.jar')
    if not os.path.exists(path):
        raise SDKException(f"Path {path} not found")
    return path


def get_android_local_sdk_path(verbose=False):
    path = os.environ.get('ANDROID_SDK_ROOT') or os.environ.get('ANDROID_HOME')
    if path is None:
        log_verbose(verbose, "  No ANDROID_SDK_ROOT or ANDROID_HOME detected")

        # on macOS, it doesn't set an environment variable
        if sys.platform == 'darwin':
            path = os.path.expanduser('~/Library/Android/sdk')
        elif sys.platform == 'win32':
            path = os.path.expandvars('${LOCALAPPDATA}/Android/Sdk')
        elif sys.platform == 'linux':
            path = os.path.expanduser('~/Android/Sdk')

        if path is not None:
            path = os.path.normpath(path)

    if path and os.path.exists(path):
        log_verbose(verbose, f"  Detected sdk path {path}")
        return path

    raise SDKException(f"Path {path} not found")

def get_android_local_ndk_path(platform, verbose=False):
    sdk_root = Path(get_android_local_sdk_path(verbose))
    return _select_android_ndk([*sdk_root.glob('ndk/*'), sdk_root / 'ndk-bundle'], sdk_root)

def get_android_local_build_tools_path(platform):
    path = get_android_local_sdk_path()
    build_tools_path = os.path.join(path, 'build-tools')
    if not os.path.exists(build_tools_path):
        raise SDKException(f"  Failed to find {build_tools_path}")

    # prefer the version pinned by the build scripts, the same one the packaged sdk uses
    path = os.path.join(build_tools_path, ANDROID_BUILD_TOOLS_VERSION)
    if os.path.exists(path):
        return path

    version = _get_latest_version_from_folders(build_tools_path)
    if not version:
        raise SDKException(f"  No build tools versions installed in {build_tools_path}")
    return os.path.join(build_tools_path, version)

def get_android_local_sdk_version(platform):
    return os.path.basename(get_android_local_build_tools_path(platform))

def get_android_local_jar_path(verbose=False):
    sdkfolder = get_android_local_sdk_path()
    platforms_folder = os.path.join(sdkfolder, 'platforms')

    # prefer the api level pinned by the build scripts, the same one the packaged sdk uses
    path = os.path.join(platforms_folder, ANDROID_PACKAGE, 'android.jar')
    if os.path.exists(path):
        log_verbose(verbose, f"  Detected android jar {path}")
        return path

    android_version = _get_latest_version_from_folders(platforms_folder, [('android-', '')])
    if not android_version:
        raise SDKException(f"  No android platforms installed in {platforms_folder}")
    path = os.path.join(platforms_folder, android_version, 'android.jar')
    if not os.path.exists(path):
        raise SDKException(f"Path {path} not found")
    return path

def get_android_bintools_path(ndk, platform):
    ndk_os = 'linux'
    if sys.platform == 'darwin':
        ndk_os = 'darwin'
    elif sys.platform == 'win32':
        ndk_os = 'windows'
    return f'{ndk}/toolchains/llvm/prebuilt/{ndk_os}-x86_64/bin'

def get_android_clang_name(platform, api_version):
    if platform == 'arm64-android':
        return f'aarch64-linux-android{api_version}-clang'
    elif platform == 'x86_64-android':
        return f'x86_64-linux-android{api_version}-clang'
    else:
        return f'armv7a-linux-androideabi{api_version}-clang'


## **********************************************************************************************

# Linux

_is_wsl = None
_local_compiler_info = None

def is_wsl():
    global _is_wsl
    if _is_wsl is not None:
        return _is_wsl

    """ Checks if we're running on native Linux on in WSL """
    _is_wsl = False
    if 'Linux' == platform.system():
        with open("/proc/version") as f:
            data = f.read()
            _is_wsl = "Microsoft" in data
    return _is_wsl

def _get_compiler_root_from_path(path):
    substr = '/bin'
    if substr in path:
        i = path.find(substr)
        return path[:i]
    return None

def _get_local_compiler_info():
    global _local_compiler_info
    if _local_compiler_info is not None:
        return _local_compiler_info

    compiler_path = shutil.which('clang++')
    if compiler_path is not None:
        _local_compiler_info = {
            'name': 'clang++',
            'path': compiler_path,
            'root': _get_compiler_root_from_path(compiler_path),
            'version': run.shell_command('clang++ -dumpversion').strip(),
        }
        return _local_compiler_info

    compiler_path = shutil.which('g++')
    if compiler_path is not None:
        _local_compiler_info = {
            'name': 'g++',
            'path': compiler_path,
            'root': _get_compiler_root_from_path(compiler_path),
            'version': run.shell_command('g++ -dumpversion').strip(),
        }
        return _local_compiler_info

    _local_compiler_info = {}
    return _local_compiler_info

def get_local_compiler_from_bash():
    info = _get_local_compiler_info()
    return info.get('name', None)

def get_local_compiler_path():
    info = _get_local_compiler_info()
    return info.get('root', None)

def get_local_compiler_version():
    info = _get_local_compiler_info()
    return info.get('version', None)


## **********************************************************************************************

# Windows

windows_info = None
windows_info_error = None
windows_info_trace = None

def _fatal(msg):
    print("sdk.py: %s" % msg)
    sys.exit(1)

def _run_windows_command(args):
    try:
        process = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding='utf-8', errors='replace', check=True)
        return process.stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return None

def _get_local_vswhere_installations():
    vswhere_path = _get_local_vswhere_path()
    if not vswhere_path:
        return []

    output = _run_windows_command([
        vswhere_path,
        '-utf8',
        '-products', '*',
        '-format', 'json',
    ])
    if not output:
        return []

    try:
        installations = json.loads(output)
    except ValueError:
        return []

    if not isinstance(installations, list):
        return []

    def _version_key(installation):
        version = installation.get('installationVersion', '')
        if not version:
            return ()
        return tuple(int(token) for token in version.split('.'))

    return sorted(installations, key=_version_key, reverse=True)

def _get_common_visual_studio_roots():
    roots = []
    for base in filter(None, [os.environ.get('ProgramFiles'), os.environ.get('ProgramFiles(x86)')]):
        for year in ('18', '2026', '2022'):
            for edition in ('BuildTools', 'Community', 'Professional', 'Enterprise'):
                installation_root = os.path.join(base, 'Microsoft Visual Studio', year, edition)
                if os.path.exists(installation_root):
                    roots.append(os.path.normpath(installation_root))

    deduped = []
    for root in roots:
        if root not in deduped:
            deduped.append(root)
    return deduped

def _get_local_vswhere_path():
    candidates = []

    program_files_x86 = os.environ.get('ProgramFiles(x86)')
    if program_files_x86:
        candidates.append(os.path.join(program_files_x86, 'Microsoft Visual Studio', 'Installer', 'vswhere.exe'))

    program_files = os.environ.get('ProgramFiles')
    if program_files:
        candidates.append(os.path.join(program_files, 'Microsoft Visual Studio', 'Installer', 'vswhere.exe'))

    which = shutil.which('vswhere.exe') or shutil.which('vswhere')
    if which:
        candidates.append(which)

    for candidate in candidates:
        if candidate and os.path.exists(candidate):
            return os.path.normpath(candidate)
    return None

def _get_windows_sdk_root():
    for key in ('WindowsSdkDir', 'WindowsSDKDir'):
        value = os.environ.get(key)
        if value and os.path.exists(value):
            return os.path.normpath(value)

    try:
        import winreg

        access_modes = [0]
        for access_name in ('KEY_WOW64_32KEY', 'KEY_WOW64_64KEY'):
            access_mode = getattr(winreg, access_name, None)
            if access_mode is not None:
                access_modes.append(access_mode)

        for access_mode in access_modes:
            try:
                key = winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r'SOFTWARE\Microsoft\Windows Kits\Installed Roots', 0, winreg.KEY_READ | access_mode)
                value = winreg.QueryValueEx(key, 'KitsRoot10')[0]
                key.Close()
                if value and os.path.exists(value):
                    return os.path.normpath(value)
            except OSError:
                pass
    except ImportError:
        pass

    program_files_x86 = os.environ.get('ProgramFiles(x86)')
    if program_files_x86:
        candidate = os.path.join(program_files_x86, 'Windows Kits', '10')
        if os.path.exists(candidate):
            return os.path.normpath(candidate)

    program_files = os.environ.get('ProgramFiles')
    if program_files:
        candidate = os.path.join(program_files, 'Windows Kits', '10')
        if os.path.exists(candidate):
            return os.path.normpath(candidate)

    return None

def _get_windows_sdk_version(sdk_root):
    include_root = os.path.join(sdk_root, 'Include')
    if not os.path.isdir(include_root):
        return None

    versions = []
    for version in os.listdir(include_root):
        version_root = os.path.join(include_root, version)
        if not os.path.isdir(version_root):
            continue
        if not re.match(r'^\d+(\.\d+)+$', version):
            continue

        required_paths = [
            os.path.join(version_root, 'ucrt'),
            os.path.join(version_root, 'winrt'),
            os.path.join(version_root, 'um'),
            os.path.join(version_root, 'shared'),
            os.path.join(sdk_root, 'Lib', version, 'ucrt'),
            os.path.join(sdk_root, 'Lib', version, 'um'),
            os.path.join(sdk_root, 'bin', version),
        ]
        if all(os.path.exists(path) for path in required_paths):
            versions.append(version)

    if not versions:
        return None

    env_version = os.environ.get('WindowsSdkVersion') or os.environ.get('UCRTVersion')
    if env_version:
        env_version = env_version.rstrip('\\/')
        if env_version in versions:
            return env_version

    return _sort_version_strings(versions)[0]

def _get_windows_msvc_root(installation_root):
    msvc_root = os.path.join(installation_root, 'VC', 'Tools', 'MSVC')
    if not os.path.isdir(msvc_root):
        return None, None

    versions = [version for version in os.listdir(msvc_root)
                if os.path.isdir(os.path.join(msvc_root, version)) and re.match(r'^\d+(\.\d+)+$', version)]
    if not versions:
        return None, None

    for version in _sort_version_strings(versions):
        vs_root = os.path.join(msvc_root, version)
        required_paths = [
            os.path.join(vs_root, 'include'),
            os.path.join(vs_root, 'lib'),
            os.path.join(vs_root, 'bin'),
        ]
        if all(os.path.exists(path) for path in required_paths):
            return os.path.normpath(vs_root), version

    return None, None

def _get_windows_llvm_bin_dir(installation_root):
    llvm_bin_dir = os.path.join(installation_root, 'VC', 'Tools', 'Llvm', 'bin')
    clang = os.path.join(llvm_bin_dir, 'clang.exe')
    clangpp = os.path.join(llvm_bin_dir, 'clang++.exe')
    if os.path.isdir(llvm_bin_dir) and os.path.exists(clang) and os.path.exists(clangpp):
        return os.path.normpath(llvm_bin_dir)
    return None

def _get_windows_visual_studio_year(installation=None, installation_root=None):
    if installation:
        for value in (
            installation.get('displayName', ''),
            (installation.get('catalog') or {}).get('productLineVersion', ''),
        ):
            match = re.search(r'\b(20\d{2})\b', str(value))
            if match:
                return match.group(1)

    if installation_root:
        for part in os.path.normpath(installation_root).split(os.sep):
            if re.match(r'^20\d{2}$', part):
                return part

        # Visual Studio 2026 uses the major version in the installation path.
        major_to_year = {
            '18': '2026',
            '17': '2022'
        }
        for part in os.path.normpath(installation_root).split(os.sep):
            if part in major_to_year:
                return major_to_year[part]

    return None

def _log_windows_detection_trace(verbose):
    global windows_info_trace

    if not verbose or windows_info_trace is None:
        return

    trace = windows_info_trace
    log_verbose(verbose, f"  vswhere.exe: {trace.get('vswhere_path')}")

    installations = trace.get('vswhere_installations', [])
    if installations:
        log_verbose(verbose, "  vswhere installations:")
        for installation_root in installations:
            log_verbose(verbose, f"    {installation_root}")
    else:
        log_verbose(verbose, "  vswhere installations: none")

    candidate_roots = trace.get('candidate_roots', [])
    if candidate_roots:
        log_verbose(verbose, "  Visual Studio candidate roots:")
        for installation_root in candidate_roots:
            log_verbose(verbose, f"    {installation_root}")
    else:
        log_verbose(verbose, "  Visual Studio candidate roots: none")

    log_verbose(verbose, f"  Selected Visual Studio installation: {trace.get('installation_root')}")
    log_verbose(verbose, f"  Selected Visual Studio year: {trace.get('vs_year')}")
    log_verbose(verbose, f"  Selected MSVC root: {trace.get('vs_root')}")
    log_verbose(verbose, f"  Selected MSVC version: {trace.get('vs_version')}")
    log_verbose(verbose, f"  Visual Studio LLVM bin dir: {trace.get('llvm_bin_dir')}")
    log_verbose(verbose, f"  Windows SDK root: {trace.get('sdk_root')}")
    log_verbose(verbose, f"  Windows SDK version: {trace.get('sdk_version')}")

def _detect_windows_local_sdk(platform='x86_64-win32', verbose=False):
    global windows_info
    global windows_info_error
    global windows_info_trace

    if windows_info is not None:
        _log_windows_detection_trace(verbose)
        return windows_info, None

    if windows_info_error is not None:
        _log_windows_detection_trace(verbose)
        return None, windows_info_error

    if sys.platform != 'win32':
        windows_info_error = 'Local Visual Studio detection is only supported on Windows.'
        windows_info_trace = {
            'vswhere_path': None,
            'vswhere_installations': [],
            'candidate_roots': [],
            'vs_root': None,
            'vs_version': None,
            'sdk_root': None,
            'sdk_version': None,
        }
        _log_windows_detection_trace(verbose)
        return None, windows_info_error

    vswhere_path = _get_local_vswhere_path()
    vswhere_installations = []
    vswhere_installations_by_root = {}
    installation_roots = []
    for installation in _get_local_vswhere_installations():
        installation_root = installation.get('installationPath')
        if installation_root:
            installation_root = os.path.normpath(installation_root)
            vswhere_installations.append(installation_root)
            vswhere_installations_by_root[installation_root] = installation
            installation_roots.append(installation_root)

    for installation_root in _get_common_visual_studio_roots():
        if installation_root not in installation_roots:
            installation_roots.append(installation_root)

    selected_installation_root = None
    vs_root = None
    vs_version = None
    for installation_root in installation_roots:
        vs_root, vs_version = _get_windows_msvc_root(installation_root)
        if vs_root:
            selected_installation_root = installation_root
            break

    sdk_root = _get_windows_sdk_root()
    sdk_version = _get_windows_sdk_version(sdk_root) if sdk_root else None
    llvm_bin_dir = _get_windows_llvm_bin_dir(selected_installation_root) if selected_installation_root else None
    vs_year = _get_windows_visual_studio_year(vswhere_installations_by_root.get(selected_installation_root), selected_installation_root)

    windows_info_trace = {
        'vswhere_path': vswhere_path,
        'vswhere_installations': vswhere_installations,
        'candidate_roots': installation_roots,
        'installation_root': selected_installation_root,
        'vs_year': vs_year,
        'vs_root': vs_root,
        'vs_version': vs_version,
        'llvm_bin_dir': llvm_bin_dir,
        'sdk_root': sdk_root,
        'sdk_version': sdk_version,
    }
    _log_windows_detection_trace(verbose)

    errors = []
    if not installation_roots:
        errors.append('Visual Studio was not found. Install Visual Studio Community or Build Tools with Desktop development with C++.')
    elif not vs_root:
        errors.append('Visual Studio was found, but the MSVC C++ toolchain is missing. Install the MSVC build tools component.')

    if not sdk_root:
        errors.append('Windows Kits 10 was not found. Install the Windows 10 SDK component.')
    elif not sdk_version:
        errors.append(f"Windows Kits 10 was found at '{sdk_root}', but no usable SDK version was found under Include/Lib/bin.")

    if errors:
        windows_info_error = '\n'.join(errors)
        return None, windows_info_error

    windows_info = get_windows_info(vs_root, vs_version, sdk_root, sdk_version, platform, llvm_bin_dir)
    windows_info['vs_year'] = vs_year
    return windows_info, None

def win_locale_vswhere(platform='x86_64-win32'):
    info, _ = _detect_windows_local_sdk(platform)
    return info

def get_windows_include_dirs(vs_root, sdk_includes_root):
    includes = [os.path.join(vs_root,'include'),
                os.path.join(vs_root,'atlmfc','include'),
                os.path.join(sdk_includes_root,'ucrt'),
                os.path.join(sdk_includes_root,'winrt'),
                os.path.join(sdk_includes_root,'um'),
                os.path.join(sdk_includes_root,'shared')]

    for x in includes:
        if not os.path.exists(x):
            _fatal("Path does not exist: %s" % x)

    return ','.join(includes)

def get_windows_lib_dirs(vs_root, sdk_libs_root, arch):
    libdirs = [ os.path.join(vs_root,'lib',arch),
                os.path.join(vs_root,'atlmfc','lib',arch),
                os.path.join(sdk_libs_root,'ucrt',arch),
                os.path.join(sdk_libs_root,'um',arch)]

    for x in libdirs:
        if not os.path.exists(x):
            _fatal("Path does not exist: %s" % x)

    return ','.join(libdirs)

def get_windows_bin_dirs(vs_root, sdk_bin_root, arch, extra_bin_dirs=None):
    bindirs = [ os.path.join(vs_root,'bin', 'Host%s'%arch, arch),
                os.path.join(sdk_bin_root, arch)]

    if extra_bin_dirs:
        bindirs.extend(extra_bin_dirs)

    for x in bindirs:
        if not os.path.exists(x):
            _fatal("Path does not exist: %s" % x)

    return ','.join(bindirs)

def get_windows_info(vs_root, vs_version, sdk_root, sdk_version, platform, llvm_bin_dir=None):
    arch = 'x64'

    sdk_includes_root = os.path.join(sdk_root, 'Include', sdk_version)
    sdk_libs_root = os.path.join(sdk_root, 'Lib', sdk_version)
    sdk_bin_root = os.path.join(sdk_root, 'bin', sdk_version)

    includes = get_windows_include_dirs(vs_root, sdk_includes_root)
    lib_paths = get_windows_lib_dirs(vs_root, sdk_libs_root, arch)
    extra_bin_dirs = []
    if llvm_bin_dir:
        extra_bin_dirs.append(llvm_bin_dir)
    bin_paths = get_windows_bin_dirs(vs_root, sdk_bin_root, arch, extra_bin_dirs)

    info = {}
    info['sdk_root'] = sdk_root
    info['sdk_version'] = sdk_version
    info['includes'] = includes
    info['lib_paths'] = lib_paths
    info['bin_paths'] = bin_paths
    info['llvm_bin_dir'] = llvm_bin_dir
    info['vs_root'] = vs_root
    info['vs_version'] = vs_version
    return info


def get_windows_local_sdk_info(platform):
    info, _ = _detect_windows_local_sdk(platform)
    return info


def get_windows_packaged_sdk_info(sdkdir, platform):
    global windows_info
    if windows_info is not None:
        return windows_info

    # We return these mappings in a format that the waf tools would have returned (if they worked, and weren't very very slow)
    msvcdir = os.path.join(sdkdir, 'Win32', 'MicrosoftVisualStudio14.0')
    windowskitsdir = os.path.join(sdkdir, 'Win32', 'WindowsKits')

    arch = 'x64'

    # Since the programs(Windows!) can update, we do this dynamically to find the correct version
    ucrt_dirs = [ x for x in os.listdir(os.path.join(windowskitsdir,'10','Include'))]
    ucrt_dirs = [ x for x in ucrt_dirs if x.startswith('10.0')]
    ucrt_dirs.sort(key=lambda x: int((x.split('.'))[2]))
    ucrt_version = ucrt_dirs[-1]
    if not ucrt_version.startswith('10.0'):
        conf.fatal("Unable to determine ucrt version: '%s'" % ucrt_version)

    msvc_version = [x for x in os.listdir(os.path.join(msvcdir,'VC','Tools','MSVC'))]
    msvc_version = [x for x in msvc_version if x.startswith('14.')]
    msvc_version.sort(key=lambda x: map(int, x.split('.')))
    msvc_version = msvc_version[-1]
    if not msvc_version.startswith('14.'):
        conf.fatal("Unable to determine msvc version: '%s'" % msvc_version)

    msvc_path = (os.path.join(msvcdir,'VC', 'Tools', 'MSVC', msvc_version, 'bin', 'Host'+arch, arch),
                os.path.join(windowskitsdir,'10','bin',ucrt_version,arch))

    vs_root = os.path.join(msvcdir,'VC','Tools','MSVC',msvc_version)
    sdk_root = os.path.join(windowskitsdir,'10')

    windows_info = get_windows_info(vs_root, msvc_version, sdk_root, ucrt_version, platform)
    return windows_info

def _setup_info_from_windowsinfo(windowsinfo, platform):

    info = {}
    info['sdk_root'] = windowsinfo['sdk_root']
    info['sdk_version'] = windowsinfo['sdk_version']
    info[platform] = {}
    info[platform]['version'] = windowsinfo['sdk_version']
    info[platform]['path'] = windowsinfo['sdk_root']

    info['msvc'] = {}
    info['msvc']['version'] = windowsinfo['vs_version']
    info['msvc']['path'] = windowsinfo['vs_root']

    info['bin_paths'] = {}
    info['bin_paths']['version'] = info[platform]['version']
    info['bin_paths']['path'] = windowsinfo['bin_paths'].split(',')

    info['lib_paths'] = {}
    info['lib_paths']['version'] = info[platform]['version']
    info['lib_paths']['path'] = windowsinfo['lib_paths'].split(',')

    info['includes'] = {}
    info['includes']['version'] = info[platform]['version']
    info['includes']['path'] = windowsinfo['includes'].split(',')

    return info


## **********************************************************************************************
# Emscripten

def get_defold_emsdk():
    emsdk = os.path.join(SDK_ROOT, 'emsdk-' + EMSCRIPTEN_VERSION_STR)
    if emsdk is None:
        raise SDKException(f"Failed to installed EMSDK installation")
    return emsdk

def get_defold_emsdk_cache():
    emsdk = get_defold_emsdk()
    return os.path.join(emsdk, '.defold_cache')

def get_defold_emsdk_config():
    emsdk = get_defold_emsdk()
    return os.path.join(emsdk, '.emscripten')

def _find_node_in_emsdk(emsdk):
    node_dir = _get_latest_version_from_folders(os.path.join(emsdk, 'node'), [('_64bit', '')])
    node = os.path.join(emsdk, 'node', node_dir, 'bin', 'node' + _get_host_exe_suffix())
    if os.path.exists(node):
        return os.path.normpath(node).replace('\\', '/')
    raise SDKException(f"Failed to find local EMSDK_NODE installation: {node}")

def get_defold_emsdk_node():
    return _find_node_in_emsdk(get_defold_emsdk())

# ------------------------------------------------------------

def _get_local_emsdk():
    emsdk = os.environ.get('EMSDK', None)
    if emsdk is None:
        raise SDKException(f"Failed to find local EMSDK installation")
    return emsdk

# https://emscripten.org/docs/tools_reference/emcc.html?highlight=em_cache
def _get_local_emsdk_cache():
    emsdk = _get_local_emsdk()
    return os.path.join(emsdk, '.defold_cache')

# https://emscripten.org/docs/tools_reference/emcc.html?highlight=em_config
def _get_local_emsdk_config():
    emsdk = _get_local_emsdk()
    return os.path.join(emsdk, '.emscripten')

def _get_local_emsdk_node():
    node = os.environ.get('EMSDK_NODE', None)
    if node is not None:
        return node
    return _find_node_in_emsdk(_get_local_emsdk())

## **********************************************************************************************

def _get_defold_path(sdkfolder, platform):
    return os.path.join(sdkfolder, defold_info[platform]['pattern'])

def check_defold_sdk(sdkfolder, host_platform, platform, verbose=False):
    folders = []
    log_verbose(verbose, f"check_defold_sdk: {platform} {sdkfolder}")

    if sdk_vendor is not None and sdk_vendor.supports_platform(platform):
        folders = sdk_vendor.get_defold_sdk_folders(platform)

    elif platform in ('x86_64-macos', 'arm64-macos', 'arm64-ios', 'arm64_sim-ios'):
        folders.append(_get_defold_path(sdkfolder, 'xcode'))
        folders.append(_get_defold_path(sdkfolder, platform))

    elif platform == 'x86_64-win32':
        folders.append(os.path.join(sdkfolder, 'Win32','WindowsKits','10'))
        folders.append(os.path.join(sdkfolder, 'Win32','MicrosoftVisualStudio14.0','VC'))

    elif platform in ('armv7-android', 'arm64-android', 'x86_64-android'):
        folders.append(get_android_sdk_path(sdkfolder))
        folders.append(get_android_ndk_path(sdkfolder))

    elif platform in ('x86_64-linux','arm64-linux'):
        folders.append(os.path.join(sdkfolder, host_platform))

    elif platform in ('wasm-web','wasm_pthread-web'):
        folders.append(get_defold_emsdk())

    if not folders:
        log.log("sdk.py: No SDK folders specified for %s" % platform)
        return False

    count = 0
    msg = ''
    for f in folders:
        if not os.path.exists(f):
            msg += f"  Missing SDK in {f}\n"
        else:
            count = count + 1
    result = count == len(folders)

    if not result:
        raise SDKException(msg + "  No prepackaged sdk found.")
    else:
        log_verbose(verbose, "  Found prepackaged sdk folders:")
        for f in folders:
            log_verbose(verbose, "    %s" % f)

    return result

def check_local_sdk(platform, verbose=False):
    log_verbose(verbose, f"check_local_sdk: {platform}")

    if platform in ('x86_64-macos', 'arm64-macos', 'arm64-ios', 'arm64_sim-ios'):
        xcode_version = get_local_darwin_toolchain_version()
        if not xcode_version:
            raise SDKException(f"Failed to find XCode version")

    elif platform == 'x86_64-win32':
        info, error = _detect_windows_local_sdk(platform, verbose)
        if info is None:
            raise SDKException(error)

    elif platform in ('armv7-android', 'arm64-android', 'x86_64-android'):
        path = get_android_local_sdk_path()
        ndkpath = get_android_local_ndk_path(platform, verbose)
        return path is not None and ndkpath is not None

    return True


def _get_defold_sdk_info(sdkfolder, host_platform, platform):
    info = {}

    if sdk_vendor is not None and sdk_vendor.supports_platform(platform):
        return sdk_vendor.get_sdk_info(platform)

    elif platform in ('x86_64-macos', 'arm64-macos','arm64-ios','arm64_sim-ios'):
        info['xcode'] = {}
        info['xcode']['version'] = VERSION_XCODE
        info['xcode']['path'] = _get_defold_path(sdkfolder, 'xcode')
        info['xcode-clang'] = defold_info['xcode-clang']['version']
        info['clang-version'] = info['xcode-clang']
        info['asan'] = {}
        info['asan']['path'] = os.path.join(info['xcode']['path'], MACOS_ASAN_PATH%info['xcode-clang'])
        info[platform] = {}
        info[platform]['version'] = defold_info[platform]['version']
        info[platform]['path'] = _get_defold_path(sdkfolder, platform) # what we use for sysroot

    elif platform in ('x86_64-linux','arm64-linux'):
        info[platform] = {}
        info[platform]['version'] = defold_info[platform]['version']
        info['clang-version'] = defold_info[platform]['version']
        # We download the package for the host platform, and rely on its ability cross compile
        info[platform]['path'] = _get_defold_path(sdkfolder, host_platform)

    elif platform == 'x86_64-win32':
        windowsinfo = get_windows_packaged_sdk_info(sdkfolder, platform)
        return _setup_info_from_windowsinfo(windowsinfo, platform)

    elif platform in ('armv7-android', 'arm64-android', 'x86_64-android'):
        info['version']     = ANDROID_BUILD_TOOLS_VERSION
        info['sdk']         = get_android_sdk_path(sdkfolder)
        info['ndk']         = get_android_ndk_path(sdkfolder)
        info['build_tools'] = get_android_build_tools_path(sdkfolder)
        info['jar']         = get_android_jar_path(sdkfolder)
        info['bintools']    = get_android_bintools_path(info['ndk'], platform)
        info['api']         = ANDROID_NDK_API_VERSION
        info['clangname']   = get_android_clang_name(platform, info['api'])

    elif platform in ('wasm-web', 'wasm_pthread-web'):
        info['emsdk'] = {}
        info['emsdk']['path'] = get_defold_emsdk()
        info['emsdk']['cache'] = get_defold_emsdk_cache()
        info['emsdk']['config'] = get_defold_emsdk_config()
        info['emsdk']['node'] = get_defold_emsdk_node()

    return info

def _get_local_sdk_info(platform, verbose=False):
    info = {}
    if platform in ('x86_64-macos', 'arm64-macos','arm64-ios','arm64_sim-ios'):
        info['xcode'] = {}
        info['xcode']['version'] = get_local_darwin_toolchain_version()
        info['xcode']['path'] = get_local_darwin_toolchain_path()
        info['xcode-clang'] = get_local_darwin_clang_version()
        info['clang-version'] = info['xcode-clang']
        info['asan'] = {}
        info['asan']['path'] = os.path.join(info['xcode']['path'], MACOS_ASAN_PATH%info['xcode-clang'])
        info[platform] = {}
        info[platform]['version'] = get_local_darwin_sdk_version(platform)
        info[platform]['path'] = get_local_darwin_sdk_path(platform) # what we use for sysroot

        if not os.path.exists(info['asan']['path']):
            print("sdk.py: Couldn't find '%s'" % info['asan']['path'], file=sys.stderr)

    elif platform in ('x86_64-linux','arm64-linux'):
        info[platform] = {}
        info[platform]['version'] = get_local_compiler_version()
        info['clang-version'] = info[platform]['version']
        info[platform]['path'] = get_local_compiler_path()

    elif platform == 'x86_64-win32':
        windowsinfo = get_windows_local_sdk_info(platform)
        return _setup_info_from_windowsinfo(windowsinfo, platform)

    elif platform in ('armv7-android', 'arm64-android', 'x86_64-android'):
        ndk_os = 'linux'
        if sys.platform == 'darwin':
            ndk_os = 'darwin'
        elif sys.platform == 'win32':
            ndk_os = 'windows'

        info['version']     = get_android_local_sdk_version(platform)
        info['sdk']         = get_android_local_sdk_path(verbose)
        info['ndk']         = get_android_local_ndk_path(platform, verbose)
        info['jar']         = get_android_local_jar_path(verbose)
        info['build_tools'] = get_android_local_build_tools_path(platform)
        info['bintools']    = get_android_bintools_path(info['ndk'], platform)
        info['api']         = ANDROID_NDK_API_VERSION
        info['clangname']   = get_android_clang_name(platform, info['api'])

    elif platform in ('wasm-web', 'wasm_pthread-web'):
        info['emsdk'] = {}
        info['emsdk']['path'] = _get_local_emsdk()
        info['emsdk']['cache'] = _get_local_emsdk_cache()
        info['emsdk']['config'] = _get_local_emsdk_config()
        info['emsdk']['node'] = _get_local_emsdk_node()

    return info

class sdk_vendor(object):
    @classmethod
    def _module_for_platform(cls, platform):
        from private_hooks import load_hook_module
        module = load_hook_module('sdk', platform)
        if module:
            module.SDKException = SDKException
        return module

    @classmethod
    def _call(cls, platform, name, default, *args):
        module = cls._module_for_platform(platform)
        func = getattr(module, name, None) if module else None
        return func(*args) if func else default

    @classmethod
    def supports_platform(cls, platform):
        return cls._call(platform, 'supports_platform', False, platform)

    @classmethod
    def get_defold_sdk_folders(cls, platform):
        return cls._call(platform, 'get_defold_sdk_folders', [], platform)

    @classmethod
    def get_sdk_info(cls, platform):
        return cls._call(platform, 'get_sdk_info', None, platform)


def check_vendor_sdk(sdkfolder, platform, verbose):
    return sdk_vendor._call(platform, 'check_vendor_sdk', None, sdkfolder, platform, verbose)

# ********************************************************************

def get_host_platform():
    machine = platform.machine().lower()
    if machine == 'amd64':
        machine = 'x86_64'

    if sys.platform == 'linux':
        if machine == 'aarch64':
            machine = 'arm64'
        return '%s-linux' % machine
    elif sys.platform == 'win32':
        if machine == 'arm64':
            machine = 'x86_64' # we don't support arm64 windows targets yet
        if machine != 'x86_64' or sys.maxsize <= 2**32:
            raise Exception("32-bit Windows hosts are not supported")
        return '%s-win32' % machine
    elif sys.platform == 'darwin':
        return '%s-macos' % machine

    raise Exception("Unknown host platform: %s, %s" % (sys.platform, machine))

# It's only cached for the duration of one build
cached_platforms = defaultdict(defaultdict)


def get_sdk_info(sdkfolder, platform, verbose=False):
    if platform in cached_platforms:
        return cached_platforms[platform]

    host_platform = get_host_platform()
    try:
        if check_vendor_sdk(sdkfolder, platform, verbose):
            result = _get_defold_sdk_info(sdkfolder, host_platform, platform)
            cached_platforms[platform] = result
            return result
    except SDKException as e:
        log_verbose(verbose, e)

    try:
        if check_defold_sdk(sdkfolder, host_platform, platform, verbose):
            result = _get_defold_sdk_info(sdkfolder, host_platform, platform)
            cached_platforms[platform] = result
            return result
    except SDKException as e:
        log_verbose(verbose, e)

    try:
        if check_local_sdk(platform, verbose):
            result = _get_local_sdk_info(platform, verbose)
            cached_platforms[platform] = result
            return result
    except SDKException as e:
        log_verbose(verbose, e)

    return None

def _create_hello_world(path):
    parent = os.path.dirname(path)
    if not os.path.exists(parent):
        os.makedirs(parent)
    with open(path, 'w', encoding='utf-8') as f:
        s  = "#include <stdio.h>\n"
        s += "int main(int argc, char** argv)\n"
        s += "{\n"
        s += "    printf(\"hello world!\\n\");\n"
        s += "    return 0;\n"
        s += "}\n"
        s += ""
        f.write(s)

def _get_clang_arch_from_platform(platform):
    if platform == 'x86_64-linux':  return 'x86_64-unknown-linux-gnu'
    if platform == 'arm64-linux':   return 'aarch64-unknown-linux-gnu'
    if platform == 'x86_64-macos':  return 'x86_64-apple-darwin19'
    if platform == 'arm64-macos':   return 'arm64-apple-darwin19'
    return None

class TestSdkException(Exception):
    pass

def _get_clang_from_info(info):
    clang = info.get('clang', None)
    if clang is not None:
        return clang

    clang = shutil.which('clang++')
    if clang is None:
        raise TestSdkException("Path not found for clang!")

    info['clang'] = clang
    return clang

def _parse_version_tuple(version):
    match = re.search(r'(\d+(?:\.\d+)+)', version)
    if not match:
        raise TestSdkException(f"Failed to parse version from '{version}'")
    return tuple(int(token) for token in match.group(1).split('.'))

def _test_version_clang(platform, info, can_run, verbose):
    required_version = None

    if platform in ['arm64-linux', 'x86_64-linux']:
        required_version = VERSION_LINUX_CLANG
    elif platform in ['arm64-macos', 'x86_64-macos', 'arm64-ios', 'arm64_sim-ios']:
        required_version = VERSION_XCODE_CLANG

    if required_version is None:
        return

    version_str = info.get('clang-version', None)
    if version_str is None:
        raise TestSdkException(f"Failed to get clang version for {platform}")
    actual_version = _parse_version_tuple(version_str)
    minimum_version = _parse_version_tuple(required_version)
    actual_version_str = '.'.join(str(token) for token in actual_version)

    log.log(f"clang version for {platform}: required={required_version}, actual={actual_version_str}")

    if actual_version < minimum_version:
        raise TestSdkException(f"Invalid clang version for {platform}: found {actual_version}, expected at least {required_version}")

def _compile_file_clang(platform, info, srcfile, exefile, verbose):
    # if we can rely on the PATH variable
    use_local_path = False
    clang = 'clang++'
    if platform in ['arm64-linux', 'x86_64-linux', 'arm64-macos', 'x86_64-macos', 'arm64-ios', 'arm64_sim-ios']:
        use_local_path = True
        clang = _get_clang_from_info(info)
        if verbose:
            log.log(clang)
    cmd = [clang]

    if platform in ['arm64-android', 'armv7-android', 'x86_64-android']:
        clang = os.path.join(info['bintools'], info['clangname'])
        cmd = [clang]

    elif platform in ['arm64-ios', 'arm64_sim-ios']:
        # Both the device and the simulator are arm64, the platform prefix is not the cpu arch
        cmd.extend(['-isysroot', info[platform]['path'], '-arch', 'arm64'])

    if not use_local_path:
        if not os.path.exists(clang):
            raise TestSdkException(f"Path not found for clang: '{clang}'")

    target = _get_clang_arch_from_platform(platform)
    if target is not None:
        cmd.append(f'--target={target}')

    cmd.extend([srcfile, '-o', exefile])
    return run.command(cmd)

def _test_compiler_clang(platform, info, can_run, verbose):
    testdir = os.path.join(os.environ['DYNAMO_HOME'], 'sdktest')
    testfile = os.path.join(testdir, 'hello.cpp')
    exefile = os.path.join(testdir, 'a.out')
    _create_hello_world(testfile)
    output = _compile_file_clang(platform, info, testfile, exefile, verbose)

    if verbose:
        output = run.command(['file', exefile])
        log.log(output)

    if can_run:
        output = run.command([exefile])
        if verbose:
            log.log(output)


def test_sdk(platform, info, verbose=False):
    host = get_host_platform()
    use_clang = False

    can_run = host == platform
    if not can_run:
        can_run = host == 'arm64-macos' and platform == 'x86_64-macos'

    if platform in ['arm64-linux', 'x86_64-linux',
                    'arm64-macos', 'x86_64-macos',
                    'arm64-ios', 'arm64_sim-ios',
                    'arm64-android', 'armv7-android', 'x86_64-android']:
        use_clang = True

    try:
        if use_clang:
            _test_version_clang(platform, info, can_run, verbose)
            _test_compiler_clang(platform, info, can_run, verbose)

    except TestSdkException as e:
        log.log(e)
        return False

    return True

def get_toolchain_root(sdkinfo, platform):
    if platform in ('x86_64-macos','arm64-macos','arm64-ios','arm64_sim-ios'):
        return sdkinfo['xcode']['path']
    if platform in ('x86_64-linux','arm64-linux'):
        return sdkinfo[platform]['path']
    return None


def get_strip_executable(platform, sdkinfo):
    if platform in ('armv7-android', 'arm64-android', 'x86_64-android'):
        return os.path.join(sdkinfo['bintools'], 'llvm-strip')

    if platform in ('x86_64-macos', 'arm64-macos', 'arm64-ios', 'arm64_sim-ios'):
        return os.path.join(get_toolchain_root(sdkinfo, platform), 'usr', 'bin', 'strip')

    return 'strip'
