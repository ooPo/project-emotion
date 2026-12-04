#include "vif/vif.h"

#include "common/bits.h"
#include "common/usage.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <utility>

namespace {

constexpr u32 reg_stat = 0x00;
constexpr u32 reg_fbrst = 0x10;
constexpr u32 reg_err = 0x20;
constexpr u32 reg_mark = 0x30;
constexpr u32 reg_cycle = 0x40;
constexpr u32 reg_mode = 0x50;
constexpr u32 reg_num = 0x60;
constexpr u32 reg_mask = 0x70;
constexpr u32 reg_code = 0x80;
constexpr u32 reg_itops = 0x90;
constexpr u32 reg_base = 0xA0;
constexpr u32 reg_ofst = 0xB0;
constexpr u32 reg_tops = 0xC0;
constexpr u32 reg_itop = 0xD0;
constexpr u32 reg_top = 0xE0;
constexpr u32 reg_row = 0x100;
constexpr u32 reg_column = 0x140;

constexpr u32 stat_waiting_for_data = 1;
constexpr u32 stat_decoding = 2;
constexpr u32 stat_vu_running = 1u << 2;
constexpr u32 stat_mark = 1u << 6;
constexpr u32 stat_double_buffer = 1u << 7;
constexpr u32 stat_force_break = 1u << 9;
constexpr u32 stat_interrupt_stall = 1u << 10;
constexpr u32 stat_interrupt = 1u << 11;
constexpr u32 stat_code_error = 1u << 13;
constexpr unsigned stat_fifo_count_shift = 24;

constexpr u32 fbrst_reset = 1u << 0;
constexpr u32 fbrst_force_break = 1u << 1;
constexpr u32 fbrst_stall_cancel = 1u << 3;

constexpr u32 err_mask_interrupt = 1u << 0;
constexpr u32 err_mask_code_error = 1u << 2;

constexpr u32 cmd_nop = 0x00;
constexpr u32 cmd_stcycl = 0x01;
constexpr u32 cmd_offset = 0x02;
constexpr u32 cmd_base = 0x03;
constexpr u32 cmd_itop = 0x04;
constexpr u32 cmd_stmod = 0x05;
constexpr u32 cmd_mskpath3 = 0x06;
constexpr u32 cmd_mark = 0x07;
constexpr u32 cmd_flushe = 0x10;
constexpr u32 cmd_flush = 0x11;
constexpr u32 cmd_flusha = 0x13;
constexpr u32 cmd_mscal = 0x14;
constexpr u32 cmd_mscalf = 0x15;
constexpr u32 cmd_mscnt = 0x17;
constexpr u32 cmd_stmask = 0x20;
constexpr u32 cmd_strow = 0x30;
constexpr u32 cmd_stcol = 0x31;
constexpr u32 cmd_mpg = 0x4A;
constexpr u32 cmd_direct = 0x50;
constexpr u32 cmd_directhl = 0x51;
constexpr u32 cmd_unpack = 0x60;

constexpr u32 ten_bits = 0x3FF;

constexpr u32 mode_offset = 1;
constexpr u32 mode_accumulate = 2;
constexpr u32 mode_keep = 3;

constexpr u32 mask_row = 1;
constexpr u32 mask_column = 2;
constexpr u32 mask_protect = 3;

// How fast a VIF goes (docs/hardware/vif-hardware.md, measured 2026-12-04 with a VU program's
// loads as the clock, scripts/vif-unpack-probe's vif-timing-4 suite): a code takes a cycle, and
// so does each word behind one, but that a STROW's or STCOL's four take three, or one when
// they're a quadword to themselves, and an UNPACK's none; an UNPACK takes a cycle more to begin
// and two for each vector it writes, read or filled, whatever the format. A write also waits for a
// cycle the VU's program isn't loading or storing in. MPG's words aren't measured.
constexpr Tick unpack_begin = 2 * ticks_per_ee_cycle;
constexpr Tick write_time = 2 * ticks_per_ee_cycle;
// The DMA feeds a VIF's FIFO in bursts of 8 quadwords, one a bus cycle, the first burst 32
// cycles after it's asked for. The next begins 40 cycles after the last began, and no sooner
// than 38 after the VIF took the quadword that left room for 6: VIF0's FIFO of 8 has that with
// two left in it, which are the two a VIF holds ahead. A fit to the same measurements and the
// suites', where VIF1's runs differ.
constexpr u32 feed_burst = 8;
constexpr s32 feed_room = 6;
constexpr Tick feed_latency = 32 * ticks_per_ee_cycle;
constexpr Tick feed_period = 40 * ticks_per_ee_cycle;
constexpr Tick feed_after_room = 38 * ticks_per_ee_cycle;
// A program an MSCAL starts runs its first instruction this long after the VIF takes the MSCAL.
constexpr Tick program_start_delay = 4 * ticks_per_ee_cycle;
constexpr Tick retry_delay = 16 * ticks_per_bus_cycle;

constexpr u32 quadword_size = 16;

constexpr u32 elements_5551 = 3;

const char* code_name(u32 command) {
    switch (command) {
    case cmd_nop: return "NOP";
    case cmd_stcycl: return "STCYCL";
    case cmd_offset: return "OFFSET";
    case cmd_base: return "BASE";
    case cmd_itop: return "ITOP";
    case cmd_stmod: return "STMOD";
    case cmd_mskpath3: return "MSKPATH3";
    case cmd_mark: return "MARK";
    case cmd_flushe: return "FLUSHE";
    case cmd_flush: return "FLUSH";
    case cmd_flusha: return "FLUSHA";
    case cmd_mscal: return "MSCAL";
    case cmd_mscalf: return "MSCALF";
    case cmd_mscnt: return "MSCNT";
    case cmd_stmask: return "STMASK";
    case cmd_strow: return "STROW";
    case cmd_stcol: return "STCOL";
    case cmd_mpg: return "MPG";
    case cmd_direct: return "DIRECT";
    case cmd_directhl: return "DIRECTHL";
    default: return nullptr;
    }
}

// For the census: a VIFcode other than UNPACK, with what changes what it does.
void note_code(u32 index, u32 word) {
    const u32 command = bits(word, 30, 24);
    u32 option = 0;
    if (command == cmd_stmod) {
        option = bits(word, 1, 0);
    } else if (command == cmd_mskpath3) {
        option = bit(word, 15);
    }
    usage::note("vif.code", u64{index} << 40 | u64{bit(word, 31)} << 32 | command << 8 | option,
                [&] {
                    const char* name = code_name(command);
                    std::string text = std::format("VIF{} ", index);
                    text += name != nullptr ? name : std::format("unknown-{:#04x}", command);
                    if (command == cmd_stmod) {
                        text += std::format("-{}", option);
                    } else if (command == cmd_mskpath3) {
                        text += option != 0 ? " mask" : " unmask";
                    }
                    if (bit(word, 31)) {
                        text += " interrupt";
                    }
                    return text;
                });
}

} // namespace

