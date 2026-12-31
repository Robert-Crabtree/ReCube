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
build="$repo/.build"

engine="${ENGINE:-$repo/.engine/gekko-recomp}"
if [ ! -d "$engine/.git" ] && [ -d "$source/engine/.git" ]; then engine="$source/engine"; fi
"$source/engine.sh"

# The program.
#
# GCC 14's libstdc++ no longer includes <algorithm> by itself, and the engine's dsp.cpp uses std::clamp without
# including it, so every C++ file gets that header first. Nothing else changes.
# zlib is linked in, so the handheld does not need to have it.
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
    -DZLIB_LIBRARY=/usr/lib/aarch64-linux-gnu/libz.a
# With another profile everything has to be compiled anew, or the link fails with "IDs have conflicting values".
if ! cmp -s "$source/player.profdata" "$build/player.profdata"; then
    ninja -C "$build" -t clean
    cp "$source/player.profdata" "$build/player.profdata"
fi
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
