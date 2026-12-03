#include "iop/spu2.h"

#include "common/bits.h"
#include "common/usage.h"

#include <algorithm>
#include <bit>
#include <format>
#include <optional>
#include <utility>

namespace {

// Offsets within a core. Core 1's registers sit 0x400 above core 0's.
constexpr u32 voice_registers_end = 0x180;
constexpr u32 voice_stride = 0x10;
constexpr u32 voice_volume_left = 0x0;
constexpr u32 voice_volume_right = 0x2;
constexpr u32 voice_pitch = 0x4;
constexpr u32 voice_adsr1 = 0x6;
constexpr u32 voice_adsr2 = 0x8;
constexpr u32 voice_envelope = 0xA;
constexpr u32 voice_current_left = 0xC; // Where a sweep has reached
constexpr u32 voice_current_right = 0xE;

constexpr u32 reg_pitch_modulation = 0x180;
constexpr u32 reg_noise = 0x184;
constexpr u32 reg_mix_left = 0x188;
constexpr u32 reg_mix_wet_left = 0x18C;
constexpr u32 reg_mix_right = 0x190;
constexpr u32 reg_mix_wet_right = 0x194;
constexpr u32 reg_output_mix = 0x198;
constexpr u32 reg_attributes = 0x19A;
constexpr u32 reg_irq_address = 0x19C;
constexpr u32 reg_key_on = 0x1A0;
constexpr u32 reg_key_off = 0x1A4;
constexpr u32 reg_transfer_address = 0x1A8;
constexpr u32 reg_transfer_data = 0x1AC;
constexpr u32 reg_auto_dma = 0x1B0;
constexpr u32 voice_addresses = 0x1C0;
constexpr u32 voice_addresses_end = 0x2E0;
constexpr u32 voice_address_stride = 12;
constexpr u32 voice_start = 0x0;
constexpr u32 voice_loop = 0x4;
constexpr u32 voice_next = 0x8;
constexpr u32 reg_reverb_start = 0x2E0;
constexpr u32 reg_reverb_offsets = 0x2E4;
constexpr u32 reg_reverb_end = 0x33C;
constexpr u32 reg_end_flags = 0x340;
constexpr u32 reg_status = 0x344;

// Volumes sit above the per-core blocks, and are spaced by their own stride.
constexpr u32 core_volumes = 0x760;
constexpr u32 core_volumes_stride = 0x28;
constexpr u32 volume_master = 0x0;
constexpr u32 volume_effect = 0x4;
constexpr u32 volume_external = 0x8;
constexpr u32 volume_input = 0xC;
constexpr u32 reverb_coefficients = 0x14;
constexpr u32 reg_irq_info = 0x7C2;

constexpr u16 attribute_enable = 1u << 15;
constexpr u16 attribute_unmute = 1u << 14;
constexpr u16 attribute_reverb = 1u << 7;
constexpr u16 attribute_irq_enable = 1u << 6;

constexpr u16 status_dma_request = 1u << 7;

// In the output mix, each source has wet bits for right and left, then dry ones: the external
// input in bits 0-3, the core's input in 4-7, and the voices in 8-11, as measured on a PS2.
constexpr u32 source_external = 0;
constexpr u32 source_input = 4;
constexpr u32 source_voices = 8;
constexpr u32 mix_wet_right = 0;
constexpr u32 mix_wet_left = 1;
constexpr u32 mix_dry_right = 2;
constexpr u32 mix_dry_left = 3;

constexpr u32 auto_dma_base = 0x2000;
constexpr u32 auto_dma_core_stride = 0x400;
constexpr u32 auto_dma_right = 0x200;
constexpr u32 auto_dma_half = 0x100;
constexpr u32 auto_dma_size = 2 * auto_dma_half;

constexpr u32 ram_mask = Spu2::ram_halfwords - 1;

// Where each core writes voices 1 and 3's output.
constexpr u32 capture_core_stride = 0x800;
constexpr u32 capture_voice1 = 0x400;
constexpr u32 capture_voice3 = 0x600;
constexpr u32 capture_output_left = 0x800; // Core 0's only
constexpr u32 capture_output_right = 0xA00;
constexpr u32 capture_dry_left = 0x1000;
constexpr u32 capture_dry_right = 0x1200;
constexpr u32 capture_wet_left = 0x1400;
constexpr u32 capture_wet_right = 0x1600;
constexpr u32 capture_mix_core_stride = 0x800;
constexpr u32 capture_halfwords = 0x200;

// What read sound RAM at the IRQ address, for the census.
constexpr u32 irq_from_voice = 0;
constexpr u32 irq_from_transfer_write = 1;
constexpr u32 irq_from_transfer_read = 2;
constexpr u32 irq_from_reverb = 3;

// Registers polled, for the census.
constexpr u32 read_envx = 0;
constexpr u32 read_volx = 1;
constexpr u32 read_nax = 2;
constexpr u32 read_statx = 3;
constexpr u32 read_endx = 4;
constexpr u32 read_irq_info = 5;
constexpr u32 read_data_port = 6;

// Rounding down, as a PS2 does.
s32 apply_volume(s32 sample, s32 volume) {
    return (sample * volume) >> 15;
}

s16 saturated(s32 sample) {
    return static_cast<s16>(std::clamp(sample, -0x8000, 0x7FFF));
}

} // namespace

