#include "iop/spu2.h"

#include "sim/scheduler.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <vector>

namespace {

constexpr u32 reg_attributes = 0x19A;
constexpr u32 reg_transfer_high = 0x1A8;
constexpr u32 reg_transfer_low = 0x1AA;
constexpr u32 reg_transfer_data = 0x1AC;
constexpr u32 reg_irq_low = 0x19E;
constexpr u32 reg_key_on = 0x1A0;
constexpr u32 reg_key_off = 0x1A4;
constexpr u32 reg_auto_dma = 0x1B0;
constexpr u32 reg_end_flags = 0x340;
constexpr u32 reg_status = 0x344;
constexpr u32 reg_mix_left = 0x188;
constexpr u32 reg_mix_right = 0x190;
constexpr u32 reg_output_mix = 0x198;
constexpr u32 core1 = 0x400;
constexpr u32 core1_external_volume = 0x790;
constexpr u32 core1_master_volume = 0x788;
constexpr u32 core0_master_volume = 0x760;
constexpr u32 core1_input_volume = 0x794;

constexpr u16 enable = 0xC000;
constexpr u16 irq_enable = 0x40;
constexpr u16 full_volume = 0x3FFF;
constexpr u16 fastest_attack = 0x0000;
constexpr u16 sustain_at_top = 0x000F;

constexpr u16 output_all = 0x0FFF;
constexpr u32 sample_start = 0x4000;

struct Machine {
    Scheduler scheduler;
    Spu2 spu2{scheduler};
    std::vector<s16> left;
    std::vector<s16> right;

    Machine() {
        spu2.on_sample = [this](s16 l, s16 r) {
            left.push_back(l);
            right.push_back(r);
        };
    }

    void write(u32 offset, u16 value) {
        u128 data{};
        data.halves[0] = value;
        spu2.write(Spu2::base_address + offset, 2, data);
    }

    u16 read(u32 offset) {
        return static_cast<u16>(spu2.read(Spu2::base_address + offset, 2).words[0]);
    }

    void run_samples(u64 count) {
        scheduler.run_until((left.size() + count + 1) * Spu2::ticks_per_sample);
    }

    void upload(u32 address, std::vector<u16> data) {
        write(reg_transfer_high, static_cast<u16>(address >> 16));
        write(reg_transfer_low, static_cast<u16>(address));
        for (const u16 value : data) {
            write(reg_transfer_data, value);
        }
    }

    void route_everything_out() {
        write(reg_attributes, enable);
        write(core1 + reg_attributes, enable);
        write(reg_output_mix, output_all);
        write(core1 + reg_output_mix, output_all);
        write(reg_mix_left, 0xFFFF);
        write(reg_mix_right, 0xFFFF);
        write(core0_master_volume, full_volume);
        write(core0_master_volume + 2, full_volume);
        write(core1_master_volume, full_volume);
        write(core1_master_volume + 2, full_volume);
        write(core1_external_volume, 0x7FFF);
        write(core1_external_volume + 2, 0x7FFF);
    }

    // Voice 0 of core 0, at the output rate, with an envelope that jumps to full and stays there.
    void set_up_voice() {
        write(0x0, full_volume);
        write(0x2, full_volume);
        write(0x4, 0x1000);
        write(0x6, static_cast<u16>(fastest_attack | sustain_at_top));
        write(0x8, 0);
        write(0x1C0, static_cast<u16>(sample_start >> 16));
        write(0x1C2, static_cast<u16>(sample_start));
    }
};

// A block whose samples are all `nibble`, with no shift or filter.
std::vector<u16> flat_block(u8 nibble, u8 flags) {
    const u16 word = static_cast<u16>(nibble * 0x1111);
    return {static_cast<u16>(flags << 8), word, word, word, word, word, word, word};
}

constexpr u8 flag_end = 1;
constexpr u8 flag_repeat = 2;
constexpr u8 flag_loop_start = 4;

} // namespace

TEST_CASE("the transfer port writes sound RAM and advances") {
    Machine m;

    m.upload(0x1234, {0xAAAA, 0xBBBB});

    CHECK(m.spu2.ram()[0x1234] == 0xAAAA);
    CHECK(m.spu2.ram()[0x1235] == 0xBBBB);
    CHECK(m.read(reg_transfer_low) == 0x1236);
}

