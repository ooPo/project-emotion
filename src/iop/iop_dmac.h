#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/state_archive.h"
#include "common/types.h"
#include "sim/port.h"
#include "sim/scheduler.h"

#include <array>
#include <functional>
#include <optional>

// The IOP's DMA controller: the PS1's seven channels and six more. Like the EE's, it runs on
// events. A channel with no peer yet warns once, then finishes without moving data, so that a
// driver waiting on it carries on.
class IopDmac {
public:
    void serialize(StateArchive& archive) {
        archive(channels_, dpcr_, dpcr2_, dicr_, dicr2_, enable_, interrupt_enable_,
                interrupt_asserted_);
    }

    static constexpr u32 channel_count = 13;
    static constexpr u32 channel_cdvd = 3;
    static constexpr u32 channel_spu2_core0 = 4;
    static constexpr u32 channel_spu2_core1 = 7;
    static constexpr u32 channel_sif0 = 9;
    static constexpr u32 channel_sif1 = 10;
    static constexpr u32 channel_sio2_in = 11;
    static constexpr u32 channel_sio2_out = 12;

    IopDmac(Scheduler& scheduler, Bus& bus);

    static bool contains(u32 address);
    u32 read(u32 address);
    // A channel's registers can be written a halfword at a time, so `mask` says which bits count.
    void write(u32 address, u32 value, u32 mask = 0xFFFFFFFF);

    // Starts listening to the inputs, once they are connected.
    void attach();

    // Logs each tag and quadword of SIF's two channels, for seeing what the processors say to
    // each other (--watch-sif).
    bool watch_sif = false;

    Output<u128> sif0_output;
    Input<u128> sif1_input;

    std::function<void()> on_interrupt;

    // SIO2's data port, a byte at a time.
    std::function<void(u8)> sio2_write;
    std::function<u8()> sio2_read;
    std::function<void(u32)> sio2_input_block;
    std::function<void(u32)> sio2_output_block;
    std::function<bool()> sio2_replies_ready;

    // The disc drive's data port, also a byte at a time.
    std::function<u8()> cdvd_read;
    std::function<bool()> cdvd_data_ready;

    // The sound processor's data ports, a halfword at a time for either core.
    std::function<bool(u32)> spu2_auto_dma;
    std::function<bool(u32)> spu2_ready;
    std::function<void(u32, u16)> spu2_write;
    std::function<u16(u32)> spu2_read;
    std::function<void(u32)> spu2_finished;

    // Wakes a channel waiting for its peripheral.
    void wake(u32 index);

private:
    struct Channel {
        u32 madr = 0;
        u32 bcr = 0;
        u32 chcr = 0;
        u32 tadr = 0;
        u32 words_left = 0;
        bool tag_end = false;
        bool tag_interrupt = false;
        std::optional<EventId> event;
    };

    bool enabled(u32 index) const;
    bool has_peer(u32 index) const;
    void start(u32 index);
    void wake_channels();
    void run(u32 index);
    void run_sif0();
    void run_sif1();
    u32 block_bytes(u32 index) const;
    void run_cdvd();
    void run_spu2(u32 index);
    void run_sio2_in();
    void run_sio2_out();
    u32 transfer_words(u32 index) const;
    Tick transfer_time(u32 index) const;
    void begin_tag(u32 index, u32 header, u32 words);
    void schedule_run(u32 index, Tick delay);
    void finish(u32 index);
    void raise_flag(u32 index);
    void update_interrupt();

    Scheduler& scheduler_;
    EventType run_event_;
    Bus& bus_;
    std::array<Channel, channel_count> channels_;

    u32 dpcr_ = 0x07777777;
    u32 dpcr2_ = 0x07777777;
    u32 dicr_ = 0;
    u32 dicr2_ = 0;
    u32 enable_ = 0;
    u32 interrupt_enable_ = 1;
    bool interrupt_asserted_ = false;
    logging::FirstSeen warned_;
};
