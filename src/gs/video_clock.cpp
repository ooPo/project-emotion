#include "gs/video_clock.h"

namespace {

constexpr u32 privileged_base = 0x12000000;
constexpr u32 privileged_stride = 0x10;
constexpr u32 csr_address = 0x12001000;
constexpr u32 imr_address = 0x12001010;

constexpr u64 csr_hsync = 1u << 2;
constexpr u64 csr_vsync = 1u << 3;
constexpr u64 csr_reset = 1u << 9;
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
        odd_field_ = !odd_field_;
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

void GsBlanks::write(u32 address, unsigned bytes, u128 value) {
    const u64 written = value.dwords[0];
    const u32 index = (address - privileged_base) / privileged_stride;
    if (index < registers_.size()) {
        registers_[index] = written;
    } else if (address == csr_address) {
        flags_ &= (written & csr_reset) != 0 ? 0 : ~(written & (csr_hsync | csr_vsync));
        update_interrupt();
    } else if (address == imr_address) {
        imr_ = written;
        update_interrupt();
    }
    gs_.write(address, bytes, value);
}
