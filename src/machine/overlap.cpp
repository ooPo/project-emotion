#include "machine/overlap.h"
#include <algorithm>

namespace {

constexpr u64 csr_finish = 1u << 1;

} // namespace

void Overlap::begin(Tick now) {
    ++counts_.lists;
    const Tick last = started_;
    const bool was_flying = flying_;

    // The two sides join. First the graphics side, which then has sent the GS all it will up
    // to now: the last flight lands, and what the last list did there is read.
    bool graphics_quiet = false;
    bool steady = false;
    machine_.with_graphics([&] {
        if (was_flying) {
            land_graphics();
        }
        const Tick drained = vif1_.drained_at();
        const Tick before = length_;
        length_ = last != 0 && drained > last ? drained - last : 0;
        const Tick apart = length_ > before ? length_ - before : before - length_;
        steady = before != 0 && length_ >= least_length && apart <= std::max(length_, before) / 16;
        const u64 sent = machine_.graphics_sent() - machine_.channels_told();
        graphics_quiet = sent == graphics_sent_;
        graphics_sent_ = sent;
    });

    // Then the GS: whether FINISH is all it can interrupt with, and when the last list's came.
    bool fly = false;
    machine_.with_gs([&] {
        if (was_flying) {
            land_gs();
        }
        const u64 sources = gs_.interrupt_sources();
        const u64 raised = gs_.finishes() - finishes_;
        finishes_ = gs_.finishes();
        finish_after_ = 0;
        bool finish_known = sources == 0 && raised == 0;
        if (sources == csr_finish && raised == 1 && gs_.last_finish() > last) {
            finish_after_ = gs_.last_finish() - last;
            finish_known = true;
        }
        fly = steady && graphics_quiet && finish_known;
        if (fly) {
            gs_.keep_finish(true);
            blanks_.keep_finish(true, gs_.status_flags());
        }
    });
    if (fly) {
        machine_.with_graphics([&] {
            machine_.fly_channels(true);
            machine_.quiet_graphics(true);
        });
        ++counts_.flown;
    }

    started_ = now;
    flying_ = fly;
    told_finish_ = false;
    finish_due_ = fly && finish_after_ != 0 ? now + finish_after_ : never;
}

void Overlap::run(Tick now) {
    if (flying_ && now >= finish_due_) {
        finish_due_ = never;
        told_finish_ = true;
        ++counts_.finishes_told;
        blanks_.raise_finish();
    }
}

void Overlap::land() {
    if (!flying_) {
        return;
    }
    ++counts_.landed_early;
    machine_.with_graphics([&] { land_graphics(); });
    machine_.with_gs([&] { land_gs(); });
    flying_ = false;
    finish_due_ = never;
}

void Overlap::land_graphics() {
    machine_.quiet_graphics(false);
    machine_.fly_channels(false);
}

// FINISH goes back to the GS: a flag the EE was told of and hasn't cleared, one the GS raised
// that the rule hadn't told yet, or one told that the GS has still to raise and must then drop.
void Overlap::land_gs() {
    const u32 raised = gs_.finishes_kept();
    const u32 told = told_finish_ ? 1 : 0;
    const bool flag = blanks_.finish_flag();
    blanks_.keep_finish(false);
    gs_.keep_finish(false);
    if (flag) {
        gs_.set_finish();
    }
    if (raised > told) {
        ++counts_.finishes_untold;
        gs_.raise_finish();
    } else if (told > raised) {
        ++counts_.finishes_early;
        gs_.swallow_finishes(told - raised);
    }
}

Overlap::Counts Overlap::counts() const {
    Counts counts = counts_;
    counts.late = machine_.graphics_late ? machine_.graphics_late() : 0;
    return counts;
}