Vif::Vif(Scheduler& scheduler, VectorUnit& unit, VuCore& core, u32 index)
    : scheduler_{scheduler}, pump_event_{scheduler.register_event(std::format("vif{}.pump", index),
                                                                  [this](u32) { pump(); })},
      unit_{unit}, core_{core}, index_{index} {}

void Vif::attach() {
    if (input.connected()) {
        input.set_on_data([this] { wake(); });
    }
    core_.next_write = [this]() -> std::optional<Tick> {
        return event_ ? std::optional<Tick>{event_->time} : std::nullopt;
    };
}

void Vif::schedule(Tick delay) {
    event_ = scheduler_.schedule(scheduler_.now() + delay, pump_event_);
}

void Vif::wake() {
    if (!event_) {
        // No sooner than it's done with what it last wrote.
        const Tick now = scheduler_.now();
        schedule(std::max(ticks_per_bus_cycle, busy_until_ > now ? busy_until_ - now : Tick{0}));
    }
}

// Quadwords of a burst arrive as they're due, while the channel holds them and the FIFO has
// room. A burst the channel runs out for ends there, so the next transfer asks afresh. Behind
// a whole one the next is due a period after it began, at once if the FIFO has room for it,
// and put off by as long as the take that made the room says.
void Vif::advance_feed(Tick at) {
    const std::size_t present = input.size();
    while (feed_.burst_left > 0 && feed_.next <= at && feed_.level < fifo_capacity(index_)) {
        if (feed_.level >= present) {
            feed_.burst_left = 0;
            feed_.held = 0;
            break;
        }
        ++feed_.level;
        --feed_.burst_left;
        feed_.next += ticks_per_bus_cycle;
        if (feed_.burst_left == 0) {
            feed_.next += feed_period - feed_burst * ticks_per_bus_cycle +
                          std::exchange(feed_.held, u16{0}) * ticks_per_ee_cycle;
            if (feed_room_left() >= feed_room) {
                feed_.burst_left = feed_burst;
            }
        }
    }
}

// The room in the FIFO, counting a burst on its way as arrived.
s32 Vif::feed_room_left() const {
    return static_cast<s32>(fifo_capacity(index_)) - static_cast<s32>(feed_.level) -
           feed_.burst_left;
}

// When, from `at`, the next quadword can be taken.
Tick Vif::feed_ready(Tick at) {
    if (bulk_) {
        return at;
    }
    advance_feed(at);
    if (feed_.level > 0) {
        return at;
    }
    if (feed_.burst_left == 0) {
        feed_.burst_left = feed_burst;
        feed_.next = at + feed_latency;
    }
    return feed_.next;
}

// Takes one, which may make room for the next burst: behind a burst that's all here, that one
// is asked for now; behind one still arriving, it's put off when that ends. A quadword the
// full FIFO kept out comes in now.
void Vif::feed_take(Tick at) {
    if (bulk_) {
        return;
    }
    if (feed_.level == fifo_capacity(index_) && feed_.burst_left > 0) {
        feed_.next = std::max(feed_.next, at);
    }
    --feed_.level;
    const s32 room = feed_room_left();
    if (feed_.burst_left == 0 && room >= feed_room) {
        feed_.burst_left = feed_burst;
        feed_.next = std::max(feed_.next, at + feed_after_room);
    } else if (feed_.burst_left > 0 && room == feed_room) {
        const Tick next_burst = feed_.next + feed_.burst_left * ticks_per_bus_cycle + feed_period -
                                feed_burst * ticks_per_bus_cycle;
        if (at + feed_after_room > next_burst) {
            feed_.held = static_cast<u16>((at + feed_after_room - next_burst) / ticks_per_ee_cycle);
        }
    }
}

// A vector's write: two cycles from when the VIF is free, and then at the first cycle its
// unit's program leaves the memory alone, the program run up to there. Where the core isn't
// caught up word by word, only the time is counted.
void Vif::time_write() {
    Tick at = std::max(word_time_, busy_until_) + write_time;
    if (catch_up_each_word_ && span_cycles_ == 0 && !bulk_) {
        at = core_.write_time(at);
        core_.catch_up(at);
    }
    busy_until_ = at;
}

