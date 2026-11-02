#include "iop/spu2.h"

#include "common/bits.h"

#include <algorithm>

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

constexpr u32 reg_pitch_modulation = 0x180;
constexpr u32 reg_noise = 0x184;
constexpr u32 reg_mix_left = 0x188;
constexpr u32 reg_mix_right = 0x190;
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
constexpr u32 reg_end_flags = 0x340;
constexpr u32 reg_status = 0x344;

// Volumes sit above the per-core blocks, and are spaced by their own stride.
constexpr u32 core_volumes = 0x760;
constexpr u32 core_volumes_stride = 0x28;
constexpr u32 volume_master = 0x0;
constexpr u32 volume_external = 0x8;
constexpr u32 volume_input = 0xC;
constexpr u32 reg_irq_info = 0x7C2;

constexpr u16 attribute_enable = 1u << 15;
constexpr u16 attribute_unmute = 1u << 14;
constexpr u16 attribute_irq_enable = 1u << 6;

constexpr u16 status_dma_request = 1u << 7;

// In the output mix, each source has dry and wet bits. Only the dry ones matter without reverb.
constexpr u32 mix_voices_right = 2;
constexpr u32 mix_voices_left = 3;
constexpr u32 mix_input_right = 6;
constexpr u32 mix_input_left = 7;
constexpr u32 mix_external_right = 10;
constexpr u32 mix_external_left = 11;

constexpr u32 auto_dma_base = 0x2000;
constexpr u32 auto_dma_core_stride = 0x400;
constexpr u32 auto_dma_right = 0x200;
constexpr u32 auto_dma_half = 0x100;
constexpr u32 auto_dma_size = 2 * auto_dma_half;

constexpr u32 ram_mask = Spu2::ram_halfwords - 1;

// Voice and master volumes are 15 bits, signed from bit 14, and bit 15 selects a sweep instead.
// Sweeps aren't modelled, so one reads as whatever its low bits say.
s32 fixed_volume(u16 value) {
    return static_cast<s16>(static_cast<u16>(value << 1));
}

s32 apply_volume(s32 sample, s32 volume) {
    return sample * volume / 0x8000;
}

s16 saturated(s32 sample) {
    return static_cast<s16>(std::clamp(sample, -0x8000, 0x7FFF));
}

} // namespace

Spu2::Spu2(Scheduler& scheduler) : scheduler_{scheduler}, ram_(ram_halfwords) {
    scheduler_.schedule(ticks_per_sample, [this] { run_sample(); });
}

u32 Spu2::core_address(u32 core, u32 offset) const {
    return (u32{core_reg(core, offset)} << 16 | core_reg(core, offset + 2)) & ram_mask;
}

void Spu2::set_core_address(u32 core, u32 offset, u32 value) {
    const u32 base = core * core_stride + offset;

    registers_[base / 2] = static_cast<u16>(value >> 16);
    registers_[base / 2 + 1] = static_cast<u16>(value);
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

    // A block is 256 left samples, then 256 right, and it fills whichever half has finished.
    Core& state = cores_[core];
    const u32 base = auto_dma_base + core * auto_dma_core_stride;
    const u32 half = (state.play_position / auto_dma_half + state.free_blocks) % 2;
    const u32 sample = state.fill_halfwords % auto_dma_half;
    const u32 side = state.fill_halfwords < auto_dma_half ? 0 : auto_dma_right;

    ram_[base + side + half * auto_dma_half + sample] = value;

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

    check_irq(address, 1);
    ram_[address] = value;
    set_core_address(core, reg_transfer_address, (address + 1) & ram_mask);
}

u16 Spu2::transfer_read(u32 core) {
    const u32 address = core_address(core, reg_transfer_address);

    check_irq(address, 1);
    set_core_address(core, reg_transfer_address, (address + 1) & ram_mask);
    return ram_[address];
}

// Either core can watch any address, whichever core touched it.
void Spu2::check_irq(u32 address, u32 halfwords) {
    for (u32 core = 0; core < core_count; ++core) {
        const u32 flag = 4u << core;

        if ((core_reg(core, reg_attributes) & attribute_irq_enable) == 0 ||
            (irq_info_ & flag) != 0) {
            continue;
        }

        const u32 watched = core_address(core, reg_irq_address);

        if (watched >= address && watched < address + halfwords) {
            irq_info_ |= static_cast<u16>(flag);
            if (on_interrupt) {
                on_interrupt();
            }
        }
    }
}

void Spu2::reset_auto_dma(u32 core) {
    Core& state = cores_[core];

    state.play_position = 0;
    state.fill_halfwords = 0;
    state.free_blocks = auto_dma(core) ? 2 : 0;
}

