#!/bin/bash
# Moving the saves from gcbuilder/saves to saves/gc, with a pretend card. bash saves.sh ../../../ReCube.sh
L=$1; # A second argument: a folder with busybox links to put first on PATH.
 [ -n "$2" ] && export PATH="$2:$PATH"; T=$(mktemp -d); fails=0
ok() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fails=1; fi; }
new() { C=$T/$1; A=$C/roms/ports/gcbuilder; O="$A/saves/USA/Card A"; N="$C/saves/gc/USA/Card A"; mkdir -p "$A"; cp $L $C/roms/ports/ReCube.sh
  printf '#!/bin/bash\necho "ran: $*" >> ran\n[ "$1" = home ] && { [ -e once ] && exit 0; touch once; exit 10; }\nexit 0\n' > $A/gcbuilder; }
go() { rm -f $A/once $A/ran; bash $C/roms/ports/ReCube.sh; R=$(grep -c . $A/ran); }
fill() { mkdir -p "$O/removed-1"; echo one > "$O/01-GAFE-town.gci"; echo two > "$O/01-GM4E-kart data.gci"; echo id > "$O/card.txt"; echo rm > "$O/removed-1/x.gci"; echo raw > $A/saves/memcard-a.raw.imported; }
new fresh; go; ok "fresh: folder made, passed to the player" '[ -d $C/saves/gc ] && [ ! -e $A/saves ] && grep -q "play conf/choice $C/saves/gc" $A/ran'
new move; fill; go; ok "move: all four there" '[ "$(cat "$N/01-GAFE-town.gci" "$N/01-GM4E-kart data.gci" "$N/card.txt" "$N/removed-1/x.gci" | tr "\n" ,)" = one,two,id,rm, ]'
ok "move: old ones gone, loose file left" '[ ! -e $A/saves/USA ] && [ -e $A/saves/memcard-a.raw.imported ]'; ok "move: logged, no leftovers" 'grep -q "moved 4 files" $A/log.txt && [ -z "$(find $C -name "*.part" -o -name .try)" ]'
go; ok "second start: nothing new" '[ $(grep -c "Saves:" $A/log.txt) = 1 ] && [ "$(cat "$N/01-GAFE-town.gci")" = one ]'
new both; fill; mkdir -p "$N"; echo newer > "$N/01-GAFE-town.gci"; echo id > "$N/card.txt"; go
ok "both: neither lost, others moved" '[ "$(cat "$N/01-GAFE-town.gci")" = newer ] && [ "$(cat "$O/01-GAFE-town.gci")" = one ] && [ -e "$N/01-GM4E-kart data.gci" ] && [ ! -e "$O/card.txt" ] && grep -q "both are kept" $A/log.txt'
new blocked; fill; echo x > $C/saves; go; ok "can't make saves/gc: old folder used, untouched" 'grep -q "play conf/choice $A/saves" $A/ran && [ "$(cat "$O/01-GAFE-town.gci")" = one ]'
new full; fill; mkdir -p $T/bin; printf '#!/bin/bash\ncase "$1" in *kart*) head -c 1 "$1" > "$2"; exit 1;; esac\nexec /bin/cp "$@"\n' > $T/bin/cp; chmod +x $T/bin/cp; P=$PATH; PATH=$T/bin:$PATH; go; PATH=$P
ok "card full: old folder used, whole, no copies left" 'grep -q "play conf/choice $A/saves" $A/ran && [ $(find "$O" -type f | wc -l) = 4 ] && [ -z "$(find $C/saves -type f)" ]'
go; ok "room again: moved" '[ $(find "$N" -type f | wc -l) = 4 ] && [ ! -e "$O" ] && grep -q "play conf/choice $C/saves/gc" $A/ran'
new cut; fill; mkdir -p "$N"; echo on > "$N/01-GAFE-town.gci.part"; go; ok "power cut while copying: whole after" '[ "$(cat "$N/01-GAFE-town.gci")" = one ] && [ -z "$(find $C -name "*.part")" ]'
rm -rf "$T"; echo "fails: $fails"