void Vif::pump() {
    event_.reset();
    const Tick began = scheduler_.now();
    // In a span (docs/granularity.md, C7, stage 4) the pump goes on across programs, for the
    // span's cycles rather than a burst's words; a program's end it holds gets its event
    // however the pump is left.
    const u32 limit = span_cycles_ != 0 ? span_cycles_ : burst_words_;
    struct HeldEnd {
        Vif& vif;
        ~HeldEnd() {
            vif.core_.schedule_held_end();
            if (std::exchange(vif.direct_unsent_, false) && vif.direct_sent) {
                vif.direct_sent();
            }
        }
    } held_end{*this};

    u32 moved = 0;
    // A span left with its time ahead of the scheduler's comes back at that time and no sooner,
    // whatever else would wake it: VIF1 has been busy until then.
    const auto leave = [&] {
        if (span_cycles_ == 0 || moved == 0) {
            return;
        }
        const Tick reached = began + moved * ticks_per_ee_cycle;
        if (!event_ || event_->time < reached) {
            if (event_) {
                scheduler_.cancel(*event_);
            }
            event_ = scheduler_.schedule(reached, pump_event_);
        }
    };
    // What a word costs: a cycle, but for an UNPACK's, whose vectors' writes take the time.
    u32 cost = 0;
    const auto busy = [&] {
        if (busy_until_ > began + moved * ticks_per_ee_cycle) {
            moved = static_cast<u32>((busy_until_ - began + ticks_per_ee_cycle - 1) /
                                     ticks_per_ee_cycle);
        }
    };
    for (; moved < limit; moved += cost) {
        cost = 1;
        busy();
        if (stalled()) {
            return leave();
        }
        word_time_ = began + moved * ticks_per_ee_cycle;
        if (catch_up_each_word_ || moved == 0) {
            core_.catch_up(word_time_);
        }

        // In a span, a DIRECT's data at a quadword's start goes to the GIF as a run of whole
        // quadwords, as many as are here and the span has room for, where each word would
        // have gone in turn and each fourth made a quadword of them.
        if (next_word_ == 4 && span_cycles_ != 0 && bulk_ && receiving_ == Receiving::Direct &&
            word_index_ % 4 == 0 && words_left_ >= 4 && direct_run_to_gif) {
            std::array<u128, 128> run;
            std::size_t count = std::min<std::size_t>(
                {run.size(), words_left_ / 4, (limit - moved) / 4, input.size()});
            for (std::size_t ahead = 0; ahead < count; ++ahead) {
                if (input.peek_marked(ahead)) {
                    count = ahead;
                }
            }
            if (count > 0 && direct_can_run_to_gif()) {
                input.pop_run(run.data(), count);
                direct_run_to_gif(std::span<const u128>{run.data(), count});
                direct_unsent_ = true;
                words_ = run[count - 1].words;
                const auto words = static_cast<u32>(count * 4);
                word_index_ += words;
                words_left_ -= words;
                moved += words - 1;
                if (words_left_ == 0) {
                    finish_command();
                }
                continue;
            }
        }

        if (next_word_ == 4) {
            // With a burst on its way and the channel behind it, which may have nothing here
            // yet, it comes back when the burst is due: its event tells the VU how far it can
            // run before the next write.
            if (input.connected() && input.size() == 0 && !bulk_ && feed_.burst_left > 0 &&
                feed_.next > word_time_) {
                event_ = scheduler_.schedule(std::max(feed_.next, busy_until_), pump_event_);
                return;
            }
            if (!input.connected() || input.size() == 0) {
                if (std::exchange(fed_, false)) {
                    drained_at_.store(word_time_, std::memory_order_relaxed);
                }
                return leave(); // The next quadword to arrive wakes this.
            }
            fed_ = true;
            const Tick ready = feed_ready(word_time_);
            if (ready > word_time_) {
                fill_starved();
                event_ = scheduler_.schedule(std::max(ready, busy_until_), pump_event_);
                return;
            }
            const bool tag = input.front_marked();
            const std::optional<u128> quadword = input.try_pop();
            feed_take(word_time_);
            words_ = quadword->words;
            next_word_ = tag ? 2 : 0; // Of a DMA tag, only the upper half is the VIF's
            if (std::exchange(fill_pending_, false)) {
                fill_ahead();
                // Its first word is taken when the fills are done.
                cost = 0;
                continue;
            }
        }

        // A whole quadword of an unpack goes at once, when the burst has room for all of it.
        if (next_word_ == 0 && receiving_ == Receiving::Unpack && words_left_ >= 4 &&
            moved + 4 <= limit) {
            unpack_bytes(reinterpret_cast<const u8*>(words_.data()), sizeof(words_), 0);
            word_index_ += 4;
            words_left_ -= 4;
            next_word_ = 4;
            cost = 0;
            // In bulk, the rest of the UNPACK that's in the FIFO, one quadword after another.
            while (bulk_ && words_left_ >= 4 && busy_until_ < began + limit * ticks_per_ee_cycle &&
                   input.size() > 0 && !input.front_marked()) {
                words_ = input.try_pop()->words;
                if (std::exchange(fill_pending_, false)) {
                    fill_ahead();
                }
                unpack_bytes(reinterpret_cast<const u8*>(words_.data()), sizeof(words_), 0);
                word_index_ += 4;
                words_left_ -= 4;
            }
            if (words_left_ == 0) {
                finish_command();
            }
            continue;
        }

        // In a span, an UNPACK whose data is all here goes in one piece.
        if (span_cycles_ != 0 && receiving_ == Receiving::Command && next_word_ < 4 &&
            (words_[next_word_] >> 24 & 0x7F) >= cmd_unpack && !fill_pending_) {
            if (unpack_whole(limit - moved) != 0) {
                continue;
            }
        }
        // An UNPACK's words take no time of their own. A STROW's or STCOL's four take three
        // cycles, and one when they're a quadword to themselves.
        const bool free = receiving_ == Receiving::Unpack ||
                          ((receiving_ == Receiving::Row || receiving_ == Receiving::Column) &&
                           (word_index_ == 0 || (next_word_ == word_index_ && word_index_ < 3)));
        if (!process(words_[next_word_])) {
            return leave(); // Whatever it's waiting for wakes this, or a retry does.
        }
        if (free) {
            cost = 0;
        }
        // A wait for a program's held end moved the time on to it.
        if (const Tick planned = began + moved * ticks_per_ee_cycle; word_time_ > planned) {
            moved = static_cast<u32>((word_time_ - began + ticks_per_ee_cycle - 1) /
                                     ticks_per_ee_cycle);
        }
        ++next_word_;
        if (std::exchange(end_burst_, false)) {
            ++moved;
            busy();
            schedule(moved * ticks_per_ee_cycle);
            return;
        }
    }

    busy();
    schedule(moved * ticks_per_ee_cycle);
}

bool Vif::process(u32 word) {
    switch (receiving_) {
    case Receiving::Command: return execute(word);
    case Receiving::Direct:
        if (!receive_direct(word)) {
            schedule(retry_delay);
            return false;
        }
        break;
    default: receive(word); break;
    }

    if (words_left_ == 0) {
        finish_command();
    }
    return true;
}

void Vif::start_core(std::optional<u32> address) {
    if (index_ == 1) {
        top_ = tops_;
        double_buffer_ = !double_buffer_;
        tops_ = base_ + (double_buffer_ ? offset_ : 0);
    }
    itop_ = itops_;
    core_.set_tops(top_, itop_);

    const Tick delay = word_time_ - scheduler_.now() + program_start_delay;
    // In a span the program runs here and now; if it ends in its burst, the pump goes on.
    if (span_cycles_ != 0 && core_.can_start_whole() &&
        core_.start_whole(address ? *address : core_.resume_address(), scheduler_.now() + delay)) {
        return;
    }
    if (core_.running()) {
        // Begun in a span, and going on by its own events.
    } else if (address) {
        core_.start(*address, delay);
    } else {
        core_.resume(delay);
    }
    end_burst_ = true;
}