Spu2::Spu2(Scheduler& scheduler)
    : scheduler_{scheduler},
      sample_event_{scheduler.register_event("spu2.sample", [this](u32) { run_sample(); })},
      ram_(ram_halfwords) {
    scheduler_.schedule(ticks_per_sample, sample_event_);
}

u32 Spu2::core_address(u32 core, u32 offset) const {
    return (u32{core_reg(core, offset)} << 16 | core_reg(core, offset + 2)) & ram_mask;
}

void Spu2::set_core_address(u32 core, u32 offset, u32 value) {
    const u32 base = core * core_stride + offset;

    registers_[base / 2] = static_cast<u16>(value >> 16);
    registers_[base / 2 + 1] = static_cast<u16>(value);
}

// The offset registers are 32-bit pairs in the same order as the fields of Offsets.
SpuReverb::Settings Spu2::reverb_settings(u32 core) const {
    SpuReverb::Settings settings;

    settings.start = core_address(core, reg_reverb_start);
    settings.end = (u32{core_reg(core, reg_reverb_end)} << 16 | 0xFFFF) & ram_mask;

    std::array<u32, sizeof(SpuReverb::Offsets) / sizeof(u32)> offsets;
    for (u32 i = 0; i < offsets.size(); ++i) {
        offsets[i] = core_address(core, reg_reverb_offsets + i * 4);
    }
    settings.offsets = std::bit_cast<SpuReverb::Offsets>(offsets);

    const u32 base = core_volumes + core * core_volumes_stride + reverb_coefficients;
    const auto coefficient = [&](u32 index) {
        return s32{static_cast<s16>(reg(base + index * 2))};
    };

    settings.coefficients = {
        .reflection = coefficient(0),
        .comb1 = coefficient(1),
        .comb2 = coefficient(2),
        .comb3 = coefficient(3),
        .comb4 = coefficient(4),
        .wall = coefficient(5),
        .apf1 = coefficient(6),
        .apf2 = coefficient(7),
        .input_left = coefficient(8),
        .input_right = coefficient(9),
    };
    return settings;
}

u32 Spu2::voice_mask(u32 core, u32 offset) const {
    return u32{core_reg(core, offset)} | u32{core_reg(core, offset + 2)} << 16;
}

bool Spu2::auto_dma(u32 core) const {
    return bit(core_reg(core, reg_auto_dma), core);
}

bool Spu2::dma_ready(u32 core) const {
    return !auto_dma(core) || cores_[core].free_blocks > 0;
}

void Spu2::dma_write(u32 core, u16 value) {
    if (!auto_dma(core)) {
        transfer_write(core, value);
        return;
    }

    // A block is 256 left samples, then 256 right, and it fills the half just played.
    Core& state = cores_[core];
    const u32 base = auto_dma_base + core * auto_dma_core_stride;
    const u32 sample = state.fill_halfwords % auto_dma_half;
    const u32 side = state.fill_halfwords < auto_dma_half ? 0 : auto_dma_right;

    ram_[base + side + state.fill_half * auto_dma_half + sample] = value;

    if (++state.fill_halfwords == auto_dma_block_halfwords) {
        state.fill_halfwords = 0;
        --state.free_blocks;
    }
}

