#include "gs/draw_thread.h"
#include "gs/software_renderer.h"
#include "gs/vram.h"
#include "gs/vulkan/gpu_drawing.h"
#include "gs/vulkan/gpu_primitive.h"
#include "gs/vulkan/gpu_vram.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

// VRAM on the GPU must hold exactly what the CPU's does. These run on lavapipe, Mesa's Vulkan on
// the CPU, so they need no GPU, and on the host's own GPU when there is one.

namespace {

std::unique_ptr<VulkanContext> context_on(const char* device) {
    // Mesa's optimiser takes three minutes over the drawing shader each time it changes, in every
    // test that draws, and twenty seconds without; the tests draw too little for its code's
    // speed to matter. A setting made outside is left alone.
    setenv("GALLIVM_PERF", "nopt", 0);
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
    constexpr GsPrimitiveType types[] = {GsPrimitiveType::Triangle,  GsPrimitiveType::Triangle,
                                         GsPrimitiveType::Triangle,  GsPrimitiveType::Sprite,
                                         GsPrimitiveType::Sprite,    GsPrimitiveType::Line,
                                         GsPrimitiveType::LineStrip, GsPrimitiveType::Point};
    p.type = types[below(8)];
    p.gouraud = below(2) == 0;
    p.frame = u64{0} | (u64{4} << 16) | (u64{static_cast<u8>(frame_psm)} << 24) |
              (below(4) == 0 ? u64{below(0x10000)} << 32 | (u64{0xFF} << 56) : 0);
    p.zbuf = u64{64} | (u64{static_cast<u8>(z_psm) & 0xFu} << 24) | (u64{below(4) == 0} << 32);
    // Every test and stage of the pipeline, each on about half the time.
    p.test = (u64{1} << 16) | (u64{below(4)} << 17) | below(2) | (u64{below(8)} << 1) |
             (u64{below(256)} << 4) | (u64{below(4)} << 12) | (u64{below(2)} << 14) |
             (u64{below(2)} << 15);
    p.fogged = below(2) == 0;
    p.fogcol = below(0x1000000);
    p.blended = below(2) == 0;
    p.antialiased = below(4) == 0;
    p.alpha = below(4) | (u64{below(4)} << 2) | (u64{below(4)} << 4) | (u64{below(4)} << 6) |
              (u64{below(256)} << 32);
    p.pabe = below(2);
    p.colclamp = below(2);
    p.dthe = below(2);
    p.dimx = (u64{static_cast<u32>(random())} << 32) | static_cast<u32>(random());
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
        v.fog = static_cast<u8>(random());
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

namespace {

// Random primitives into a frame of one format and a Z buffer of each, on one device. A test for
// each device and frame format, so that they run side by side: as one test this took as long as
// everything else put together.
void draws_as_the_software_renderer(const char* device, Psm frame_psm) {
    auto context = context_on(device);
    INFO("on " << context->device_name());
    // One GPU VRAM for the four Z formats, each of which fills all of it before it draws: making
    // one compiles the drawing shader, which takes Mesa three seconds every time.
    GpuVram gpu{*context};
    for (const Psm z_psm : {Psm::Z32, Psm::Z24, Psm::Z16, Psm::Z16s}) {
        INFO("frame " << int(frame_psm) << " Z " << int(z_psm));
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
}

} // namespace

TEST_CASE("the GPU draws as the software renderer does, to CT32 on Mesa", "[vulkan]") {
    draws_as_the_software_renderer("llvmpipe", Psm::Ct32);
}
TEST_CASE("the GPU draws as the software renderer does, to CT24 on Mesa", "[vulkan]") {
    draws_as_the_software_renderer("llvmpipe", Psm::Ct24);
}
TEST_CASE("the GPU draws as the software renderer does, to CT16 on Mesa", "[vulkan]") {
    draws_as_the_software_renderer("llvmpipe", Psm::Ct16);
}
TEST_CASE("the GPU draws as the software renderer does, to CT16S on Mesa", "[vulkan]") {
    draws_as_the_software_renderer("llvmpipe", Psm::Ct16s);
}
TEST_CASE("the GPU draws as the software renderer does, to CT32 on the host's GPU", "[vulkan]") {
    draws_as_the_software_renderer("", Psm::Ct32);
}
TEST_CASE("the GPU draws as the software renderer does, to CT24 on the host's GPU", "[vulkan]") {
    draws_as_the_software_renderer("", Psm::Ct24);
}
TEST_CASE("the GPU draws as the software renderer does, to CT16 on the host's GPU", "[vulkan]") {
    draws_as_the_software_renderer("", Psm::Ct16);
}
TEST_CASE("the GPU draws as the software renderer does, to CT16S on the host's GPU", "[vulkan]") {
    draws_as_the_software_renderer("", Psm::Ct16s);
}

namespace {

u32 float_bits(float value) {
    u32 bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

// A random texture, in the top half of VRAM, away from the frame and Z buffer the primitives draw
// to, with every texture register random.
void texture(GsPrimitive& p, std::mt19937& random) {
    const auto below = [&](u32 limit) { return static_cast<u64>(random() % limit); };
    constexpr u64 texture_formats[] = {0x00, 0x01, 0x02, 0x0A, 0x13, 0x14, 0x1B,
                                       0x24, 0x2C, 0x30, 0x31, 0x32, 0x3A};
    constexpr u64 clut_formats[] = {0x00, 0x02, 0x0A};
    p.textured = true;
    p.use_uv = below(2) == 0;
    p.tex0 = (0x2000 + below(0x1000)) | ((1 + below(8)) << 14) |
             (texture_formats[below(13)] << 20) | (below(9) << 26) | (below(9) << 30) |
             (below(2) << 34) | (below(4) << 35) | (clut_formats[below(3)] << 51) |
             (below(32) << 56);
    p.tex1 = below(2) | (below(4) << 2) | (below(2) << 5) | (below(6) << 6) | (below(4) << 19) |
             (below(0x1000) << 32);
    const auto mip = [&] { return (0x2000 + below(0x1000)) | ((1 + below(8)) << 14); };
    p.miptbp1 = mip() | (mip() << 20) | (mip() << 40);
    p.miptbp2 = mip() | (mip() << 20) | (mip() << 40);
    // Region clamps and repeats within 256 texels, so the texture can't reach the frame.
    p.clamp = below(4) | (below(4) << 2) | (below(256) << 4) | (below(256) << 14) |
              (below(256) << 24) | (below(256) << 34);
    p.texa = below(256) | (below(2) << 15) | (below(256) << 32);
    for (GsVertex& v : p.vertices) {
        v.u = static_cast<u32>(below(0x4000));
        v.v = static_cast<u32>(below(0x4000));
        const float q = below(16) == 0 ? 0.0F
                                       : (below(8) == 0 ? -1.0F : 1.0F) *
                                             (0.05F + static_cast<float>(below(4000)) / 1000.0F);
        v.s = float_bits((static_cast<float>(below(4000)) / 1000.0F - 2.0F) * q);
        v.t = float_bits((static_cast<float>(below(4000)) / 1000.0F - 2.0F) * q);
        v.q = float_bits(q);
    }
}

} // namespace

TEST_CASE("the GPU textures as the software renderer does", "[vulkan]") {
    const char* device = GENERATE("llvmpipe", "");
    auto context = context_on(device);
    INFO("on " << context->device_name());

    GpuVram gpu{*context};
    Vram cpu;
    std::mt19937 random{7};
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

    std::vector<GsClut> cluts(4);
    for (GsClut& clut : cluts) {
        for (u32& entry : clut) {
            entry = static_cast<u32>(random());
        }
    }

    SoftwareRenderer renderer;
    for (int batch = 0; batch < 12; ++batch) {
        std::vector<GpuPrimitive> drawn;
        for (int i = 0; i < 40; ++i) {
            GsPrimitive primitive = random_primitive(random, Psm::Ct32, Psm::Z32);
            texture(primitive, random);
            const auto clut = static_cast<u32>(random() % cluts.size());
            const std::optional<GpuPrimitive> on_gpu = gpu_primitive_of(primitive, clut);
            REQUIRE(on_gpu);
            drawn.push_back(*on_gpu);
            renderer.draw(primitive, cpu, cluts[clut]);
            if (std::getenv("DEBUG_TEXTURES") != nullptr) {
                gpu.draw(std::span{&drawn.back(), 1}, cluts);
                std::vector<u8> now(Vram::size);
                gpu.read(now);
                if (now != cpu.bytes()) {
                    std::size_t at = 0;
                    while (now[at] == cpu.bytes()[at]) {
                        ++at;
                    }
                    for (u32 py = 0; py < 256; ++py) {
                        for (u32 px = 0; px < 256; ++px) {
                            const u32 address = cpu.byte_address(Psm::Ct32, 0, 4, px, py);
                            u32 mine = 0;
                            u32 theirs = 0;
                            std::memcpy(&mine, now.data() + address, 4);
                            std::memcpy(&theirs, cpu.bytes().data() + address, 4);
                            if (mine != theirs) {
                                UNSCOPED_INFO("pixel " << px << "," << py << " gpu " << std::hex
                                                       << mine << " cpu " << theirs << std::dec);
                                px = py = 256;
                            }
                        }
                    }
                    const GsVertex& a = primitive.vertices[0];
                    const GsVertex& b = primitive.vertices[1];
                    UNSCOPED_INFO("a " << a.x << "," << a.y << " uv " << a.u << "," << a.v << " b "
                                       << b.x << "," << b.y << " uv " << b.u << "," << b.v
                                       << " color " << int(b.r) << " " << int(b.g) << " "
                                       << int(b.b) << " " << int(b.a));
                    FAIL("batch " << batch << " primitive " << i << " type " << int(primitive.type)
                                  << " uv " << primitive.use_uv << " tex0 " << std::hex
                                  << primitive.tex0 << " tex1 " << primitive.tex1 << " clamp "
                                  << primitive.clamp << " texa " << primitive.texa << std::dec
                                  << " at " << at << " gpu " << int(now[at]) << " cpu "
                                  << int(cpu.bytes()[at]));
                }
            }
        }
        if (std::getenv("DEBUG_TEXTURES") == nullptr) {
            gpu.draw(drawn, cluts);
        }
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

TEST_CASE("drawing through the GPU leaves VRAM as the software renderer does", "[vulkan]") {
    const char* device = GENERATE("llvmpipe", "");
    auto context = context_on(device);
    INFO("on " << context->device_name());

    std::mt19937 random{11};
    Vram reference;
    Vram vram;
    GsUpload fill{};
    fill.psm = Psm::Ct32;
    fill.width = 16;
    fill.columns = 1024;
    fill.pixels.resize(1024 * 1024);
    for (u32& pixel : fill.pixels) {
        pixel = static_cast<u32>(random());
    }
    fill.apply(reference);
    fill.apply(vram);

    GpuDrawing drawing{std::move(context), vram};
    SoftwareRenderer renderer;
    auto clut = std::make_shared<GsClut>();
    for (u32& entry : *clut) {
        entry = static_cast<u32>(random());
    }

    for (int i = 0; i < 400; ++i) {
        const u32 choice = static_cast<u32>(random() % 10);
        if (choice == 0) {
            // An upload somewhere in the texture area.
            auto upload = std::make_shared<GsUpload>();
            upload->psm = Psm::Ct32;
            upload->base = 0x2000 + static_cast<u32>(random() % 0x1000);
            upload->width = 1 + static_cast<u32>(random() % 4);
            upload->columns = 1 + static_cast<u32>(random() % 64);
            upload->pixels.resize(1 + random() % 2000);
            for (u32& pixel : upload->pixels) {
                pixel = static_cast<u32>(random());
            }
            upload->pages = all_of_vram;
            upload->apply(reference);
            drawing.submit(upload);
        } else if (choice == 1) {
            // A CLUT load, from the frame the primitives draw to or from the texture area.
            auto load = std::make_shared<GsClutLoad>();
            load->tex0 =
                (u64{random() % 2 == 0 ? 0u : 0x2000u + static_cast<u32>(random() % 0x800)} << 37) |
                (u64{0x13} << 20);
            load->from = clut;
            auto loaded = std::make_shared<GsClut>(*clut);
            load->to = loaded;
            load->pages = all_of_vram;
            GsClut expected = *clut;
            load_gs_clut(expected, reference, load->tex0, 0);
            drawing.submit(load);
            drawing.finish();
            CHECK(*loaded == expected);
            clut = loaded;
        } else {
            GsPrimitive primitive = random_primitive(random, Psm::Ct32, Psm::Z32);
            if (random() % 2 == 0) {
                texture(primitive, random);
                if (random() % 3 == 0) {
                    // Sampling the frame it draws to.
                    primitive.tex0 = (primitive.tex0 & ~u64{0x3FFF}) | 0;
                    primitive.tex1 &= ~u64{0x1C}; // One level, so its pages are its own
                }
            }
            renderer.draw(primitive, reference, *clut);
            drawing.submit(primitive, clut);
        }
    }
    drawing.finish();

    std::size_t first_difference = 0;
    while (first_difference < Vram::size &&
           vram.bytes()[first_difference] == reference.bytes()[first_difference]) {
        ++first_difference;
    }
    INFO("first difference at byte " << first_difference);
    CHECK(first_difference == Vram::size);
}