bool Vif::execute(u32 word) {
    const u32 command = bits(word, 30, 24);
    const u32 number = bits(word, 23, 16);
    const u32 immediate = bits(word, 15, 0);

    const bool waits_for_program =
        command == cmd_flushe || command == cmd_flush || command == cmd_flusha ||
        command == cmd_mscal || command == cmd_mscalf || command == cmd_mscnt || command == cmd_mpg;
    const bool waits_for_path1 =
        command == cmd_flush || command == cmd_flusha || command == cmd_mscalf;

    // In a span, a program's held end is taken up here: the time moves on to when its event
    // would have woken this.
    if (waits_for_program) {
        if (const std::optional<Tick> end = core_.held_end()) {
            word_time_ = std::max(word_time_, *end + ticks_per_bus_cycle);
            core_.end_held();
        }
    }
    if ((waits_for_program && core_.running()) || (waits_for_path1 && core_.kicking())) {
        return false; // The core wakes this when it's idle.
    }

    if (command < cmd_unpack) {
        note_code(index_, word);
    }
    code_ = word;

    // VIF0 hasn't got VIF1's own codes: on a PS2 one stalls it with ER1, CODE holding it, and
    // nothing after it runs. With ER1 masked in ERR, it's taken to pass as a NOP, unmeasured.
    if (index_ == 0 && (command == cmd_offset || command == cmd_base || command == cmd_mskpath3 ||
                        command == cmd_flush || command == cmd_flusha || command == cmd_direct ||
                        command == cmd_directhl)) {
        interrupt_after_ = false;
        words_left_ = 0;
        // Taken, so that cancelling the stall goes on after it.
        code_error_ = (error_mask_ & err_mask_code_error) == 0;
        return true;
    }
    interrupt_after_ = bit(word, 31);
    words_left_ = 0;
    word_index_ = 0;

    switch (command) {
    case cmd_nop:
    case cmd_flushe:
    case cmd_flush:
    case cmd_flusha: break;
    case cmd_stcycl:
        cycle_length_ = bits(immediate, 7, 0);
        write_length_ = bits(immediate, 15, 8);
        break;
    case cmd_offset:
        offset_ = immediate & ten_bits;
        double_buffer_ = false;
        tops_ = base_;
        break;
    case cmd_base: base_ = immediate & ten_bits; break;
    case cmd_itop: itops_ = immediate & ten_bits; break;
    case cmd_stmod: mode_ = immediate & 3; break;
    case cmd_mskpath3:
        if (on_path3_mask) {
            on_path3_mask(bit(immediate, 15));
        }
        break;
    case cmd_mark:
        mark_ = immediate;
        mark_flag_ = true;
        break;
    case cmd_mscal:
    case cmd_mscalf: start_core(immediate * 8); break;
    case cmd_mscnt: start_core(std::nullopt); break;
    case cmd_stmask:
        receiving_ = Receiving::Mask;
        words_left_ = 1;
        break;
    case cmd_strow:
        receiving_ = Receiving::Row;
        words_left_ = 4;
        break;
    case cmd_stcol:
        receiving_ = Receiving::Column;
        words_left_ = 4;
        break;
    case cmd_mpg:
        receiving_ = Receiving::Program;
        words_left_ = (number != 0 ? number : 256) * 2;
        program_address_ = immediate * 8;
        break;
    case cmd_direct:
    case cmd_directhl:
        receiving_ = Receiving::Direct;
        words_left_ = (immediate != 0 ? immediate : 0x10000) * 4;
        break;
    default:
        if (command >= cmd_unpack) {
            begin_unpack(command, number, immediate);
        } else if (warned_(command)) {
            logging::warn("vif", "unknown VIFcode {:#010x}", word);
        }
        break;
    }

    if (words_left_ == 0) {
        finish_command();
    }
    return true;
}

void Vif::finish_command() {
    // Vectors left to fill after an UNPACK's last data, whose look-ahead reaches past the quadword
    // it was in, wait for the next quadword and fill from it, which then goes on to be read as
    // codes (scripts/vif-unpack-probe's leftovers suite: a MARK, STROW and its words).
    if (receiving_ == Receiving::Unpack && unpack_writes_left_ > 0 && in_fill_cycle()) {
        fill_pending_ = true;
    }
    receiving_ = Receiving::Command;

    if (interrupt_after_) {
        interrupt_after_ = false;
        interrupt_flag_ = true;
        // A PS2 stalls after any code with the interrupt bit but a MARK, which only raises the
        // interrupt and carries on.
        interrupt_stall_ =
            (error_mask_ & err_mask_interrupt) == 0 && (code_ >> 24 & 0x7F) != cmd_mark;
        if (on_interrupt) {
            on_interrupt();
        }
    }
}

void Vif::receive(u32 word) {
    switch (receiving_) {
    case Receiving::Mask: mask_ = word; break;
    case Receiving::Row: row_[word_index_] = word; break;
    case Receiving::Column: column_[word_index_] = word; break;
    case Receiving::Program: {
        const auto memory = unit_.code().bytes();
        std::memcpy(memory.data() + (program_address_ & (memory.size() - 1)), &word, sizeof(word));
        unit_.note_code_written();
        program_address_ += 4;
        break;
    }
    default: unpack_word(word); break;
    }

    ++word_index_;
    --words_left_;
}

bool Vif::receive_direct(u32 word) {
    const u32 lane = word_index_ % 4;

    if (lane == 3 && gif_output.connected() && gif_output.full()) {
        return false;
    }

    direct_quadword_.words[lane] = word;
    if (lane == 3 && gif_output.connected()) {
        // In a span, straight into the GIF while it takes PATH2 so, as stage 1 has PATH1.
        if (span_cycles_ != 0 && direct_to_gif && direct_to_gif(direct_quadword_)) {
            direct_unsent_ = true;
        } else {
            gif_output.try_push(direct_quadword_);
        }
    }

    ++word_index_;
    --words_left_;
    return true;
}

bool Vif::in_fill_cycle() const {
    return write_length() > cycle_length_ && unpack_cycle_ >= cycle_length_;
}

void Vif::begin_unpack(u32 command, u32 number, u32 immediate) {
    constexpr std::array<u32, 4> element_bits = {32, 16, 8, 5};

    const u32 writes = number != 0 ? number : 256;
    const u32 elements = bits(command, 1, 0);

    receiving_ = Receiving::Unpack;
    unpack_components_ = bits(command, 3, 2) + 1;
    unpack_element_bits_ = element_bits[elements];
    unpack_masked_ = bit(command, 4);
    unpack_unsigned_ = bit(immediate, 14);
    unpack_address_ = (immediate & ten_bits) + (bit(immediate, 15) ? tops_ : 0);
    unpack_writes_left_ = writes;
    unpack_cycle_ = 0;
    unpack_bytes_.clear();
    busy_until_ = std::max(word_time_, busy_until_) + unpack_begin;

    note_unpack(command, immediate);

    // When filling, only the first CL writes of each WL take data from the stream.
    u32 reads = writes;
    if (write_length() > cycle_length_) {
        reads = writes / write_length() * cycle_length_ +
                std::min(writes % write_length(), cycle_length_);
    }

    const u32 vector_bits =
        elements == elements_5551 ? 16 : unpack_components_ * unpack_element_bits_;
    words_left_ = (reads * vector_bits + 31) / 32;

    // With a CL of 0 nothing is read and every write fills, looking ahead as any fill does, at
    // the word after the code, which then goes on to be read as a code itself
    // (scripts/vif-unpack-probe's edges suite). In this quadword if there's one, or else from
    // the next when it comes, as finish_command() arranges.
    if (words_left_ == 0 && next_word_ + 1 < 4) {
        const u32 from = (next_word_ + 1) * 4;
        const auto* bytes = reinterpret_cast<const u8*>(words_.data()) + from;
        while (unpack_writes_left_ > 0 && in_fill_cycle() &&
               fill_vector(bytes, 0, quadword_size - from, static_cast<std::ptrdiff_t>(from))) {
        }
    }
}

