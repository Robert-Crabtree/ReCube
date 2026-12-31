#!/bin/sh
# Checks the release the way BananaOS reads it: the folder's gameinfo.xml, and the paths in it relative to the root
# the package is extracted into (the card's roms/ports).
#
# Usage: check-release.sh release/ReCube-test-24.zip
set -e

zip="${1:?Usage: check-release.sh RELEASE.zip}"
[ -f "$zip" ] || { echo "No such release: $zip"; exit 1; }

root="$(mktemp -d)"
trap 'rm -rf "$root"' EXIT
unzip -q "$zip" -d "$root"

# The entry point, and the folder beside it.
[ -f "$root/ReCube.sh" ] || { echo "No ReCube.sh in the release"; exit 1; }
[ -x "$root/ReCube.sh" ] || { echo "ReCube.sh is not executable"; exit 1; }

# The list, and what it points at.
found=0
for info in "$root"/*/gameinfo.xml; do
    [ -f "$info" ] || continue
    found=1
    echo "The list: $(basename "$(dirname "$info")")/gameinfo.xml"
    for path in $(sed -n 's:.*<path>\(.*\)</path>.*:\1:p' "$info"); do
        [ -e "$root/$path" ] || { echo "  the entry point $path is missing"; exit 1; }
        echo "  the entry point: $path"
    done
    for image in $(sed -n 's:.*<image>\(.*\)</image>.*:\1:p' "$info"); do
        [ -e "$root/$image" ] || { echo "  the picture $image is missing"; exit 1; }
        echo "  the picture: $image"
    done
done
[ "$found" = 1 ] || { echo "No gameinfo.xml in the release"; exit 1; }

# The program, and what it needs beside it.
folder="$root/gcbuilder"
[ -x "$folder/gcbuilder" ] || { echo "No program in the folder"; exit 1; }
[ -d "$folder/games" ] || { echo "No games folder"; exit 1; }
for file in version libEGL.so.1 libGLESv2.so.2 libgbm.so.1 gbm/dri_gbm.so "libgallium-$(cat "$folder/driver/version").so"; do
    [ -s "$folder/driver/$file" ] || { echo "The driver's $file is missing"; exit 1; }
done
[ -d "$folder/source/engine" ] || { echo "The engine's source is missing"; exit 1; }
[ -f "$folder/source/engine/LICENSE" ] || { echo "The engine's licence is missing"; exit 1; }

# What a run leaves behind must not be in the release.
for junk in conf saves recomps gba-backups; do
    [ -e "$folder/$junk" ] && { echo "The release holds $junk"; exit 1; }
done
[ -z "$(find "$folder" -maxdepth 1 -name 'log.*' -o -maxdepth 1 -name 'report*')" ] || { echo "The release holds a log"; exit 1; }

echo "The release is in order"
