#include "ee/ee_dmac.h"

#include "common/bits.h"
#include "common/usage.h"

#include <cstring>
#include <format>
#include <limits>
#include <string>
#include <utility>

namespace {

constexpr std::array<u32, EeDmac::channel_count> channel_bases = {
    0x10008000, 0x10009000, 0x1000A000, 0x1000B000, 0x1000B400,
    0x1000C000, 0x1000C400, 0x1000C800, 0x1000D000, 0x1000D400,
};

constexpr u32 channel_size = 0x400;
constexpr u32 vif0_channel = 0;

constexpr u32 reg_chcr = 0x00;
constexpr u32 reg_madr = 0x10;
constexpr u32 reg_qwc = 0x20;
constexpr u32 reg_tadr = 0x30;
constexpr u32 reg_asr0 = 0x40;
constexpr u32 reg_asr1 = 0x50;
constexpr u32 reg_sadr = 0x80;

constexpr u32 d_ctrl = 0x1000E000;
constexpr u32 d_stat = 0x1000E010;
constexpr u32 d_pcr = 0x1000E020;
constexpr u32 d_sqwc = 0x1000E030;
constexpr u32 d_rbsr = 0x1000E040;
constexpr u32 d_rbor = 0x1000E050;

constexpr u32 chcr_tte = 1u << 6;
constexpr u32 chcr_tie = 1u << 7;
constexpr u32 chcr_direction_from_memory = 1u << 0;
constexpr u32 chcr_start = 1u << 8;

constexpr unsigned chcr_mode_high = 3;
constexpr unsigned chcr_mode_low = 2;
constexpr unsigned chcr_asp_high = 5;
constexpr unsigned chcr_asp_low = 4;

constexpr u32 mode_normal = 0;
constexpr u32 mode_chain = 1;
constexpr u32 mode_interleave = 2;

constexpr u32 ctrl_enable = 1u << 0;
constexpr u32 mfifo_drain_vif1 = 2; // D_CTRL's MFD field
constexpr u32 mfifo_drain_gif = 3;
constexpr u32 stat_mfifo_empty = 1u << 14;

constexpr u32 channel_status_mask = 0x3FF;
constexpr u32 stat_status_bits = 0x0000E3FF;
constexpr u32 stat_mask_bits = 0x63FF0000;

constexpr u32 tag_refe = 0;
constexpr u32 tag_cnt = 1;
constexpr u32 tag_next = 2;
constexpr u32 tag_ref = 3;
constexpr u32 tag_refs = 4;
constexpr u32 tag_call = 5;
constexpr u32 tag_ret = 6;
constexpr u32 tag_end = 7;
constexpr std::size_t ipu_fifo_quadwords = 8; // Ipu::fifo_capacity, which this can't see

constexpr u32 memory_scratchpad = 1u << 31;
constexpr u32 scratchpad_mask = 0x3FFF;

constexpr u32 quadword_size = 16;

constexpr std::array<const char*, EeDmac::channel_count> channel_names = {
    "VIF0", "VIF1", "GIF", "IPU-from", "IPU-to", "SIF0", "SIF1", "SIF2", "SPR-from", "SPR-to",
};

constexpr std::array<const char*, 8> tag_names = {"REFE", "CNT",  "NEXT", "REF",
                                                  "REFS", "CALL", "RET",  "END"};

// For the census: a channel starting, in its mode, and whether D_CTRL ties it to the MFIFO or a
// stall.
void note_start(u32 index, u32 chcr, u32 ctrl, bool resuming) {
    const u32 mode = bits(chcr, chcr_mode_high, chcr_mode_low);
    const u32 mfifo = bits(ctrl, 3, 2);
    const u32 stall_source = bits(ctrl, 5, 4);
    const u32 stall_drain = bits(ctrl, 7, 6);
    // Which of the MFIFO, as its source (SPR-from) or drain, and a stall, as source or drain.
    const bool mfifo_source = mfifo >= 2 && index == 8;
    const bool mfifo_drain = (mfifo == 2 && index == 1) || (mfifo == 3 && index == 2);
    const bool stalls_source = (stall_source == 1 && index == 5) ||
                               (stall_source == 2 && index == 8) ||
                               (stall_source == 3 && index == 3);
    const bool stalls_drain = (stall_drain == 1 && index == 1) ||
                              (stall_drain == 2 && index == 2) || (stall_drain == 3 && index == 6);
    const u64 detail = u64{index} << 32 | mode | (chcr & 1) << 2 | (chcr & chcr_tte) |
                       (chcr & chcr_tie) | u64{resuming} << 8 | u64{mfifo_source} << 9 |
                       u64{mfifo_drain} << 10 | u64{stalls_source} << 11 | u64{stalls_drain} << 12;

    usage::note("dma.start", detail, [&] {
        constexpr std::array<const char*, 4> modes = {"normal", "chain", "interleave", "mode-3"};
        std::string text = std::format("{} {} {}", channel_names[index], modes[mode],
                                       (chcr & 1) != 0 ? "from-memory" : "to-memory");
        if ((chcr & chcr_tte) != 0) {
            text += " TTE";
        }
        if ((chcr & chcr_tie) != 0) {
            text += " TIE";
        }
        if (resuming) {
            text += " resuming";
        }
        if (mfifo_source) {
            text += " MFIFO-source";
        }
        if (mfifo_drain) {
            text += " MFIFO-drain";
        }
        if (stalls_source) {
            text += " stall-source";
        }
        if (stalls_drain) {
            text += " stall-drain";
        }
        return text;
    });
}

} // namespace

