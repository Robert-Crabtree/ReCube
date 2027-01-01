#!/bin/sh
# Usage: tests/run.sh BUILD-FOLDER. Needs clang, Python with Pillow and x86-64 SDL2, GLESv2 and zlib.
cd "$(dirname "$0")/.." || exit 1
E="${ENGINE:-../gekko-recomp}"; S="$1"; Z="$E/third_party/starlet"; mkdir -p "$S/include/SDL2"
# Debian keeps the machine-specific half of SDL's headers beside each architecture.
ln -sf "$(find /usr/include -name _real_SDL_config.h | head -n 1)" "$S/include/SDL2/_real_SDL_config.h"
I="-I$E/frontend/include -I/usr/include/SDL2 -I/usr/include/x86_64-linux-gnu -I$S/include -I$E/runtime/include -I$Z/include -I$Z/third_party/zstd/lib"
for d in $(find "$Z" -maxdepth 4 -type d -name include); do I="$I -I$d"; done
CXX="clang++ -std=c++20 -Wall -Wextra -g -O1 -fsanitize=undefined -fsanitize-trap=undefined"
SDL="-l:libSDL2-2.0.so.0 -lpthread"
[ -f "$S/zstd.o" ] || { for f in "$Z"/third_party/zstd/lib/common/*.c "$Z"/third_party/zstd/lib/decompress/*.c; do
    clang -O2 -DZSTD_DISABLE_ASM=1 -c "$f" -o "$S/z-$(basename "$f" .c).o" || exit 1; done; ld -r -o "$S/zstd.o" "$S"/z-*.o; }
M="-Imgba/include -DM_CORE_GBA -DMINIMAL_CORE=2 -DDISABLE_THREADING -DHAVE_STRDUP -DHAVE_STRNDUP -DHAVE_LOCALE -D_GNU_SOURCE"
[ -f "$S/mgba.a" ] || { mkdir -p "$S/mgba"; xargs -P 4 -I{} sh -c 'clang -std=gnu11 -O2 -w '"$M"' -Imgba/src -DMGBA_STANDALONE -DHAVE_LOCALTIME_R \
    -c mgba/{} -o "$0/$(echo {} | tr / _).o"' "$S/mgba" < mgba/sources.txt && ar rcs "$S/mgba.a" "$S"/mgba/*.o || exit 1; }
GBA="$M gba.cpp gba_port.cpp cartridge.cpp $S/mgba.a -lm"
DISC="$Z/src/disc/image.cpp $Z/src/disc/compact.cpp $Z/src/disc/fst.cpp $Z/src/disc/sha1.cpp $S/zstd.o -l:libz.so.1"
clang -shared -fPIC -o "$S/shim.so" tests/shim.c $I -ldl || exit 1
$CXX "-DFONT_BIN=\"$PWD/font.bin\"" $I tests/lower_screen_test.cpp lower_screen.cpp panel.cpp canvas.cpp report.cpp driver.cpp $GBA -o "$S/lstest" $SDL -l:libz.so.1 &
A=$!; $CXX $I tests/library_test.cpp library.cpp $DISC -lpthread -o "$S/libtest" & B=$!
$CXX "-DFONT_BIN=\"$PWD/font.bin\"" $I tests/home_test.cpp home.cpp library.cpp gl_canvas.cpp lower_screen.cpp panel.cpp canvas.cpp report.cpp driver.cpp \
    $DISC $GBA -o "$S/hometest" $SDL -l:libGLESv2.so.2 & C=$!
$CXX $I tests/driver_memory_test.cpp driver_memory.cpp -o "$S/drivertest" -lpthread -ldl & D=$!
$CXX $I tests/cores_test.cpp cores.cpp -o "$S/corestest" & F=$!
mkdir -p "$S/driver-test"; $CXX $I tests/driver_test.cpp driver.cpp -o "$S/driver-test/test" & G=$!
wait $A && wait $B && wait $C && wait $D && wait $F && wait $G || exit 1
"$S/drivertest" || exit 1
"$S/corestest" "$S/cores" || exit 1
tests/driver.sh "$S/driver-test" || exit 1
rm -rf "$S/touch" "$S/keys" "$S/pad" "$S/conf" "$S/gc"
python3 -I tests/make-discs.py "$S/gc" && "$S/libtest" "$S/gc" || exit 1
# The RG DS Plus, and beside it the regular RG DS, in a folder of its own: the test keeps its settings beside itself.
R="$S/rgds"; rm -rf "$R"; mkdir -p "$R" && cp "$S/lstest" "$R" || exit 1
SHIM_RGDS=1 SHIM="$R" LD_PRELOAD="$S/shim.so" "$R/lstest" > "$R/log" & A=$!
SHIM="$S" LD_PRELOAD="$S/shim.so" "$S/lstest"; ok=$?
wait $A || ok=1; echo "The same on a regular RG DS:"; cat "$R/log"; [ $ok = 0 ] || exit 1
# Then tests/home.py BUILD-FOLDER, and once more with rgds behind it, which goes through the home screen in Xvfb.