u16 Spu2::dma_read(u32 core) {
    return transfer_read(core);
}

void Spu2::dma_finished(u32 core) {
    cores_[core].status |= status_dma_request;
}

void Spu2::transfer_write(u32 core, u16 value) {
    const u32 address = core_address(core, reg_transfer_address);

    // A write raises it at the address after it too, where the transfer goes next; a read
    // only where it reads.
    check_irq(address, 2, irq_from_transfer_write);
    ram_[address] = value;
    set_core_address(core, reg_transfer_address, (address + 1) & ram_mask);
}

u16 Spu2::transfer_read(u32 core) {
    const u32 address = core_address(core, reg_transfer_address);

    check_irq(address, 1, irq_from_transfer_read);
    set_core_address(core, reg_transfer_address, (address + 1) & ram_mask);
    return ram_[address];
}

// Either core can watch any address, whichever core touched it.
void Spu2::check_irq(u32 address, u32 halfwords, u32 source) {
    for (u32 core = 0; core < core_count; ++core) {
        const u32 flag = 4u << core;

        if ((core_reg(core, reg_attributes) & attribute_irq_enable) == 0 ||
            (irq_info_ & flag) != 0) {
            continue;
        }

        const u32 watched = core_address(core, reg_irq_address);

        if (watched >= address && watched < address + halfwords) {
            irq_info_ |= static_cast<u16>(flag);
            usage::note("spu2.irq", u64{core} << 8 | source, [&] {
                static constexpr const char* sources[] = {"voice", "transfer-write",
                                                          "transfer-read", "reverb-write"};
                return std::format("core-{} {}", core, sources[source]);
            });
            if (on_interrupt) {
                on_interrupt();
            }
        }
    }
}

void Spu2::reset_auto_dma(u32 core) {
    Core& state = cores_[core];

    // A PS2 takes no block until the half it's playing ends.
    state.fill_half = 0;
    state.fill_halfwords = 0;
    state.free_blocks = 0;
}

void Spu2::key_on(u32 core, u32 voices) {
    for (u32 voice = 0; voice < voice_count; ++voice) {
        if (bit(voices, voice)) {
            note_key_on(core, voice);
            const u32 offset = voice_addresses + voice * voice_address_stride + voice_start;

            cores_[core].voices[voice].key_on(core_address(core, offset));
            cores_[core].end_flags &= ~(1u << voice);
        }
    }
}

void Spu2::key_off(u32 core, u32 voices) {
    for (u32 voice = 0; voice < voice_count; ++voice) {
        if (bit(voices, voice)) {
            cores_[core].voices[voice].key_off();
        }
    }
}

void Spu2::write_attributes(u32 core, u16 value) {
    const u16 old = core_reg(core, reg_attributes);
    usage::note("spu2.attributes", u64{core} << 16 | (value & 0xC0FFu), [&] {
        static constexpr const char* transfers[] = {"no-transfer", "transfer-io",
                                                    "transfer-dma-write", "transfer-dma-read"};
        std::string text =
            std::format("core-{} {} {} {}", core, bit(value, 15) ? "enabled" : "disabled",
                        bit(value, 14) ? "unmuted" : "muted", transfers[bits<u32>(value, 5, 4)]);
        text += bit(value, 7) ? " reverb" : "";
        text += bit(value, 6) ? " irq" : "";
        if ((value & 0xF) != 0) {
            text += std::format(" low-bits-{:#x}", value & 0xF);
        }
        return text;
    });
    Core& state = cores_[core];

    // A driver waits for a freshly enabled core to report no status at all.
    if ((value & attribute_enable) != 0 && (old & attribute_enable) == 0) {
        state.status = 0;
    }
    // Choosing a transfer mode says that a transfer is about to start.
    if (bits<u32>(value, 5, 4) != 0) {
        state.status &= ~u32{status_dma_request};
    }
    // Turning the interrupt off is how a driver acknowledges one.
    if ((value & attribute_irq_enable) == 0) {
        irq_info_ &= static_cast<u16>(~(4u << core));
    }

    registers_[(core * core_stride + reg_attributes) / 2] = value;
}