EeDmac::EeDmac(Scheduler& scheduler, Bus& bus, std::span<u8> scratchpad)
    : scheduler_{scheduler},
      run_event_{scheduler.register_event("ee_dmac.run", [this](u32 index) { run(index); })},
      bus_{bus}, scratchpad_{scratchpad} {}

Output<u128>* EeDmac::output_of(u32 index) {
    if (index == channel_vif0 && vif0_output.connected()) {
        return &vif0_output;
    }
    if (index == channel_vif1 && vif1_output.connected()) {
        return &vif1_output;
    }
    if (index == channel_gif && gif_output.connected()) {
        return &gif_output;
    }
    if (index == channel_ipu_to && ipu_output.connected()) {
        return &ipu_output;
    }
    return index == channel_sif1 && sif1_output.connected() ? &sif1_output : nullptr;
}

bool EeDmac::has_peer(u32 index) {
    return output_of(index) != nullptr || index == channel_from_scratchpad ||
           index == channel_to_scratchpad || (index == channel_sif0 && sif0_input.connected()) ||
           (index == channel_ipu_from && ipu_input.connected());
}

void EeDmac::listen(Input<u128>& input, u32 index) {
    if (!input.connected()) {
        return;
    }
    input.set_on_data([this, index] {
        Channel& channel = channels_[index];
        if ((channel.chcr & chcr_start) != 0 && !channel.event) {
            schedule_run(index, ticks_per_bus_cycle);
        }
    });
}

// A channel whose peer's FIFO is full waits for room there rather than looking again and again.
void EeDmac::listen_for_room(Output<u128>& output, u32 index) {
    if (!output.connected()) {
        return;
    }
    output.set_on_room([this, index] {
        Channel& channel = channels_[index];
        if ((channel.chcr & chcr_start) != 0 && !channel.event) {
            schedule_run(index, ticks_per_bus_cycle);
        }
    });
}

void EeDmac::attach() {
    listen(sif0_input, channel_sif0);
    listen(ipu_input, channel_ipu_from);
    listen_for_room(vif0_output, channel_vif0);
    listen_for_room(vif1_output, channel_vif1);
    listen_for_room(gif_output, channel_gif);
    listen_for_room(ipu_output, channel_ipu_to);
    listen_for_room(sif1_output, channel_sif1);
}

void EeDmac::publish_signals() {
    const u32 status = stat_ & (channel_status_mask | (7u << 13));
    const u32 mask = (stat_ >> 16) & (channel_status_mask | (3u << 13));

    if (on_int1) {
        on_int1((status & mask) != 0);
    }

    const u32 control = pcr_ & channel_status_mask;
    if (on_condition) {
        on_condition(((~control | stat_) & channel_status_mask) == channel_status_mask);
    }
}

u128 EeDmac::read_memory(u32 address) const {
    if ((address & memory_scratchpad) != 0) {
        u128 value;
        std::memcpy(&value, scratchpad_.data() + (address & scratchpad_mask & ~15u), sizeof(value));
        return value;
    }
    return bus_.read<u128>(address & 0x7FFFFFF0);
}

void EeDmac::write_memory(u32 address, u128 value) {
    if ((address & memory_scratchpad) != 0) {
        std::memcpy(scratchpad_.data() + (address & scratchpad_mask & ~15u), &value, sizeof(value));
        return;
    }
    bus_.write<u128>(address & 0x7FFFFFF0, value);
}

std::optional<u32> EeDmac::mfifo_drain() const {
    switch (bits(ctrl_, 3, 2)) {
    case mfifo_drain_vif1: return channel_vif1;
    case mfifo_drain_gif: return channel_gif;
    default: return std::nullopt;
    }
}

bool EeDmac::in_ring(u32 address) const {
    return address >= rbor_ && address < rbor_ + rbsr_ + quadword_size;
}

u32 EeDmac::ring(u32 address) const {
    return rbor_ + (address & rbsr_);
}

