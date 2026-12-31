ReCube's graphics driver
========================

The Panfrost driver of Mesa 25.0.7 (https://www.mesa3d.org, MIT and similar licences), the one BananaOS uses, with the
same options. BananaOS's own files are not touched: ReCube starts its games with these files in front of them
(../driver.cpp), and goes back to BananaOS's when no picture comes up or a game crashes in its first half minute.

mesa.patch            what is different from Mesa 25.0.7
    pan_bo.c          a buffer in the driver's store stays mapped                       (Pocket Native)
    pan_job.c         going back to the same framebuffer goes on with its drawing pass  (Pocket Native)
    bi_ra.c           shaders are compiled faster                                       (Pocket Native)
    pan_pack_helpers.h, pan_util.h   the two patches BananaOS has too
    pan_cmdstream.c, pan_context.h   repeated models: each gets its own vertex count, as in Mesa 26.2.4
games.profdata.xz     which code of the driver games use, so that the compiler places it together. Counts only, no part of
                      any game. Recorded with ReCube's reports of five games, and merged with Pocket Native's.

Pocket Native: https://github.com/whovian64/pocket-native, by fearkov and whovian, MIT (LICENSE-pocket-native.txt).
../driver.sh fetches Mesa, applies the patch and builds the driver into gcbuilder/driver.
