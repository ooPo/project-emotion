#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/state_archive.h"
#include "common/types.h"
#include "iop/memory_card.h"
#include "iop/pad.h"
#include "sim/scheduler.h"

#include <array>
#include <deque>
#include <functional>

// The serial port behind controllers and memory cards. A controller sits on port 0 and a memory
// card on port 2, with a second controller on port 1 and a second card on port 3 when one is put
// there. Anything else finishes by reporting its peripheral as disconnected.
class Sio2 : public IoDevice {
public:
    void serialize(StateArchive& archive) {
        archive(commands_, port_control_, input_, replies_, reply_lengths_, input_block_,
                replies_ready_, pad_, memory_card_, ctrl_, recv1_, recv3_, interrupt_status_);
    }

    static constexpr u32 base_address = 0x1F808000;
    static constexpr u32 mapped_size = 0x1000;

    explicit Sio2(Scheduler& scheduler);

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

    // The IOP's DMA channels for SIO2 move bytes through these.
    void write_data(u8 value) { input_.push_back(value); }
    u8 read_data();

    // DMA gives each command a whole block in both directions, whatever its real lengths.
    void set_input_block(u32 bytes) { input_block_ = bytes; }
    void pad_next_reply(u32 block_bytes);
    bool replies_ready() const { return replies_ready_; }

    Pad& pad() { return pad_; }
    // How many times the pad has been asked what's pressed, for something watching from
    // outside. Not the machine's state: a saved state has the pad as it was, and no more.
    u32 pad_polls() const { return pad_polls_; }
    // The controller in port 2, there once it's plugged in. Like the second card, it isn't in a
    // saved state: a state saved with it there comes back without it.
    Pad& second_pad() { return second_pad_; }
    void plug_second_pad() { second_pad_plugged_ = true; }
    MemoryCard& memory_card() { return memory_card_; }
    // The card in slot 2. It isn't in a saved state, whose form is kept as it is: a state saved
    // with a card here comes back without it.
    MemoryCard& second_memory_card() { return second_memory_card_; }

    std::function<void()> on_interrupt;
    std::function<void()> on_replies_ready;

private:
    void start_transfer();
    void run_commands();
    void finish_transfer();
    void reset();

    Scheduler& scheduler_;
    EventType finish_transfer_event_;
    std::array<u32, 16> commands_{};
    std::array<u32, 8> port_control_{};
    std::deque<u8> input_;
    std::deque<u8> replies_;
    std::deque<u32> reply_lengths_;
    u32 input_block_ = 0;
    bool replies_ready_ = false;
    Pad pad_;
    u32 pad_polls_ = 0;
    Pad second_pad_;
    bool second_pad_plugged_ = false;
    MemoryCard memory_card_;
    MemoryCard second_memory_card_;
    u32 ctrl_ = 0;
    u32 recv1_ = 0;
    // The last transfer's length, received, in its high half, as a PS2 shows it
    // (scripts/iop-probe's pad-lengths suite, one command a transfer: which of several commands' it
    // holds is taken to be the last's, unmeasured).
    u32 recv3_ = 0;
    u32 interrupt_status_ = 0;
    logging::FirstSeen warned_;
};
