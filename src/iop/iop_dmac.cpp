#include "iop/iop_dmac.h"

#include "common/bits.h"

#include <algorithm>

namespace {

constexpr u32 legacy_base = 0x1F801080;
constexpr u32 legacy_end = 0x1F8010F0;
constexpr u32 new_base = 0x1F801500;
constexpr u32 new_end = 0x1F801570;
constexpr u32 new_channels_end = 0x1F801560; // Past this is a block with no channel behind it.
constexpr u32 channel_stride = 0x10;
constexpr u32 legacy_channels = 7;

constexpr u32 reg_madr = 0x0;
constexpr u32 reg_bcr = 0x4;
constexpr u32 reg_chcr = 0x8;
constexpr u32 reg_tadr = 0xC;

constexpr u32 reg_dpcr = 0x1F8010F0;
constexpr u32 reg_dicr = 0x1F8010F4;
constexpr u32 reg_dpcr2 = 0x1F801570;
constexpr u32 reg_dicr2 = 0x1F801574;
constexpr u32 reg_dmacen = 0x1F801578;
constexpr u32 reg_dmacinten = 0x1F80157C;

constexpr u32 chcr_to_device = 1u << 0;
constexpr u32 chcr_tag_payload = 1u << 8;
constexpr u32 chcr_start = 1u << 24;

constexpr u32 tag_address_mask = 0xFFFFFF;
constexpr u32 tag_interrupt = 1u << 30;
constexpr u32 tag_end = 1u << 31;

constexpr u32 dicr_writable = 0x00FFFFFF;
constexpr u32 dicr_bus_error = 1u << 15;
constexpr u32 dicr_master_enable = 1u << 23;
constexpr u32 dicr_flags = 0x7F000000;
constexpr u32 dicr2_flags = 0x3F000000;
constexpr u32 dicr_master_flag = 1u << 31;

constexpr u32 interrupt_enable_channels = 1u << 0;
constexpr u32 interrupt_disable_line = 1u << 1;

constexpr u32 spu2_auto_dma_words = 256;

constexpr u32 words_per_quadword = 4;
constexpr u32 burst_quadwords = 8;
constexpr Tick ticks_per_quadword = words_per_quadword * ticks_per_iop_cycle;
constexpr Tick retry_delay = 16 * ticks_per_iop_cycle;

u32 index_of(u32 address) {
    return address < legacy_end ? (address - legacy_base) / channel_stride
                                : legacy_channels + (address - new_base) / channel_stride;
}

// Data crosses the SIF in quadwords, so a tag's size always rounds up to one.
constexpr u32 rounded_to_quadwords(u32 words) {
    return (words + words_per_quadword - 1) & ~(words_per_quadword - 1);
}

constexpr bool is_spu2(u32 index) {
    return index == IopDmac::channel_spu2_core0 || index == IopDmac::channel_spu2_core1;
}

} // namespace

IopDmac::IopDmac(Scheduler& scheduler, Bus& bus)
    : scheduler_{scheduler},
      run_event_{scheduler.register_event("iop_dmac.run", [this](u32 index) { run(index); })},
      bus_{bus} {}

bool IopDmac::contains(u32 address) {
    return (address >= legacy_base && address < legacy_end) ||
           (address >= new_base && address < new_end + 0x10) || address == reg_dpcr ||
           address == reg_dicr;
}

void IopDmac::attach() {
    if (sif1_input.connected()) {
        sif1_input.set_on_data([this] { wake(channel_sif1); });
    }
}

bool IopDmac::enabled(u32 index) const {
    const u32 priority = index < legacy_channels ? dpcr_ : dpcr2_;
    const u32 slot = index < legacy_channels ? index : index - legacy_channels;

    return (enable_ & 1) != 0 && (channels_[index].chcr & chcr_start) != 0 &&
           bit(priority, slot * 4 + 3);
}

bool IopDmac::has_peer(u32 index) const {
    return (index == channel_sif0 && sif0_output.connected()) ||
           (index == channel_sif1 && sif1_input.connected()) ||
           (index == channel_cdvd && cdvd_read) || (is_spu2(index) && spu2_write) ||
           (index == channel_sio2_in && sio2_write) || (index == channel_sio2_out && sio2_read);
}

