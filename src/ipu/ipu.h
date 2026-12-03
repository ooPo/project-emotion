#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/state_archive.h"
#include "common/types.h"
#include "ipu/ipu_bitstream.h"
#include "ipu/ipu_macroblock.h"
#include "sim/port.h"
#include "sim/scheduler.h"

#include <array>
#include <cstddef>
#include <deque>
#include <functional>
#include <span>

// The image processing unit: a command-driven MPEG-2 decoder. Compressed data arrives on DMA
// channel 4 and pictures leave on channel 3. A command stays busy until its data has arrived and
// its results have left, so everything here can stop and resume.
class Ipu : public IoDevice {
public:
    void serialize(StateArchive& archive) {
        archive(stream_, pending_output_, busy_, retry_scheduled_, skipped_forward_, command_,
                progress_, result_, control_, start_code_, error_code_, command_sent_, slice_ended_,
                slice_quantiser_, coded_blocks_, intra_matrix_, non_intra_matrix_, vq_table_,
                threshold0_, threshold1_, dc_predictors_);
    }

    static constexpr u32 register_address = 0x10002000;
    static constexpr u32 fifo_address = 0x10007000;
    static constexpr u32 fifo_capacity = 8;

    explicit Ipu(Scheduler& scheduler);

    // Call once the ports are connected.
    void attach();

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

    Input<u128> input;        // From DMA
    Output<u128> fifo_output; // Register writes to the FIFO, which feed `input`
    Output<u128> output;      // To DMA

    std::function<void()> on_interrupt;

private:
    enum class Command : u32 {
        Bclr = 0,
        Idec = 1,
        Bdec = 2,
        Vdec = 3,
        Fdec = 4,
        Setiq = 5,
        Setvq = 6,
        Csc = 7,
        Pack = 8,
        Setth = 9,
    };

    static constexpr u32 macroblock_bytes = 384;

    void reset();
    void start(u32 command);
    void pump();
    void retry_later();
    bool run_command();
    void finish();

    bool need_bits(u32 count);
    bool flush_output();
    bool run_load_table(u8* table, u32 size);
    bool run_csc();
    bool run_pack();
    bool run_bdec();
    bool find_start_code();
    bool run_idec();
    bool run_vdec();
    void skip_forward();
    void reset_dc();
    void empty_stream();
    IpuBlockSettings block_settings() const;
    std::array<u32, 256> convert_to_rgb32(std::span<const u8, 384> macroblock, bool sign_offset);
    void emit_pixels(const std::array<u32, 256>& pixels, bool as_rgb16, bool dither);
    void emit_indexed(const std::array<u32, 256>& pixels, bool dither);
    void emit(std::span<const std::byte> bytes);

    u64 read_control() const;
    u64 read_bit_pointer() const;
    u64 read_top();

    Scheduler& scheduler_;
    EventType retry_event_;
    IpuBitstream stream_;
    std::deque<u128> pending_output_;
    logging::FirstSeen warned_;

    bool busy_ = false;
    bool retry_scheduled_ = false;
    bool skipped_forward_ = false;
    u32 command_ = 0;
    u32 progress_ = 0;
    u32 result_ = 0;
    u32 control_ = 0;
    bool start_code_ = false;
    bool error_code_ = false;
    bool command_sent_ = false;
    bool slice_ended_ = false;
    u32 slice_quantiser_ = 0;
    u32 coded_blocks_ = 0;

    std::array<u8, 64> intra_matrix_{};
    std::array<u8, 64> non_intra_matrix_{};
    std::array<u8, 32> vq_table_{};
    u32 threshold0_ = 0;
    u32 threshold1_ = 0;
    IpuDcPredictors dc_predictors_{};
};
