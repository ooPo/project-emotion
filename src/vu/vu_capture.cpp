#include "vu/vu_capture.h"

#include <array>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <span>
#include <string>
#include <utility>

namespace {

constexpr std::array<char, 8> magic = {'V', 'U', 'C', 'A', 'P', '0', '0', '1'};
constexpr std::size_t most_captures = 4000;

// The starts of a program kept: the first two, then each power of ten.
bool kept_start(u64 count) {
    return count == 1 || count == 2 || count == 10 || count == 100 || count == 1000 ||
           count == 10000;
}

u64 hash_of(std::span<const u8> bytes) {
    u64 hash = 0xCBF29CE484222325;
    for (const u8 byte : bytes) {
        hash = (hash ^ byte) * 0x100000001B3;
    }
    return hash;
}

struct Capturer {
    std::filesystem::path folder;
    u64 code_writes_seen = ~u64{0};
    u64 code_hash = 0;
    std::map<std::pair<u32, u64>, u64> starts; // By start address and code
    std::size_t saved = 0;
};

Capturer* capturer() {
    static Capturer* const instance = [] () -> Capturer* {
        const char* folder = std::getenv("PS2EMU_VU_CAPTURE");
        if (folder == nullptr) {
            return nullptr;
        }
        std::filesystem::create_directories(folder);
        auto* made = new Capturer;
        made->folder = folder;
        return made;
    }();
    return instance;
}

template <typename T> void put(std::ofstream& out, const T& value) {
    out.write(reinterpret_cast<const char*>(&value), sizeof(value));
}

template <typename T> bool get(std::ifstream& in, T& value) {
    return static_cast<bool>(in.read(reinterpret_cast<char*>(&value), sizeof(value)));
}

} // namespace

void capture_vu_program(VectorUnit& vu, u32 pc, u32 top, u32 itop) {
    Capturer* const c = capturer();
    if (c == nullptr || c->saved >= most_captures) {
        return;
    }
    // The code is hashed again only once it's been written since.
    if (*vu.code_writes() != c->code_writes_seen) {
        c->code_writes_seen = *vu.code_writes();
        c->code_hash = hash_of(vu.code().bytes());
    }
    const u64 count = ++c->starts[{pc, c->code_hash}];
    if (!kept_start(count)) {
        return;
    }
    const auto path = c->folder / std::format("vu1_{:04x}_{:016x}_{}.vucap", pc, c->code_hash,
                                              count);
    std::ofstream out{path, std::ios::binary};
    out.write(magic.data(), magic.size());
    put(out, pc);
    put(out, top);
    put(out, itop);
    put(out, static_cast<u32>(sizeof(VuRegisters)));
    put(out, static_cast<u32>(vu.code().size()));
    put(out, static_cast<u32>(vu.data().size()));
    out.write(reinterpret_cast<const char*>(vu.code().bytes().data()),
              static_cast<std::streamsize>(vu.code().size()));
    out.write(reinterpret_cast<const char*>(vu.data().bytes().data()),
              static_cast<std::streamsize>(vu.data().size()));
    put(out, vu.registers());
    ++c->saved;
}

std::optional<VuCapture> read_vu_capture(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    std::array<char, 8> found{};
    if (!in.read(found.data(), found.size()) || found != magic) {
        return std::nullopt;
    }
    VuCapture capture;
    u32 registers_size = 0;
    u32 code_size = 0;
    u32 data_size = 0;
    if (!get(in, capture.pc) || !get(in, capture.top) || !get(in, capture.itop) ||
        !get(in, registers_size) || !get(in, code_size) || !get(in, data_size) ||
        registers_size != sizeof(VuRegisters)) {
        return std::nullopt;
    }
    capture.code.resize(code_size);
    capture.data.resize(data_size);
    if (!in.read(reinterpret_cast<char*>(capture.code.data()), code_size) ||
        !in.read(reinterpret_cast<char*>(capture.data.data()), data_size) ||
        !get(in, capture.registers)) {
        return std::nullopt;
    }
    return capture;
}