// The size of a transfer from BCR's block size and count.
u32 IopDmac::transfer_words(u32 index) const {
    const u32 bcr = channels_[index].bcr;
    const u32 block_words = bits(bcr, 15, 0) != 0 ? bits(bcr, 15, 0) : 0x10000;

    return block_words * std::max(bits(bcr, 31, 16), u32{1});
}

u32 IopDmac::block_bytes(u32 index) const {
    const u32 block_words = bits(channels_[index].bcr, 15, 0);

    return (block_words != 0 ? block_words : 0x10000) * 4;
}

Tick IopDmac::transfer_time(u32 index) const {
    return transfer_words(index) * ticks_per_iop_cycle;
}

void IopDmac::schedule_run(u32 index, Tick delay) {
    channels_[index].event = scheduler_.schedule(scheduler_.now() + delay, run_event_, index);
}

void IopDmac::wake(u32 index) {
    if (enabled(index) && !channels_[index].event) {
        schedule_run(index, has_peer(index) ? ticks_per_iop_cycle : transfer_time(index));
    }
}

void IopDmac::wake_channels() {
    for (u32 index = 0; index < channel_count; ++index) {
        if (enabled(index) && !has_peer(index) && warned_(index)) {
            logging::warn("iop dmac", "channel {} started, but has no peer", index);
        }
        wake(index);
    }
}

void IopDmac::start(u32 index) {
    Channel& channel = channels_[index];

    channel.words_left = 0;
    channel.tag_end = false;
    channel.tag_interrupt = false;
    if (is_spu2(index)) {
        channel.words_left = transfer_words(index);
    }
    wake_channels();
}

void IopDmac::begin_tag(u32 index, u32 header, u32 words) {
    Channel& channel = channels_[index];

    logging::trace("iop dmac", "channel {} tag {:#010x}, {} words", index, header, words);

    channel.madr = header & tag_address_mask;
    channel.words_left = rounded_to_quadwords(words);
    channel.tag_end = (header & (tag_end | tag_interrupt)) != 0;
    channel.tag_interrupt = (header & tag_interrupt) != 0;
}

void IopDmac::run_sif0() {
    Channel& channel = channels_[channel_sif0];
    u32 moved = 0;

    while (moved < burst_quadwords) {
        if (channel.words_left == 0 && channel.tag_end) {
            finish(channel_sif0);
            return;
        }
        if (sif0_output.full()) {
            break;
        }

        u128 quadword{};
        const bool was_data = channel.words_left != 0;

        if (channel.words_left == 0) {
            begin_tag(channel_sif0, bus_.read<u32>(channel.tadr), bus_.read<u32>(channel.tadr + 4));
            quadword.words[0] = bus_.read<u32>(channel.tadr + 8);
            quadword.words[1] = bus_.read<u32>(channel.tadr + 12);
            channel.tadr += (channel.chcr & chcr_tag_payload) != 0 ? 16 : 8;
        } else {
            for (u32 i = 0; i < words_per_quadword; ++i) {
                quadword.words[i] = bus_.read<u32>(channel.madr);
                channel.madr += 4;
            }
            channel.words_left -= words_per_quadword;
        }

        if (watch_sif) {
            logging::info("sif", "to the EE {} {:08x} {:08x} {:08x} {:08x}",
                          was_data ? "data" : "tag ", quadword.words[0], quadword.words[1],
                          quadword.words[2], quadword.words[3]);
        }
        sif0_output.try_push(quadword);
        ++moved;
    }

    schedule_run(channel_sif0, moved > 0 ? moved * ticks_per_quadword : retry_delay);
}

