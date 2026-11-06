#include "gs/draw_thread.h"
#include "gs/software_renderer.h"
#include "gs/vram.h"
#include "gs/vulkan/gpu_primitive.h"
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

namespace {

// Primitives the GPU draws, over a 256x256 frame and Z buffer that start from random contents,
// overlapping so that order and depth matter.
GsPrimitive random_primitive(std::mt19937& random, Psm frame_psm, Psm z_psm) {
    const auto below = [&](u32 limit) { return static_cast<u32>(random() % limit); };
    GsPrimitive p{};
    p.type = below(3) == 0 ? GsPrimitiveType::Sprite : GsPrimitiveType::Triangle;
    p.gouraud = below(2) == 0;
    p.frame = u64{0} | (u64{4} << 16) | (u64{static_cast<u8>(frame_psm)} << 24) |
              (below(4) == 0 ? u64{below(0x10000)} << 32 | (u64{0xFF} << 56) : 0);
    p.zbuf = u64{64} | (u64{static_cast<u8>(z_psm) & 0xFu} << 24) | (u64{below(4) == 0} << 32);
    p.test = (u64{1} << 16) | (u64{below(4)} << 17);
    p.scissor = u64{below(16)} | (u64{240 + below(16)} << 16) | (u64{below(16)} << 32) |
                (u64{240 + below(16)} << 48);
    p.fba = below(4) == 0;
    p.scanmsk = below(8) == 0 ? 2 + below(2) : 0;
    for (GsVertex& v : p.vertices) {
        v.x = static_cast<s32>(below(260 * 16));
        v.y = static_cast<s32>(below(260 * 16));
        v.z = static_cast<u32>(random());
        v.r = static_cast<u8>(random());
        v.g = static_cast<u8>(random());
        v.b = static_cast<u8>(random());
        v.a = static_cast<u8>(random());
    }
    if (below(3) == 0) {
        // Small ones, as most are.
        for (GsVertex& v : p.vertices) {
            v.x = p.vertices[0].x + static_cast<s32>(below(400));
            v.y = p.vertices[0].y + static_cast<s32>(below(400));
        }
    }
    return p;
}

} // namespace

TEST_CASE("the GPU draws as the software renderer does", "[vulkan]") {
    const char* device = GENERATE("llvmpipe", "");
    auto context = context_on(device);
    INFO("on " << context->device_name());
    const Psm frame_psm = GENERATE(Psm::Ct32, Psm::Ct24, Psm::Ct16, Psm::Ct16s);
    const Psm z_psm = GENERATE(Psm::Z32, Psm::Z24, Psm::Z16, Psm::Z16s);
    INFO("frame " << int(frame_psm) << " Z " << int(z_psm));

    GpuVram gpu{*context};
    Vram cpu;
    std::mt19937 random{static_cast<u32>(frame_psm) * 64 + static_cast<u32>(z_psm)};
    // All of VRAM starts random, as 1024x1024 CT32 pixels.
    GsUpload fill{};
    fill.psm = Psm::Ct32;
    fill.width = 16;
    fill.columns = 1024;
    fill.pixels.resize(1024 * 1024);
    for (u32& pixel : fill.pixels) {
        pixel = static_cast<u32>(random());
    }
    fill.apply(cpu);
    gpu.upload(fill);

    SoftwareRenderer renderer;
    const GsClut clut{};
    for (int batch = 0; batch < 8; ++batch) {
        std::vector<GpuPrimitive> drawn;
        for (int i = 0; i < 40; ++i) {
            const GsPrimitive primitive = random_primitive(random, frame_psm, z_psm);
            const std::optional<GpuPrimitive> on_gpu = gpu_primitive_of(primitive);
            REQUIRE(on_gpu);
            drawn.push_back(*on_gpu);
            renderer.draw(primitive, cpu, clut);
        }
        gpu.draw(drawn);
    }

    std::vector<u8> read(Vram::size);
    gpu.read(read);
    std::size_t first_difference = 0;
    while (first_difference < read.size() &&
           read[first_difference] == cpu.bytes()[first_difference]) {
        ++first_difference;
    }
    INFO("first difference at byte " << first_difference);
    CHECK(first_difference == read.size());
}
