// ReCube's own build of the graphics driver, in gcbuilder/driver (source/driver has what it is made from).
#pragma once

namespace driver {
// Before the first use of the graphics. Starts the program anew with ReCube's driver in front of the system's, or returns:
// it is running already, not wanted, not there, not made for this chip, or no picture came up with it before.
void use(bool wanted, char** argv);
// ReCube's is running.
bool running();
// ReCube's was wanted and the system's is running.
bool gave_way();
// Pictures are on the screen.
void works();
// The game has run for a while: a later crash is not put down to the driver.
void proven();
// The game crashed. Before proven() ReCube's driver may be why, so the next start takes the system's. If
// the game ends early with that one too, it was not the driver.
void trouble();
// The player chose a driver by hand: what went wrong before no longer counts.
void forget();
}