TEST_CASE("a core is quiet after enabling, and requests DMA once a transfer ends") {
    Machine m;

    m.write(reg_attributes, enable);
    CHECK((m.read(reg_status) & 0x7FF) == 0);

    m.write(reg_attributes, enable | 0x20);
    m.spu2.dma_write(0, 0x1111);
    m.spu2.dma_finished(0);
    CHECK((m.read(reg_status) & 0x80) != 0);

    m.write(reg_attributes, enable | 0x20);
    CHECK((m.read(reg_status) & 0x80) == 0);
}

TEST_CASE("a voice plays a sample, then stops and reports its end") {
    Machine m;
    m.route_everything_out();
    m.upload(sample_start, flat_block(4, flag_end));
    m.set_up_voice();

    m.write(reg_key_on, 1);
    m.run_samples(10);

    CHECK(m.left.back() != 0);
    CHECK(m.read(0xA) != 0);

    m.run_samples(40);

    CHECK(m.left.back() == 0);
    CHECK(m.read(reg_end_flags) == 1);
    CHECK(m.read(0xA) == 0);
}

TEST_CASE("a repeating sample goes back to its loop start") {
    Machine m;
    m.route_everything_out();
    auto blocks = flat_block(4, flag_loop_start);
    const auto last = flat_block(4, flag_end | flag_repeat);
    blocks.insert(blocks.end(), last.begin(), last.end());
    m.upload(sample_start, blocks);
    m.set_up_voice();

    m.write(reg_key_on, 1);
    m.run_samples(500);

    CHECK(m.left.back() != 0);
    CHECK(m.read(reg_end_flags) == 1);
    CHECK(m.read(0x1C8 + 2) >= sample_start);
    CHECK(m.read(0x1C8 + 2) <= sample_start + SpuVoice::block_halfwords);
}

TEST_CASE("key off lets the envelope fall to nothing") {
    Machine m;
    m.route_everything_out();
    auto block = flat_block(4, flag_loop_start | flag_end | flag_repeat);
    m.upload(sample_start, block);
    m.set_up_voice();

    m.write(reg_key_on, 1);
    m.run_samples(100);
    REQUIRE(m.read(0xA) != 0);

    m.write(reg_key_off, 1);
    m.run_samples(50000);

    CHECK(m.read(0xA) == 0);
    CHECK(m.left.back() == 0);
}

TEST_CASE("the filter predicts from earlier samples") {
    SpuVoice voice;
    std::vector<u16> ram(0x100);
    constexpr u16 filter_one = 1u << 4;
    constexpr u16 shift = 4;
    ram[0] = filter_one | shift;
    ram[1] = 0x0004;

    u32 loop = 0;
    voice.key_on(0);
    std::vector<s32> levels;
    for (u32 i = 0; i < 20; ++i) {
        levels.push_back(voice.step(ram, 0x1000, sustain_at_top, 0, loop).sample);
    }

    // After one impulse, the sample keeps ringing, decaying by 60/64 each step.
    CHECK(levels[5] != 0);
    CHECK(std::abs(levels[10]) < std::abs(levels[5]));
}

TEST_CASE("an IRQ address fires when a voice reads it, until the driver acknowledges it") {
    Machine m;
    int interrupts = 0;
    m.spu2.on_interrupt = [&] { ++interrupts; };
    m.route_everything_out();
    m.upload(sample_start, flat_block(4, flag_loop_start | flag_end | flag_repeat));
    m.set_up_voice();
    m.write(reg_irq_low, static_cast<u16>(sample_start));
    m.write(reg_attributes, enable | irq_enable);

    m.write(reg_key_on, 1);
    m.run_samples(100);

    CHECK(interrupts == 1);
    CHECK((m.read(0x7C2) & 4) != 0);

    m.write(reg_attributes, enable);
    CHECK(m.read(0x7C2) == 0);
}

