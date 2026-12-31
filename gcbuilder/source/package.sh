#!/bin/sh
# The release: the folder the handheld runs, with the program in it and the source it was made from, zipped for the
# card.
#
# Runs in the image from Dockerfile, with the repository mounted at /work. The zip goes to release/.
#
# The layout is the one BananaOS expects: the entry point and the folder side by side in the card's roms/ports,
# with the game's list (gameinfo.xml) in the folder and its paths relative to that root.
set -e

repo="${REPO:-/work}"
source="$repo/gcbuilder/source"
out="$repo/release"

# The version is the one ReCube.sh writes in the log, so there is one place to change it.
version=$(grep -o 'ReCube test [0-9]\+' "$repo/ReCube.sh" | head -1 | grep -o '[0-9]\+')
[ -n "$version" ] || { echo "No version in ReCube.sh"; exit 1; }
name="ReCube-test-$version"

engine="${ENGINE:-$repo/.engine/gekko-recomp}"
if [ ! -d "$engine/.git" ] && [ -d "$source/engine/.git" ]; then engine="$source/engine"; fi

stage="$out/stage"
rm -rf "$stage" "$out/$name.zip"
mkdir -p "$stage/gcbuilder"

# The entry point and the folder.
cp "$repo/ReCube.sh" "$stage/ReCube.sh"
chmod +x "$stage/ReCube.sh"
cp -a "$repo/gcbuilder/." "$stage/gcbuilder/"

# The engine's source, patched: the program is made of it, so it travels with the program (GPLv3).
case "$engine" in
    "$source/engine")
        echo "The engine's source is already in the folder"
        ;;
    *)
        mkdir -p "$stage/gcbuilder/source/engine"
        (cd "$engine" && tar --exclude-vcs -cf - .) | (cd "$stage/gcbuilder/source/engine" && tar xf -)
        ;;
esac

# What a run leaves behind is not in the release.
rm -rf "$stage/gcbuilder/conf" "$stage/gcbuilder/saves" "$stage/gcbuilder/recomps" "$stage/gcbuilder/gba-backups"
rm -f "$stage/gcbuilder"/log.* "$stage/gcbuilder"/report* "$stage/gcbuilder"/*.ppm
find "$stage/gcbuilder" -name __pycache__ -type d -exec rm -rf {} + 2>/dev/null || true
chmod +x "$stage/gcbuilder/gcbuilder"

# The zip: flat, so that it is extracted into the card's roms/ports.
mkdir -p "$out"
(cd "$stage" && zip -qr "$out/$name.zip" ReCube.sh gcbuilder)
rm -rf "$stage"

echo "Packed $out/$name.zip"
ls -la "$out/$name.zip"
