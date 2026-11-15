// Runs a GS probe's commands through the emulator's GS, writing what it reads back in the same
// form tests/hardware/gs_probe.c does on a real PS2, so the two can be compared byte for byte.
//
// usage: gs-replay [--usage <path>] [--gpu] <commands> <output>
//
// --usage writes which of the GS's features the commands used, as ps2emu's does. --gpu draws
// through the GPU (Vulkan), as ps2emu does by default, instead of the CPU's software renderer.
//
// The commands are the probe's: little-endian 64-bit words, the magic "GSPROBE1", then
// `1 register value` to write a register and `2 bitbltbuf trxpos trxreg qwc` to read VRAM back,
// ending with 0.

#include "common/usage.h"
#include "gs/gs.h"
#include "sim/scheduler.h"
#if PS2_HAS_VULKAN
#include "gs/vulkan/gpu_drawing.h"
#include "gs/vulkan/vulkan_context.h"
#endif

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <print>
#include <string_view>
#include <vector>

namespace {

std::vector<u64> read_words(const char* path) {
    std::ifstream file{path, std::ios::binary};
    const std::vector<char> bytes{std::istreambuf_iterator<char>{file}, {}};
    if (bytes.size() < 8 || std::memcmp(bytes.data(), "GSPROBE1", 8) != 0) {
        return {};
    }
    std::vector<u64> words((bytes.size() - 8) / 8);
    std::memcpy(words.data(), bytes.data() + 8, words.size() * 8);
    return words;
}

} // namespace

int main(int argc, char** argv) {
    const char* usage_path = nullptr;
    bool gpu = false;
    while (argc > 3) {
        const std::string_view flag{argv[1]};
        if (flag == "--usage" && argc > 4) {
            usage_path = argv[2];
            usage::enable();
            argv += 2;
            argc -= 2;
        } else if (flag == "--gpu") {
            gpu = true;
            argv += 1;
            argc -= 1;
        } else {
            break;
        }
    }
    if (argc != 3) {
        std::println(stderr, "usage: gs-replay [--usage <path>] [--gpu] <commands> <output>");
        return 64;
    }
    const std::vector<u64> words = read_words(argv[1]);
    if (words.empty()) {
        std::println(stderr, "gs-replay: {} holds no probe commands", argv[1]);
        return 65;
    }
    std::ofstream out{argv[2], std::ios::binary};

    Scheduler scheduler;
    Gs gs{scheduler};
    if (gpu) {
#if PS2_HAS_VULKAN
        std::unique_ptr<VulkanContext> context = VulkanContext::create();
        if (!context) {
            std::println(stderr, "gs-replay: no Vulkan device to draw with");
            return 69;
        }
        gs.use_drawing([&context](Vram& vram) {
            return std::make_unique<GpuDrawing>(std::move(context), vram);
        });
#else
        std::println(stderr, "gs-replay: built without Vulkan");
        return 69;
#endif
    }
    std::size_t at = 0;
    int reads = 0;
    while (at < words.size() && words[at] != 0) {
        const u64 kind = words[at++];
        if (kind == 1 && at + 2 <= words.size()) {
            gs.write_register(static_cast<u8>(words[at]), words[at + 1]);
            at += 2;
        } else if (kind == 2 && at + 4 <= words.size()) {
            gs.write_register(Gs::reg_bitbltbuf, words[at]);
            gs.write_register(Gs::reg_trxpos, words[at + 1]);
            gs.write_register(Gs::reg_trxreg, words[at + 2]);
            gs.write_register(Gs::reg_trxdir, 1);
            for (u64 i = 0; i < words[at + 3] * 2; ++i) {
                const u64 value = gs.read_hwreg();
                out.write(reinterpret_cast<const char*>(&value), sizeof(value));
            }
            at += 4;
            ++reads;
        } else {
            std::println(stderr, "gs-replay: unknown command {} at word {}", kind, at - 1);
            return 65;
        }
    }
    std::println("gs-replay: {} reads", reads);
    if (usage_path != nullptr && !usage::save(usage_path)) {
        std::println(stderr, "gs-replay: can't write {}", usage_path);
        return 1;
    }
    return 0;
}