// How much the scratchpad channel has written past `address`, which the drain may read.
u32 EeDmac::ring_quadwords_after(u32 address) const {
    const u32 written = channels_[channel_from_scratchpad].madr;
    if (address <= written) {
        return (written - address) / quadword_size;
    }
    const u32 top = rbor_ + rbsr_ + quadword_size;
    return ((written - rbor_) + (top - address)) / quadword_size;
}

// How much the scratchpad channel may still write before it would reach what the drain hasn't
// read: the drain reads from its MADR while it's in data in the ring, and from its TADR otherwise.
// One quadword stays free, so that a full ring isn't taken for an empty one.
u32 EeDmac::ring_room() const {
    const std::optional<u32> drain = mfifo_drain();
    const Channel& reader = channels_[drain.value_or(channel_vif1)];
    const u32 reading = reader.qwc != 0 && in_ring(reader.madr) ? reader.madr : reader.tadr;
    const u32 capacity = (rbsr_ + quadword_size) / quadword_size;
    const u32 waiting = ring_quadwords_after(ring(reading));
    return waiting + 1 >= capacity ? 0 : capacity - 1 - waiting;
}

// The scratchpad channel waits while the ring is full, until the drain reads some.
void EeDmac::wake_mfifo_source() {
    Channel& source = channels_[channel_from_scratchpad];
    if ((source.chcr & chcr_start) != 0 && !source.event) {
        schedule_run(channel_from_scratchpad, ticks_per_bus_cycle);
    }
}

// The drain waits when it catches up with the scratchpad channel, until more is written.
void EeDmac::wake_mfifo_drain() {
    const std::optional<u32> drain = mfifo_drain();
    if (drain && (channels_[*drain].chcr & chcr_start) != 0 && !channels_[*drain].event) {
        schedule_run(*drain, ticks_per_bus_cycle);
    }
}

void EeDmac::schedule_run(u32 index, Tick delay) {
    channels_[index].event = scheduler_.schedule(scheduler_.now() + delay, run_event_, index);
}

void EeDmac::start(u32 index) {
    Channel& channel = channels_[index];

    // Started in chain mode with data still to go, a channel is partway through a tag's data,
    // and what it does at the data's end is whatever CHCR's TAG field now says, as written:
    // a PS2 keeps nothing else of the tag it read (scripts/ipu-probe's chain-interludes). So a
    // REFE or END there ends the chain, as does a tag's interrupt bit with TIE; a CNT finds the
    // next tag after the data, wherever MADR and QWC now put that; and anything else, a RET
    // among them, finds it at TADR. A program that stops a chain to use the channel for
    // something else has to put TAG back, and Gran Turismo 4 does, around every picture.
    channel.tag_end = false;
    if (bits(channel.chcr, chcr_mode_high, chcr_mode_low) == mode_chain && channel.qwc > 0) {
        const u32 id = bits(channel.chcr, 30, 28);
        channel.tag_end = id == tag_refe || id == tag_end ||
                          (bit(channel.chcr, 31) && (channel.chcr & chcr_tie) != 0);
        channel.cnt_in_flight = id == tag_cnt;
    } else {
        // With no data to go the field counts for nothing: the tag at TADR is read, whatever
        // was written there (experiments/2026-12-02/ipu-chain/restart.py).
        channel.cnt_in_flight = false;
    }

    note_start(index, channel.chcr, ctrl_,
               bits(channel.chcr, chcr_mode_high, chcr_mode_low) == mode_chain && channel.qwc > 0);

    if (!has_peer(index)) {
        if (warned_(index)) {
            logging::warn("dmac", "channel {} started, but has no peer", index);
        }
        return;
    }

    if (flight_ != nullptr && index == channel_vif1 &&
        (channel.chcr & chcr_direction_from_memory) != 0) {
        if (channel.event) {
            scheduler_.cancel(*channel.event); // A wake left for the last list's flight
            channel.event.reset();
        }
        flight_->begin(scheduler_.now());
    }
    if (!channel.event) { // A flight landing makes room, which wakes the channel by itself
        schedule_run(index, ticks_per_bus_cycle);
    }
}

// Channel 1's event, while it has none of its own, at the time the flight next wants running.
void EeDmac::wake_for_flight() {
    Channel& channel = channels_[channel_vif1];
    const Tick due = flight_->due();
    if (!channel.event && due != std::numeric_limits<Tick>::max()) {
        const Tick now = scheduler_.now();
        schedule_run(channel_vif1, due > now ? due - now : ticks_per_bus_cycle);
    }
}