void IopDmac::run_sif1() {
    Channel& channel = channels_[channel_sif1];

    for (u32 moved = 0; moved < burst_quadwords; ++moved) {
        if (channel.words_left == 0 && channel.tag_end) {
            finish(channel_sif1);
            return;
        }

        const std::optional<u128> quadword = sif1_input.try_pop();
        if (!quadword) {
            return; // The next quadword to arrive wakes the channel.
        }

        if (watch_sif) {
            logging::info("sif", "to the IOP {} {:08x} {:08x} {:08x} {:08x}",
                          channel.words_left == 0 ? "tag " : "data", quadword->words[0],
                          quadword->words[1], quadword->words[2], quadword->words[3]);
        }
        if (channel.words_left == 0) {
            begin_tag(channel_sif1, quadword->words[0], quadword->words[1]);
        } else {
            for (u32 i = 0; i < words_per_quadword; ++i) {
                bus_.write<u32>(channel.madr, quadword->words[i]);
                channel.madr += 4;
            }
            channel.words_left -= words_per_quadword;
        }
    }

    schedule_run(channel_sif1, burst_quadwords * ticks_per_quadword);
}

void IopDmac::run_cdvd() {
    Channel& channel = channels_[channel_cdvd];

    if (!cdvd_data_ready()) {
        return; // The drive wakes this when its sectors arrive.
    }

    const u32 bytes = transfer_words(channel_cdvd) * 4;

    for (u32 i = 0; i < bytes; ++i) {
        bus_.write<u8>(channel.madr, cdvd_read());
        channel.madr += 1;
    }
    finish(channel_cdvd);
}

// A plain transfer moves everything, then takes its time to finish. In AutoDMA the core asks for a
// block whenever it has played one, which is what paces the channel.
void IopDmac::run_spu2(u32 index) {
    Channel& channel = channels_[index];
    const u32 core = index == channel_spu2_core0 ? 0 : 1;

    if (channel.words_left == 0) {
        finish(index);
        spu2_finished(core);
        return;
    }
    if (!spu2_ready(core)) {
        return; // The core wakes this when it has room.
    }

    const bool streaming = spu2_auto_dma(core);
    const u32 words =
        streaming ? std::min(channel.words_left, spu2_auto_dma_words) : channel.words_left;

    for (u32 i = 0; i < words * 2; ++i) {
        if ((channel.chcr & chcr_to_device) != 0) {
            spu2_write(core, bus_.read<u16>(channel.madr));
        } else {
            bus_.write<u16>(channel.madr, spu2_read(core));
        }
        channel.madr += 2;
    }

    channel.words_left -= words;
    schedule_run(index, words * ticks_per_iop_cycle);
}

void IopDmac::run_sio2_in() {
    Channel& channel = channels_[channel_sio2_in];
    const u32 bytes = transfer_words(channel_sio2_in) * 4;

    if (sio2_input_block) {
        sio2_input_block(block_bytes(channel_sio2_in));
    }

    for (u32 i = 0; i < bytes; ++i) {
        sio2_write(bus_.read<u8>(channel.madr));
        channel.madr += 1;
    }
    finish(channel_sio2_in);
}

void IopDmac::run_sio2_out() {
    Channel& channel = channels_[channel_sio2_out];

    if (sio2_replies_ready && !sio2_replies_ready()) {
        return; // SIO2 wakes this when its replies are ready.
    }

    const u32 bytes = transfer_words(channel_sio2_out) * 4;

    for (u32 i = 0; i < bytes; ++i) {
        if (sio2_output_block && i % block_bytes(channel_sio2_out) == 0) {
            sio2_output_block(block_bytes(channel_sio2_out));
        }
        bus_.write<u8>(channel.madr, sio2_read());
        channel.madr += 1;
    }
    finish(channel_sio2_out);
}

void IopDmac::run(u32 index) {
    channels_[index].event.reset();

    if (!enabled(index)) {
        return;
    }
    if (!has_peer(index)) {
        finish(index);
    } else if (index == channel_sif0) {
        run_sif0();
    } else if (index == channel_sif1) {
        run_sif1();
    } else if (index == channel_cdvd) {
        run_cdvd();
    } else if (is_spu2(index)) {
        run_spu2(index);
    } else if (index == channel_sio2_in) {
        run_sio2_in();
    } else {
        run_sio2_out();
    }
}

