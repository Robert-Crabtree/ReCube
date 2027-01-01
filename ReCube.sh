#!/bin/bash
# ReCube: recompiles your own GameCube games and plays them. Needs only BananaOS.
APP="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)/gcbuilder"
cd "$APP" || exit 1
mkdir -p conf
# log.txt keeps the earlier starts too, up to about 1 MB.
[ -s log.txt ] && tail -c 1000000 log.txt > log.tmp && mv log.tmp log.txt
rm -f log.tmp
exec >> log.txt 2>&1
echo; echo "ReCube test 59, $(date)"; grep MemAvailable /proc/meminfo

# roms/gc on this card, and on the second card when there is one.
GC=("$(cd "$APP/../.." && pwd)/gc")
second="$(cat /run/banana/sd2/roms 2>/dev/null)"
[ -d "$second/gc" ] && [ ! "$second/gc" -ef "${GC[0]}" ] && GC+=("$second/gc")
mkdir -p "${GC[0]}"

# Saves are in saves/gc on this card, beside BananaOS's other saves. Until test 22 they were in gcbuilder/saves: those are
# copied over, and the old ones go only when every copy is safely on the card. A save that is in both places and differs
# stays in both.
SAVES="$(cd "$APP/../../.." && pwd)/saves/gc"
move_saves() {
  local f to old=() new=()
  mkdir -p "$SAVES" && touch "$SAVES/.try" && rm -f "$SAVES/.try" || return 1
  [ -d saves ] || return 0
  while IFS= read -r f; do
    case "$f" in saves/*/*) old+=("$f") ;; esac
  done < <(find saves -type f)
  for f in "${old[@]}"; do
    to="$SAVES/${f#saves/}"
    [ -e "$to" ] && continue
    new+=("$to")
    mkdir -p "$(dirname "$to")" && cp "$f" "$to.part" && cmp -s "$f" "$to.part" && continue
    rm -f "${new[@]/%/.part}"
    return 1
  done
  sync
  for to in "${new[@]}"; do
    mv "$to.part" "$to" && continue
    rm -f "${new[@]}" "${new[@]/%/.part}"
    return 1
  done
  sync
  for f in "${old[@]}"; do
    to="$SAVES/${f#saves/}"
    if cmp -s "$f" "$to"; then rm -f "$f"; else echo "Saves: $f differs from $to, which is used; both are kept"; fi
  done
  find saves -depth -type d -exec rmdir {} \; 2>/dev/null
  [ ${#new[@]} = 0 ] || echo "Saves: moved ${#new[@]} files to $SAVES"
  return 0
}
if ! move_saves; then
  echo "Saves: can't use $SAVES, staying in gcbuilder/saves"
  SAVES="$APP/saves"; mkdir -p "$SAVES"
fi

chmod +x gcbuilder
last=0
rm -f conf/quit
while :; do
  ./gcbuilder home "$last" conf/choice "${GC[@]}"
  code=$?
  [ $code = 10 ] || { echo "The home screen closed with code $code"; break; }
  ./gcbuilder play conf/choice "$SAVES"
  last=$?
  echo "The game ended with code $last"
  # It ended before its first picture with ReCube's graphics driver: once more, which takes BananaOS's (driver.cpp).
  case "$last $(cat conf/driver 2>/dev/null)" in
    "0 "*) ;;
    *" starting "* | *" again "*)
      echo "Again, with BananaOS's graphics driver"
      ./gcbuilder play conf/choice "$SAVES"
      last=$?
      echo "The game ended with code $last" ;;
  esac
  [ -e conf/quit ] && break # "Quit to BananaOS" in the game's menu
done
rm -f conf/quit
exit 0
