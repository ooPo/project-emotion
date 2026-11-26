#pragma once

#include "common/types.h"

// Logs to find what makes two runs that should be the same part, as one run on one thread and
// another with its steps cut short (--cut-steps) must be the same (docs/testing.md, "When two runs
// differ"). With PS2EMU_DET_LOG=<prefix>, each stream below keeps a rolling hash of what it's
// noted, in <prefix>.<stream>, a line every 4,096 notes, and every note between
// PS2EMU_DET_WIN_LO and PS2EMU_DET_WIN_HI, times in ticks. Two runs' files differ first where
// they parted, which narrows the window for the next pair of runs. Off, each note is a test of a
// flag.
namespace det_log {

enum Stream : u32 {
    delivered_0 = 0, // What each domain is handed, by domain: delivered_0 + domain
    remote_read = 8, // The leader's reads of other domains' devices
    remote_write = 9,
    ee_run = 10,       // Each run of the EE's engine: where it began, and how far it went
    ee_exception = 11, // Each exception the EE takes
    streams = 12,
};

// Set once, before anything runs, from PS2EMU_DET_LOG: read where every note is made, so it's a
// plain flag rather than a call.
extern const bool on;

inline bool enabled() {
    return on;
}
void record(Stream stream, u64 time, u64 a, u64 b = 0, u64 c = 0, u64 d = 0);

inline void note(Stream stream, u64 time, u64 a, u64 b = 0, u64 c = 0, u64 d = 0) {
    if (on) {
        record(stream, time, a, b, c, d);
    }
}

} // namespace det_log
