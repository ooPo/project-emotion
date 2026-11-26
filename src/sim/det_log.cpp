#include "sim/det_log.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <mutex>

namespace det_log {

namespace {

struct Log {
    std::FILE* file = nullptr;
    u64 hash = 0xCBF29CE484222325;
    u64 count = 0;
};

const char* prefix() {
    static const char* const value = std::getenv("PS2EMU_DET_LOG");
    return value;
}

u64 window(const char* name, u64 otherwise) {
    const char* value = std::getenv(name);
    return value != nullptr ? std::strtoull(value, nullptr, 0) : otherwise;
}

} // namespace

bool enabled() {
    static const bool on = prefix() != nullptr;
    return on;
}

// Each stream is written by one domain's thread, but a domain may move between threads, so a
// lock keeps the files whole.
void record(Stream stream, u64 time, u64 a, u64 b, u64 c, u64 d) {
    static std::array<Log, streams> logs;
    static std::mutex lock;
    static const u64 low = window("PS2EMU_DET_WIN_LO", 0);
    static const u64 high = window("PS2EMU_DET_WIN_HI", 0);
    const std::lock_guard held{lock};
    Log& log = logs[stream];
    if (log.file == nullptr) {
        log.file =
            std::fopen(std::format("{}.{}", prefix(), static_cast<u32>(stream)).c_str(), "w");
        if (log.file == nullptr) {
            return;
        }
    }
    for (const u64 x : {time, a, b, c, d}) {
        log.hash = (log.hash ^ x) * 0x100000001B3ull;
    }
    ++log.count;
    if ((time >= low && time <= high) || log.count % 4096 == 0) {
        std::fprintf(log.file, "%llu t=%llu h=%016llx | %llx %llx %llx %llx\n",
                     static_cast<unsigned long long>(log.count),
                     static_cast<unsigned long long>(time),
                     static_cast<unsigned long long>(log.hash), static_cast<unsigned long long>(a),
                     static_cast<unsigned long long>(b), static_cast<unsigned long long>(c),
                     static_cast<unsigned long long>(d));
    }
}

} // namespace det_log
