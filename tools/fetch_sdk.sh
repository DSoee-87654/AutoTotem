#!/bin/sh
# Puts the pinned Preloader headers into third_party/preloader. They have no licence file upstream,
# so they are not part of this source archive.
set -eu
cd "$(dirname "$0")/.."
. ./tools/preloader.lock
dir=third_party/preloader
if [ ! -f "$dir/include/pl/ModMenu.hpp" ]; then
    rm -rf "$dir"
    git init -q "$dir"
    git -C "$dir" fetch -q --depth 1 "$repository" "$commit"
    git -C "$dir" checkout -q FETCH_HEAD
fi
found=$(sha256sum "$dir/include/pl/ModMenu.hpp" | cut -d' ' -f1)
[ "$found" = "$modmenu_sha256" ] || { echo "ModMenu.hpp is not the pinned one" >&2; exit 1; }
grep -q onKeybind "$dir/include/pl/ModMenu.hpp"
echo "Preloader SDK $commit"