// For the census: an UNPACK's format and options, with the cycle, mode and mask it runs under.
void Vif::note_unpack(u32 command, u32 immediate) const {
    const bool masked = bit(command, 4);
    u32 mask_kinds = 0; // Which of data, row, column and protect the mask asks for
    if (masked) {
        for (u32 i = 0; i < 16; ++i) {
            mask_kinds |= 1u << ((mask_ >> (2 * i)) & 3);
        }
    }
    const u32 cycle = cycle_length_ == write_length() ? 0 : cycle_length_ > write_length() ? 1 : 2;
    const u64 detail = u64{index_} << 40 | u64{bits(command, 4, 0)} | u64{bit(immediate, 14)} << 5 |
                       u64{bit(immediate, 15)} << 6 | u64{mode_} << 7 | u64{cycle} << 9 |
                       u64{mask_kinds} << 11;

    usage::note("vif.unpack", detail, [&] {
        constexpr std::array<const char*, 16> formats = {
            "S-32",  "S-16",  "S-8",  "S-?",  "V2-32", "V2-16", "V2-8", "V2-?",
            "V3-32", "V3-16", "V3-8", "V3-?", "V4-32", "V4-16", "V4-8", "V4-5",
        };
        constexpr std::array<const char*, 3> cycles = {"CL=WL", "CL>WL-skipping", "CL<WL-filling"};
        constexpr std::array<const char*, 4> modes = {"", " offset-mode", " difference-mode",
                                                      " mode-3"};
        std::string text = std::format("VIF{} UNPACK {}", index_, formats[bits(command, 3, 0)]);
        const u32 elements = bits(command, 1, 0);
        if (elements != 0 && elements != elements_5551) {
            text += bit(immediate, 14) ? " unsigned" : " signed";
        }
        if (bit(immediate, 15)) {
            text += " +TOPS";
        }
        text += std::format(" {}{}", cycles[cycle], modes[mode_]);
        if (masked) {
            text += " masked";
            constexpr std::array<const char*, 4> kinds = {" mask-data", " mask-row", " mask-column",
                                                          " mask-protect"};
            for (u32 i = 0; i < 4; ++i) {
                if ((mask_kinds >> i & 1) != 0) {
                    text += kinds[i];
                }
            }
        }
        return text;
    });
}

// The vectors to fill when the look-ahead wants the next quadword and the FIFO hasn't got it:
// a PS2's VIF doesn't wait, and fills from what it last read instead, the vector's last two
// elements where it read them as a pair and its last alone otherwise, decoded as any fill is.
// So behind a V3-32 that ends its quadword a filled vector is that vector's z and 0, and
// behind a V4-32 its z and w (experiments/2026-12-02/vif-fill/edge.py; only those two formats
// are measured starving, and the rest follow the same reading here).
void Vif::fill_starved() {
    const bool waiting = (receiving_ == Receiving::Unpack || fill_pending_) &&
                         unpack_writes_left_ > 0 && in_fill_cycle() && unpack_bytes_.empty();
    if (!waiting || unpack_element_bits_ == 5) {
        return;
    }
    const u32 element = unpack_element_bits_ / 8;
    const u32 back = unpack_components_ % 2 == 0 ? 2 * element : element;
    const auto* bytes = reinterpret_cast<const u8*>(words_.data()) + quadword_size - back;
    while (unpack_writes_left_ > 0 && in_fill_cycle()) {
        fill_vector(bytes, 0, back, static_cast<std::ptrdiff_t>(quadword_size - back));
    }
    fill_pending_ = false;
}

// The vectors an UNPACK left to fill, from the quadword just taken, from the word the VIF reads
// next, as the look-ahead would have seen it had it arrived with the data.
void Vif::fill_ahead() {
    const auto* bytes = reinterpret_cast<const u8*>(words_.data()) + next_word_ * 4;
    const std::size_t available = quadword_size - next_word_ * 4;
    while (unpack_writes_left_ > 0 && in_fill_cycle()) {
        if (!fill_vector(bytes, 0, available, static_cast<std::ptrdiff_t>(next_word_ * 4))) {
            break;
        }
    }
}

namespace {

u32 element_value(const u8* source, u32 bytes, bool is_unsigned) {
    u32 raw = 0;
    std::memcpy(&raw, source, bytes);
    if (bytes == 4 || is_unsigned) {
        return raw;
    }
    const u32 sign = 1u << (bytes * 8 - 1);
    return (raw ^ sign) - sign;
}

s64 floor_div(s64 value, s64 by) {
    return value >= 0 ? value / by : -((-value + by - 1) / by);
}

} // namespace

// A vector written without data while filling, as a PS2 writes it (scripts/vif-unpack-probe's
// fill suite, 209 of 211 vectors): the data at the next vector's start, not taken, decoded as a V2
// of the same element size, the element after the first only if it's in the same 64 bits of the
// transfer, else 0, and the two again; an S format's element everywhere; V4-5's next pixel. `bytes`
// holds what's arrived and the rest of the current quadword, `available` of them; `at` is where the
// next vector starts, and `start` where `bytes` starts relative to the current quadword. Returns
// false, writing nothing, when that data hasn't arrived.
bool Vif::fill_vector(const u8* bytes, std::size_t at, std::size_t available,
                      std::ptrdiff_t start) {
    if (unpack_element_bits_ == 5) {
        // V4-5's is the next pixel, decoded as it would be.
        if (at + 2 > available) {
            return false;
        }
        u16 pixel;
        std::memcpy(&pixel, bytes + at, sizeof(pixel));
        write_vector({bits(u32{pixel}, 4, 0) << 3, bits(u32{pixel}, 9, 5) << 3,
                      bits(u32{pixel}, 14, 10) << 3, bits(u32{pixel}, 15, 15) << 7},
                     true);
        return true;
    }
    const u32 element = unpack_element_bits_ / 8;
    if (at + element > available) {
        return false;
    }
    const u32 x = element_value(bytes + at, element, unpack_unsigned_);
    if (unpack_components_ == 1) {
        write_vector({x, x, x, x}, true);
        return true;
    }
    const s64 place = static_cast<s64>(start) + static_cast<s64>(at);
    u32 y = 0;
    if (floor_div(place, 8) == floor_div(place + element, 8)) {
        if (at + 2 * element > available) {
            return false;
        }
        y = element_value(bytes + at + element, element, unpack_unsigned_);
    }
    write_vector({x, y, x, y}, true);
    return true;
}