void Spu2::key_on(u32 core, u32 voices) {
    for (u32 voice = 0; voice < voice_count; ++voice) {
        if (bit(voices, voice)) {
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
    case reg_key_on: key_on(core, value); return;
    case reg_key_on + 2: key_on(core, u32{value} << 16); return;
    case reg_key_off: key_off(core, value); return;
    case reg_key_off + 2: key_off(core, u32{value} << 16); return;
    case reg_end_flags: cores_[core].end_flags = 0; return;
    case reg_auto_dma:
        registers_[base / 2] = value;
        reset_auto_dma(core);
        return;
    case reg_pitch_modulation:
    case reg_pitch_modulation + 2:
    case reg_noise:
    case reg_noise + 2:
        if (value != 0 && warned_(offset)) {
            logging::warn("spu2", "pitch modulation and noise aren't modelled ({:#x} = {:#06x})",
                          offset, value);
        }
        break;
    default: break;
    }

    registers_[base / 2] = value;
}

void Spu2::write_halfword(u32 offset, u16 value) {
    if (offset < core_volumes) {
        const u32 core = offset / core_stride;

        write_core_register(core, offset - core * core_stride, value);
    } else {
        registers_[offset / 2] = value;
    }
}

u16 Spu2::read_halfword(u32 offset) {
    if (offset >= core_volumes) {
        return offset == reg_irq_info ? irq_info_ : reg(offset);
    }

    const u32 core = offset / core_stride;
    const u32 local = offset - core * core_stride;
    const Core& state = cores_[core];

    if (local < voice_registers_end) {
        const u32 voice = local / voice_stride;

        if (local % voice_stride == voice_envelope) {
            return static_cast<u16>(state.voices[voice].envelope_level());
        }
    } else if (local >= voice_addresses && local < voice_addresses_end) {
        const u32 voice = (local - voice_addresses) / voice_address_stride;
        const u32 field = (local - voice_addresses) % voice_address_stride;

        if (field == voice_next) {
            return static_cast<u16>(state.voices[voice].address() >> 16);
        }
        if (field == voice_next + 2) {
            return static_cast<u16>(state.voices[voice].address());
        }
    }

    switch (local) {
    case reg_status: return static_cast<u16>(state.status);
    case reg_end_flags: return static_cast<u16>(state.end_flags);
    case reg_end_flags + 2: return static_cast<u16>(state.end_flags >> 16);
    case reg_transfer_data: return transfer_read(core);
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

Spu2::Stereo Spu2::mix_voices(u32 core) {
    Core& state = cores_[core];
    const u32 left_mask = voice_mask(core, reg_mix_left);
    const u32 right_mask = voice_mask(core, reg_mix_right);
    Stereo mixed;

    for (u32 voice = 0; voice < voice_count; ++voice) {
        SpuVoice& channel = state.voices[voice];

        if (!channel.active()) {
            continue;
        }

        const u32 registers = voice * voice_stride;
        const u32 addresses = voice_addresses + voice * voice_address_stride;
        u32 loop_address = core_address(core, addresses + voice_loop);
        const SpuVoice::Step step = channel.step(
            ram_, core_reg(core, registers + voice_pitch), core_reg(core, registers + voice_adsr1),
            core_reg(core, registers + voice_adsr2), loop_address);

        set_core_address(core, addresses + voice_loop, loop_address);
        if (step.fetched) {
            check_irq(channel.address(), SpuVoice::block_halfwords);
        }
        if (step.reached_end) {
            state.end_flags |= 1u << voice;
        }

        const s32 left = fixed_volume(core_reg(core, registers + voice_volume_left));
        const s32 right = fixed_volume(core_reg(core, registers + voice_volume_right));

        if (bit(left_mask, voice)) {
            mixed.left += apply_volume(step.sample, left);
        }
        if (bit(right_mask, voice)) {
            mixed.right += apply_volume(step.sample, right);
        }
    }
    return mixed;
}

Spu2::Stereo Spu2::play_auto_dma(u32 core) {
    if (!auto_dma(core)) {
        return {};
    }

    Core& state = cores_[core];
    const u32 base = auto_dma_base + core * auto_dma_core_stride;
    u16& left = ram_[base + state.play_position];
    u16& right = ram_[base + auto_dma_right + state.play_position];
    const Stereo sample{static_cast<s16>(left), static_cast<s16>(right)};

    // Zeroing what's played means an underrun is silent, rather than a repeat of the last block.
    left = 0;
    right = 0;
    state.play_position = (state.play_position + 1) % auto_dma_size;

    if (state.play_position % auto_dma_half == 0) {
        state.free_blocks = std::min(state.free_blocks + 1, 2u);
        if (on_dma_request) {
            on_dma_request(core);
        }
    }
    return sample;
}

Spu2::Stereo Spu2::mix_core(u32 core, Stereo external) {
    const Stereo voices = mix_voices(core);
    const Stereo input = play_auto_dma(core);
    const u16 mix = core_reg(core, reg_output_mix);
    const u16 attributes = core_reg(core, reg_attributes);
    const u32 volumes = core_volumes + core * core_volumes_stride;
    Stereo output;

    if (bit(mix, mix_voices_left)) {
        output.left += voices.left;
    }
    if (bit(mix, mix_voices_right)) {
        output.right += voices.right;
    }
    if (bit(mix, mix_input_left)) {
        output.left += apply_volume(input.left, static_cast<s16>(reg(volumes + volume_input)));
    }
    if (bit(mix, mix_input_right)) {
        output.right +=
            apply_volume(input.right, static_cast<s16>(reg(volumes + volume_input + 2)));
    }
    if (bit(mix, mix_external_left)) {
        output.left +=
            apply_volume(external.left, static_cast<s16>(reg(volumes + volume_external)));
    }
    if (bit(mix, mix_external_right)) {
        output.right +=
            apply_volume(external.right, static_cast<s16>(reg(volumes + volume_external + 2)));
    }

    if ((attributes & attribute_enable) == 0 || (attributes & attribute_unmute) == 0) {
        return {};
    }

    return Stereo{apply_volume(output.left, fixed_volume(reg(volumes + volume_master))),
                  apply_volume(output.right, fixed_volume(reg(volumes + volume_master + 2)))};
}

void Spu2::run_sample() {
    const Stereo core0 = mix_core(0, {});
    const Stereo core1 = mix_core(1, core0);

    if (on_sample) {
        on_sample(saturated(core1.left), saturated(core1.right));
    }
    scheduler_.schedule(scheduler_.now() + ticks_per_sample, [this] { run_sample(); });
}