TEST_CASE("AutoDMA plays one block per half of its buffer, and asks for the next") {
    Machine m;
    int requests = 0;
    m.spu2.on_dma_request = [&](u32 core) {
        CHECK(core == 1);
        ++requests;
    };
    m.route_everything_out();
    m.write(core1_input_volume, 0x7FFF);
    m.write(core1_input_volume + 2, 0x7FFF);
    m.write(core1 + reg_auto_dma, 2);

    REQUIRE(m.spu2.auto_dma(1));
    REQUIRE(m.spu2.dma_ready(1));

    for (u32 i = 0; i < Spu2::auto_dma_block_halfwords; ++i) {
        m.spu2.dma_write(1, i < 256 ? 1000 : 2000);
    }
    m.run_samples(100);

    CHECK(requests == 0);
    CHECK(std::abs(m.left.back() - 999) <= 2);
    CHECK(std::abs(m.right.back() - 1999) <= 2);

    m.run_samples(200);

    CHECK(requests == 1);
    CHECK(m.left.back() == 0); // Nothing was queued for the second half, so it's silent.
}

TEST_CASE("the second core's mix includes the first core's output") {
    Machine m;
    m.route_everything_out();
    m.write(core1 + reg_output_mix, 0);
    m.upload(sample_start, flat_block(4, flag_loop_start | flag_end | flag_repeat));
    m.set_up_voice();

    m.write(reg_key_on, 1);
    m.run_samples(100);
    CHECK(m.left.back() == 0);

    m.write(core1 + reg_output_mix, output_all);
    m.run_samples(10);
    CHECK(m.left.back() != 0);
}

TEST_CASE("a voice sent to the reverb comes back through the effect volume") {
    Machine m;
    constexpr u32 reg_reverb_start_low = 0x2E2;
    constexpr u32 reg_reverb_end = 0x33C;
    constexpr u32 reg_mix_wet_left = 0x18C;
    constexpr u32 left_same_low = 0x2EE;
    constexpr u32 left_comb1_low = 0x2F6;
    constexpr u32 work_area = 0x10000;
    constexpr u32 delay = 0x40;
    constexpr u32 reflection = 0x774;
    constexpr u32 comb1 = 0x776;
    constexpr u32 input_left = 0x784;
    constexpr u32 effect_volume = 0x764;

    m.route_everything_out();
    m.write(reg_output_mix, 0x0002); // Only the voices' wet left.
    m.write(reg_attributes, enable | 0x80);
    m.write(reg_mix_wet_left, 1);
    m.write(reg_reverb_start_low, static_cast<u16>(0));
    m.write(0x2E0, static_cast<u16>(work_area >> 16));
    m.write(reg_reverb_end, 1);
    // Sound is written ahead of the moving cursor, and read back when the cursor arrives. Every
    // other delay line sits out of the way, so that it can't overwrite that.
    m.write(left_same_low, delay);
    m.write(left_comb1_low, 0);
    m.write(0x2F2, 0x100);
    m.write(0x30E, 0x100);
    m.write(0x312, 0x100);
    m.write(reflection, 0x7FFF);
    m.write(comb1, 0x7FFF);
    m.write(input_left, 0x7FFF);
    m.write(effect_volume, full_volume);
    m.upload(sample_start, flat_block(4, flag_end));
    m.set_up_voice();

    m.write(reg_key_on, 1);
    m.run_samples(20);
    CHECK(m.left.back() == 0); // The delay hasn't passed, and nothing goes out dry.

    m.run_samples(2 * delay + 20);
    CHECK(std::ranges::any_of(m.left, [](s16 sample) { return sample != 0; }));
    CHECK(std::ranges::any_of(m.spu2.ram().subspan(work_area, 0x200),
                              [](u16 value) { return value != 0; }));
}

TEST_CASE("reverb leaves sound RAM alone unless the core enables it") {
    Machine m;
    constexpr u32 work_area = 0x10000;

    m.route_everything_out();
    m.write(0x2E0, static_cast<u16>(work_area >> 16));
    m.write(0x33C, 1);
    m.write(0x774, 0x7FFF);
    m.write(0x784, 0x7FFF);
    m.write(0x18C, 1);
    m.upload(sample_start, flat_block(4, flag_end));
    m.set_up_voice();

    m.write(reg_key_on, 1);
    m.run_samples(40);

    CHECK(m.spu2.ram()[work_area] == 0);
}