void Spu2::write_core_register(u32 core, u32 offset, u16 value) {
    const u32 base = core * core_stride + offset;

    switch (offset) {
    case reg_attributes: write_attributes(core, value); return;
    case reg_transfer_data: transfer_write(core, value); return;
    case reg_key_on: cores_[core].pending_key_on |= value; return;
    case reg_key_on + 2: cores_[core].pending_key_on |= u32{value} << 16; return;
    case reg_key_off: cores_[core].pending_key_off |= value; return;
    case reg_key_off + 2: cores_[core].pending_key_off |= u32{value} << 16; return;
    case reg_end_flags: cores_[core].end_flags = 0; return;
    case reg_auto_dma:
        usage::note("spu2.auto-dma", u64{core} << 16 | value,
                    [&] { return std::format("core-{} value-{:#x}", core, value); });
        registers_[base / 2] = value;
        reset_auto_dma(core);
        return;
    default: break;
    }

    registers_[base / 2] = value;
}

void Spu2::write_halfword(u32 offset, u16 value) {
    // A volume that sweeps: a voice's, below the voice registers' end, or a master volume.
    const bool voice_volume = offset < core_volumes && offset % core_stride < voice_registers_end &&
                              offset % voice_stride <= voice_volume_right;
    const bool master_volume = offset >= core_volumes &&
                               offset < core_volumes + core_count * core_volumes_stride &&
                               (offset - core_volumes) % core_volumes_stride <= volume_master + 2;
    if ((voice_volume || master_volume) && bit(value, 15)) {
        usage::note("spu2.sweep", u64{voice_volume} << 8 | bits<u32>(value, 14, 12), [&] {
            return std::format("{} {} {}{}", voice_volume ? "voice" : "master",
                               bit(value, 14) ? "exponential" : "linear",
                               bit(value, 13) ? "decrease" : "increase",
                               bit(value, 12) ? " negative" : "");
        });
    }
    if (offset < core_volumes) {
        const u32 core = offset / core_stride;

        write_core_register(core, offset - core * core_stride, value);
    } else {
        registers_[offset / 2] = value;
    }
}

// Each core writes voices 1 and 3's output, after the envelope and before the volume, to rings of
// 512 halfwords in sound RAM, one sample each, as measured on a PS2.
// A voice's output lands a position behind the mixes it goes into, as measured.
void Spu2::capture_voice(u32 core, u32 voice, s32 sample) {
    if (voice == 1 || voice == 3) {
        const u32 base =
            core * capture_core_stride + (voice == 1 ? capture_voice1 : capture_voice3);
        ram_[base + (samples_ + capture_halfwords - 1) % capture_halfwords] =
            static_cast<u16>(saturated(sample));
    }
}

// Each core writes several of its signals to rings of 512 halfwords in sound RAM, one sample each,
// all at the same position, as measured on a PS2: voices 1 and 3, its voices' dry and wet mixes,
// and core 0 its output, which is core 1's external input.
void Spu2::capture(u32 core, u32 ring, s32 sample) {
    const bool mixes = ring >= capture_dry_left;
    const u32 base = ring + core * (mixes ? capture_mix_core_stride : capture_core_stride);
    ram_[base + samples_ % capture_halfwords] = static_cast<u16>(saturated(sample));
}

// Which registers a program polls, for the census.
void Spu2::note_read(u32 core, u32 kind) {
    usage::note("spu2.read", u64{core} << 8 | kind, [&] {
        static constexpr const char* names[] = {"envx", "volx",     "nax",      "statx",
                                                "endx", "irq-info", "data-port"};
        return std::format("core-{} {}", core, names[kind]);
    });
}

