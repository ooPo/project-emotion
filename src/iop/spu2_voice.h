#pragma once

#include "common/types.h"

#include <array>
#include <optional>
#include <span>

// One step of the arithmetic that envelopes and volume sweeps share: a higher shift waits longer
// between changes, and a lower one makes bigger ones. `level` stays within 0 to 0x7FFF.
// `wait` starting at spu_envelope_fresh waits a whole period before the first step. The level
// stays at or above `least`.
inline constexpr u32 spu_envelope_fresh = 0xFFFFFFFF;
void spu_envelope_advance(s32& level, u32& wait, bool exponential, bool decrease, u32 shift,
                          s32 step, s32 least = 0);

// The envelope that shapes a voice's volume: attack, decay, sustain, then release. It is stepped
// once per output sample, and its rates come from the voice's ADSR registers. Measured on a PS2
// (docs/hardware/spu2-hardware.md): each phase waits a whole period before its first step, an
// exponential decrease rounds its step down, and a release step can take the level below 0, which
// reads back as negative for a sample before the level settles at 0.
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

    void enter(Phase phase);
    void advance(bool exponential, bool decrease, u32 shift, s32 step, s32 least = 0) {
        spu_envelope_advance(level_, wait_, exponential, decrease, shift, step, least);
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
//
// As measured on a PS2 (docs/hardware/spu2-hardware.md), a voice fetches sound RAM a halfword at a
// time, ahead of what it plays: the halfword it's decoding and three more are fetched, and its next
// address (NAX) is the one after them, which it reads a sample later. It handles a block's flags as
// it fetches past the block's end, so the end flag and the jump to the loop address come before the
// block has been heard. Keyed on, it takes six samples to fetch before it plays. It never stops
// once keyed on: at an end without repeat it's muted and goes on from the loop address.
class SpuVoice {
public:
    // A compressed block: 2 header bytes and 14 bytes of 4-bit samples.
    static constexpr u32 block_halfwords = 8;
    static constexpr u32 samples_per_block = 28;

    void key_on(u32 start_address);
    void key_off() { envelope_.key_off(); }

    // Whether the voice has been keyed on, and so runs; and whether it's sounding.
    bool running() const { return running_; }
    bool active() const { return !envelope_.idle(); }
    u32 next_address() const { return fetch_address_; }
    s32 envelope_level() const { return envelope_.level(); }

    // What a step produced: its sample, the sound RAM it read, and whether it fetched past the end
    // of a block marked as last.
    struct Step {
        s32 sample = 0;
        std::array<u32, 4> reads{};
        u32 read_count = 0;
        bool reached_end = false;
        bool muted = false;      // At an end without repeat
        bool loop_start = false; // A block marked as the loop's start set the loop address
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

    // What the voice put out two samples ago, which is what modulates the next voice's pitch
    // on a PS2 (scripts/iop-probe's spu-modulation), and the note of each sample's output
    // that keeps it. The two live in the struct's padding, so states saved before still load.
    s32 output_two_samples_ago() const { return output_before_; }
    void put_out(s32 sample) {
        output_before_ = output_last_;
        output_last_ = static_cast<s16>(sample);
    }

private:
    // A fetched halfword of four samples, with its block's shift and filter.
    struct Fetched {
        u16 data = 0;
        u8 shift = 0;
        u8 filter = 0;
    };
    static constexpr u32 queued_halfwords = 4; // The one being decoded, and three more

    void fetch(std::span<const u16> ram, u32& loop_address, Step& step);
    void read_header(std::span<const u16> ram, u32& loop_address, Step& step);
    void read_later(u32 address);
    void decode_sample();

    SpuEnvelope envelope_;
    bool running_ = false;
    s16 output_last_ = 0; // The sample before this one's output; in what was padding
    u32 warming_ = 0;     // Samples since key on, while the voice fetches before it plays
    u32 block_address_ = 0;
    u32 fetch_address_ = 0;
    u8 block_flags_ = 0;
    u8 block_shift_ = 0;
    u8 block_filter_ = 0;
    std::array<Fetched, queued_halfwords> queue_{};
    u32 queue_count_ = 0;
    u32 nibble_ = 0;   // Within the halfword at the front of the queue
    u32 consumed_ = 0; // Samples passed by the fetching, which paces the queue
    u32 phase_ = 0;
    // What's heard runs on its own position, ahead of the fetching: at the envelope's first
    // sample it's three samples and a step into the data, as measured.
    u64 position_ = 0; // In 4096ths of a sample
    u32 decoded_ = 0;  // Samples decoded
    std::array<s32, 2> history_{};
    std::array<s32, 4> recent_{}; // The last four samples decoded, oldest first
    bool mute_ = false;           // An end without repeat was fetched: silence the envelope next
    s16 output_before_ = 0;       // The output two samples before; in what was padding
    // Sound RAM is read a sample after NAX moves to it, with the block's header as it moves
    // into a block: what's read next sample, which the IRQ address watches.
    std::array<u32, 2> later_{};
    u32 later_count_ = 0;
};
static_assert(sizeof(SpuVoice) == 120, "saved states hold voices as they are");
