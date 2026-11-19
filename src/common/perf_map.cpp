#include "common/perf_map.h"

#include <cstdio>
#include <cstdlib>
#include <mutex>

#include <unistd.h>

namespace {

std::FILE* open_map() {
    if (std::getenv("PS2EMU_PERF_MAP") == nullptr) {
        return nullptr;
    }
    char path[64];
    std::snprintf(path, sizeof(path), "/tmp/perf-%d.map", static_cast<int>(getpid()));
    return std::fopen(path, "w");
}

} // namespace

void note_compiled_code(const void* code, std::size_t size, const char* unit, u32 guest_address) {
    static std::FILE* const map = open_map();
    if (map == nullptr || code == nullptr || size == 0) {
        return;
    }
    static std::mutex writing;
    const std::lock_guard lock{writing};
    std::fprintf(map, "%zx %zx %s 0x%08x\n", reinterpret_cast<std::size_t>(code), size, unit,
                 guest_address);
    std::fflush(map);
}
