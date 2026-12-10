#!/usr/bin/env bash
set -eu

if [ "$#" -ne 1 ]; then
    echo "Usage: $0 <patched LuaJIT checkout>" >&2
    exit 1
fi

script_dir=$(cd "$(dirname "$0")" && pwd)
source "$script_dir/version.sh"

checkout=$(git -C "$1" rev-parse --show-toplevel)
if [ "$(git -C "$checkout" rev-parse HEAD)" != "$SHA1" ]; then
    echo "Check out LuaJIT revision $SHA1 before staging the Defold changes" >&2
    exit 1
fi

patch=$(mktemp "$script_dir/defold.patch.XXXXXX")
trap 'rm -f "$patch"' EXIT
git -C "$checkout" diff --cached --binary --full-index --no-ext-diff --no-color \
    --src-prefix=a/ --dst-prefix=b/ "$SHA1" -- > "$patch"
if [ ! -s "$patch" ]; then
    echo "Stage the Defold changes in the LuaJIT checkout before generating the patch" >&2
    exit 1
fi
chmod 644 "$patch"
mv "$patch" "$script_dir/defold.patch"
