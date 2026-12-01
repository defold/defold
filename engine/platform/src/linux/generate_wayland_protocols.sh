#!/usr/bin/env bash
set -euo pipefail

output_dir=${1:?Usage: generate_wayland_protocols.sh OUTPUT_DIRECTORY}
mkdir -p "$output_dir"
output_dir=$(cd "$output_dir" && pwd)
work_dir=$(mktemp -d)
trap 'rm -rf "$work_dir"' EXIT
cd "$work_dir"

fetch_release() {
    local project=$1 version=$2 sha256=$3
    local archive="$project-$version.tar.xz"
    curl -fsSL --retry 3 -o "$archive" "https://gitlab.freedesktop.org/wayland/$project/-/releases/$version/downloads/$archive"
    echo "$sha256  $archive" | sha256sum --check
    tar -xf "$archive"
}

wayland_version=1.22.0
protocols_version=1.50
fetch_release wayland "$wayland_version" 1540af1ea698a471c2d8e9d288332c7e0fd360c8f1d12936ebb7e7cbc2425842
fetch_release wayland-protocols "$protocols_version" 4460c20cfcf68b994a5ee206ed15fc19ad312f16c96075186e83b0e3f4aa48a5

meson setup build "wayland-$wayland_version" -Dlibraries=false -Ddocumentation=false -Dtests=false -Ddtd_validation=false
meson compile -C build wayland-scanner

protocols=wayland-protocols-$protocols_version
mkdir generated
for xml in \
    "wayland-$wayland_version/protocol/wayland.xml" \
    "$protocols/stable/xdg-shell/xdg-shell.xml" \
    "$protocols/stable/viewporter/viewporter.xml" \
    "$protocols/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml" \
    "$protocols/unstable/relative-pointer/relative-pointer-unstable-v1.xml" \
    "$protocols/unstable/pointer-constraints/pointer-constraints-unstable-v1.xml" \
    "$protocols/unstable/idle-inhibit/idle-inhibit-unstable-v1.xml" \
    "$protocols/staging/xdg-activation/xdg-activation-v1.xml" \
    "$protocols/staging/xdg-session-management/xdg-session-management-v1.xml" \
    "$protocols/staging/fractional-scale/fractional-scale-v1.xml"
do
    name=$(basename "$xml" .xml)
    build/src/wayland-scanner private-code "$xml" "generated/$name-protocol.c"
    build/src/wayland-scanner client-header "$xml" "generated/$name-client-protocol.h"
done
cp generated/* "$output_dir/"
