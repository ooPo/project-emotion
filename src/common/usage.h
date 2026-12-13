#pragma once

#include "common/types.h"

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <string>
#include <unordered_map>

// A census of the hardware features a program uses: which IPU commands with which options, which
// VIF codes and UNPACK formats, which DMA modes and tags, which GS modes, and so on. Each unit
// notes what it's asked to do, as a family ("vif.code") and a detail that tells uses apart, named
// the first time it's seen. Comparing a game's census with the census of the programs held to a
// PS2 says what a game relies on that nothing has checked.
//
// The families that begin "bios." count what's asked of the BIOS and not of the hardware: the
// EE's system calls (ee_exceptions.cpp), and the IOP's calls through imports and its opens
// (iop.cpp). Project Tabula's census is made from those.
//
// Counting is off until enable(), which any thread may call at any time, and costs only a test of
// a flag while it is. Each thread counts on its own, and save() adds them up, so call it once
// nothing else is running.
namespace usage {

namespace detail {

struct Key {
    const char* family;
    u64 detail;

    bool operator==(const Key&) const = default;
};

struct KeyHash {
    std::size_t operator()(const Key& key) const {
        return std::hash<const void*>{}(key.family) ^ (key.detail * 0x9E3779B97F4A7C15ull);
    }
};

struct Entry {
    std::string name;
    u64 count = 0;
};

using Counts = std::unordered_map<Key, Entry, KeyHash>;

extern std::atomic<bool> on;
Counts& local_counts();

} // namespace detail

void enable();
bool enabled();

// A disc's game is started by the BIOS's own programs, the browser and the logo among them.
// What's asked of the BIOS before the game's own program is opened isn't the game's, so it's
// noted apart, in families that begin "bios.before.". `await_program` says a run begins at
// the reset with a disc, and `program_opened` that the game's program has been: until then
// `before_program` is true. A run that starts a program itself, or from a saved state, never
// waits.
void await_program();
void program_opened();
bool before_program();

// One use of what `detail` stands for in `family`, a string that lives as long as the program.
// `describe` gives it a name, the first time each thread sees it.
template <class Describe> void note(const char* family, u64 detail, Describe&& describe) {
    if (!detail::on.load(std::memory_order_relaxed)) [[likely]] {
        return;
    }
    auto [found, fresh] = detail::local_counts().try_emplace(detail::Key{family, detail});
    if (fresh) {
        found->second.name = describe();
    }
    ++found->second.count;
}

// Writes every use noted so far, one to a line, as family, name and count separated by tabs, in
// order. False if the file can't be written.
bool save(const std::filesystem::path& path);

} // namespace usage
