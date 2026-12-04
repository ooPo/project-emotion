#pragma once

#include "common/types.h"
#include "target/target.h"

// Listens on `port` of this computer, and for as long as hosts come, passes their frames to
// the target and its frames to them, running the machine between whiles when it has a program.
// Returns the program's status: it doesn't return unless the port can't be had.
int serve_target(target::Target& target, u16 port);
