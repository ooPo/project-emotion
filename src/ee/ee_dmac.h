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
#include <span>

// The DMA controller. Channels run as events rather than a process, so an idle DMAC costs nothing.
// A channel with no peer yet warns once, and stays busy.
class EeDmac : public IoDevice {
public:
    void serialize(StateArchive& archive) {
        archive(channels_, ctrl_, stat_, pcr_, sqwc_, rbsr_, rbor_);
    }

    static constexpr u32 base_address = 0x10008000;
    static constexpr u32 mapped_size = 0x7000;

    static constexpr u32 channel_count = 10;
    static constexpr u32 channel_vif0 = 0;
    static constexpr u32 channel_vif1 = 1;
    static constexpr u32 channel_gif = 2;
    static constexpr u32 channel_ipu_from = 3;
    static constexpr u32 channel_ipu_to = 4;
    static constexpr u32 channel_sif0 = 5;
    static constexpr u32 channel_sif1 = 6;
    static constexpr u32 channel_from_scratchpad = 8;
    static constexpr u32 channel_to_scratchpad = 9;

    EeDmac(Scheduler& scheduler, Bus& bus, std::span<u8> scratchpad);

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

    // Starts listening to the inputs, once they are connected.
    void attach();

    Output<u128> vif0_output;
    Output<u128> vif1_output;
    Output<u128> gif_output;
    Output<u128> ipu_output;
    Output<u128> sif1_output;
    Input<u128> sif0_input;
    Input<u128> ipu_input;

    // The GS's HWREG, which a VIF1 download reads pictures out through.
    std::function<u64()> gs_read;

    std::function<void(bool)> on_int1;
    std::function<void(bool)> on_condition;

    // Publishes the reset state of the interrupt line and BC0 condition.
    void publish_signals();

    // For the realtime machine's overlap (docs/overlap.md): what flies a list sent on channel 1,
    // the graphics side working on it while the EE goes on. The DMAC tells it of each list's
    // start, holds a flying list's end to the time it gives, runs it when it's due, and lands
    // the flight if a channel to the graphics side fills.
    class ListFlight {
    public:
        virtual ~ListFlight() = default;
        virtual void begin(Tick now) = 0; // A list starts on channel 1
        virtual bool flying() const = 0;
        virtual Tick end() const = 0; // Flying: when the list's end is told
        virtual Tick due() const = 0; // When it next wants run(), or never
        virtual void run(Tick now) = 0;
        virtual void land() = 0;
    };
    void set_list_flight(ListFlight* flight) { flight_ = flight; }

    // How finely it runs (docs/granularity.md): the most quadwords a channel moves an event.
    void set_granularity(u32 burst_quadwords) { burst_quadwords_ = burst_quadwords; }

private:
    u32 burst_quadwords_ = 16;
    ListFlight* flight_ = nullptr;
    bool flies(u32 index) const {
        return flight_ != nullptr && (index == channel_vif1 || index == channel_gif) &&
               flight_->flying();
    }
    void wake_for_flight();
    struct Channel {
        u32 chcr = 0;
        u32 madr = 0;
        u32 qwc = 0;
        u32 tadr = 0;
        u32 asr0 = 0;
        u32 asr1 = 0;
        u32 sadr = 0;
        bool tag_end = false;
        // A CNT's data is going. TADR stays at the CNT's own tag until that data ends, and
        // only then moves to the tag after it, as a PS2's does (scripts/ipu-probe's
        // chain-interludes: a CNT in flight started again as a REF sends the CNT's data
        // again). It sits where the struct had padding, so states saved before load.
        bool cnt_in_flight = false;
        std::optional<EventId> event;
    };
    static_assert(sizeof(Channel) == 7 * sizeof(u32) + 4 + sizeof(std::optional<EventId>));

    void start(u32 index);
    void run(u32 index);
    void finish_scratchpad_transfers();
    u32 ring_room() const;
    void wake_mfifo_source();
    void run_sif0();
    void run_ipu_from();
    void run_vif1_download();
    void run_from_scratchpad();
    void skip_interleaved(Channel& channel) const;
    void listen(Input<u128>& input, u32 index);
    void listen_for_room(Output<u128>& output, u32 index);
    void schedule_run(u32 index, Tick delay);
    void finish(u32 index);
    bool read_tag(u32 index);
    u128 read_memory(u32 address) const;
    void write_memory(u32 address, u128 value);
    Output<u128>* output_of(u32 index);
    bool has_peer(u32 index);

    // The MFIFO: a ring buffer in memory that the scratchpad channel fills and VIF1 or the GIF
    // drains, each wrapping their addresses within it.
    std::optional<u32> mfifo_drain() const;
    bool in_ring(u32 address) const;
    u32 ring(u32 address) const;
    u32 ring_quadwords_after(u32 address) const;
    void wake_mfifo_drain();

    Scheduler& scheduler_;
    EventType run_event_;
    Bus& bus_;
    std::span<u8> scratchpad_;
    std::array<Channel, channel_count> channels_;

    u32 ctrl_ = 0;
    u32 stat_ = 0;
    u32 pcr_ = 0;
    u32 sqwc_ = 0;
    u32 rbsr_ = 0;
    u32 rbor_ = 0;
    logging::FirstSeen warned_;
};
