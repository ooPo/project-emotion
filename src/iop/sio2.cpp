#include "iop/sio2.h"

#include "common/bits.h"
#include "common/usage.h"

#include <algorithm>
#include <format>
#include <string>
#include <vector>

namespace {

constexpr u32 reg_send3 = 0x1F808200;
constexpr u32 reg_send3_end = 0x1F808240;
constexpr u32 reg_send1 = 0x1F808240;
constexpr u32 reg_send1_end = 0x1F808260;
constexpr u32 reg_fifo_in = 0x1F808260;
constexpr u32 reg_fifo_out = 0x1F808264;
constexpr u32 reg_ctrl = 0x1F808268;
constexpr u32 reg_recv1 = 0x1F80826C;
constexpr u32 reg_recv2 = 0x1F808270;
constexpr u32 reg_recv3 = 0x1F808274;
constexpr u32 reg_interrupt_status = 0x1F808280;

constexpr u32 ctrl_start = 1u << 0;
constexpr u32 ctrl_reset = 0b1100;

// From ps2tek, which gives these as the values seen for each case.
constexpr u32 recv1_connected = 0x1100;
constexpr u32 recv1_any_missing = 0xD100;
constexpr unsigned recv1_missing_shift = 16;
constexpr u32 recv2_always = 0xF;

constexpr u8 reply_nothing_connected = 0xFF;
constexpr u8 peripheral_pad = 0x01;
constexpr u8 peripheral_memory_card = 0x81;
constexpr u32 port_second_pad = 1;
constexpr u32 port_memory_card = 2;
constexpr u32 port_second_memory_card = 3;
constexpr Tick transfer_time = 1024 * ticks_per_iop_cycle;

} // namespace

Sio2::Sio2(Scheduler& scheduler)
    : scheduler_{scheduler}, finish_transfer_event_{scheduler.register_event(
                                 "sio2.finish_transfer", [this](u32) { finish_transfer(); })} {}

void Sio2::reset() {
    input_.clear();
    replies_.clear();
    reply_lengths_.clear();
    input_block_ = 0;
    replies_ready_ = false;
}

void Sio2::pad_next_reply(u32 block_bytes) {
    if (reply_lengths_.empty()) {
        return;
    }

    const u32 length = reply_lengths_.front();
    reply_lengths_.pop_front();

    if (block_bytes > length && length <= replies_.size()) {
        replies_.insert(replies_.begin() + length, block_bytes - length, u8{0});
    }
}

u8 Sio2::read_data() {
    if (replies_.empty()) {
        return 0;
    }

    const u8 value = replies_.front();
    replies_.pop_front();
    return value;
}

// SIO2MAN reads the status registers right after setting the start bit, so the results have to be
// there at once. Only the interrupt takes time.
void Sio2::start_transfer() {
    run_commands();
    scheduler_.schedule(scheduler_.now() + transfer_time, finish_transfer_event_);
}

