#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/state_archive.h"
#include "common/types.h"
#include "sim/port.h"
#include "sim/scheduler.h"
#include "vu/vector_unit.h"
#include "vu/vu_core.h"

#include <array>
#include <atomic>
#include <functional>
#include <optional>
#include <vector>

// Reads a stream of VIFcodes for one vector unit: uploading programs, unpacking data into its
// memory, starting it, and on VIF1, passing data straight to the GIF.
class Vif : public IoDevice {
public:
    void serialize(StateArchive& archive) {
        archive(event_, words_, next_word_, receiving_, words_left_, word_index_, program_address_,
                interrupt_after_, interrupt_stall_, interrupt_flag_, force_break_, code_error_,
                direct_quadword_, code_, mark_, mark_flag_, error_mask_, cycle_length_,
                write_length_, mode_, mask_, itop_, itops_, top_, tops_, base_, offset_,
                double_buffer_, row_, column_, unpack_components_, unpack_element_bits_,
                unpack_masked_, unpack_unsigned_, unpack_address_, unpack_writes_left_,
                unpack_cycle_, unpack_bytes_, fill_pending_, feed_);
    }

    static constexpr u32 fifo_capacity(u32 index) { return index == 0 ? 8 : 16; }
    static constexpr u32 register_address(u32 index) {
        return index == 0 ? 0x10003800 : 0x10003C00;
    }
    static constexpr u32 fifo_address(u32 index) { return index == 0 ? 0x10004000 : 0x10005000; }

    Vif(Scheduler& scheduler, VectorUnit& unit, VuCore& core, u32 index);

    // Call once the ports are connected.
    void attach();

    // Tries to carry on, after whatever it was waiting for may have changed.
    void wake();

    // Whether it has words still to work through: in a command's data, partway through a
    // quadword, or with more in its FIFO. VPU_STAT's bit 7 shows this for VIF0 (vpu-stat-probe).
    bool working() const {
        return receiving_ != Receiving::Command || next_word_ < 4 ||
               (input.connected() && input.size() != 0);
    }

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

    Input<u128> input;        // From DMA
    Output<u128> fifo_output; // Register writes to the FIFO, which feed `input`
    Output<u128> gif_output;  // PATH2, on VIF1 only

    std::function<void()> on_interrupt;
    std::function<void(bool)> on_path3_mask;

    // How finely it runs (docs/granularity.md): words an event, and whether its core is caught
    // up for each word that may write its memory, or once an event, which isn't exact.
    void set_granularity(u32 burst_words, bool catch_up_each_word) {
        burst_words_ = burst_words;
        catch_up_each_word_ = catch_up_each_word;
    }

    // For the realtime machine (granularity.md, C7, 3): an UNPACK's quadwords already in the FIFO
    // unpacked one after another in one go, and the DMA's feed into the FIFO not timed, a
    // quadword ready once it's arrived.
    void unpack_in_bulk(bool bulk) { bulk_ = bulk; }

    // For the realtime machine (granularity.md, C7, stage 4): the pump goes on across programs
    // for this many cycles, each program run to its end at its MSCAL. None: an event for each.
    void set_span(u32 cycles) { span_cycles_ = cycles; }
    // In a span, PATH2's quadwords go straight to the GIF while this takes them, and it's told
    // once they've all been given.
    std::function<bool(const u128&)> direct_to_gif;
    std::function<void()> direct_sent;
    // And a run of whole quadwords at once, where the GIF says it can take PATH2 so.
    // When its FIFO last ran dry after being fed, by its own clock: a list's end, for the
    // realtime machine's overlap (docs/overlap.md), read with VIF1 standing still.
    Tick drained_at() const { return drained_at_.load(std::memory_order_relaxed); }

    std::function<bool()> direct_can_run_to_gif;
    std::function<void(std::span<const u128>)> direct_run_to_gif;

private:
    u32 span_cycles_ = 0;
    bool direct_unsent_ = false; // Within a pump only
    bool fed_ = false;           // Not in a state: a list cut by a load is one not measured
    std::atomic<Tick> drained_at_{0};
    std::vector<u32> whole_; // An UNPACK's code and data in one run, for unpack_whole()
    u32 burst_words_ = 32;
    bool catch_up_each_word_ = true;
    bool bulk_ = false;
    enum class Receiving { Command, Mask, Row, Column, Program, Unpack, Direct };

    void schedule(Tick delay);
    void pump();
    bool process(u32 word);
    bool execute(u32 word);
    void receive(u32 word);
    bool receive_direct(u32 word);
    void finish_command();
    void reset();

