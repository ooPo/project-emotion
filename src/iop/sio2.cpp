#include "iop/sio2.h"

#include "common/bits.h"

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

// From ps2tek, which gives these as the values seen with nothing connected.
constexpr u32 recv1_disconnected = 0x1D100;
constexpr u32 recv2_always = 0xF;

constexpr u8 reply_nothing_connected = 0xFF;
constexpr Tick transfer_time = 1024 * ticks_per_iop_cycle;

} // namespace

void Sio2::reset() {
    replies_.clear();
    recv1_ = 0;
}

void Sio2::start_transfer() {
    // Each command's real length includes its peripheral byte, and every byte earns a reply.
    for (const u32 command : commands_) {
        replies_.insert(replies_.end(), bits(command, 24, 18), reply_nothing_connected);
    }
    scheduler_.schedule(scheduler_.now() + transfer_time, [this] { finish_transfer(); });
}

void Sio2::finish_transfer() {
    recv1_ = recv1_disconnected;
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
        if (!replies_.empty()) {
            value.words[0] = replies_.front();
            replies_.pop_front();
        }
    } else if (address == reg_ctrl) {
        value.words[0] = ctrl_;
    } else if (address == reg_recv1) {
        value.words[0] = recv1_;
    } else if (address == reg_recv2) {
        value.words[0] = recv2_always;
    } else if (address == reg_interrupt_status) {
        value.words[0] = interrupt_status_;
    } else if (address != reg_recv3 && warned_(address)) {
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
        if ((written & ctrl_reset) != 0) {
            reset();
        }
        if ((written & ctrl_start) != 0) {
            start_transfer();
        }
    } else if (address == reg_interrupt_status) {
        interrupt_status_ &= ~written;
    } else if (address != reg_fifo_in && warned_(address)) {
        logging::warn("sio2", "unknown {}-byte register write at {:#010x}", bytes, address);
    }
}
