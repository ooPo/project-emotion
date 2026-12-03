#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/state_archive.h"
#include "common/types.h"
#include "sim/port.h"
#include "sim/scheduler.h"

#include <array>
#include <atomic>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <vector>

// Moves GIF packets from up to three paths to the GS. Paths are numbered from zero, in priority
// order, so PATH1 is index 0 and PATH3 is index 2. A path keeps the GIF until its packet ends.
class Gif : public IoDevice {
public:
    // When the last write that the GS may interrupt for was sent (Gs::InterruptCauses), kept
    // here for the clock: set wherever one is sent, and to "not known" by a loaded state.
    std::atomic<Tick>* interrupting_write = nullptr;

    void serialize(StateArchive& archive) {
        send_writes(); // Nothing is held between calls; this is for certain
        if (archive.loading() && interrupting_write != nullptr) {
            interrupting_write->store(std::numeric_limits<Tick>::max(), std::memory_order_release);
            last_write_known_ = false;
        }
        archive(pump_scheduled_, active_path_, path3_masked_, vif_path3_masked_, paused_, tag_,
                path3_count_, register_count_, register_index_, items_left_, end_of_packet_,
                format_, descriptors_, q_, path3_tag_, intermittent_);
    }

    static constexpr u32 register_address = 0x10003000;
    static constexpr u32 fifo_address = 0x10006000;
    static constexpr u32 fifo_capacity = 16; // Quadwords, on PATH3 only

    static constexpr u32 path_count = 3;
    static constexpr u32 path1 = 0;
    static constexpr u32 path2 = 1;
    static constexpr u32 path3 = 2;

    explicit Gif(Scheduler& scheduler);

    // Call once the paths are connected.
    void attach();

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

    std::array<Input<u128>, path_count> paths;
    Output<u128> fifo_output; // Register writes to the FIFO, which feed PATH3

    std::function<void(u8 address, u64 value)> on_gs_write;
    // The same writes, as many as one call made at one time, each its address and value's halves
    // as {address, low, high, 0}, where the GS is another domain's and that's cheaper. Set, the
    // GIF holds what it writes until the call that wrote it ends.
    using GsWrite = std::array<u32, 4>;
    std::function<void(std::span<const GsWrite>)> on_gs_writes;
    // An IMAGE packet's quadwords, each of which is its two halves written to HWREG in turn,
    // for a GS in another domain to take as a run. Empty, they go as writes.
    std::function<void(std::span<const u128>)> on_gs_image;
    // Sends what's held. The GIF's own calls do; a sender giving it quadwords directly does when
    // it's given all it will at that time.
    void send_writes();
    std::function<u64()> on_gs_read;

    // VIF1's MSKPATH3, which masks PATH3 alongside the GIF's own control.
    void set_vif_path3_mask(bool masked);

    // Takes a quadword straight from `path`'s sender, as pump() would take it from the path's
    // channel, if it could now: not paused, on that path or on none, and nothing waiting in the
    // path's channel. Returns false otherwise, and the sender's channel takes it instead. For the
    // realtime machine (granularity.md, C7): the quadword is written now, not a bus cycle on.
    bool take_directly(u32 path, const u128& quadword);
    bool can_take_directly(u32 path) const;
    void take_run_directly(u32 path, std::span<const u128> quadwords);

    // How finely it runs (docs/granularity.md): the most quadwords it takes an event.
    void set_granularity(u32 burst_quadwords) { burst_quadwords_ = burst_quadwords; }

private:
    u32 burst_quadwords_ = 16;
    enum class Format { Packed, Reglist, Image };

    void schedule_pump();
    void pump();
    std::optional<u32> choose_path() const;
    void transfer(const u128& quadword);
    void transfer_uncounted(const u128& quadword);
    void read_tag(const u128& quadword);
    void write_packed(u32 descriptor, const u128& quadword);
    void write_gs(u8 address, u64 value);
    std::vector<GsWrite> held_writes_;
    u32 next_descriptor();
    void finish_item();
    void reset();

    Scheduler& scheduler_;
    bool last_write_known_ = true;
    void know_last_write();
    EventType pump_event_;
    bool pump_scheduled_ = false;
    std::optional<u32> active_path_;

    // Control
    bool path3_masked_ = false;
    bool vif_path3_masked_ = false;
    bool paused_ = false;

    // The GIFtag in progress.
    u128 tag_{};
    u32 path3_tag_ = 0;         // GIF_P3TAG: PATH3's last tag's NLOOP and EOP
    bool intermittent_ = false; // GIF_MODE's IMT, which GIF_STAT shows (scripts/gif-probe)
    // GIF_CNT's upper field on a PS2: how many quadwords the GIF has taken from PATH3 since
    // power on, which no reset clears, a step ahead while it waits for a tag inside a packet
    // (experiments/2026-12-02/gif-cnt). The top bit says it is that step ahead.
    u32 path3_count_ = 0;
    u32 register_count_ = 0;
    u32 register_index_ = 0;
    u32 items_left_ = 0;
    bool end_of_packet_ = false;
    Format format_ = Format::Packed;
    u64 descriptors_ = 0;
    u32 q_ = 0;

    logging::FirstSeen warned_;
};