    void begin_unpack(u32 command, u32 number, u32 immediate);
    void note_unpack(u32 command, u32 immediate) const;
    void unpack_word(u32 word);
    void unpack_bytes(const u8* data, std::size_t count, u32 position);
    std::size_t unpack_plain(const u8* data, std::size_t vectors, std::size_t kept, u32 position);
    void unpack_vector(const u8* source, const u8* fourth);
    const u8* fourth_element(std::size_t offset, std::size_t kept, u32 position) const;
    void write_vector(const std::array<u32, 4>& source, bool has_data);
    void fill_ahead();
    void fill_starved();
    void time_write();
    // Until when it's taken up with what it last wrote. Not in a state, which loses a write's
    // two cycles at most.
    Tick busy_until_ = 0;
    bool fill_vector(const u8* bytes, std::size_t at, std::size_t available, std::ptrdiff_t start);
    bool in_fill_cycle() const;
    // WL as an UNPACK uses it: 0 is as good as endless, the first CL vectors read and every one
    // after filled, and no UNPACK writes more than 256 (the edges suite).
    u32 write_length() const { return write_length_ != 0 ? write_length_ : 256; }
    bool stalled() const { return interrupt_stall_ || force_break_ || code_error_; }

    void start_core(std::optional<u32> address);
    u32 unpack_whole(u32 room);
    void advance_feed(Tick at);
    s32 feed_room_left() const;
    Tick feed_ready(Tick at);
    void feed_take(Tick at);

    Scheduler& scheduler_;
    EventType pump_event_;
    VectorUnit& unit_;
    VuCore& core_;
    u32 index_;
    std::optional<EventId> event_;

    std::array<u32, 4> words_{};
    u32 next_word_ = 4;

    Receiving receiving_ = Receiving::Command;
    u32 words_left_ = 0;
    u32 word_index_ = 0;
    u32 program_address_ = 0;
    bool interrupt_after_ = false;
    bool interrupt_stall_ = false;
    bool interrupt_flag_ = false;
    bool force_break_ = false;
    bool code_error_ = false; // ER1: a code this VIF hasn't got, which stalls it
    u128 direct_quadword_{};

    // Registers
    u32 code_ = 0;
    u32 mark_ = 0;
    bool mark_flag_ = false;
    u32 error_mask_ = 0;
    u32 cycle_length_ = 1;
    u32 write_length_ = 1;
    u32 mode_ = 0;
    u32 mask_ = 0;
    u32 itop_ = 0;
    u32 itops_ = 0;
    u32 top_ = 0;
    u32 tops_ = 0;
    u32 base_ = 0;
    u32 offset_ = 0;
    bool double_buffer_ = false;
    std::array<u32, 4> row_{};
    std::array<u32, 4> column_{};

    // The UNPACK in progress.
    u32 unpack_components_ = 0;
    u32 unpack_element_bits_ = 0;
    bool unpack_masked_ = false;
    bool unpack_unsigned_ = false;
    u32 unpack_address_ = 0;
    u32 unpack_writes_left_ = 0;
    u32 unpack_cycle_ = 0;
    std::vector<u8> unpack_bytes_;
    // Vectors still to fill once an UNPACK's data has ended on a quadword: they look ahead into the
    // next quadword, which then goes on to be read as codes.
    bool fill_pending_ = false;

    // How the DMA's quadwords reach the FIFO, as measured with scripts/vif-unpack-probe's
    // vif-timing suites: the VIF takes them as this says they arrive, though the channel from the
    // DMAC, which holds a lookahead's worth between domains, may have them sooner.
    struct Feed {
        u32 level = 0;      // Arrived and not yet taken
        u16 burst_left = 0; // Still to arrive of the burst asked for
        u16 held = 0;       // Cycles the burst after it is put off by, for want of room
        Tick next = 0;      // When the next of them arrives, or the next burst may begin
    };
    Feed feed_;
    Tick word_time_ = 0;     // When the word in hand is taken, within the pump's burst
    bool end_burst_ = false; // Set by an MSCAL, so the program it starts runs first

    logging::FirstSeen warned_;
};

// The page shared by the GIF's registers and both VIFs'.
class VifGifRegisters : public IoDevice {
public:
    VifGifRegisters(IoDevice& gif, IoDevice& vif0, IoDevice& vif1)
        : gif_{gif}, vif0_{vif0}, vif1_{vif1} {}

    u128 read(u32 address, unsigned bytes) override { return device(address).read(address, bytes); }
    void write(u32 address, unsigned bytes, u128 value) override {
        device(address).write(address, bytes, value);
    }

private:
    IoDevice& device(u32 address) {
        if (address >= Vif::register_address(1)) {
            return vif1_;
        }
        return address >= Vif::register_address(0) ? vif0_ : gif_;
    }

    IoDevice& gif_;
    IoDevice& vif0_;
    IoDevice& vif1_;
};