bool EeDmac::read_tag(u32 index) {
    Channel& channel = channels_[index];
    Output<u128>* output = output_of(index);
    // The GIF's channel sends no tag with TTE set, as measured (scripts/gif-dma-probe): GIF_STAT
    // reads idle after a chain with TTE whose tags' upper halves are zero, and the GIF holds the
    // last packet's tag, not a tag's upper half.
    const bool transfers_tag =
        (channel.chcr & chcr_tte) != 0 && output != nullptr && index != channel_gif;

    // A tag can carry commands in its upper half, so it mustn't be taken until those fit.
    if (transfers_tag && output->full()) {
        return false;
    }

    const u128 tag = read_memory(channel.tadr);
    const auto header = tag.words[0];
    const u32 address = tag.words[1];
    const u32 id = bits(header, 30, 28);
    const u32 stack = bits(channel.chcr, chcr_asp_high, chcr_asp_low);

    channel.qwc = bits(header, 15, 0);
    channel.chcr = with_bits(channel.chcr, 31, 16, header >> 16);

    const u32 next_data = channel.tadr + quadword_size;

    // The IPU's channel has no address stack, and a PS2 stops it at a CALL or a RET: the tag
    // read into CHCR and QWC, MADR after the tag, TADR left at it, nothing sent, and the
    // channel's interrupt flagged (experiments/2026-12-02/ipu-chain/call.c). The other
    // channels without a stack aren't measured, and follow the tag here.
    if (index == channel_ipu_to && (id == tag_call || id == tag_ret)) {
        channel.madr = next_data;
        finish(index);
        return true;
    }

    switch (id) {
    case tag_refe:
        channel.madr = address;
        channel.tadr = next_data;
        channel.tag_end = true;
        break;
    case tag_cnt:
        channel.madr = next_data;
        channel.cnt_in_flight = true; // TADR moves when the data has gone
        break;
    case tag_next:
        channel.madr = next_data;
        channel.tadr = address;
        break;
    case tag_ref:
    case tag_refs:
        channel.madr = address;
        channel.tadr = next_data;
        break;
    case tag_call: {
        // With both addresses already pushed, a PS2 stops at the tag, with its data still to
        // go (scripts/vif-unpack-probe's "CALL three deep"). Whether it flags the channel's
        // interrupt isn't measured; this ends it as a transfer's end does.
        if (stack == 2) {
            channel.madr = next_data;
            channel.chcr &= ~chcr_start;
            stat_ |= 1u << index;
            publish_signals();
            return true;
        }
        channel.madr = next_data;
        const u32 after = next_data + channel.qwc * quadword_size;
        if (stack == 0) {
            channel.asr0 = after;
        } else {
            channel.asr1 = after;
        }
        channel.tadr = address;
        channel.chcr = with_bits(channel.chcr, chcr_asp_high, chcr_asp_low, stack + 1);
        break;
    }
    case tag_ret:
        channel.madr = next_data;
        if (stack == 2) {
            channel.tadr = channel.asr1;
        } else if (stack == 1) {
            channel.tadr = channel.asr0;
        } else {
            channel.tag_end = true;
        }
        if (stack != 0) {
            channel.chcr = with_bits(channel.chcr, chcr_asp_high, chcr_asp_low, stack - 1);
        }
        break;
    case tag_end:
        channel.madr = next_data;
        channel.tag_end = true;
        break;
    default: break;
    }

    if (bit(header, 31) && (channel.chcr & chcr_tie) != 0) {
        channel.tag_end = true;
    }

    const bool interrupts = bit(header, 31) && (channel.chcr & chcr_tie) != 0;
    const bool data_in_scratchpad = (address & memory_scratchpad) != 0 && id != tag_cnt &&
                                    id != tag_next && id != tag_call && id != tag_end;
    usage::note("dma.tag",
                u64{index} << 32 | id | u64{interrupts} << 3 | u64{stack} << 4 |
                    u64{data_in_scratchpad} << 6 | u64{channel.qwc == 0} << 7,
                [&] {
                    std::string text = std::format("{} {}", channel_names[index], tag_names[id]);
                    if (interrupts) {
                        text += " interrupt";
                    }
                    if (stack != 0) {
                        text += std::format(" in-call-{}", stack);
                    }
                    if (data_in_scratchpad) {
                        text += " from-scratchpad";
                    }
                    if (channel.qwc == 0) {
                        text += " empty";
                    }
                    return text;
                });

    // A VIF takes only a tag's upper half, which can carry VIF codes or the data of one, and
    // knows the tag for what it is even in the middle of a command; a mark tells it.
    // Into the scratchpad, TTE writes the whole tag ahead of its data, as measured on a PS2
    // (scripts/gif-packet-probe's gif-scratchpad).
    if (index == channel_to_scratchpad && (channel.chcr & chcr_tte) != 0) {
        write_memory(memory_scratchpad | channel.sadr, tag);
        channel.sadr = (channel.sadr + quadword_size) & scratchpad_mask;
    }
    if (transfers_tag) {
        u128 transferred{};
        transferred.dwords[1] = tag.dwords[1];
        if (index == channel_vif0 || index == channel_vif1) {
            output->try_push_marked(transferred);
        } else {
            output->try_push(transferred);
        }
    }
    return true;
}