void Vif::unpack_word(u32 word) {
    unpack_bytes(reinterpret_cast<const u8*>(&word), sizeof(word), next_word_ * 4);
}

// New bytes after any left over from before, which a vector is at most 16 of: as many vectors as
// they make, and what's left kept for the next.
// Where a V3's fourth element is, for a vector at `offset` in unpack_bytes()'s buffer, whose new
// data, after `kept` bytes left from before, starts `position` bytes into the current quadword:
// the element after its third, if that's in the same 64 bits of the transfer as the third, as the
// VIF holds data 64 bits at a time; or null. The third element arrived with the new data, so it's
// in the current quadword, and so is anything in its 64 bits.
const u8* Vif::fourth_element(std::size_t offset, std::size_t kept, u32 position) const {
    const u32 element = unpack_element_bits_ / 8;
    if (unpack_components_ == 2) {
        // A V2's W is its Y when the two are in the same 64 bits of the transfer; any pointer
        // says so, as the decoder takes Y from the vector itself.
        const s64 x = s64{position} + static_cast<s64>(offset) - static_cast<s64>(kept);
        return floor_div(x, 8) == floor_div(x + element, 8)
                   ? reinterpret_cast<const u8*>(words_.data())
                   : nullptr;
    }
    if (unpack_components_ != 3) {
        return nullptr;
    }
    const s64 third =
        s64{position} + static_cast<s64>(offset + 2 * element) - static_cast<s64>(kept);
    if (third < 0 || third / 8 != (third + element) / 8) {
        return nullptr;
    }
    return reinterpret_cast<const u8*>(words_.data()) + third + element;
}

void Vif::unpack_bytes(const u8* data, std::size_t count, u32 position) {
    std::array<u8, 48> buffer;
    const std::size_t kept = unpack_bytes_.size();
    // Either may be empty, with no memory behind it, which memcpy mustn't be handed.
    std::ranges::copy(unpack_bytes_, buffer.begin());
    std::copy_n(data, count, buffer.begin() + static_cast<std::ptrdiff_t>(kept));
    const std::size_t total = kept + count;
    // The rest of the current quadword, which a filled vector looks at without taking.
    const std::size_t end = position + count;
    const std::size_t ahead = end < quadword_size ? quadword_size - end : 0;
    std::memcpy(buffer.data() + total, reinterpret_cast<const u8*>(words_.data()) + end, ahead);
    const std::ptrdiff_t start =
        static_cast<std::ptrdiff_t>(position) - static_cast<std::ptrdiff_t>(kept);

    const u32 size = unpack_element_bits_ == 5 ? 2 : unpack_components_ * unpack_element_bits_ / 8;
    std::size_t used = 0;

    // Most unpacks write every field as it comes, with no mask, no row added, and no filling.
    if (!unpack_masked_ && mode_ == 0 && unpack_element_bits_ != 5 &&
        write_length() <= cycle_length_) {
        used = unpack_plain(buffer.data(), (total / size), kept, position) * size;
    }
    while (unpack_writes_left_ > 0) {
        if (in_fill_cycle()) {
            if (!fill_vector(buffer.data(), used, total + ahead, start)) {
                break;
            }
            continue;
        }
        if (total - used < size) {
            break;
        }
        unpack_vector(buffer.data() + used, fourth_element(used, kept, position));
        used += size;
    }
    unpack_bytes_.assign(buffer.begin() + static_cast<std::ptrdiff_t>(used),
                         buffer.begin() + static_cast<std::ptrdiff_t>(total));
}

namespace {

// One element, extended as the UNPACK asks.
template <u32 bytes, bool is_unsigned> u32 element_at(const u8* source) {
    if constexpr (bytes == 4) {
        u32 raw;
        std::memcpy(&raw, source, 4);
        return raw;
    } else if constexpr (bytes == 2) {
        u16 raw;
        std::memcpy(&raw, source, 2);
        return is_unsigned ? u32{raw} : static_cast<u32>(static_cast<s32>(static_cast<s16>(raw)));
    } else {
        return is_unsigned ? u32{source[0]}
                           : static_cast<u32>(static_cast<s32>(static_cast<s8>(source[0])));
    }
}

// One vector's fields, as unpack_vector() makes them, for one element size and count. What a
// PS2 writes to the fields a vector hasn't got was measured with scripts/vif-unpack-probe: a V2's
// z is its x, and its w its y when the two are in the same 64 bits of the transfer, which `fourth`
// says by not being null, and 0 otherwise (only V2-32's can be apart). A V3's w is the next
// element of the data when that's in the same 64 bits of the transfer as its third, and 0
// otherwise; `fourth` is where that element is, or null.
template <u32 bytes, u32 components, bool is_unsigned>
void decode_vector(const u8* source, std::array<u32, 4>& fields, const u8* fourth) {
    for (u32 i = 0; i < components; ++i) {
        fields[i] = element_at<bytes, is_unsigned>(source + i * bytes);
    }
    if constexpr (components == 1) {
        fields = {fields[0], fields[0], fields[0], fields[0]};
    } else if constexpr (components == 2) {
        fields[2] = fields[0];
        fields[3] = fourth != nullptr ? fields[1] : 0;
    } else if constexpr (components == 3) {
        fields[3] = fourth != nullptr ? element_at<bytes, is_unsigned>(fourth) : 0;
    }
}

using Decoder = void (*)(const u8*, std::array<u32, 4>&, const u8*);

template <u32 bytes, bool is_unsigned> constexpr std::array<Decoder, 4> decoders_of() {
    return {&decode_vector<bytes, 1, is_unsigned>, &decode_vector<bytes, 2, is_unsigned>,
            &decode_vector<bytes, 3, is_unsigned>, &decode_vector<bytes, 4, is_unsigned>};
}

// By element size, 32, 16 or 8 bits, then signedness, then components.
constexpr std::array<std::array<std::array<Decoder, 4>, 2>, 3> decoders = {{
    {decoders_of<4, false>(), decoders_of<4, true>()},
    {decoders_of<2, false>(), decoders_of<2, true>()},
    {decoders_of<1, false>(), decoders_of<1, true>()},
}};

} // namespace

