#!/bin/sh
# build.sh <NDK> <test.so> <launcher.so>: the libraries for run.py (mod sources plus stand-ins) and package_run.py
set -eu
cd "$(dirname "$0")/../.."
"$1"/toolchains/llvm/prebuilt/*/bin/clang++ --target=aarch64-linux-android28 -std=c++20 -O2 -g -shared -fPIC \
    -Isrc -isystem third_party/preloader/include -fvisibility=hidden -Wl,--allow-shlib-undefined -Wl,-z,undefs \
    src/core/*.cpp src/engine/Engine.cpp src/game/*.cpp src/mod/Menu.cpp tests/emulator/harness.cpp -o "$2"
"$1"/toolchains/llvm/prebuilt/*/bin/clang++ --target=aarch64-linux-android28 -std=c++20 -O2 -shared -fPIC \
    -isystem third_party/preloader/include -isystem third_party/fmt/include -DFMT_HEADER_ONLY \
    -fvisibility=hidden -Wl,-z,undefs tests/emulator/launcher.cpp -o "$3"