// SIF0 is a destination chain: its tags arrive in the data, and say where the data goes.
void EeDmac::run_sif0() {
    Channel& channel = channels_[channel_sif0];

    for (u32 moved = 0; moved < burst_quadwords_; ++moved) {
        if (channel.qwc == 0 && channel.tag_end) {
            finish(channel_sif0);
            return;
        }

        const std::optional<u128> quadword = sif0_input.try_pop();
        if (!quadword) {
            return; // The next quadword to arrive wakes the channel.
        }

        if (channel.qwc == 0) {
            const u32 header = quadword->words[0];
            const bool irq = bit(header, 31) && (channel.chcr & chcr_tie) != 0;

            channel.qwc = bits(header, 15, 0);
            channel.chcr = with_bits(channel.chcr, 31, 16, header >> 16);
            channel.madr = quadword->words[1];
            channel.tag_end = bits(header, 30, 28) == tag_end || irq;
        } else {
            write_memory(channel.madr, *quadword);
            channel.madr += quadword_size;
            --channel.qwc;
        }
    }

    schedule_run(channel_sif0, burst_quadwords_ * ticks_per_bus_cycle);
}

// Pictures from the IPU go wherever MADR says, until QWC runs out.
void EeDmac::run_ipu_from() {
    Channel& channel = channels_[channel_ipu_from];

    for (u32 moved = 0; moved < burst_quadwords_; ++moved) {
        if (channel.qwc == 0) {
            finish(channel_ipu_from);
            return;
        }

        const std::optional<u128> quadword = ipu_input.try_pop();
        if (!quadword) {
            return; // The next quadword to arrive wakes the channel.
        }

        write_memory(channel.madr, *quadword);
        channel.madr += quadword_size;
        --channel.qwc;
    }

    schedule_run(channel_ipu_from, burst_quadwords_ * ticks_per_bus_cycle);
}

// With VIF1 reversed, its channel carries a picture from the GS to memory.
void EeDmac::run_vif1_download() {
    Channel& channel = channels_[channel_vif1];
    u32 moved = 0;

    for (; moved < burst_quadwords_ && channel.qwc > 0; ++moved) {
        u128 quadword{};
        quadword.dwords[0] = gs_read();
        quadword.dwords[1] = gs_read();
        write_memory(channel.madr, quadword);
        channel.madr += quadword_size;
        --channel.qwc;
    }

    if (channel.qwc == 0) {
        finish(channel_vif1);
    } else {
        schedule_run(channel_vif1, moved * ticks_per_bus_cycle);
    }
}

// Interleave mode, on the scratchpad's channels: after each run of D_SQWC's TQWC quadwords,
// MADR passes over its SQWC more, the last run's too, while SADR goes straight on
// (scripts/fpu-probe's interleave set). A run ends where what's left of QWC is a multiple of
// TQWC, which holds for every transfer that ends on a PS2: with a TQWC of 0, or a QWC that
// isn't a multiple of it, a console's never does, and here it ends with no more skipped.
void EeDmac::skip_interleaved(Channel& channel) const {
    if (bits(channel.chcr, chcr_mode_high, chcr_mode_low) != mode_interleave) {
        return;
    }
    const u32 run = bits(sqwc_, 23, 16);
    if (run != 0 && channel.qwc % run == 0) {
        channel.madr += bits(sqwc_, 7, 0) * quadword_size;
    }
}

