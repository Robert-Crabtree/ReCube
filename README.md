# ReCube

ReCube turns your own GameCube discs into native ARM64 games, right on the handheld. No PC is needed, and no emulator runs the game.

**Engine by HammyGameDev. Recomp by Producdevity** ([gekko-recomp](https://github.com/Producdevity/gekko-recomp) and
[Starlet](https://github.com/Producdevity/starlet)).

ReCube is made for the Anbernic RG DS Plus running [BananaOS](https://github.com/Bananalinux/BananaLinux). Other devices are untested.

> The app was called GC Builder until test 19, and its files and screens still say so. The next version gets the new name.

## What it does

- Finds your games in `roms/gc`: ISO, GCM, CISO, GCZ, RVZ and WIA.
- Recompiles a game once and keeps it in `roms/gc/recomps`. You start your games from the home screen.
- Uses the lower screen for a touch C-stick, a touch Z button and a settings menu (Anbernic button).
- Lets you put every GameCube button on any key, for each game.

## Games

ReCube is early. These games are known to run on the handheld:

| Game | How it runs |
|---|---|
| Animal Crossing | Boots and shows the picture; not played far |
| Mario Kart: Double Dash!! | Mostly 55-60 fps in races |
| Super Mario Sunshine | Mostly 30 fps, its full speed; some graphics glitches |

Other games are untested, and many may not work yet.

## You need your own games

ReCube contains no games and no Nintendo code, and none can be downloaded here. Please don't ask for them or upload them. Use only copies
that you made from your own discs. ReCube is not affiliated with Nintendo.

## Building

This repository holds the source. [gcbuilder/source/README.txt](gcbuilder/source/README.txt) explains how to build the program. Put the
finished `gcbuilder` program in the `gcbuilder` folder, then copy that folder and `GC Builder.sh` to `roms/ports`.

## License

[GPLv3](LICENSE). The font is DejaVu ([license](gcbuilder/source/FONT-LICENSE.txt)), and zlib is linked in
([license](gcbuilder/source/ZLIB-LICENSE.txt)).
