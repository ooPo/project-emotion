#include "gs/draw_thread.h"
#include "gs/vram.h"
#include "gs/vulkan/gpu_vram.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cstring>
#include <random>
#include <vector>

// VRAM on the GPU must hold exactly what the CPU's does. These run on lavapipe, Mesa's Vulkan on
// the CPU, so they need no GPU, and on the host's own GPU when there is one.

namespace {

std::unique_ptr<VulkanContext> context_on(const char* device) {
    auto context = VulkanContext::create(device);
    if (!context) {
        SKIP("no Vulkan device matching \"" << device << "\"");
    }
    return context;
}

constexpr Psm formats[] = {Psm::Ct32, Psm::Ct24, Psm::Ct16, Psm::Ct16s, Psm::T8,
                           Psm::T4,   Psm::T8h,  Psm::T4hl, Psm::T4hh,  Psm::Z32,
                           Psm::Z24,  Psm::Z16,  Psm::Z16s};

} // namespace

TEST_CASE("uploads land in GPU VRAM as in the CPU's", "[vulkan]") {
    const char* device = GENERATE("llvmpipe", "");
    auto context = context_on(device);
    INFO("on " << context->device_name());
    GpuVram gpu{*context};
    Vram cpu;

    std::mt19937 random{1};
    const auto below = [&](u32 limit) { return static_cast<u32>(random() % limit); };
    for (int i = 0; i < 60; ++i) {
        const Psm psm = formats[i % std::size(formats)];
        GsUpload upload{};
        upload.psm = psm;
        upload.base = below(0x3000);
        upload.width = 1 + below(16);
        upload.left = below(2048);
        upload.top = below(2048);
        // Some wider than their buffers, and some past 2048 columns, which write places twice.
        upload.columns = i % 10 == 9 ? 2048 + below(400) : 1 + below(200);
        upload.x = below(upload.columns);
        upload.y = below(4);
        upload.pixels.resize(1 + below(6000));
        for (u32& pixel : upload.pixels) {
            pixel = static_cast<u32>(random());
        }
        upload.apply(cpu);
        gpu.upload(upload);
    }

    std::vector<u8> read(Vram::size);
    gpu.read(read);
    const std::vector<u8>& expected = cpu.bytes();
    std::size_t first_difference = 0;
    while (first_difference < read.size() && read[first_difference] == expected[first_difference]) {
        ++first_difference;
    }
    INFO("first difference at byte " << first_difference);
    CHECK(first_difference == read.size());
}

TEST_CASE("GPU VRAM keeps what's written to it", "[vulkan]") {
    auto context = context_on("llvmpipe");
    GpuVram gpu{*context};
    std::vector<u8> bytes(Vram::size);
    std::mt19937 random{2};
    for (u8& byte : bytes) {
        byte = static_cast<u8>(random());
    }
    gpu.write(bytes);
    std::vector<u8> read(Vram::size);
    gpu.read(read);
    CHECK(read == bytes);
}
