#pragma once

#include "common/types.h"

#include <chrono>

struct Ps2;

// Reports how fast a run went, and how each thread spent its time, so that the slowest part
// stands out. A thread's time is running its domain, or waiting for the others.
void print_stats(const Ps2& ps2, Tick guest, std::chrono::nanoseconds wall);
