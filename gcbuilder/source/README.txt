ReCube (GC Builder until test 19). Engine by HammyGameDev. Recomp by Producdevity: gekko-recomp (translator, runtime) and Starlet (graphics,
disc images), GPLv3, github.com/Producdevity/gekko-recomp. Licence: LICENSE. The font is DejaVu, see FONT-LICENSE.txt.
zlib is linked in, see ZLIB-LICENSE.txt.

Build: check out gekko-recomp 06584e4 with submodules, apply gekko-recomp.patch there and starlet.patch in
third_party/starlet, then
cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=toolchain.cmake -DCMAKE_BUILD_TYPE=Release -DENGINE=/path/to/gekko-recomp \
    -DGC_PROFILE_USE=$PWD/player.profdata
ninja -C build gcbuilder

player.profdata (how often each part of the player runs) and games/ID.layout, games/ID.programs come from recorded play;
gekko-recomp's README says how to make them. games/GMSE01.programs is from github.com/Producdevity/sms-linux-arm-port
(GPLv3). They hold counts, addresses and settings, nothing of a game.

icon/ holds ReCube's icon (recube.svg is the drawing). The app's own copy is icon.png beside the program; gameinfo.xml
tells BananaOS its name and picture.

A game without a games/ID.layout learns its own while it is played: ID.hot (counts), ID.map and ID.layout in the recomp's
folder. The game is recompiled with it at a later start.
