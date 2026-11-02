#pragma once

#include "common/types.h"

#include <array>
#include <span>

// The envelope that shapes a voice's volume: attack, decay, sustain, then release. It is stepped
// once per output sample, and its rates come from the voice's ADSR registers.
class SpuEnvelope {
public:
    static constexpr s32 maximum = 0x7FFF;

    void key_on();
    void key_off();
    void silence();

    void step(u16 adsr1, u16 adsr2);

    s32 level() const { return level_; }
    bool idle() const { return phase_ == Phase::Off; }

private:
    enum class Phase : u8 { Off, Attack, Decay, Sustain, Release };

    void advance(bool exponential, bool decrease, u32 shift, s32 step);

    Phase phase_ = Phase::Off;
    s32 level_ = 0;
    u32 wait_ = 0;
};

// One of a core's 24 voices: it decodes blocks of ADPCM from sound RAM and steps through them at
// its own pitch. Registers stay with Spu2, which passes in what each step needs.
class SpuVoice {
public:
    // A compressed block: 2 header bytes and 14 bytes of 4-bit samples.
    static constexpr u32 block_halfwords = 8;
    static constexpr u32 samples_per_block = 28;

    void key_on(u32 start_address);
    void key_off() { envelope_.key_off(); }

    bool active() const { return !envelope_.idle(); }
    u32 address() const { return address_; }
    s32 envelope_level() const { return envelope_.level(); }

    // What a step produced, and whether it read a block or passed the end of one marked as last.
    struct Step {
        s32 sample = 0;
        bool fetched = false;
        bool reached_end = false;
    };

    // Advances one output sample. `loop_address` is where a repeating sample returns to, and a
    // block marked as the loop's start updates it.
    Step step(std::span<const u16> ram, u16 pitch, u16 adsr1, u16 adsr2, u32& loop_address);

private:
    void fetch_block(std::span<const u16> ram, u32& loop_address, Step& step);

    SpuEnvelope envelope_;
    std::array<s32, samples_per_block> decoded_{};
    std::array<s32, 2> history_{};
    u32 address_ = 0;
    u32 next_sample_ = 0;
    bool needs_first_block_ = false;
    u32 phase_ = 0;
    s32 previous_ = 0;
    s32 current_ = 0;
    bool stop_after_block_ = false;
    bool repeat_after_block_ = false;
};
