#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/state_archive.h"
#include "common/types.h"
#include "gs/display.h"
#include "gs/draw_thread.h"
#include "gs/gs_renderer.h"
#include "gs/video_clock.h"
#include "gs/vram.h"
#include "sim/port.h"
#include "sim/scheduler.h"

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <span>
#include <vector>

// The GS as the rest of the machine sees it: registers, video timing and local memory. Timing
// comes only from guest time, so it can't depend on how fast pixels are drawn.
class Gs : public IoDevice {
public:
    void serialize(StateArchive& archive) {
        finish_drawing();
        if (archive.loading()) {
            clut_ = std::make_shared<GsClut>();
        }
        archive(vram_, registers_, queue_, queued_, *clut_, clut_base_0_, clut_base_1_, busy_until_,
                privileged_, csr_, imr_, interrupt_line_, busdir_, signal_id_, label_id_, scanout_,
                transfer_active_, transfer_x_, transfer_y_, transfer_bytes_);
        video_.serialize(archive);
        if (archive.loading()) {
            // A FINISH waiting for drawing to end, if there is one, comes by then.
            interrupt_causes.settled_after.store(busy_until_, std::memory_order_release);
            tell_quiet();
        }
    }

    static constexpr u32 base_address = 0x12000000;
    static constexpr u32 mapped_size = 0x2000;

    static constexpr Tick ticks_per_line = ntsc_ticks_per_line;
    static constexpr u32 display_lines = 240;

    // General registers, from the GIF.
    static constexpr u8 reg_prim = 0x00;
    static constexpr u8 reg_rgbaq = 0x01;
    static constexpr u8 reg_st = 0x02;
    static constexpr u8 reg_uv = 0x03;
    static constexpr u8 reg_xyzf2 = 0x04;
    static constexpr u8 reg_xyz2 = 0x05;
    static constexpr u8 reg_tex0_1 = 0x06;
    static constexpr u8 reg_tex0_2 = 0x07;
    static constexpr u8 reg_clamp_1 = 0x08;
    static constexpr u8 reg_fog = 0x0A;
    static constexpr u8 reg_xyzf3 = 0x0C;
    static constexpr u8 reg_xyz3 = 0x0D;
    static constexpr u8 reg_tex1_1 = 0x14;
    static constexpr u8 reg_tex2_1 = 0x16;
    static constexpr u8 reg_tex2_2 = 0x17;
    static constexpr u8 reg_xyoffset_1 = 0x18;
    static constexpr u8 reg_prmodecont = 0x1A;
    static constexpr u8 reg_prmode = 0x1B;
    static constexpr u8 reg_texclut = 0x1C;
    static constexpr u8 reg_scanmsk = 0x22;
    static constexpr u8 reg_miptbp1_1 = 0x34;
    static constexpr u8 reg_miptbp2_1 = 0x36;
    static constexpr u8 reg_texa = 0x3B;
    static constexpr u8 reg_fogcol = 0x3D;
    static constexpr u8 reg_scissor_1 = 0x40;
    static constexpr u8 reg_alpha_1 = 0x42;
    static constexpr u8 reg_dimx = 0x44;
    static constexpr u8 reg_dthe = 0x45;
    static constexpr u8 reg_colclamp = 0x46;
    static constexpr u8 reg_test_1 = 0x47;
    static constexpr u8 reg_pabe = 0x49;
    static constexpr u8 reg_fba_1 = 0x4A;
    static constexpr u8 reg_frame_1 = 0x4C;
    static constexpr u8 reg_zbuf_1 = 0x4E;
    static constexpr u8 reg_bitbltbuf = 0x50;
    static constexpr u8 reg_trxpos = 0x51;
    static constexpr u8 reg_trxreg = 0x52;
    static constexpr u8 reg_trxdir = 0x53;
    static constexpr u8 reg_hwreg = 0x54;
    static constexpr u8 reg_signal = 0x60;
    static constexpr u8 reg_finish = 0x61;
    static constexpr u8 reg_label = 0x62;

    explicit Gs(Scheduler& scheduler);
    // Stops the drawing side first: what it still has queued writes the picture and reads the
    // rest of this, which would otherwise be gone before its thread was.
    ~Gs();

    void write_register(u8 address, u64 value);
    u64 general_register(u8 address) const { return registers_[address]; }

    // The next doubleword of a VRAM to host transfer.
    u64 read_hwreg();

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

    Vram& vram() {
        finish_drawing();
        return vram_;
    }

    // Host time the drawing threads have spent, and the GS has waited for them.
    GsDrawing::HostTime drawing_time() const { return drawing_->host_time(); }

    // PMODE to BGCOLOR, as the EE last wrote them.
    const GsPrivilegedRegisters& privileged() const { return privileged_; }
    // Which of them have been written, a bit each, and how many writes there have been, since
    // the count was last forgotten: for something watching from outside. Not the machine's
    // state.
    u32 privileged_written() const { return privileged_written_; }
    u32 privileged_writes() const { return privileged_writes_; }
    void forget_privileged_writes() { privileged_written_ = privileged_writes_ = 0; }

    // The picture the display registers currently describe, once lines being composed alongside
    // the drawing are done. Only between runs.
    const GsFrame& current_frame() {
        settle_display();
        return scanout_;
    }

    // Takes effect at the next draw.
    void set_renderer(std::unique_ptr<GsRenderer> renderer) {
        finish_drawing();
        renderer_ = std::move(renderer);
        drawing_->use(*renderer_);
    }

    // Draws through `make`'s backend from now on, such as the GPU's, in place of the CPU's
    // drawing threads. It's given the GS's VRAM to keep up to date.
    void use_drawing(const std::function<std::unique_ptr<GsDrawing>(Vram&)>& make) {
        finish_drawing();
        drawing_ = make(vram_);
    }