void Spu2::note_key_on(u32 core, u32 voice) {
    const u32 registers = voice * voice_stride;
    const u16 adsr1 = core_reg(core, registers + voice_adsr1);
    const u16 adsr2 = core_reg(core, registers + voice_adsr2);
    const u16 pitch = core_reg(core, registers + voice_pitch);
    const bool noise = bit(voice_mask(core, reg_noise), voice);
    const bool modulated = voice > 0 && bit(voice_mask(core, reg_pitch_modulation), voice);
    const bool wet =
        bit(voice_mask(core, reg_mix_wet_left) | voice_mask(core, reg_mix_wet_right), voice);
    const u32 pitch_class = pitch < 0x1000 ? 0 : pitch == 0x1000 ? 1 : 2;
    const u64 detail = u64{core} | u64{bit(adsr1, 15)} << 1 | u64{bit(adsr2, 15)} << 2 |
                       u64{bit(adsr2, 14)} << 3 | u64{bit(adsr2, 5)} << 4 | u64{noise} << 5 |
                       u64{modulated} << 6 | u64{wet} << 7 | u64{pitch_class} << 8;
    usage::note("spu2.key-on", detail, [&] {
        static constexpr const char* pitches[] = {"pitch-below-1", "pitch-1", "pitch-above-1"};
        std::string text = std::format(
            "core-{} attack-{} sustain-{}-{} release-{} {}", core,
            bit(adsr1, 15) ? "exponential" : "linear", bit(adsr2, 15) ? "exponential" : "linear",
            bit(adsr2, 14) ? "decrease" : "increase", bit(adsr2, 5) ? "exponential" : "linear",
            pitches[pitch_class]);
        text += noise ? " noise" : "";
        text += modulated ? " modulated" : "";
        text += wet ? " reverb" : "";
        return text;
    });
}

u16 Spu2::read_halfword(u32 offset) {
    if (offset >= core_volumes) {
        if (offset == reg_irq_info) {
            note_read(0, read_irq_info);
            return irq_info_;
        }
        return reg(offset);
    }

    const u32 core = offset / core_stride;
    const u32 local = offset - core * core_stride;
    const Core& state = cores_[core];

    if (local < voice_registers_end) {
        const u32 voice = local / voice_stride;

        switch (local % voice_stride) {
        case voice_envelope:
            note_read(core, read_envx);
            return static_cast<u16>(state.voices[voice].envelope_level());
        case voice_current_left:
            note_read(core, read_volx);
            return static_cast<u16>(state.volumes[voice][0].volume());
        case voice_current_right:
            note_read(core, read_volx);
            return static_cast<u16>(state.volumes[voice][1].volume());
        default: break;
        }
    } else if (local >= voice_addresses && local < voice_addresses_end) {
        const u32 voice = (local - voice_addresses) / voice_address_stride;
        const u32 field = (local - voice_addresses) % voice_address_stride;

        if (field == voice_next || field == voice_next + 2) {
            note_read(core, read_nax);
        }
        if (field == voice_next) {
            return static_cast<u16>(state.voices[voice].next_address() >> 16);
        }
        if (field == voice_next + 2) {
            return static_cast<u16>(state.voices[voice].next_address());
        }
    }

    switch (local) {
    case reg_status: note_read(core, read_statx); return static_cast<u16>(state.status);
    case reg_end_flags: note_read(core, read_endx); return static_cast<u16>(state.end_flags);
    case reg_end_flags + 2:
        note_read(core, read_endx);
        return static_cast<u16>(state.end_flags >> 16);
    case reg_transfer_data: note_read(core, read_data_port); return transfer_read(core);
    default: return reg(offset);
    }
}

u128 Spu2::read(u32 address, unsigned bytes) {
    const u32 offset = address - base_address;
    u128 value{};

    value.words[0] = read_halfword(offset);
    if (bytes == 4) {
        value.words[0] |= u32{read_halfword(offset + 2)} << 16;
    }
    return value;
}

void Spu2::write(u32 address, unsigned bytes, u128 value) {
    const u32 offset = address - base_address;

    write_halfword(offset, static_cast<u16>(value.words[0]));
    if (bytes == 4) {
        write_halfword(offset + 2, static_cast<u16>(value.words[0] >> 16));
    }
}

