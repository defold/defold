#!/usr/bin/env bash
# Package Bob's AAPT2 from a host SDK created by package_android_sdk.sh.
set -euo pipefail

script_dir=$(cd "$(dirname "$0")" && pwd)
eval "$(python3 "$script_dir/../../build_tools/set_sdk_vars.py" ANDROID_PACKAGE ANDROID_BUILD_TOOLS_VERSION)"
case "${1:-}" in
    darwin) host=darwin; platforms=(arm64-macos x86_64-macos); tool=aapt2 ;;
    linux) host=linux; platforms=(x86_64-linux); tool=aapt2 ;;
    win|windows) host=win; platforms=(x86_64-win32); tool=aapt2.exe ;;
    *) echo "Usage: $0 darwin|linux|windows" >&2; exit 1 ;;
esac
out="$PWD/local_sdks"
sdk="android-sdk-$host-$ANDROID_PACKAGE-$ANDROID_BUILD_TOOLS_VERSION"
stage=$(mktemp -d "$out/aapt2.XXXXXX")
trap 'rm -rf "$stage"' EXIT

tar -xOf "$out/$sdk.tar.gz" "$sdk/build-tools/$ANDROID_BUILD_TOOLS_VERSION/$tool" > "$stage/$tool"
for platform in "${platforms[@]}"; do
    root="$stage/$platform"
    bin="$root/bin/$platform"
    mkdir -p "$bin"
    if [[ "$host" == darwin ]]; then
        lipo "$stage/$tool" -thin "${platform%-macos}" -output "$bin/$tool"
    else
        cp "$stage/$tool" "$bin/$tool"
    fi
    chmod 755 "$bin/$tool"
    name="aapt2-$ANDROID_BUILD_TOOLS_VERSION-$platform.tar.gz"
    COPYFILE_DISABLE=1 tar -czf "$stage/$name" -C "$root" bin
    mv "$stage/$name" "$out/"
done