    std::function<void()> on_interrupt;

    // Told, whenever IMR changes, whether every source of on_interrupt is masked, so that the GS
    // can't interrupt until IMR changes again. Only the EE writes IMR, so its side can run ahead
    // while it's so.
    std::function<void(bool)> on_quiet;
    // And whether the only sources unmasked are SIGNAL and FINISH, which are raised by a write
    // to those registers and nothing else, so that the GS can't interrupt but for one of those
    // (Clock::quiet_but_for). interrupt_causes says when the last was sent, which whoever
    // writes the GS's registers keeps, and until when the GS may still raise one it has had.
    std::function<void(bool)> on_quiet_but_for_writes;
    struct InterruptCauses {
        std::atomic<Tick> last_write{0};
        std::atomic<Tick> settled_after{0};
    };
    InterruptCauses interrupt_causes;

    // Every general register write, as it arrives, for recording what software draws.
    std::function<void(u8 address, u64 value)> on_register_write;
    void tell_quiet();

    // For the realtime machine's overlap (docs/overlap.md), each called by the EE's side with
    // the GS standing at its time. While FINISH is kept, raising it is only counted and timed:
    // the EE's side tells it by rule and holds its flag, and it's no source of the GS's
    // interrupt. Handing it back, set_finish() gives the GS a flag the EE was told of and
    // hasn't cleared, raise_finish() one it wasn't told of, and swallow_finishes() has the GS
    // drop as many as it was told of before the GS raised them.
    void keep_finish(bool kept);
    u32 finishes_kept() const { return finishes_kept_; }
    u64 finishes() const { return finishes_; }
    Tick last_finish() const { return last_finish_; }
    void set_finish();
    void raise_finish();
    void swallow_finishes(u32 count) { finishes_to_swallow_ += count; }
    // The CSR flags that can interrupt as IMR stands, FINISH among them kept or not, and the
    // flags that are up.
    u64 interrupt_sources() const;
    u64 status_flags() const;

    // How many fields have been shown since counting began, and in how many the picture had
    // changed, which is the frame rate the game reached. Hashing each field's picture costs a
    // little, so it's off until asked for.
    struct Pictures {
        u64 fields = 0;
        u64 new_pictures = 0;
    };
    void count_pictures() { counting_pictures_ = true; }
    Pictures pictures() {
        settle_display();
        return pictures_;
    }

    // Leaves HSINT and VSINT out of on_interrupt, for when something that follows the beam on
    // the EE's side raises them instead, such as GsBlanks.
    void leave_beam_interrupts() { beam_interrupts_ = false; }

private:
    u64 unmasked_sources() const;
    void kick_vertex(u64 packed_xy_z, bool has_fog, bool draws);
    void draw_primitive();
    void finish_drawing();
    void load_clut(u64 tex0);
    void set_automatic_mip_bases(u32 context, u64 tex0);

    void begin_line(const GsBeam& beam);
    void raise_status(u32 flag);
    void update_interrupt();
    void start_transfer(u32 direction);
    void write_transfer_bytes(u64 value);
    void write_transfer_pixel(u32 value);
    void write_transfer_pixels(std::span<const u32> pixels);
    void queue_transfer_pixel(u32 value);
    void start_upload();
    u32 read_transfer_pixel();
    void advance_transfer();
    void copy_local_to_local();

    Scheduler& scheduler_;
    GsVideoClock video_; // Reads privileged_, declared below, only once its events run
    EventType finish_event_;
    Vram vram_;
    std::unique_ptr<GsRenderer> renderer_;
    std::unique_ptr<GsDrawing> drawing_;

    VramPages drawn_pages_; // Everything the queued draws might write.
    VramPages transfer_pages_;

    // Pixels of the current upload, which go to the drawing thread while it has draws queued, so
    // the GS doesn't wait for them to finish.
    std::shared_ptr<GsUpload> upload_;
    void submit_upload();
    // Waits for lines the drawing side is composing.
    void settle_display() {
        if (composing_) {
            drawing_->settle();
            composing_ = false;
        }
    }
    std::array<u64, 256> registers_{};

    std::array<GsVertex, 3> queue_{};
    u32 queued_ = 0;
    // The CLUT that draws from now on use. Draws hold on to the one they were sent with, so a load
    // makes a new one. A load queued behind draws fills it on the drawing thread.
    std::shared_ptr<GsClut> clut_ = std::make_shared<GsClut>();
    u32 clut_base_0_ = 0;
    u32 clut_base_1_ = 0;
    Tick busy_until_ = 0;
    GsPrivilegedRegisters privileged_{};
    u32 privileged_written_ = 0;
    u32 privileged_writes_ = 0;

    u64 csr_ = 0;
    u64 imr_ = 0x7F00;
    bool finish_kept_ = false; // The overlap's; none of it is in a state
    u32 finishes_kept_ = 0;
    u32 finishes_to_swallow_ = 0;
    u64 finishes_ = 0;
    Tick last_finish_ = 0;
    bool interrupt_line_ = false;
    bool beam_interrupts_ = true;
    bool counting_pictures_ = false;
    bool composing_ = false; // Lines are queued for the drawing side, which writes the picture
    Pictures pictures_;
    u64 last_picture_ = 0;
    u64 busdir_ = 0;
    u32 signal_id_ = 0;
    u32 label_id_ = 0;

    GsFrame scanout_;

    bool transfer_active_ = false;
    u32 transfer_x_ = 0;
    u32 transfer_y_ = 0;
    std::vector<u8> transfer_bytes_;
    logging::FirstSeen warned_;
};