// Up to `vectors` whole vectors, written as they are, as unpack_vector() and write_vector()
// would without a mask, a mode or filling. Returns how many.
std::size_t Vif::unpack_plain(const u8* data, std::size_t vectors, std::size_t kept, u32 position) {
    const u32 size_index = unpack_element_bits_ == 32 ? 0 : unpack_element_bits_ == 16 ? 1 : 2;
    const Decoder decode = decoders[size_index][unpack_unsigned_ ? 1 : 0][unpack_components_ - 1];
    const u32 size = unpack_components_ * unpack_element_bits_ / 8;
    const auto memory = unit_.data().bytes();
    const u32 wrap = static_cast<u32>(memory.size() - 1);
    const u32 skip = cycle_length_ > write_length() ? cycle_length_ - write_length() : 0;

    const std::size_t count = std::min<std::size_t>(vectors, unpack_writes_left_);
    std::array<u32, 4> fields;
    for (std::size_t i = 0; i < count; ++i) {
        decode(data + i * size, fields, fourth_element(i * size, kept, position));
        time_write();
        std::memcpy(memory.data() + (unpack_address_ * quadword_size & wrap), fields.data(), 16);
        ++unpack_cycle_;
        if (unpack_cycle_ == write_length()) {
            unpack_address_ += skip;
            unpack_cycle_ = 0;
        }
        ++unpack_address_;
    }
    unpack_writes_left_ -= static_cast<u32>(count);
    return count;
}

// An UNPACK done in one piece, for a span (docs/granularity.md, B6): its code is the word in
// hand, and if all its data is in the FIFO behind it, with no DMA tag between, every vector is
// decoded and written straight from there, and VIF1 is left as the words one by one would
// leave it. Only the plain kinds, which are nearly all of them: no mask, nothing to fill, not
// V4-5, the data written as it is or with the row added, and no interrupt after. Returns the
// words taken, code and data, or 0 for anything else, which goes the usual way.
u32 Vif::unpack_whole(u32 room) {
    constexpr std::array<u32, 4> element_bits = {32, 16, 8, 5};
    const u32 word = words_[next_word_];
    const u32 command = bits(word, 30, 24);
    const u32 number = bits(word, 23, 16);
    const u32 immediate = bits(word, 15, 0);
    const u32 writes = number != 0 ? number : 256;
    const u32 elements = bits(command, 1, 0);
    const u32 components = bits(command, 3, 2) + 1;
    if (bit(word, 31) || bit(command, 4) || elements == elements_5551 ||
        (mode_ != 0 && mode_ != mode_offset) || write_length() == 0 ||
        write_length() > cycle_length_) {
        return 0;
    }
    const u32 element = element_bits[elements] / 8;
    const u32 size = components * element;
    const u32 data_words = (writes * size * 8 + 31) / 32;
    const u32 total = 1 + data_words;
    if (total > room) {
        return 0;
    }

    // The code, its data, and the rest of the quadword the data ends in, which a V3's fourth
    // field may look at: all of it must have arrived.
    const u32 lanes = next_word_ + total;
    const u32 more = (lanes + 3) / 4 - 1; // Quadwords behind the one in hand
    if (more > input.size()) {
        return 0;
    }
    for (u32 ahead = 0; ahead < more; ++ahead) {
        if (input.peek_marked(ahead)) {
            return 0;
        }
    }
    whole_.resize(std::size_t{more + 1} * 4);
    std::memcpy(whole_.data(), words_.data(), sizeof(words_));
    for (u32 ahead = 0; ahead < more; ++ahead) {
        std::memcpy(whole_.data() + std::size_t{ahead + 1} * 4, input.peek(ahead).words.data(),
                    quadword_size);
    }

    // As execute() begins any code.
    code_ = word;
    interrupt_after_ = false;
    words_left_ = 0;
    word_index_ = 0;
    begin_unpack(command, number, immediate);

    const u32 size_index = element == 4 ? 0 : element == 2 ? 1 : 2;
    const Decoder decode = decoders[size_index][unpack_unsigned_ ? 1 : 0][components - 1];
    const auto memory = unit_.data().bytes();
    const u32 wrap = static_cast<u32>(memory.size() - 1);
    const u32 skip = cycle_length_ - write_length();
    const u8* bytes = reinterpret_cast<const u8*>(whole_.data());
    const u32 first = (next_word_ + 1) * 4; // Where the data starts, in bytes from the quadword's
    std::array<u32, 4> fields;
    for (u32 i = 0; i < writes; ++i) {
        const u32 at = first + i * size;
        // A V2's fourth field is its second, and a V3's the element after its third, where
        // the two are in the same 64 bits of the transfer; nothing otherwise.
        const u8* fourth = nullptr;
        if (components == 2 && at / 8 == (at + element) / 8) {
            fourth = bytes;
        } else if (components == 3) {
            const u32 third = at + 2 * element;
            if (third / 8 == (third + element) / 8) {
                fourth = bytes + third + element;
            }
        }
        decode(bytes + at, fields, fourth);
        if (mode_ == mode_offset) {
            for (u32 field = 0; field < 4; ++field) {
                fields[field] += row_[field];
            }
        }
        std::memcpy(memory.data() + (unpack_address_ * quadword_size & wrap), fields.data(), 16);
        ++unpack_cycle_;
        if (unpack_cycle_ == write_length()) {
            unpack_address_ += skip;
            unpack_cycle_ = 0;
        }
        ++unpack_address_;
    }
    unpack_writes_left_ = 0;
    word_index_ = data_words;
    words_left_ = 0;
    busy_until_ += writes * write_time;
    finish_command();

    // The quadwords it was in are taken, and the one it ends in is in hand.
    for (u32 ahead = 0; ahead < more; ++ahead) {
        words_ = input.try_pop()->words;
    }
    next_word_ = lanes - more * 4;
    return total;
}

void Vif::unpack_vector(const u8* source, const u8* fourth) {
    std::array<u32, 4> fields{};

    if (unpack_element_bits_ == 5) {
        u16 pixel;
        std::memcpy(&pixel, source, sizeof(pixel));
        fields = {bits(u32{pixel}, 4, 0) << 3, bits(u32{pixel}, 9, 5) << 3,
                  bits(u32{pixel}, 14, 10) << 3, bits(u32{pixel}, 15, 15) << 7};
    } else {
        const u32 size_index = unpack_element_bits_ == 32 ? 0 : unpack_element_bits_ == 16 ? 1 : 2;
        decoders[size_index][unpack_unsigned_ ? 1 : 0][unpack_components_ - 1](source, fields,
                                                                               fourth);
    }

    write_vector(fields, true);
}

