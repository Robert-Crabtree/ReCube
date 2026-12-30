#!/bin/sh
# Builds the program for the handheld: the engine first, then the program.
#
# Runs in the image from Dockerfile, with the repository mounted at /work. The engine is fetched from GitHub and
# kept beside the repository, so the next run does not fetch it again. A release that carries the engine's source
# builds from that copy instead.
#
# The build itself is the one gcbuilder/source/README.txt describes, with the tools the image holds.
set -e

repo="${REPO:-/work}"
source="$repo/gcbuilder/source"
pin="${GEKKO_RECOMP:-06584e4}"
build="$repo/.build"

# The engine: the one beside the repository, or the one a release carries, or a new one.
engine="${ENGINE:-$repo/.engine/gekko-recomp}"
if [ ! -d "$engine/.git" ] && [ -d "$source/engine/.git" ]; then engine="$source/engine"; fi

if [ ! -d "$engine/.git" ]; then
    echo "Fetching the engine ($pin)"
    mkdir -p "$(dirname "$engine")"
    git clone --recursive -q https://github.com/Producdevity/gekko-recomp "$engine"
fi

# The engine at the pinned commit and nothing else. The patches add files, and a second run must not trip over
# the files the run before added, so the checkout is cleaned first.
git -C "$engine/third_party/starlet" clean -qfxd 2>/dev/null || true
git -C "$engine" clean -qfxd 2>/dev/null || true
git -C "$engine" checkout -q -f "$pin"
git -C "$engine" submodule update --init --recursive -q --force
git -C "$engine/third_party/starlet" clean -qfxd 2>/dev/null || true

# The patches.
patch -p1 -d "$engine" -i "$source/gekko-recomp.patch"
patch -p1 -d "$engine/third_party/starlet" -i "$source/starlet.patch"

# The program.
#
# GCC 14's libstdc++ no longer includes <algorithm> by itself, and the engine's dsp.cpp uses std::clamp without
# including it, so every C++ file gets that header first. Nothing else changes.
cmake -S "$source" -B "$build" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$source/toolchain.cmake" \
    -DCMAKE_BUILD_TYPE=Release \
    -DENGINE="$engine" \
    -DGC_PROFILE_USE="$source/player.profdata" \
    -DCMAKE_CXX_FLAGS="-include algorithm" \
    -DSDL2_INCLUDE_DIR=/usr/include/SDL2 \
    -DSDL2_LIBRARY=/usr/lib/aarch64-linux-gnu/libSDL2-2.0.so.0 \
    -DSTARLET_GLES_INCLUDE_DIR=/usr/include \
    -DSTARLET_GLES_LIBRARY=/usr/lib/aarch64-linux-gnu/libGLESv2.so \
    -DZLIB_LIBRARY=/usr/lib/aarch64-linux-gnu/libz.so
ninja -C "$build" gcbuilder

# The program goes into the folder the release has.
cp "$build/gcbuilder" "$repo/gcbuilder/gcbuilder"
chmod +x "$repo/gcbuilder/gcbuilder"

# And it must start: the handheld's own libraries are not here, but Ubuntu's arm64 ones are close enough.
sysroot="$(mktemp -d)"
mkdir -p "$sysroot/lib"
cp /lib/aarch64-linux-gnu/ld-linux-aarch64.so.1 "$sysroot/lib/"
output=$(LD_LIBRARY_PATH=/usr/lib/aarch64-linux-gnu qemu-aarch64-static -L "$sysroot" "$repo/gcbuilder/gcbuilder" 2>&1) || true
rm -rf "$sysroot"
echo "$output"
echo "$output" | grep -q "Start ReCube.sh instead."

echo "Built $repo/gcbuilder/gcbuilder"
