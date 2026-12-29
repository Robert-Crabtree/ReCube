#!/bin/bash
# GC Builder: recompiles your own GameCube games and plays them. Needs only BananaOS.
APP="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)/gcbuilder"
cd "$APP" || exit 1
mkdir -p conf saves
# log.txt keeps the earlier starts too, up to about 1 MB.
[ -s log.txt ] && tail -c 1000000 log.txt > log.tmp && mv log.tmp log.txt
rm -f log.tmp
exec >> log.txt 2>&1
echo; echo "GC Builder test 19, $(date)"; grep MemAvailable /proc/meminfo

# roms/gc on this card, and on the second card when there is one.
GC=("$(cd "$APP/../.." && pwd)/gc")
second="$(cat /run/banana/sd2/roms 2>/dev/null)"
[ -d "$second/gc" ] && [ ! "$second/gc" -ef "${GC[0]}" ] && GC+=("$second/gc")
mkdir -p "${GC[0]}"

chmod +x gcbuilder
last=0
rm -f conf/quit
while :; do
  ./gcbuilder home "$last" conf/choice "${GC[@]}"
  code=$?
  [ $code = 10 ] || { echo "The home screen closed with code $code"; break; }
  ./gcbuilder play conf/choice "$APP/saves"
  last=$?
  echo "The game ended with code $last"
  [ -e conf/quit ] && break # "Quit to BananaOS" in the game's menu
done
rm -f conf/quit
exit 0