// Scratchpad to memory. SADR steps through the scratchpad, wrapping at its end. In chain mode
// it's a destination chain, as SIF0 is: each tag sits in the scratchpad before its data, and says
// how much there is and where in memory it goes. CNT and CNTS carry on to the next tag, and END
// stops after its data. (CNTS would also update the stall address, which isn't modelled.)
void EeDmac::run_from_scratchpad() {
    Channel& channel = channels_[channel_from_scratchpad];
    const bool chain = bits(channel.chcr, chcr_mode_high, chcr_mode_low) == mode_chain;
    const bool mfifo = mfifo_drain().has_value() && rbsr_ != 0;
    u32 moved = 0;

    for (; moved < burst_quadwords_; ++moved) {
        if (channel.qwc == 0) {
            if (!chain || channel.tag_end) {
                finish(channel_from_scratchpad);
                if (mfifo) {
                    wake_mfifo_drain();
                }
                return;
            }
            const u128 tag = read_memory(memory_scratchpad | channel.sadr);
            const u32 header = tag.words[0];
            channel.qwc = bits(header, 15, 0);
            channel.chcr = with_bits(channel.chcr, 31, 16, header >> 16);
            channel.madr = tag.words[1];
            channel.tag_end = bits(header, 30, 28) == tag_end ||
                              (bit(header, 31) && (channel.chcr & chcr_tie) != 0);
            channel.sadr = (channel.sadr + quadword_size) & scratchpad_mask;
            continue;
        }
        if (mfifo && in_ring(channel.madr) && ring_room() == 0) {
            wake_mfifo_drain();
            return; // Full: the drain wakes this once it has read some
        }
        write_memory(channel.madr, read_memory(memory_scratchpad | channel.sadr));
        channel.madr += quadword_size;
        if (mfifo && in_ring(channel.madr - quadword_size)) {
            channel.madr = ring(channel.madr);
        }
        channel.sadr = (channel.sadr + quadword_size) & scratchpad_mask;
        --channel.qwc;
        skip_interleaved(channel);
    }

    if (mfifo) {
        wake_mfifo_drain();
    }
    schedule_run(channel_from_scratchpad, moved * ticks_per_bus_cycle);
}

// Transfers one burst, one quadword per bus cycle, then comes back for the rest.
void EeDmac::run(u32 index) {
    Channel& channel = channels_[index];

    channel.event.reset();

    if (flight_ != nullptr && index == channel_vif1) {
        flight_->run(scheduler_.now());
        if ((channel.chcr & chcr_start) == 0) {
            wake_for_flight();
            return;
        }
    }
    if ((ctrl_ & ctrl_enable) == 0 || (channel.chcr & chcr_start) == 0) {
        return;
    }

    if (index == channel_sif0) {
        run_sif0();
        return;
    }
    if (index == channel_ipu_from) {
        run_ipu_from();
        return;
    }

    if (index == channel_from_scratchpad) {
        run_from_scratchpad();
        return;
    }
    if (index == channel_vif1 && (channel.chcr & chcr_direction_from_memory) == 0 && gs_read) {
        run_vif1_download();
        return;
    }

    Output<u128>* output = output_of(index);
    // The IPU asks for more only once its input is empty, and then takes the 8 quadwords it
    // holds, or fewer if a tag's data ends first, as the next tag waits for the next asking: a
    // PS2 has sent 8, 16 or 24 however far into them the IPU has read, and after a short CNT
    // is found between tags (scripts/ipu-probe's chain-feed). Taking any out wakes this, so
    // it comes back.
    const bool to_ipu = index == channel_ipu_to && output != nullptr;
    if (to_ipu && output->room() < ipu_fifo_quadwords) {
        return;
    }
    const u32 mode = bits(channel.chcr, chcr_mode_high, chcr_mode_low);
    const bool draining = mode == mode_chain && mfifo_drain() == index && rbsr_ != 0;
    u32 moved = 0;

    while (moved < burst_quadwords_) {
        if (channel.qwc == 0) {
            if (channel.cnt_in_flight) {
                channel.tadr = channel.madr; // The tag after a CNT's data
                channel.cnt_in_flight = false;
            }
            if (mode == mode_normal || mode == mode_interleave || channel.tag_end) {
                // A list in flight ends when the flight says, not when the last of it is sent.
                if (index == channel_vif1 && flies(index) && scheduler_.now() < flight_->end()) {
                    schedule_run(index,
                                 std::min(flight_->end(), flight_->due()) - scheduler_.now());
                    return;
                }
                finish(index);
                if (flight_ != nullptr && index == channel_vif1) {
                    wake_for_flight();
                }
                return;
            }
            if (to_ipu && output->room() < ipu_fifo_quadwords) {
                return; // Something went this time: the next tag is for the next
            }
            if (draining) {
                if (ring_quadwords_after(channel.tadr) == 0) {
                    stat_ |= stat_mfifo_empty; // Waits for the scratchpad channel to wake it
                    publish_signals();
                    return;
                }
                channel.tadr = ring(channel.tadr);
            }
            if (!read_tag(index)) {
                if (flies(index)) {
                    flight_->land(); // The reader says what it has taken, and there may be room
                    continue;
                }
                break;
            }
            if ((channel.chcr & chcr_start) == 0) {
                return; // The tag stopped the channel
            }
            if (draining) {
                // Data that follows its tag is in the ring too; data a REF tag points at needn't
                // be.
                const u32 id = bits(channel.chcr, 30, 28);
                const bool referenced = id == tag_refe || id == tag_ref || id == tag_refs;
                channel.tadr = ring(channel.tadr);
                if (!referenced || in_ring(channel.madr)) {
                    channel.madr = ring(channel.madr);
                }
            }
            ++moved;
            continue;
        }

        // Data inside the ring is only there once the scratchpad channel has written it.
        const bool from_ring = draining && in_ring(channel.madr);
        if (from_ring && ring_quadwords_after(channel.madr) == 0) {
            stat_ |= stat_mfifo_empty;
            publish_signals();
            return;
        }

        // A run of quadwords from main memory goes to the channel together: the same quadwords
        // at the same time as one by one, without the trip for each.
        if (output != nullptr && !draining && (channel.madr & memory_scratchpad) == 0) {
            const u32 address = channel.madr & 0x7FFFFFF0;
            const u32 run = static_cast<u32>(std::min<std::size_t>(
                std::min(burst_quadwords_ - moved, channel.qwc), output->room()));
            const u8* first = run >= 2 ? bus_.host(address) : nullptr;
            const u8* last =
                first != nullptr ? bus_.host(address + (run - 1) * quadword_size) : nullptr;
            if (last != nullptr && last == first + std::size_t{run - 1} * quadword_size) {
                std::array<u128, 128> quadwords;
                const u32 count = std::min<u32>(run, static_cast<u32>(quadwords.size()));
                std::memcpy(quadwords.data(), first, std::size_t{count} * quadword_size);
                output->push_run(std::span<const u128>{quadwords.data(), count});
                channel.madr += count * quadword_size;
                channel.qwc -= count;
                moved += count;
                continue;
            }
        }

        if (output == nullptr) {
            write_memory(memory_scratchpad | channel.sadr, read_memory(channel.madr));
            channel.sadr = (channel.sadr + quadword_size) & scratchpad_mask;
        } else if (output->full()) {
            if (flies(index)) {
                flight_->land();
                continue;
            }
            break;
        } else {
            output->try_push(read_memory(channel.madr));
        }

        channel.madr += quadword_size;
        if (from_ring) {
            channel.madr = ring(channel.madr);
            wake_mfifo_source();
        }
        --channel.qwc;
        ++moved;
        if (index == channel_to_scratchpad) {
            skip_interleaved(channel);
        }
    }

    if (moved > 0 && !channel.event) {
        schedule_run(index, moved * ticks_per_bus_cycle);
    } // Otherwise the peer's FIFO is full, and room there wakes the channel.
}

