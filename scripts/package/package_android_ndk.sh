#!/usr/bin/env bash
# Package the NDK for a build host without extracting case-sensitive Linux headers.
set -euo pipefail

script_dir=$(cd "$(dirname "$0")" && pwd)
eval "$(python3 "$script_dir/../../build_tools/set_sdk_vars.py" ANDROID_NDK_VERSION)"
case "${1:-$(uname -s)}" in
    darwin|Darwin) host=darwin ;;
    linux|Linux) host=linux ;;
    win|windows|MINGW*|MSYS*|CYGWIN*) host=windows ;;
    *) echo "Usage: $0 [darwin|linux|windows]" >&2; exit 1 ;;
esac

out="$PWD/local_sdks"
cache="$out/_tmpdir/$host"
ndk="android-ndk-r$ANDROID_NDK_VERSION"
name="$ndk-$host"
mkdir -p "$cache"
if [[ -f "$out/$name.tar.gz" ]]; then
    echo "Found $out/$name.tar.gz"
    exit 0
fi
stage=$(mktemp -d "$cache/pack.XXXXXX")
trap 'rm -rf "$stage"' EXIT

if [[ ! -f "$cache/$name.zip" ]]; then
    curl -fL --retry 3 "https://dl.google.com/android/repository/$name.zip" -o "$stage/$name.zip"
    mv "$stage/$name.zip" "$cache/$name.zip"
fi

if command -v bsdtar >/dev/null; then
    tar=bsdtar
elif [[ -x /c/Windows/System32/tar.exe ]]; then
    tar=/c/Windows/System32/tar.exe
elif tar --version | grep -q bsdtar; then
    tar=tar
else
    echo "Install bsdtar (libarchive-tools) to package the NDK." >&2
    exit 1
fi

prebuilt="$ndk/toolchains/llvm/prebuilt/$host-x86_64"
(cd "$cache" && "$tar" -czf "$stage/$name.tar.gz" \
    --exclude "$prebuilt/i686-linux-android" \
    --exclude "$prebuilt/sysroot/usr/lib/i686-linux-android" "@$name.zip")
mv "$stage/$name.tar.gz" "$out/"
echo "Wrote $out/$name.tar.gz"