void IopDmac::finish(u32 index) {
    Channel& channel = channels_[index];

    logging::trace("iop dmac", "channel {} finished", index);

    channel.chcr &= ~chcr_start;
    raise_flag(index);
}

void IopDmac::raise_flag(u32 index) {
    const Channel& channel = channels_[index];

    // A flag only rises when its interrupt is enabled, and the IOP's INTRMAN relies on that. A
    // tag's own interrupt enable is separate from the channel's.
    const bool by_tag = channel.tag_interrupt && bit(dicr2_, index);

    if (index < legacy_channels) {
        if (bit(dicr_, 16 + index) || by_tag) {
            dicr_ |= 1u << (24 + index);
        }
    } else {
        const u32 slot = index - legacy_channels;
        if (bit(dicr2_, 16 + slot) || by_tag) {
            dicr2_ |= 1u << (24 + slot);
        }
    }
    update_interrupt();
}

void IopDmac::update_interrupt() {
    const bool channels_on =
        (interrupt_enable_ & interrupt_enable_channels) != 0 && (dicr_ & dicr_master_enable) != 0;
    const bool flagged = (dicr_ & dicr_flags) != 0 || (dicr2_ & dicr2_flags) != 0;
    const bool master = (dicr_ & dicr_bus_error) != 0 || (channels_on && flagged);

    dicr_ = master ? dicr_ | dicr_master_flag : dicr_ & ~dicr_master_flag;

    // The controller's line is an edge: it raises one request each time it goes high.
    const bool asserted = master && (interrupt_enable_ & interrupt_disable_line) == 0;
    const bool rising = asserted && !interrupt_asserted_;

    interrupt_asserted_ = asserted;
    if (rising && on_interrupt) {
        on_interrupt();
    }
}

u32 IopDmac::read(u32 address) {
    switch (address) {
    case reg_dpcr: return dpcr_;
    case reg_dicr: return dicr_;
    case reg_dpcr2: return dpcr2_;
    case reg_dicr2: return dicr2_;
    case reg_dmacen: return enable_;
    case reg_dmacinten: return interrupt_enable_;
    default: break;
    }

    if (address >= new_channels_end) {
        return 0;
    }

    const Channel& channel = channels_[index_of(address)];

    switch (address & (channel_stride - 1)) {
    case reg_madr: return channel.madr;
    case reg_bcr: return channel.bcr;
    case reg_chcr: return channel.chcr;
    case reg_tadr: return channel.tadr;
    default: return 0;
    }
}

void IopDmac::write(u32 address, u32 value, u32 mask) {
    switch (address) {
    case reg_dpcr:
        dpcr_ = value;
        wake_channels();
        return;
    case reg_dpcr2:
        dpcr2_ = value;
        wake_channels();
        return;
    case reg_dicr:
        dicr_ = (dicr_ & dicr_flags & ~value) | (value & dicr_writable);
        update_interrupt();
        return;
    case reg_dicr2:
        dicr2_ = (dicr2_ & dicr2_flags & ~value) | (value & dicr_writable);
        update_interrupt();
        return;
    case reg_dmacen:
        enable_ = value;
        wake_channels();
        return;
    case reg_dmacinten:
        interrupt_enable_ = value;
        update_interrupt();
        return;
    default: break;
    }

    if (address >= new_channels_end) {
        return;
    }

    const u32 index = index_of(address);
    Channel& channel = channels_[index];
    const auto merged = [value, mask](u32 old) { return (old & ~mask) | (value & mask); };

    switch (address & (channel_stride - 1)) {
    case reg_madr: channel.madr = merged(channel.madr) & tag_address_mask; break;
    case reg_bcr: channel.bcr = merged(channel.bcr); break;
    case reg_tadr: channel.tadr = merged(channel.tadr) & tag_address_mask; break;
    case reg_chcr: {
        const bool was_running = (channel.chcr & chcr_start) != 0;
        channel.chcr = merged(channel.chcr);
        if (!was_running && (channel.chcr & chcr_start) != 0) {
            start(index);
        }
        break;
    }
    default: break;
    }
}
