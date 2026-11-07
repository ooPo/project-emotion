#pragma once

#include "common/types.h"

#include <array>
#include <optional>
#include <span>

// One step of the arithmetic that envelopes and volume sweeps share: a higher shift waits longer
// between changes, and a lower one makes bigger ones. `level` stays within 0 to 0x7FFF.
void spu_envelope_advance(s32& level, u32& wait, bool exponential, bool decrease, u32 shift,
                          s32 step);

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

    void advance(bool exponential, bool decrease, u32 shift, s32 step) {
        spu_envelope_advance(level_, wait_, exponential, decrease, shift, step);
    }

    Phase phase_ = Phase::Off;
    s32 level_ = 0;
    u32 wait_ = 0;
};

// A volume register's effect. With bit 15 clear it's a fixed volume, 15 bits signed. With it set,
// the volume sweeps from where it was, stepping once per output sample as an envelope does: bit 14
// makes it exponential, bit 13 decreasing, and bit 12 negative.
class SpuSweep {
public:
    // This sample's volume, from -0x8000 to 0x7FFF.
    s32 step(u16 value);
    s32 volume() const { return volume_; }

private:
    s32 level_ = 0;
    u32 wait_ = 0;
    s32 volume_ = 0;
    bool sweeping_ = false;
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

    // Advances one output sample, by `pitch` in 4096ths of a sample, as the core works it out with
    // any pitch modulation. `loop_address` is where a repeating sample returns to, and a block
    // marked as the loop's start updates it. With `noise`, the voice plays the core's noise in
    // place of its samples, which it still steps through.
    Step step(std::span<const u16> ram, u32 pitch, u16 adsr1, u16 adsr2, u32& loop_address,
              std::optional<s32> noise = std::nullopt);

    // A voice's pitch register, as the step it takes, with the previous voice's output scaling it
    // when pitch modulation is on.
    static u32 pitch_step(u16 pitch, std::optional<s32> modulator);

private:
    void fetch_block(std::span<const u16> ram, u32& loop_address, Step& step);

    SpuEnvelope envelope_;
    std::array<s32, samples_per_block> decoded_{};
    std::array<s32, 2> history_{};
    u32 address_ = 0;
    u32 next_sample_ = 0;
    bool needs_first_block_ = false;
    u32 phase_ = 0;
    std::array<s32, 4> recent_{}; // The last four samples, oldest first, for interpolation
    bool stop_after_block_ = false;
    bool repeat_after_block_ = false;
};
