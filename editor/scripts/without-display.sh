#!/usr/bin/env bash
# Copyright 2020-2026 The Defold Foundation
# Copyright 2014-2020 King
# Copyright 2009-2014 Ragnar Svensson, Christian Murray
# Licensed under the Defold License version 1.0 (the "License"); you may not use
# this file except in compliance with the License.
#
# You may obtain a copy of the License, together with FAQs at
# https://www.defold.com/license
#
# Unless required by applicable law or agreed to in writing, software distributed
# under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
# CONDITIONS OF ANY KIND, either express or implied. See the License for the
# specific language governing permissions and limitations under the License.

set -euo pipefail

if [[ $(uname -s) != Linux ]] || ! command -v bwrap >/dev/null; then
    printf 'This script requires Linux and Bubblewrap (bwrap).\n' >&2
    exit 1
fi

if (( $# == 0 )); then
    printf 'Usage: %s <command> [argument ...]\n' "$0" >&2
    exit 2
fi

repository_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
mounts=(--ro-bind /usr /usr)
for directory in /bin /sbin /lib /lib64 /etc /opt; do
    if [[ -e $directory ]]; then
        mounts+=(--ro-bind "$directory" "$directory")
    fi
done

# Private /tmp and /run hide X11, Wayland and desktop-session sockets. A separate
# network namespace also hides X11 abstract Unix sockets and TCP listeners.
exec bwrap \
    --unshare-all \
    --die-with-parent \
    --new-session \
    --cap-drop ALL \
    "${mounts[@]}" \
    --proc /proc \
    --dev /dev \
    --tmpfs /tmp \
    --tmpfs /run \
    --dir /tmp/home \
    --perms 0700 --dir /tmp/runtime \
    --ro-bind "$repository_root" "$repository_root" \
    --clearenv \
    --setenv PATH /usr/bin:/bin \
    --setenv HOME /tmp/home \
    --setenv XDG_STATE_HOME /tmp/state \
    --setenv XDG_CONFIG_HOME /tmp/config \
    --setenv XDG_CACHE_HOME /tmp/cache \
    --setenv XDG_RUNTIME_DIR /tmp/runtime \
    --setenv LANG C.UTF-8 \
    --chdir /tmp \
    -- "$@"