// Runs each queued command against what's plugged into its port.
void Sio2::run_commands() {
    u32 missing = 0;
    u32 index = 0;

    // The queue ends at the first empty slot. Past that are commands from longer transfers.
    for (const u32 command : commands_) {
        if (command == 0) {
            break;
        }

        // A command clocks both ways at once, for the longer of its send and receive lengths. A
        // memory card read sends a few bytes and receives a whole packet.
        const u32 send_length = bits(command, 16, 8);
        const u32 receive_length = bits(command, 26, 18);
        const u32 length = std::max(send_length, receive_length);
        std::vector<u8> sent(length);
        std::vector<u8> reply(length, reply_nothing_connected);

        for (u32 i = 0; i < send_length && !input_.empty(); ++i) {
            sent[i] = input_.front();
            input_.pop_front();
        }
        for (u32 i = send_length; i < input_block_ && !input_.empty(); ++i) {
            input_.pop_front();
        }

        if (length > 1) {
            const u32 port = bits(command, 1, 0);
            usage::note("sio2.command", u64{port} << 32 | u64{sent[0]} << 8 | sent[1], [&] {
                const char* device = sent[0] == 0x01   ? "pad"
                                     : sent[0] == 0x81 ? "memory-card"
                                     : sent[0] == 0x21 ? "multitap"
                                     : sent[0] == 0x61 ? "remote"
                                                       : nullptr;
                return std::format("port-{} {}-{:#04x}", port,
                                   device != nullptr ? device : std::format("{:#04x}", sent[0]),
                                   sent[1]);
            });
        }
        if (length > 1 && warned_(bits(command, 1, 0) << 16 | u32{sent[0]} << 8 | sent[1])) {
            logging::info("sio2", "port {} peripheral {:#04x} command {:#04x}, {} bytes",
                          bits(command, 1, 0), sent[0], sent[1], length);
        }

        if (length > 0 && sent[0] == peripheral_pad && bits(command, 1, 0) == 0) {
            constexpr u8 read_what_is_pressed = 0x42;
            pad_polls_ += length > 1 && sent[1] == read_what_is_pressed ? 1 : 0;
            // A device that stops answering before the transfer ends counts as missing.
            if (pad_.exchange(sent, reply) < length) {
                missing |= 1u << index;
            }
        } else if (length > 0 && sent[0] == peripheral_pad &&
                   bits(command, 1, 0) == port_second_pad && second_pad_plugged_) {
            if (second_pad_.exchange(sent, reply) < length) {
                missing |= 1u << index;
            }
        } else if (length > 0 && sent[0] == peripheral_memory_card &&
                   bits(command, 1, 0) == port_memory_card && memory_card_.inserted()) {
            memory_card_.exchange(sent, reply);
        } else if (length > 0 && sent[0] == peripheral_memory_card &&
                   bits(command, 1, 0) == port_second_memory_card &&
                   second_memory_card_.inserted()) {
            second_memory_card_.exchange(sent, reply);
        } else if (length > 0) {
            missing |= 1u << index;
        }
        replies_.insert(replies_.end(), reply.begin(), reply.begin() + receive_length);
        reply_lengths_.push_back(receive_length);
        recv3_ = receive_length << 16;
        ++index;
    }

    // One bit for each command says whether its peripheral answered.
    recv1_ = missing != 0 ? recv1_any_missing | (missing << recv1_missing_shift) : recv1_connected;

    replies_ready_ = true;
    if (on_replies_ready) {
        on_replies_ready();
    }
}

void Sio2::finish_transfer() {
    interrupt_status_ = 1;
    if (on_interrupt) {
        on_interrupt();
    }
}

u128 Sio2::read(u32 address, unsigned bytes) {
    u128 value{};

    if (address >= reg_send3 && address < reg_send3_end) {
        value.words[0] = commands_[(address - reg_send3) / 4];
    } else if (address >= reg_send1 && address < reg_send1_end) {
        value.words[0] = port_control_[(address - reg_send1) / 4];
    } else if (address == reg_fifo_out) {
        value.words[0] = read_data();
    } else if (address == reg_ctrl) {
        value.words[0] = ctrl_;
    } else if (address == reg_recv1) {
        value.words[0] = recv1_;
    } else if (address == reg_recv2) {
        value.words[0] = recv2_always;
    } else if (address == reg_recv3) {
        value.words[0] = recv3_;
    } else if (address == reg_interrupt_status) {
        value.words[0] = interrupt_status_;
    } else if (warned_(address)) {
        logging::warn("sio2", "unknown {}-byte register read at {:#010x}", bytes, address);
    }
    return value;
}

void Sio2::write(u32 address, unsigned bytes, u128 value) {
    const u32 written = value.words[0];

    if (address >= reg_send3 && address < reg_send3_end) {
        commands_[(address - reg_send3) / 4] = written;
    } else if (address >= reg_send1 && address < reg_send1_end) {
        port_control_[(address - reg_send1) / 4] = written;
    } else if (address == reg_ctrl) {
        ctrl_ = written & ~ctrl_start;
        // SIO2MAN leaves the reset bits set in CTRL, so a start also has them. That isn't a reset,
        // or it would discard the commands that were just queued.
        if ((written & ctrl_start) != 0) {
            start_transfer();
        } else if ((written & ctrl_reset) != 0) {
            reset();
        }
    } else if (address == reg_interrupt_status) {
        interrupt_status_ &= ~written;
    } else if (address == reg_fifo_in) {
        write_data(static_cast<u8>(written));
    } else if (warned_(address)) {
        logging::warn("sio2", "unknown {}-byte register write at {:#010x}", bytes, address);
    }
}
