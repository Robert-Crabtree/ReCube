#!/bin/sh
# Fetches the engine at its pinned commit and applies the patches. build.sh and test.sh run it first.
set -e

repo="${REPO:-/work}"
source="$repo/gcbuilder/source"
pin="${GEKKO_RECOMP:-06584e4}"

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