void Vif::write_vector(const std::array<u32, 4>& given, bool has_data) {
    time_write();
    const auto memory = unit_.data().bytes();
    const u32 offset = unpack_address_ * quadword_size & static_cast<u32>(memory.size() - 1);
    const u32 mask_row_index = std::min(unpack_cycle_, u32{3});

    std::array<u32, 4> value;
    std::memcpy(value.data(), memory.data() + offset, sizeof(value));

    std::array<u32, 4> choices{};
    for (u32 field = 0; field < 4; ++field) {
        choices[field] =
            unpack_masked_ ? (mask_ >> ((mask_row_index * 4 + field) * 2)) & 3 : u32{0};
    }

    // V4-5 goes in two halves, x with y and z with w: a mask that puts the row or the column in x
    // leaves y 0, and the same for z and w; data or protection there leaves it be. Offset mode
    // adds nothing to it, and difference mode keeps it in the row, as mode 3 does, but not where
    // a field is protected (scripts/vif-unpack-probe's cycles, modes and leftovers suites).
    std::array<u32, 4> source = given;
    u32 mode = mode_;
    if (unpack_element_bits_ == 5) {
        if (choices[0] == mask_row || choices[0] == mask_column) {
            source[1] = 0;
        }
        if (choices[2] == mask_row || choices[2] == mask_column) {
            source[3] = 0;
        }
        mode = mode_ == mode_offset ? 0 : mode_ == mode_accumulate ? mode_keep : mode_;
    }

    for (u32 field = 0; field < 4; ++field) {
        const u32 choice = choices[field];

        if (choice == mask_protect) {
            // Mode 3 keeps the data in the row even where memory is protected.
            if (mode_ == mode_keep && has_data) {
                row_[field] = source[field];
            }
            continue;
        }
        if (choice == mask_row || !has_data) {
            value[field] = row_[field];
        } else if (choice == mask_column) {
            value[field] = column_[mask_row_index];
        } else if (mode == mode_offset) {
            value[field] = source[field] + row_[field];
        } else if (mode == mode_accumulate) {
            row_[field] += source[field];
            value[field] = row_[field];
        } else if (mode == mode_keep) {
            // Mode 3 writes the data as it is, and keeps it in the row; a mask's row or column
            // leaves the row alone (scripts/vif-unpack-probe's modes suite).
            row_[field] = source[field];
            value[field] = source[field];
        } else {
            value[field] = source[field];
        }
    }

    std::memcpy(memory.data() + offset, value.data(), sizeof(value));

    --unpack_writes_left_;
    ++unpack_cycle_;

    if (unpack_cycle_ == write_length()) {
        // With skipping, the rest of the cycle leaves memory alone.
        unpack_address_ += cycle_length_ > write_length() ? cycle_length_ - write_length() : 0;
        unpack_cycle_ = 0;
    }
    ++unpack_address_;
}

void Vif::reset() {
    next_word_ = 4;
    unpack_writes_left_ = 0; // NUM reads 0 after a reset
    fill_pending_ = false;
    receiving_ = Receiving::Command;
    words_left_ = 0;
    interrupt_after_ = false;
    interrupt_stall_ = false;
    interrupt_flag_ = false;
    code_error_ = false;
    force_break_ = false;
    mark_flag_ = false;
    double_buffer_ = false;
    while (input.connected() && input.try_pop()) {
    }
    feed_ = {};
}

u128 Vif::read(u32 address, unsigned) {
    u128 value{};

    if (address >= fifo_address(index_)) {
        return value;
    }

    const u32 offset = address - register_address(index_);

    if (offset >= reg_row && offset < reg_row + 0x40) {
        value.words[0] = row_[(offset - reg_row) / 0x10];
        return value;
    }
    if (offset >= reg_column && offset < reg_column + 0x40) {
        value.words[0] = column_[(offset - reg_column) / 0x10];
        return value;
    }

    switch (offset) {
    case reg_stat: {
        // A PS2's VIF holds two quadwords ahead of the one it's decoding, outside the FIFO's
        // count. Stalled after an interrupt, it reads as decoding the next code.
        const u32 queued = input.connected() ? static_cast<u32>(input.size()) : 0;
        const u32 vps = interrupt_stall_ || code_error_    ? stat_decoding
                        : receiving_ != Receiving::Command ? stat_waiting_for_data
                                                           : 0;
        value.words[0] =
            vps | (core_.running() ? stat_vu_running : 0) | (mark_flag_ ? stat_mark : 0) |
            (double_buffer_ ? stat_double_buffer : 0) | (force_break_ ? stat_force_break : 0) |
            (interrupt_stall_ ? stat_interrupt_stall : 0) | (interrupt_flag_ ? stat_interrupt : 0) |
            (code_error_ ? stat_code_error : 0) |
            ((queued - std::min<u32>(queued, 2)) << stat_fifo_count_shift);
        break;
    }
    case reg_err: value.words[0] = error_mask_; break;
    case reg_mark: value.words[0] = mark_; break;
    case reg_cycle: value.words[0] = cycle_length_ | (write_length_ << 8); break;
    case reg_mode: value.words[0] = mode_; break;
    // VIF1's goes to 256, which an UNPACK of 0 leaves here with no data behind it; VIF0's has
    // 8 bits, and reads 0 then (the edges suite).
    case reg_num:
        value.words[0] = index_ == 1 ? unpack_writes_left_ : unpack_writes_left_ & 0xFF;
        break;
    case reg_mask: value.words[0] = mask_; break;
    case reg_code: value.words[0] = code_; break;
    case reg_itops: value.words[0] = itops_; break;
    case reg_itop: value.words[0] = itop_; break;
    case reg_base: value.words[0] = base_; break;
    case reg_ofst: value.words[0] = offset_; break;
    case reg_tops: value.words[0] = tops_; break;
    case reg_top: value.words[0] = top_; break;
    default: break;
    }
    return value;
}

void Vif::write(u32 address, unsigned, u128 value) {
    if (address >= fifo_address(index_)) {
        if (fifo_output.connected() && !fifo_output.try_push(value) && warned_(address)) {
            logging::warn("vif", "write to a full FIFO dropped");
        }
        return;
    }

    const u32 written = value.words[0];

    switch (address - register_address(index_)) {
    case reg_fbrst:
        if ((written & fbrst_reset) != 0) {
            reset();
        }
        if ((written & fbrst_force_break) != 0) {
            force_break_ = true;
        }
        if ((written & fbrst_stall_cancel) != 0) {
            force_break_ = false;
            interrupt_stall_ = false;
            interrupt_flag_ = false;
            code_error_ = false;
            wake();
        }
        break;
    case reg_err: error_mask_ = written; break;
    case reg_mark:
        mark_ = written;
        mark_flag_ = false;
        break;
    default: break;
    }
}