void EeDmac::finish(u32 index) {
    channels_[index].chcr &= ~chcr_start;
    stat_ |= 1u << index;
    publish_signals();
}

// The scratchpad's channels hold the bus for a whole transfer, and the EE waits to reach a DMAC
// register until they're done: on a PS2, a read of QWC just after starting a transfer of 1,000
// quadwords returns 0, some 2,500 cycles later (tests/hardware/ee_probe.c). So the transfer
// finishes before the access, which Final Fantasy X's films need, as they set up a second
// transfer straight after a first. How long the EE waits isn't charged to it yet.
//
// Feeding the MFIFO, the channel from the scratchpad is waited for too (ee_probe.c: 32 quadwords
// into a ring with room read as done); but it stops where the ring is full, as it waits for the
// drain to read some, which can't happen inside the access. Running on past that wrote over what
// the drain hadn't read: Tekken Tag Tournament's fighters vanished. What a PS2's EE does while the
// source waits for room isn't known; here it goes on.
void EeDmac::finish_scratchpad_transfers() {
    for (const u32 index : {channel_from_scratchpad, channel_to_scratchpad}) {
        Channel& channel = channels_[index];
        for (u32 bursts = 0; bursts < 4096 && (channel.chcr & chcr_start) != 0 && channel.event;
             ++bursts) {
            scheduler_.cancel(*channel.event);
            channel.event.reset();
            run(index);
        }
    }
}

u128 EeDmac::read(u32 address, unsigned) {
    finish_scratchpad_transfers();
    u128 value{};

    for (u32 i = 0; i < channel_count; ++i) {
        if (address >= channel_bases[i] && address < channel_bases[i] + channel_size) {
            const Channel& channel = channels_[i];
            switch (address - channel_bases[i]) {
            case reg_chcr: value.words[0] = channel.chcr; break;
            case reg_madr: value.words[0] = channel.madr; break;
            case reg_qwc: value.words[0] = channel.qwc; break;
            case reg_tadr: value.words[0] = channel.tadr; break;
            case reg_asr0: value.words[0] = channel.asr0; break;
            case reg_asr1: value.words[0] = channel.asr1; break;
            case reg_sadr: value.words[0] = channel.sadr; break;
            default: break;
            }
            return value;
        }
    }

    switch (address) {
    case d_ctrl: value.words[0] = ctrl_; break;
    case d_stat: value.words[0] = stat_; break;
    case d_pcr: value.words[0] = pcr_; break;
    case d_sqwc: value.words[0] = sqwc_; break;
    case d_rbsr: value.words[0] = rbsr_; break;
    case d_rbor: value.words[0] = rbor_; break;
    default:
        if (warned_(address)) {
            logging::warn("dmac", "unknown register read at {:#010x}", address);
        }
        break;
    }
    return value;
}

