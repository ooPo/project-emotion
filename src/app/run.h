#pragma once

#include "app/options.h"
#include "app/watch.h"

struct Ps2;

// Holds and releases buttons and sticks at the cycles --press and --stick gave, so that a boot
// without a window can get past menus. Those before the machine's time, as after loading a
// state, are left out.
void schedule_presses(Ps2& ps2, const Options& options);

// Runs the machine to the cycles asked for, in a window or without, doing along the way what
// the options ask: the script's steps, saved states, screenshots, the milestone's picture. Then
// it writes what was asked for, prints the machine's state and its last frame's hash, and gives
// the status to exit with.
int run(Ps2& ps2, const Options& options, Watch& watch);
