#include "iop/spu2.h"

#include "sim/scheduler.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <optional>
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
    for (u32 i = 0; i < 30; ++i) {
        levels.push_back(voice.step(ram, 0x1000, sustain_at_top, 0, loop).sample);
    }

    // After one impulse, the sample keeps ringing, decaying by 60/64 each step. The voice plays
    // from its seventh sample.
    CHECK(levels[12] != 0);
    CHECK(std::abs(levels[20]) < std::abs(levels[12]));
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

TEST_CASE("a write raises the IRQ at the address after it too, as a PS2 does") {
    Machine m;
    m.write(reg_irq_low, 0x5010);
    m.write(reg_attributes, enable | irq_enable);

    m.upload(0x5000, std::vector<u16>(15, 0x1111)); // Ends two before
    CHECK((m.read(0x7C2) & 4) == 0);
    m.upload(0x500F, {0x2222}); // Just before
    CHECK((m.read(0x7C2) & 4) != 0);
}

TEST_CASE("AutoDMA takes a block into each half as it's played, and leaves it there") {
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

    // Nothing is taken until the half being played ends.
    REQUIRE(m.spu2.auto_dma(1));
    CHECK(!m.spu2.dma_ready(1));
    m.run_samples(300);
    CHECK(requests == 1);
    REQUIRE(m.spu2.dma_ready(1));

    // The block lands in the half just played, the first, and is heard when the position comes
    // round to it.
    for (u32 i = 0; i < Spu2::auto_dma_block_halfwords; ++i) {
        m.spu2.dma_write(1, i < 256 ? 1000 : 2000);
    }
    CHECK(!m.spu2.dma_ready(1));
    m.run_samples(300);
    CHECK(std::abs(m.left.back() - 999) <= 2);
    CHECK(std::abs(m.right.back() - 1999) <= 2);

    // Played, it stays: with no block for the other half, the buffer comes round to it again.
    m.run_samples(512);
    CHECK(std::abs(m.left.back() - 999) <= 2);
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
    m.write(reg_output_mix, 0x0200); // Only the voices' wet left.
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

TEST_CASE("a voice interpolates through the Gaussian table") {
    // A constant 0x4000 at a pitch of exactly one sample per output stays at position 0, where
    // entries 0x0FF, 0x1FF, 0x100 and 0x000 weigh the last four samples, summed before the shift
    // as measured: 16320, not quite 0x4000.
    SpuVoice voice;
    std::vector<u16> ram(0x100);
    ram[0] = static_cast<u16>((flag_loop_start | flag_end | flag_repeat) << 8);
    for (u32 i = 1; i < 8; ++i) {
        ram[i] = 0x4444;
    }

    u32 loop = 0;
    voice.key_on(0);
    s32 sample = 0;
    for (u32 i = 0; i < 2000; ++i) {
        sample = voice.step(ram, 0x1000, sustain_at_top, 0, loop).sample;
    }
    REQUIRE(voice.envelope_level() == SpuEnvelope::maximum);
    CHECK(sample == (16320 * SpuEnvelope::maximum) >> 15);
}

TEST_CASE("a pitch step is capped, and pitch modulation scales it by the voice before") {
    CHECK(SpuVoice::pitch_step(0x1000, std::nullopt) == 0x1000);
    CHECK(SpuVoice::pitch_step(0x3FFF, std::nullopt) == 0x3FFF);
    CHECK(SpuVoice::pitch_step(0x5000, std::nullopt) == 0x4000);
    CHECK(SpuVoice::pitch_step(0x1000, 0) == 0x1000);      // A silent voice before: unchanged
    CHECK(SpuVoice::pitch_step(0x1000, -0x8000) == 0);     // At its lowest: stopped
    CHECK(SpuVoice::pitch_step(0x1000, 0x7FFF) == 0x1FFF); // At its highest: nearly double
    CHECK(SpuVoice::pitch_step(0x3000, 0x7FFF) == 0x4000); // And capped again after
}

// scripts/iop-probe's spu-modulation: of the voice before's outputs, the one of two samples
// ago scales a modulated voice's step, not the one just made.
TEST_CASE("a voice modulates the next with its output of two samples ago") {
    SpuVoice voice;
    CHECK(voice.output_two_samples_ago() == 0);
    voice.put_out(100);
    CHECK(voice.output_two_samples_ago() == 0);
    voice.put_out(200);
    CHECK(voice.output_two_samples_ago() == 100);
    voice.put_out(-300);
    CHECK(voice.output_two_samples_ago() == 200);
}

TEST_CASE("a modulated voice follows the voice before it") {
    const auto nax_after = [](bool modulated) {
        Machine m;
        m.route_everything_out();
        // Voice 0 plays the lowest sample there is, over and over, which stops voice 1.
        m.upload(sample_start, flat_block(8, flag_loop_start | flag_end | flag_repeat));
        // Voice 1 plays a long sample, 64 blocks, so its address shows how far it got.
        std::vector<u16> long_sample;
        for (u32 block = 0; block < 64; ++block) {
            const auto next = flat_block(4, block == 63 ? flag_end : 0);
            long_sample.insert(long_sample.end(), next.begin(), next.end());
        }
        m.upload(sample_start + 0x100, long_sample);
        m.set_up_voice();
        m.write(0x10 + 0x4, 0x1000);
        m.write(0x10 + 0x6, static_cast<u16>(fastest_attack | sustain_at_top));
        m.write(0x1CC, 0);
        m.write(0x1CE, static_cast<u16>(sample_start + 0x100));
        m.write(0x180, modulated ? 0x0002 : 0);

        m.write(reg_key_on, 3);
        m.run_samples(100);
        const u16 before = m.read(0x1D4 + 2);
        m.run_samples(1000);
        return static_cast<u16>(m.read(0x1D4 + 2) - before);
    };

    // Unmodulated, voice 1 moves through 1,000 samples, 250 halfwords; modulated, hardly at all.
    CHECK(nax_after(false) > 200);
    CHECK(nax_after(true) < 2);
}

TEST_CASE("a noisy voice plays the core's noise, at the attributes' rate") {
    const auto output = [](u16 noise_clock) {
        Machine m;
        m.route_everything_out();
        m.write(reg_attributes, static_cast<u16>(enable | noise_clock));
        m.upload(sample_start, flat_block(0, flag_loop_start | flag_end | flag_repeat));
        m.set_up_voice();
        m.write(0x184, 1); // Voice 0 plays noise

        m.write(reg_key_on, 1);
        m.run_samples(2000);
        return std::vector<s16>(m.left.end() - 200, m.left.end());
    };

    // At the fastest clock, shift 15 and step 4, the noise changes every sample. At the slowest,
    // shift 0, it holds still for 32,768 of them.
    const std::vector<s16> fast = output(0x3C00);
    CHECK(std::ranges::adjacent_find(fast) == fast.end());
    const std::vector<s16> slow = output(0);
    CHECK(std::ranges::all_of(slow, [&](s16 sample) { return sample == slow.front(); }));
}

TEST_CASE("a volume sweep steps from where the volume was, as an envelope does") {
    SpuSweep sweep;
    CHECK(sweep.step(0x2000) == 0x4000); // Fixed: 15 bits, signed from bit 14

    // Linear, decreasing, the fastest shift and a step of -8: 0x4000 a sample, from 0x4000.
    constexpr u16 linear_down = 0x8000 | 0x2000;
    CHECK(sweep.step(linear_down) == 0);
    CHECK(sweep.step(linear_down) == 0);

    // Linear, increasing by 7 << 11 a sample, up to the top, and no further.
    constexpr u16 linear_up = 0x8000;
    CHECK(sweep.step(linear_up) == 0x3800);
    CHECK(sweep.step(linear_up) == 0x7000);
    CHECK(sweep.step(linear_up) == 0x7FFF);
    CHECK(sweep.step(linear_up) == 0x7FFF);

    // Negative phase gives the same level, inverted.
    CHECK(sweep.step(linear_up | 0x1000) == -0x7FFF);

    // Exponential decrease takes a share of the level each time, so it slows as it falls.
    SpuSweep falling;
    falling.step(0x3FFF);
    constexpr u16 exponential_down = 0x8000 | 0x4000 | 0x2000 | (8 << 2);
    s32 last = falling.volume();
    s32 last_drop = 0x8000;
    for (int i = 0; i < 20; ++i) {
        const s32 now = falling.step(exponential_down);
        if (now != last) {
            CHECK(last - now <= last_drop);
            last_drop = last - now;
        }
        last = now;
    }
    CHECK(last < 0x7FFE);
}

TEST_CASE("a voice's current volume reads back as its sweep reaches it") {
    Machine m;
    m.route_everything_out();
    m.write(0x0, 0x8000); // Voice 0's left volume sweeps up from nothing, linearly and fast
    m.run_samples(1);
    CHECK(m.read(0xC) == 0x3800);
    m.run_samples(2);
    CHECK(m.read(0xC) == 0x7FFF);
}

// As measured on a PS2, in docs/hardware/spu2-hardware.md.

TEST_CASE("a voice's next address leads what it plays by four halfwords, skipping headers") {
    Machine m;
    m.route_everything_out();
    auto blocks = flat_block(4, flag_loop_start);
    const auto last = flat_block(4, flag_end | flag_repeat);
    blocks.insert(blocks.end(), last.begin(), last.end());
    m.upload(sample_start, blocks);
    m.set_up_voice();

    m.write(reg_key_on, 1);
    std::vector<u16> addresses;
    for (u32 i = 0; i < 40; ++i) {
        m.run_samples(1);
        if (addresses.empty() || addresses.back() != m.read(0x1C8 + 2)) {
            addresses.push_back(m.read(0x1C8 + 2));
        }
    }
    // Fetched before it plays: two halfwords, then one a sample; then one each four samples,
    // past the second block's header.
    const std::vector<u16> expected = {0, 2, 3, 4, 5, 6, 7, 9, 10, 11};
    REQUIRE(addresses.size() >= expected.size());
    for (std::size_t i = 1; i < expected.size(); ++i) {
        CHECK(addresses[i] == sample_start + expected[i]);
    }
}

TEST_CASE("key on waits for an even sample, and the envelope for six more") {
    Machine m;
    m.route_everything_out();
    m.upload(sample_start, flat_block(4, flag_loop_start | flag_end | flag_repeat));
    m.set_up_voice();

    m.write(reg_key_on, 1);
    u32 samples = 0;
    while (m.read(0xA) == 0 && samples < 20) {
        m.run_samples(1);
        ++samples;
    }
    CHECK(samples >= 7);
    CHECK(samples <= 9);
}

TEST_CASE("an end without repeat mutes the voice, which goes on from the loop address") {
    Machine m;
    m.route_everything_out();
    m.upload(sample_start, flat_block(4, flag_end));
    m.upload(sample_start + 0x100, flat_block(4, flag_loop_start | flag_end | flag_repeat));
    m.set_up_voice();
    m.write(0x1C4, 0);
    m.write(0x1C6, static_cast<u16>(sample_start + 0x100));

    m.write(reg_key_on, 1);
    m.run_samples(60);

    CHECK(m.read(reg_end_flags) == 1);
    CHECK(m.read(0xA) == 0);
    CHECK(m.read(0x1C8 + 2) > sample_start + 0x100);
    CHECK(m.read(0x1C8 + 2) < sample_start + 0x108);
}

TEST_CASE("an envelope's exponential decrease rounds down, and a release can overshoot 0") {
    SpuEnvelope envelope;
    envelope.key_on();
    envelope.step(0x0000, 0); // The fastest attack: 0x3800
    envelope.step(0x0000, 0);
    envelope.step(0x0000, 0);
    REQUIRE(envelope.level() == SpuEnvelope::maximum);
    envelope.step(0x0010, 0); // Decay at shift 1, to sustain level 0
    CHECK(envelope.level() == 0x5FFF);

    SpuEnvelope release;
    release.key_on();
    for (u32 i = 0; i < 3; ++i) {
        release.step(0x0003, 0x1FC0);
    }
    release.step(0x0003, 0x1FC0); // Decay at shift 0: 0x7FFF to 0x3FFF, then to 0x1FFF
    release.step(0x0003, 0x1FC0);
    REQUIRE(release.level() == 0x1FFF);
    release.key_off();
    release.step(0x0003, 0x1FC0); // Linear release at shift 0: 0x4000 a step
    CHECK(release.level() == 0x1FFF - 0x4000);
    release.step(0x0003, 0x1FC0);
    CHECK(release.level() == 0);
}

TEST_CASE("an envelope phase waits a whole period before its first step") {
    SpuEnvelope envelope;
    envelope.key_on();
    envelope.step(0x3000, 0); // Attack rate 0x30: a step of 7 every 2 samples
    CHECK(envelope.level() == 0);
    envelope.step(0x3000, 0);
    CHECK(envelope.level() == 7);
}

TEST_CASE("the output mix takes the voices from bits 8 to 11, and the input from 4 to 7") {
    const auto output_with = [](u16 mix) {
        Machine m;
        m.route_everything_out();
        m.write(reg_output_mix, mix);
        m.upload(sample_start, flat_block(4, flag_loop_start | flag_end | flag_repeat));
        m.set_up_voice();
        m.write(reg_key_on, 1);
        m.run_samples(100);
        // Core 0's output, which it writes to a ring in sound RAM.
        const auto ring = m.spu2.ram().subspan(0x800, 0x200);
        return std::ranges::any_of(ring, [](u16 value) { return value != 0; });
    };
    CHECK(output_with(0xC00));
    CHECK_FALSE(output_with(0x00C));
    CHECK_FALSE(output_with(0x300)); // Wet only, with the reverb off
}

TEST_CASE("a core plays its input buffer even without AutoDMA") {
    Machine m;
    m.route_everything_out();
    m.write(reg_output_mix, 0x0C0);
    m.write(0x76C, 0x3FFF); // Core 0's input volume, left and right
    m.write(0x76E, 0x3FFF);
    std::vector<u16> ramp(0x400);
    for (u32 i = 0; i < ramp.size(); ++i) {
        ramp[i] = static_cast<u16>(((i * 37) & 0xFF) * 0x40);
    }
    m.upload(0x2000, ramp);
    m.run_samples(600);
    // Each sample of the output ring is the input buffer's at the same position, at half volume
    // and then the master volume's 0x7FFE.
    const s32 input = static_cast<s16>(m.spu2.ram()[0x2001]);
    CHECK(static_cast<s16>(m.spu2.ram()[0x801]) == (((input * 0x3FFF) >> 15) * 0x7FFE) >> 15);
}

TEST_CASE("attribute bit 14 lets the voices into a core's output, but not its input") {
    Machine m;
    m.route_everything_out();
    m.write(reg_output_mix, 0xC00);
    m.write(reg_attributes, 0x8000);
    m.upload(sample_start, flat_block(4, flag_loop_start | flag_end | flag_repeat));
    m.set_up_voice();
    m.write(reg_key_on, 1);
    m.run_samples(100);
    const auto any = [&](u32 ring) {
        return std::ranges::any_of(m.spu2.ram().subspan(ring, 0x200), [](u16 v) { return v != 0; });
    };
    CHECK_FALSE(any(0x800));
    CHECK(any(0x1000)); // The dry mix is written whatever bit 14 says
}

TEST_CASE("a voice's output and its core's mixes are written to rings in sound RAM") {
    Machine m;
    m.route_everything_out();
    std::vector<u16> blocks(8 * 4);
    for (u32 b = 0; b < 4; ++b) {
        const auto block = flat_block(static_cast<u8>(2 + b), b == 3 ? flag_end : 0);
        std::copy(block.begin(), block.end(), blocks.begin() + b * 8);
    }
    m.upload(sample_start, blocks);
    m.write(0x10 + 0x0, full_volume); // Voice 1, at a volume of 0x7FFE, to the dry left mix
    m.write(0x10 + 0x2, 0);
    m.write(0x10 + 0x4, 0x1000);
    m.write(0x10 + 0x6, static_cast<u16>(fastest_attack | sustain_at_top));
    m.write(0x1CC, static_cast<u16>(sample_start >> 16));
    m.write(0x1CE, static_cast<u16>(sample_start));
    m.write(reg_mix_left, 0b10);
    m.write(reg_key_on, 0b10);
    m.run_samples(120);

    // The voice's ring is a position behind the mix's.
    const auto ram = m.spu2.ram();
    u32 matched = 0;
    for (u32 i = 1; i < 512; ++i) {
        const s32 voice = static_cast<s16>(ram[0x400 + i - 1]);
        const s32 mix = static_cast<s16>(ram[0x1000 + i]);
        matched += voice != 0 && mix == (voice * 0x7FFE) >> 15;
    }
    CHECK(matched > 50);
}

TEST_CASE("the reverb is heard with its writes off, through a plain 16-bit effect volume") {
    // A work area holding a value, reverb writes off, and the reverb's taps on it: the output
    // carries it, at an effect volume of 0x7FFF meaning nearly one.
    Machine m;
    constexpr u32 work_area = 0x10000;
    m.route_everything_out();
    m.write(reg_output_mix, 0);      // Nothing but the reverb
    m.write(reg_attributes, enable); // Reverb's writes off
    m.write(0x2E0, static_cast<u16>(work_area >> 16));
    m.write(0x2E2, 0);
    m.write(0x33C, 1);
    m.write(0x776, 0x7FFF); // comb 1's volume; every tap reads offset 0
    m.write(0x764, 0x7FFF); // effect volume, left and right
    m.write(0x766, 0x7FFF);
    m.upload(work_area, std::vector<u16>(0x20000 - work_area, 0x1000));
    m.run_samples(200);

    CHECK(std::ranges::any_of(m.left, [](s16 sample) { return sample > 0x400; }));
    CHECK(m.spu2.ram()[work_area] == 0x1000); // Nothing written
}