void EeDmac::write(u32 address, unsigned, u128 value) {
    finish_scratchpad_transfers();
    const u32 written = value.words[0];

    for (u32 i = 0; i < channel_count; ++i) {
        if (address >= channel_bases[i] && address < channel_bases[i] + channel_size) {
            Channel& channel = channels_[i];
            switch (address - channel_bases[i]) {
            case reg_chcr: {
                // Only STR can change while a channel runs. The kernel relies on this: it stops
                // SIF1 by writing zero, then restarts it by setting bits in what it reads back,
                // which needs TAG to have survived.
                if ((channel.chcr & chcr_start) != 0) {
                    if ((written & chcr_start) == 0) {
                        channel.chcr &= ~chcr_start;
                        if (channel.event) {
                            scheduler_.cancel(*channel.event);
                            channel.event.reset();
                        }
                    }
                    break;
                }
                channel.chcr = written;
                // VIF0's channel only sends from memory, and on a PS2 its DIR reads 1 whatever
                // is written, as Katamari Damacy starts it clear (vif0-programs). The other
                // channels of one direction aren't measured.
                // The channel to the scratchpad reads DIR as 1 too (the interleave set).
                if (i == vif0_channel || i == channel_to_scratchpad || i == channel_ipu_to) {
                    channel.chcr |= chcr_direction_from_memory;
                }
                if ((written & chcr_start) != 0) {
                    start(i);
                }
                break;
            }
            case reg_madr:
                // The scratchpad's own channels keep neither MADR's top bit, which elsewhere
                // means the scratchpad, nor its low four: their other end is always memory
                // (scripts/fpu-probe's scratchpad set). The other channels aren't measured.
                channel.madr = i == channel_from_scratchpad || i == channel_to_scratchpad
                                   ? written & 0x7FFFFFF0
                                   : written;
                break;
            case reg_qwc: channel.qwc = written & 0xFFFF; break;
            case reg_tadr: channel.tadr = written; break;
            case reg_asr0: channel.asr0 = written; break;
            case reg_asr1: channel.asr1 = written; break;
            // Whole quadwords within the scratchpad, and nothing else (the same set).
            case reg_sadr: channel.sadr = written & scratchpad_mask & ~15u; break;
            default: break;
            }
            return;
        }
    }

    switch (address) {
    case d_ctrl:
        usage::note("dma.control", written & 0x7FF, [&] {
            constexpr std::array<const char*, 4> mfifo = {"", " MFD-1", " MFIFO-VIF1",
                                                          " MFIFO-GIF"};
            constexpr std::array<const char*, 4> sources = {"", " stall-from-SIF0",
                                                            " stall-from-SPR", " stall-from-IPU"};
            constexpr std::array<const char*, 4> drains = {"", " stall-to-VIF1", " stall-to-GIF",
                                                           " stall-to-SIF1"};
            return std::format("D_CTRL{}{}{}{}{}", bit(written, 0) ? " enabled" : " disabled",
                               bit(written, 1)
                                   ? std::format(" cycle-stealing-{}", bits(written, 10, 8))
                                   : std::string{},
                               mfifo[bits(written, 3, 2)], sources[bits(written, 5, 4)],
                               drains[bits(written, 7, 6)]);
        });
        ctrl_ = written;
        for (u32 i = 0; i < channel_count; ++i) {
            if ((channels_[i].chcr & chcr_start) != 0 && !channels_[i].event && has_peer(i)) {
                schedule_run(i, ticks_per_bus_cycle);
            }
        }
        break;
    case d_stat:
        stat_ = (stat_ & ~(written & stat_status_bits)) ^ (written & stat_mask_bits);
        publish_signals();
        break;
    case d_pcr:
        usage::note("dma.control", u64{1} << 32 | (written != 0),
                    [&] { return std::string{written != 0 ? "D_PCR-set" : "D_PCR-clear"}; });
        pcr_ = written;
        publish_signals();
        break;
    case d_sqwc:
        usage::note("dma.control", u64{2} << 32 | (written != 0),
                    [&] { return std::string{written != 0 ? "D_SQWC-set" : "D_SQWC-clear"}; });
        sqwc_ = written;
        break;
    case d_rbsr: rbsr_ = written; break;
    case d_rbor: rbor_ = written; break;
    default:
        if (warned_(address)) {
            logging::warn("dmac", "unknown register write at {:#010x}", address);
        }
        break;
    }
}
