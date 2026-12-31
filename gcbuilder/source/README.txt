ReCube (GC Builder until test 19). Engine by HammyGameDev. Recomp by Producdevity: gekko-recomp (translator, runtime) and Starlet (graphics,
disc images), GPLv3, github.com/Producdevity/gekko-recomp. Licence: LICENSE. The font is DejaVu, see FONT-LICENSE.txt.
zlib is linked in, see ZLIB-LICENSE.txt.

Build: check out gekko-recomp 06584e4 with submodules, apply gekko-recomp.patch there and starlet.patch in
third_party/starlet, then
cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=toolchain.cmake -DCMAKE_BUILD_TYPE=Release -DENGINE=/path/to/gekko-recomp \
    -DGC_PROFILE_USE=$PWD/player.profdata
ninja -C build gcbuilder

Docker: the image from Dockerfile is the environment (the tools, the arm64 libraries of the handheld and the ones for
the tests), and the steps are the process: engine.sh fetches and patches gekko-recomp, build.sh builds the program, driver.sh builds the graphics
driver, test.sh runs the tests and package.sh makes
the release. make.sh builds the image and runs the steps in it with the repository mounted, so a developer and the CI
do the same thing. The image uses Clang 18 and GCC 14's C++ library, the ones the profile was made with; another
compiler throws most of the profile away.

The release is a zip with ReCube.sh and the gcbuilder folder side by side, the program inside the folder and the
source beside it (the engine's source too: the program is made of it). It is extracted into the card's roms/ports,
where BananaOS finds the folder's gameinfo.xml and its paths are relative to that root. The version in the zip's name
is the one ReCube.sh writes in the log.

player.profdata (how often each part of the player runs) and games/ID.layout, games/ID.programs come from recorded play;
gekko-recomp's README says how to make them. games/GMSE01.programs is from github.com/Producdevity/sms-linux-arm-port
(GPLv3). They hold counts, addresses and settings, nothing of a game.

driver/ is what ReCube's own graphics driver is made from (driver/README.txt), and driver.cpp chooses between it and the
system's. ReCube works without it too.

icon/ holds ReCube's icon (recube.svg is the drawing). The app's own copy is icon.png beside the program; gameinfo.xml
tells BananaOS its name and picture.

A game without a games/ID.layout learns its own while it is played: ID.hot (counts), ID.map and ID.layout in the recomp's
folder. The game is recompiled with it at a later start.

mgba/ is the part of mGBA that runs the Game Boy Advance on the lower screen (mgba/README.txt, Mozilla Public License 2.0). gba.cpp is
the console, gba_port.cpp its thread and the link cable, cartridge.cpp the games from roms/gba and their saves. The cable's key exchange
(Starlet, src/dsp) follows what Dolphin (GPLv2 or later) found out about it.
