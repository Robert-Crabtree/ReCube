<img src="gcbuilder/icon.png" width="128" alt="ReCube icon">

# ReCube

ReCube turns your own GameCube discs into native ARM64 games, right on the handheld. No PC is needed, and no emulator runs the game.

**Engine by HammyGameDev. Recomp by Producdevity** ([gekko-recomp](https://github.com/Producdevity/gekko-recomp) and
[Starlet](https://github.com/Producdevity/starlet)).

ReCube is made for the Anbernic RG DS Plus running [BananaOS](https://github.com/Bananalinux/BananaLinux). The regular RG DS is supported since test 57, with its right stick as the C-stick. Other devices are untested.

## What it does

- Finds your games in `roms/gc`: ISO, GCM, CISO, GCZ, RVZ and WIA.
- Recompiles a game once and keeps it in `roms/gc/recomps`. You start your games from the home screen.
- Keeps your saves in `saves/gc`, beside BananaOS's other saves.
- Uses the lower screen for a touch C-stick, a touch button if you want one (Z, or whatever you choose) and a settings menu (Anbernic button).
- Lets you put every GameCube button on any key, for each game.
- Has a Game Boy Advance on the lower screen for games that work together with one, such as Animal Crossing's island. It can also run your own
  games from `roms/gba`, with the saves BananaOS keeps for them.
- Learns which code a game uses most while you play, and places it together at a later start (one short recompile), so the processor waits less for it.
- Leaves out pictures by itself, but only where drawing would make a game run in slow motion, and aims to keep 30 a second on the screen
  (frame skip: Auto, Off, or a fixed 1 in 2 to 1 in 6).
- Can save a report when a picture looks wrong (Anbernic button, "Picture looks wrong?"), and saves one by itself when a game hangs or crashes
  (`gcbuilder/stuck-….zip`). Reports hold parts of the game, so never post one in public.

## Games

ReCube is early. These games are known to run on the handheld:

| Game | How it runs |
|---|---|
| Animal Crossing | Boots and shows the picture; not played far |
| Mario Kart: Double Dash!! | Mostly 55-60 fps in races |
| Super Mario Sunshine | Mostly 30 fps, its full speed; about 22-25 fps in busy parts of Delfino Plaza. Tests 26 to 34 fell to 20 fps; test 35 should bring the old speed back |
| Metroid Prime | Mostly 50-60 fps; 20-30 fps in heavy places (test 41 should help there, not yet confirmed); not played through |
| The Legend of Zelda: The Wind Waker | Mostly 30 fps, its full speed; not played through |
| The Simpsons: Hit & Run | Runs and is playable; about 37-60 fps, depending on the place |

Star Wars Rogue Squadron II: Rogue Leader opens since test 34 (60 fps in its first screens). Test 36 got it past its loading stop; test 38 plays it, but with many models missing, the player's ship among them. Test 39 brought them back. Test 40 made room for the textures of its levels: about 30 to 50 fps on the handheld, instead of 8 to 20. After some minutes it then dropped to 3 fps, because ReCube gave up that room when memory ran low; test 42 no longer does (confirmed). Test 43 repairs its pause menu, which could show half a picture on every second frame (not yet confirmed). Test 44 is for its settings page, where the game could stand still (not yet confirmed). Test 45 repairs the ground of the Tatooine training, which had big black holes, and draws distant ships with less work, but its new way of drawing lines made busy scenes much slower. Test 46 repairs that, and the noise behind the pause menu (not yet confirmed). Leaving the training could then use up all memory, which ended the game; test 47 is for that and draws the shadows there with less work (not yet confirmed).

Tests 45 and 46 broke several games: Animal Crossing, The Simpsons: Hit & Run and The Wind Waker closed soon after their start. Test 47 repaired most of that; Hit & Run still closed at its start. Test 48 is for that (not yet confirmed).

Test 48 is speed work for every game, with the same pictures: far fewer buffers handed to the graphics driver twice, fewer wake-ups between the threads, and smaller tables. How much it brings on the handheld is not measured yet.

Test 49 goes on with that. ReCube no longer copies about 340 KB of the game's memory for every picture in games such as Double Dash, the processor's cores stay out of their deep sleep while a game plays, the drawing threads come before less urgent work, and the program is optimised as a whole. Not measured on the handheld yet either.

Test 50 is for The Sims: Bustin' Out, which closed right after its start (not yet confirmed).
Test 51 brings a graphics driver of its own: the one BananaOS uses (Mesa 25.0.7), arranged for the games ReCube plays, so that the processor
spends less time in it. BananaOS itself is not changed. If no picture comes up with it, or a game crashes in its first half minute, ReCube goes back to
BananaOS's by itself; Speed and picture > Graphics driver chooses by hand. In a model on a PC the driver has about 30 to 43% fewer cache misses for code
and about 25% fewer instructions; how much faster games run on the handheld is not measured yet.

Test 51's driver works on the handheld, and Super Mario Sunshine and Metroid Prime run better with it.

Test 52 is for Rogue Leader's training: ReCube could not draw a kind of thin line the game uses there, up to 3,000 of them in every picture, and
finding that out each time took about half of the drawing thread's time. The lines are drawn now. The game's hand-written code hands its points over with less
work too, and every game spends a few percent less time on ReCube's own bookkeeping. Not measured on the handheld yet. Every recomp is
recompiled once at its next start.

Test 53 is for a crash of Rogue Leader: when the handheld was busy, the game's sound library got its turn too late, silenced everything, and then
used a sound channel that doesn't exist. The library is told now that it is on time, and the sound gets its turn while the game waits for the
graphics. The graphics thread also has a little less work per point and per texture, and the file ReCube saves after a crash needs about
1 MB of memory instead of up to 100. Not tried on the handheld yet. Every recomp is recompiled once at its next start.

Test 54 brings the Game Boy Advance (see below) and a rumble setting: Off, which is the normal one now, Low or Normal.

Test 55 shows the Game Boy Advance on the whole lower screen, with its icon see-through on top.

Test 56 removes the tearing on the lower screen: each new picture now appears at once, at the screen's refresh.

Test 57 is for the regular RG DS: everything fits its 640x480 screens, its right stick is the C-stick, and its upper touchscreen no longer presses what is on the lower one. Nothing changes on the RG DS Plus.

Test 58 is for European discs and the Crash Bandicoot games. Games from Europe now find a European console (50 Hz, or 60 where the game offers it); before, many of them stopped on a black screen, Crash Tag Team Racing among them. Crash Bandicoot: The Wrath of Cortex no longer closes at its first loading screen. Both run on a regular RG DS.

Test 59 is for speed in heavy games, Star Wars Rogue Squadron II above all. That game and the part of ReCube that draws it often waited for each other; now the game can work further ahead. Handing finished work to the graphics chip also has a thread of its own, on a processor core that was mostly idle. All of it belongs to "Speed boost". The gain on a handheld has not been measured yet.

Test 60 is for Super Smash Bros. Melee, whose menus showed only a line of text: the game clears the screen in a way ReCube read wrong, so that
everything drawn after it was thought to be hidden. A replay of its main menu on a PC shows the whole menu now. ReCube also draws the lit lines
the game uses, up to 900 in every picture, which it left out before and which slowed one scene down to 14 fps. Not yet confirmed on the handheld.

Test 61 changes the normal keys for every game: R1 is Z and R2 is R. "R halfway" (Super Mario Sunshine sprays with it) has no key any more; give
it one under Settings > Controls > Buttons, or put it on the touch button. A game whose keys you had changed around those keeps your own. The touch
button can be any button of the GameCube now, and the touch C-stick can be turned off. Super Smash Bros. Melee (USA) prepares 480 shaders before its
first start, so that stages and characters no longer appear piece by piece.

Test 62 leaves the touch button off until you ask for it, now that R1 is Z: Settings > Controls > Touch button. It stays where you had chosen what it
does or put it on the left, and in games where none of your keys is Z.

Test 63 is for speed again, above all in the heaviest scenes of Rogue Leader. Its pictures are drawn in up to 90 parts, and only 32 could wait in
line, so two processor cores kept stopping for each other; now a whole picture may wait. The game could also stand still for up to 130 ms while it
handed a picture over, with its sound and clock standing still too. In a made-up scene on a PC with the same kind of work a picture takes about 12 ms
instead of 17. Both belong to "Speed boost". The program is also arranged by a new profile of eight games. Not measured on a handheld yet; the new
"queues:" lines in log.txt show what still waits for what.

Test 64 follows the log of test 63, which shows that those stops are gone. In heavy battles automatic frame skip could try once, just as the scene got
much heavier, call it useless and then stay off for 20 seconds while the game ran in slow motion at 16 pictures a second. It judges such a scene anew
now; in a model of it the game runs about twice as fast and shows as many pictures as before. The core that prepares the drawing, the one that limits
Rogue Leader, also has less to do: finding textures again beside picture copies, unpacking textures and fetching memory for each part of a picture.
The gain of that on a handheld is not measured yet.

Test 65: after the handheld slept, the buttons no longer worked in a game. ReCube now opens the buttons, the touchscreen and the menu button anew when
it wakes, and tries again for a few seconds if nothing is pressed. A game's clock also no longer jumps ahead by the hours slept, except in games that
live by the time of day. The cause on the handheld is not proven; log.txt says "Woke up" and whether the buttons answer.

XIII did not start in test 31 and has not been tried since. Other games are untested, and many may not work yet.

## The Game Boy Advance on the lower screen

A small Game Boy Advance icon in the lower left corner of the lower screen switches between it and the touch C-stick with its button. The
picture fills the whole screen, and the icon is see-through on top of it. The buttons go with it: they play the Game Boy Advance while its picture shows, and the GameCube otherwise. It sits in the second controller
socket: from the start for Animal Crossing, and from your first tap on the icon for other games (Settings > Game Boy Advance > Link cable).

The icon is there in every game since test 60. While nothing runs on the Game Boy Advance, it opens the list of your own games.

- **Without a cartridge** it waits for what the GameCube game sends over the cable; once that has arrived, the icon shows it. For Animal Crossing's
  island, talk to Kapp'n at the dock.
- **With a cartridge**: pick one of your own `.gba` or `.zip` files from `roms/gba` in the list. It starts at once, and uses the same save as in
  BananaOS (`saves/gba`). To take it out again: Settings > Game Boy Advance > Cartridge. Before ReCube changes a save it keeps a copy in `gcbuilder/gba-backups`.
  "Turn it off and on" restarts it, which some GameCube games ask for.

Checked on a PC with Animal Crossing's own link code: the island goes over, shows, and comes back unchanged. Trading with a cartridge, as Pokémon
Colosseum does, is built but has not been tried with real games yet. The island has been seen on the handheld too.

## You need your own games

ReCube contains no games and no Nintendo code, and none can be downloaded here. Please don't ask for them or upload them. Use only copies
that you made from your own discs. ReCube is not affiliated with Nintendo.

## Installing

Download the zip of the newest build from [Releases](https://github.com/Robert-Crabtree/ReCube/releases) and unzip it into `roms/ports` on the card. Then put your
own games in `roms/gc` and start ReCube.

## Building

This repository holds the source. [gcbuilder/source/README.txt](gcbuilder/source/README.txt) explains how to build the program. Put the
finished `gcbuilder` program in the `gcbuilder` folder, then copy that folder and `ReCube.sh` to `roms/ports`.

The build runs in a Docker image: [gcbuilder/source/Dockerfile](gcbuilder/source/Dockerfile) is the environment (the
tools and the libraries of the handheld), and `make.sh` runs the steps in it — `build.sh` builds the program, `test.sh`
runs the tests, `driver.sh` builds the graphics driver, `package.sh` makes the release zip. The release holds the `gcbuilder` folder and `ReCube.sh`, for the
card's `roms/ports`. The CI does the same and publishes a release with every build of the branch and with every tag.

## License

[GPLv3](LICENSE). The font is DejaVu ([license](gcbuilder/source/FONT-LICENSE.txt)), and zlib is linked in
([license](gcbuilder/source/ZLIB-LICENSE.txt)). The Game Boy Advance is a part of [mGBA](https://mgba.io) 0.10.5 (MPL 2.0), unchanged; see
[gcbuilder/source/mgba/README.txt](gcbuilder/source/mgba/README.txt). How its cable's key exchange works is known from [Dolphin](https://dolphin-emu.org) (GPLv2 or later). The graphics driver is [Mesa](https://www.mesa3d.org)'s, mostly MIT, with changes and measurements from
[Pocket Native](https://github.com/whovian64/pocket-native) (MIT); see [gcbuilder/source/driver/README.txt](gcbuilder/source/driver/README.txt).
