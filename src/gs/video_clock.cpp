#include "gs/video_clock.h"

namespace {

constexpr u32 privileged_base = 0x12000000;
constexpr u32 privileged_stride = 0x10;
constexpr u32 csr_address = 0x12001000;
constexpr u32 imr_address = 0x12001010;

constexpr u64 csr_finish = 1u << 1;
constexpr u64 csr_hsync = 1u << 2;
constexpr u64 csr_vsync = 1u << 3;
constexpr u64 csr_reset = 1u << 9;
constexpr u64 csr_field = 1u << 13;
constexpr u64 csr_fifo_empty = 1u << 14;
constexpr u64 csr_revision = 0x1B;
constexpr u64 csr_id = 0x55;
constexpr u64 imr_finish = csr_finish << 8;
constexpr unsigned imr_shift = 8; // IMR's mask bits sit eight above the CSR flags

} // namespace

GsVideoClock::GsVideoClock(Scheduler& scheduler, const std::string& name,
                           const GsPrivilegedRegisters& registers)
    : scheduler_{scheduler}, registers_{registers},
      begin_line_event_{
          scheduler.register_event(name + ".begin_line", [this](u32) { begin_line(); })},
      end_hblank_event_{scheduler.register_event(name + ".end_hblank", [this](u32) {
          if (on_hblank) {
              on_hblank(false);
          }
      })} {
    scheduler_.schedule(ntsc_ticks_per_line, begin_line_event_);
}

void GsVideoClock::begin_line() {
    const Tick now = scheduler_.now();
    const u32 lines = odd_field_ ? timing_.lines_in_odd_field : timing_.lines_in_even_field;

    if (on_line) {
        const u32 since_vsync = line_ >= timing_.display_lines
                                    ? line_ - timing_.display_lines
                                    : line_ + lines - timing_.display_lines;
        on_line({.line = since_vsync,
                 .lines_in_field = lines,
                 .two_fields = timing_.two_fields,
                 .odd_field = odd_field_});
    }
    if (on_hblank) {
        on_hblank(true);
    }

    ++line_;

    if (line_ == timing_.display_lines) {
        if (on_vblank) {
            on_vblank(true);
        }
    } else if (line_ >= lines) {
        line_ = 0;
        // FIELD turns over for an interlaced display. For one that isn't, a console read it
        // as 1 at every field, whichever state the interlaced display before had left it in.
        // Until a mode is set the display is NTSC's, interlaced.
        constexpr u32 reg_smode2 = 0x2;
        constexpr u32 reg_syncv = 0x6;
        const bool interlaced = (registers_[reg_smode2] & 1) != 0 || registers_[reg_syncv] == 0;
        odd_field_ = interlaced ? !odd_field_ : true;
        timing_ = video_timing(registers_);
        if (on_vblank) {
            on_vblank(false);
        }
    }

    scheduler_.schedule(now + timing_.ticks_per_line / 6, end_hblank_event_);
    scheduler_.schedule(now + timing_.ticks_per_line, begin_line_event_);
}

GsBlanks::GsBlanks(Scheduler& scheduler, IoDevice& gs)
    : gs_{gs}, clock_{scheduler, "blanks", registers_} {
    // In the same order as the GS raises its flags.
    clock_.on_hblank = [this](bool high) {
        if (high) {
            raise(csr_hsync);
        }
        if (on_hblank) {
            on_hblank(high);
        }
    };
    clock_.on_vblank = [this](bool high) {
        if (high) {
            raise(csr_vsync);
        }
        if (on_vblank) {
            on_vblank(high);
        }
    };
}

void GsBlanks::raise(u64 flag) {
    flags_ |= flag;
    update_interrupt();
}

void GsBlanks::update_interrupt() {
    const bool asserted = (flags_ & ~(imr_ >> imr_shift)) != 0;
    const bool rising = asserted && !line_;
    line_ = asserted;
    if (rising && on_interrupt) {
        on_interrupt();
    }
}

void GsBlanks::keep_finish(bool kept, u64 gs_flags) {
    finish_kept_ = kept;
    gs_flags_ = gs_flags & ~(csr_finish | csr_hsync | csr_vsync);
    flags_ &= ~csr_finish;
    update_interrupt();
}

void GsBlanks::raise_finish() {
    raise(csr_finish);
}

bool GsBlanks::finish_flag() const {
    return (flags_ & csr_finish) != 0;
}

u128 GsBlanks::read(u32 address, unsigned bytes) {
    // The GS's CSR as Gs::read() makes it, from this side's copies: the two video clocks keep
    // the same field, and the flags for the blanks are raised and cleared here as there.
    if (finish_kept_ && address == csr_address && (bytes == 4 || bytes == 8)) {
        u128 value{};
        value.dwords[0] = flags_ | gs_flags_ | (clock_.odd_field() ? csr_field : 0) |
                          csr_fifo_empty | (csr_revision << 16) | (csr_id << 24);
        return value;
    }
    return gs_.read(address, bytes);
}

void GsBlanks::write(u32 address, unsigned bytes, u128 value) {
    const u64 written = value.dwords[0];
    const u32 index = (address - privileged_base) / privileged_stride;
    // What this side can't answer for ends the keeping first, and then goes as it always does.
    if (finish_kept_ && on_land &&
        ((address == csr_address && (written & csr_reset) != 0) ||
         (address == imr_address && ((written ^ imr_) & ~imr_finish) != 0) ||
         ((address == csr_address || address == imr_address) && bytes != 4 && bytes != 8))) {
        on_land();
    }
    if (index < registers_.size()) {
        registers_[index] = written;
    } else if (address == csr_address) {
        const u64 held = csr_hsync | csr_vsync | (finish_kept_ ? csr_finish : 0);
        flags_ &= (written & csr_reset) != 0 ? 0 : ~(written & held);
        gs_flags_ &= ~written;
        update_interrupt();
    } else if (address == imr_address) {
        imr_ = written;
        update_interrupt();
    }
    if (finish_kept_ && post_write && (address == csr_address || address == imr_address)) {
        post_write(address, written);
        return;
    }
    gs_.write(address, bytes, value);
}
