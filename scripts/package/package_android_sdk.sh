#!/usr/bin/env bash
# Install Google's SDK packages for a host and archive them for build.py.
set -euo pipefail

script_dir=$(cd "$(dirname "$0")" && pwd)
eval "$(python3 "$script_dir/../../build_tools/set_sdk_vars.py" ANDROID_SDK_PLATFORM ANDROID_BUILD_TOOLS_VERSION)"
tools_id=17093898 # Android SDK Command-line Tools 24.0
sdkmanager=sdkmanager
case "$(uname -s)" in
    Darwin) native=darwin; tools_host="mac_$(uname -m)" ;;
    Linux) native=linux; tools_host=linux ;;
    MINGW*|MSYS*|CYGWIN*) native=win; tools_host=win; sdkmanager=sdkmanager.bat ;;
    *) echo "Unsupported SDK Manager host" >&2; exit 1 ;;
esac
case "${1:-$native}" in
    darwin) host=darwin; export REPO_OS_OVERRIDE=macosx ;;
    linux) host=linux; export REPO_OS_OVERRIDE=linux ;;
    win|windows) host=win; export REPO_OS_OVERRIDE=windows ;;
    *) echo "Usage: $0 [darwin|linux|win]" >&2; exit 1 ;;
esac

out="$PWD/local_sdks"
cache="$out/_tmpdir/$native"
name="android-sdk-$host-android-$ANDROID_SDK_PLATFORM-$ANDROID_BUILD_TOOLS_VERSION"
mkdir -p "$cache"
if [[ -f "$out/$name.tar.gz" ]]; then
    echo "Found $out/$name.tar.gz"
    exit 0
fi
stage=$(mktemp -d "$cache/pack.XXXXXX")
trap 'rm -rf "$stage"' EXIT
tools_zip="commandlinetools-${tools_host}-${tools_id}_latest.zip"
if [[ ! -f "$cache/$tools_zip" ]]; then
    curl -fL --retry 3 "https://dl.google.com/android/repository/$tools_zip" -o "$stage/$tools_zip"
    mv "$stage/$tools_zip" "$cache/$tools_zip"
fi
unzip -q "$cache/$tools_zip" -d "$stage"
sdk="$stage/$name"
mkdir -p "$sdk"
printf 'y\n' | "$stage/cmdline-tools/bin/$sdkmanager" --sdk_root="$sdk" --channel=0 \
    "platforms;android-$ANDROID_SDK_PLATFORM" "build-tools;$ANDROID_BUILD_TOOLS_VERSION" "platform-tools"
if [[ "$host" == win ]]; then
    d8=d8.bat
    adb=adb.exe
else
    d8=d8
    adb=adb
    # SDK Manager can give only the installing user execute access to Unix tools.
    # Extender unpacks the archive as root and runs the tools as its worker user.
    chmod -R a+rX "$sdk"
    test -x "$sdk/build-tools/$ANDROID_BUILD_TOOLS_VERSION/$d8"
    test -x "$sdk/platform-tools/$adb"
fi
test -f "$sdk/platforms/android-$ANDROID_SDK_PLATFORM/android.jar"
test -f "$sdk/build-tools/$ANDROID_BUILD_TOOLS_VERSION/$d8"
test -f "$sdk/platform-tools/$adb"
COPYFILE_DISABLE=1 tar -czf "$stage/$name.tar.gz" -C "$stage" "$name"
mv "$stage/$name.tar.gz" "$out/"
echo "Wrote $out/$name.tar.gz"
