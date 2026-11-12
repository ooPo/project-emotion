#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/state_archive.h"
#include "common/types.h"
#include "iop/spu2_reverb.h"
#include "iop/spu2_voice.h"
#include "sim/scheduler.h"

#include <array>
#include <cstddef>
#include <functional>
#include <span>
#include <vector>

// The sound processor: two cores of 24 voices each, sharing 2 MB of sound RAM. Core 0's output
// feeds core 1, whose output is the console's. It makes one stereo sample at 48 kHz.
class Spu2 : public IoDevice {
public:
    void serialize(StateArchive& archive) {
        archive(registers_, ram_, cores_, irq_info_, samples_);
    }

    static constexpr u32 base_address = 0x1F900000;
    static constexpr u32 mapped_size = 0x1000;

    static constexpr u32 core_count = 2;
    static constexpr u32 voice_count = 24;
    static constexpr u32 sample_rate = 48000;
    static constexpr Tick ticks_per_sample = 6144 * ticks_per_ee_cycle;

    // Sound RAM is addressed in 16-bit halfwords.
    static constexpr std::size_t ram_halfwords = 0x100000;

    explicit Spu2(Scheduler& scheduler);

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

    // Each output sample, left and right.
    std::function<void(s16, s16)> on_sample;
    std::function<void()> on_interrupt;
    // A core's AutoDMA buffer has room, so its DMA channel can move another block.
    std::function<void(u32 core)> on_dma_request;

    // The DMA channel's side of a transfer. In AutoDMA a core takes a block at a time, as it plays.
    static constexpr u32 auto_dma_block_halfwords = 512;

    bool auto_dma(u32 core) const;
    bool dma_ready(u32 core) const;
    void dma_write(u32 core, u16 value);
    u16 dma_read(u32 core);
    void dma_finished(u32 core);

    std::span<const u16> ram() const { return ram_; }

private:
    struct Core {
        std::array<SpuVoice, voice_count> voices;
        std::array<std::array<SpuSweep, 2>, voice_count> volumes; // Each voice's left and right
        std::array<SpuSweep, 2> master;
        SpuReverb reverb;
        u32 noise_level = 0; // 16 bits of shift register
        s32 noise_timer = 0;
        u32 end_flags = 0;
        // Key on and off wait for the next even sample, as on a PS2.
        u32 pending_key_on = 0;
        u32 pending_key_off = 0;
        u32 status = 0;
        // AutoDMA: the half of the buffer the next block lands in, the one just played; how
        // much of the block has come; and whether a block may come.
        u32 fill_half = 0;
        u32 fill_halfwords = 0;
        u32 free_blocks = 0;
    };

    using Stereo = SpuReverb::Stereo;

    // What a source sends straight to the output, and what it sends to the reverb.
    struct Sends {
        Stereo dry;
        Stereo wet;
    };

    u16 reg(u32 offset) const { return registers_[offset / 2]; }
    u16 core_reg(u32 core, u32 offset) const { return reg(core * core_stride + offset); }
    u32 core_address(u32 core, u32 offset) const;
    void set_core_address(u32 core, u32 offset, u32 value);
    u32 voice_mask(u32 core, u32 offset) const;
    SpuReverb::Settings reverb_settings(u32 core) const;

    u16 read_halfword(u32 offset);
    void write_halfword(u32 offset, u16 value);
    void write_core_register(u32 core, u32 offset, u16 value);
    void write_attributes(u32 core, u16 value);
    void key_on(u32 core, u32 voices);
    void key_off(u32 core, u32 voices);
    void note_key_on(u32 core, u32 voice);
    void capture_voice(u32 core, u32 voice, s32 sample);
    void capture(u32 core, u32 ring, s32 sample);
    void note_read(u32 core, u32 kind);
    void reset_auto_dma(u32 core);

    void transfer_write(u32 core, u16 value);
    u16 transfer_read(u32 core);
    void check_irq(u32 address, u32 halfwords, u32 source);

    void run_sample();
    Sends mix_voices(u32 core);
    Stereo play_auto_dma(u32 core);
    Stereo mix_core(u32 core, Stereo external);
    void step_noise(u32 core);

    static constexpr u32 core_stride = 0x400;
    static constexpr std::size_t halfword_count = mapped_size / 2;

    Scheduler& scheduler_;
    EventType sample_event_;
    std::array<u16, halfword_count> registers_{};
    std::vector<u16> ram_;
    std::array<Core, core_count> cores_;
    u16 irq_info_ = 0;
    u64 samples_ = 0;
    logging::FirstSeen warned_;
};
