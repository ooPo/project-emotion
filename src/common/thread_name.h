#pragma once

#include <string>

// Names the calling thread, so that profilers and debuggers can tell the emulator's threads
// apart. Names longer than the host allows are cut short.
void name_this_thread(const std::string& name);