Spu2::Sends Spu2::mix_voices(u32 core) {
    Core& state = cores_[core];
    const u32 left_mask = voice_mask(core, reg_mix_left);
    const u32 right_mask = voice_mask(core, reg_mix_right);
    const u32 wet_left_mask = voice_mask(core, reg_mix_wet_left);
    const u32 wet_right_mask = voice_mask(core, reg_mix_wet_right);
    const u32 modulated = voice_mask(core, reg_pitch_modulation);
    const u32 noisy = voice_mask(core, reg_noise);
    const auto noise = static_cast<s32>(static_cast<s16>(state.noise_level));
    Sends mixed;
    // What modulates a voice's pitch: the voice before's output of two samples ago. Voice 0
    // has no voice before it.
    s32 modulator = 0;

    for (u32 voice = 0; voice < voice_count; ++voice) {
        SpuVoice& channel = state.voices[voice];
        const u32 registers = voice * voice_stride;

        // Volume sweeps carry on whether the voice plays or not.
        const s32 volume_left =
            state.volumes[voice][0].step(core_reg(core, registers + voice_volume_left));
        const s32 volume_right =
            state.volumes[voice][1].step(core_reg(core, registers + voice_volume_right));

        const s32 own_modulator = modulator;
        modulator = channel.output_two_samples_ago();
        if (!channel.running()) {
            channel.put_out(0);
            capture_voice(core, voice, 0);
            continue;
        }

        const u32 addresses = voice_addresses + voice * voice_address_stride;
        u32 loop_address = core_address(core, addresses + voice_loop);
        const u32 pitch = SpuVoice::pitch_step(
            core_reg(core, registers + voice_pitch),
            voice > 0 && bit(modulated, voice) ? std::optional{own_modulator} : std::nullopt);
        const SpuVoice::Step step =
            channel.step(ram_, pitch, core_reg(core, registers + voice_adsr1),
                         core_reg(core, registers + voice_adsr2), loop_address,
                         bit(noisy, voice) ? std::optional{noise} : std::nullopt);
        channel.put_out(step.sample);
        capture_voice(core, voice, step.sample);

        set_core_address(core, addresses + voice_loop, loop_address);
        for (u32 i = 0; i < step.read_count; ++i) {
            check_irq(step.reads[i], 1, irq_from_voice);
        }
        if (step.reached_end || step.loop_start) {
            const u32 event = step.muted ? 2 : step.reached_end ? 1 : 0;
            usage::note("spu2.voice-event", u64{core} << 8 | event, [&] {
                static constexpr const char* names[] = {"loop-start", "end-repeat", "end-mute"};
                return std::format("core-{} {}", core, names[event]);
            });
        }
        if (step.reached_end) {
            state.end_flags |= 1u << voice;
        }

        const s32 left = apply_volume(step.sample, volume_left);
        const s32 right = apply_volume(step.sample, volume_right);

        mixed.dry.left += bit(left_mask, voice) ? left : 0;
        mixed.dry.right += bit(right_mask, voice) ? right : 0;
        mixed.wet.left += bit(wet_left_mask, voice) ? left : 0;
        mixed.wet.right += bit(wet_right_mask, voice) ? right : 0;
    }
    return mixed;
}

// A core plays its input buffer, at the position its outputs are written to, whether AutoDMA is
// on or not, and leaves what it played there, as measured on a PS2. With AutoDMA, each half it
// finishes takes the next block.
Spu2::Stereo Spu2::play_auto_dma(u32 core) {
    const u32 position = samples_ % auto_dma_size;
    const u32 base = auto_dma_base + core * auto_dma_core_stride + position;
    const Stereo sample{static_cast<s16>(ram_[base]),
                        static_cast<s16>(ram_[base + auto_dma_right])};

    if (auto_dma(core) && (position + 1) % auto_dma_half == 0) {
        Core& state = cores_[core];
        state.fill_half = position / auto_dma_half;
        state.fill_halfwords = 0;
        state.free_blocks = 1;
        if (on_dma_request) {
            on_dma_request(core);
        }
    }
    return sample;
}

// The noise every noisy voice of a core plays, as psx-spx gives it: a shift register clocked at a
// rate from the attributes' shift and step, independent of any voice's pitch.
void Spu2::step_noise(u32 core) {
    Core& state = cores_[core];
    const u16 attributes = core_reg(core, reg_attributes);
    const u32 shift = bits<u32>(attributes, 13, 10);
    const u32 step = bits<u32>(attributes, 9, 8) + 4;

    state.noise_timer -= static_cast<s32>(step);
    if (state.noise_timer < 0) {
        const u32 level = state.noise_level;
        const u32 parity =
            (bit(level, 15) ^ bit(level, 12) ^ bit(level, 11) ^ bit(level, 10) ^ 1u) & 1u;
        state.noise_level = ((level << 1) | parity) & 0xFFFF;
        state.noise_timer += static_cast<s32>(0x20000u >> shift);
    }
}

Spu2::Stereo Spu2::mix_core(u32 core, Stereo external) {
    step_noise(core);
    const u16 mix = core_reg(core, reg_output_mix);
    const u16 attributes = core_reg(core, reg_attributes);
    const u32 volumes = core_volumes + core * core_volumes_stride;

    const auto scaled_by = [this](Stereo source, u32 volume) {
        return Stereo{apply_volume(source.left, static_cast<s16>(reg(volume))),
                      apply_volume(source.right, static_cast<s16>(reg(volume + 2)))};
    };

    Sends sends;

    const auto route = [&](Stereo dry, Stereo wet, u32 source) {
        sends.dry.left += bit(mix, source + mix_dry_left) ? dry.left : 0;
        sends.dry.right += bit(mix, source + mix_dry_right) ? dry.right : 0;
        sends.wet.left += bit(mix, source + mix_wet_left) ? wet.left : 0;
        sends.wet.right += bit(mix, source + mix_wet_right) ? wet.right : 0;
    };

    Sends voices = mix_voices(core);
    voices.dry = {saturated(voices.dry.left), saturated(voices.dry.right)};
    voices.wet = {saturated(voices.wet.left), saturated(voices.wet.right)};
    capture(core, capture_dry_left, voices.dry.left);
    capture(core, capture_dry_right, voices.dry.right);
    capture(core, capture_wet_left, voices.wet.left);
    capture(core, capture_wet_right, voices.wet.right);
    // Attribute bit 14 lets the voices into the core's output; without it the input still plays.
    if ((attributes & attribute_unmute) == 0) {
        voices = {};
    }
    const Stereo input = scaled_by(play_auto_dma(core), volumes + volume_input);
    const Stereo outside = scaled_by(external, volumes + volume_external);

    route(voices.dry, voices.wet, source_voices);
    route(input, input, source_input);
    route(outside, outside, source_external);

    Stereo output = sends.dry;

    // The reverb runs, and is heard through the effect volume, a plain 16-bit one, whether it's
    // on or not: attribute bit 7 lets it write its work area.
    const Stereo wet = cores_[core].reverb.step(ram_, reverb_settings(core), sends.wet, samples_,
                                                (attributes & attribute_reverb) != 0);
    for (const u32 address : cores_[core].reverb.written()) {
        check_irq(address, 1, irq_from_reverb);
    }
    output.left += apply_volume(wet.left, static_cast<s16>(reg(volumes + volume_effect)));
    output.right += apply_volume(wet.right, static_cast<s16>(reg(volumes + volume_effect + 2)));

    const s32 master_left = cores_[core].master[0].step(reg(volumes + volume_master));
    const s32 master_right = cores_[core].master[1].step(reg(volumes + volume_master + 2));
    const Stereo result{apply_volume(saturated(output.left), master_left),
                        apply_volume(saturated(output.right), master_right)};
    if (core == 0) {
        capture(0, capture_output_left, result.left);
        capture(0, capture_output_right, result.right);
    }
    return result;
}

void Spu2::run_sample() {
    const Stereo core0 = mix_core(0, {});
    const Stereo core1 = mix_core(1, core0);

    if (on_sample) {
        on_sample(saturated(core1.left), saturated(core1.right));
    }
    // Key on and off written since take effect at the end of an even sample: a write waits one
    // to two samples, as measured.
    if (samples_++ % 2 == 0) {
        for (u32 core = 0; core < core_count; ++core) {
            Core& state = cores_[core];
            key_off(core, std::exchange(state.pending_key_off, 0));
            key_on(core, std::exchange(state.pending_key_on, 0));
        }
    }
    scheduler_.schedule(scheduler_.now() + ticks_per_sample, sample_event_);
}
