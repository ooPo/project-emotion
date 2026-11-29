#include "ee/ee_poll_skip.h"

#include "ee/ee_exceptions.h"
#include "ee/ee_interpreter.h"

#include <algorithm>
#include <cstring>

bool pollable_register(u32 address) {
    const bool timer_count = address == 0x10000000 || address == 0x10000800 ||
                             address == 0x10001000 || address == 0x10001800;
    return timer_count || address == 0x1000F000 || address == 0x1000F010 ||
           (address >= 0x1000F200 && address < 0x1000F250) ||
           (address >= 0x1000F520 && address < 0x1000F5A0) ||
           (address >= 0x10008000 && address < 0x1000E070) || address == 0x10003020 ||
           address == 0x10003800 || address == 0x10003C00 || address == 0x12001000;
}

std::optional<EeTranslation> EePollSkip::translate(EeState& state, u32 address, EeAccess access,
                                                   u32& hint) {
    const auto translation = translate_ee(state, address, access, hint);
    if (!translation) {
        return std::nullopt;
    }
    return *translation;
}

// Looks for a poll loop around the load at `executing`, or remembers what it found last time.
std::optional<EePollLoop> EePollSkip::find(EeState& state, u32 executing) {
    const auto host_of = [&](u32 address) -> const u8* {
        const auto translation = translate(state, address, EeAccess::Fetch, fetch_hint_);
        return translation && !translation->scratchpad ? bus_.host(translation->address) : nullptr;
    };
    const auto fetch = [&](u32 address) -> std::optional<u32> {
        const u8* host = host_of(address);
        if (host == nullptr) {
            return std::nullopt;
        }
        u32 word;
        std::memcpy(&word, host, sizeof(word));
        return word;
    };

    // The search looks no further than 64 bytes either side of the load. Those words come from
    // one page of plain memory, or the answer isn't kept.
    constexpr u32 reach = 64;
    const u32 first = executing - reach;
    Answer answer;
    constexpr auto window_bytes = static_cast<u32>(sizeof(answer.words));
    const bool one_page = (first >> 12) == ((first + window_bytes - 1) >> 12) && first < executing;
    const u8* host = one_page ? host_of(first) : nullptr;
    if (host == nullptr) {
        return find_ee_poll_loop(executing, fetch);
    }

    std::memcpy(answer.words.data(), host, window_bytes);
    if (const auto found = answers_.find(executing);
        found != answers_.end() && found->second.words == answer.words) {
        return found->second.loop;
    }

    constexpr std::size_t most_answers = 4096;
    if (answers_.size() >= most_answers) {
        answers_.clear();
    }
    answer.loop = find_ee_poll_loop(executing, fetch);
    return answers_.insert_or_assign(executing, answer).first->second.loop;
}

void EePollSkip::read_status(EeState& state, u32 executing) {
    if (loop_ || no_loop_at_ == executing) {
        return;
    }

    auto loop = find(state, executing);
    if (!loop && follow_calls_) {
        // Or a loop that asks through a call, which returns to the branch that closes it.
        loop = find_ee_call_poll_loop(executing, state.gpr[31].words[0], [&](u32 address) {
            const auto translation = translate(state, address, EeAccess::Fetch, fetch_hint_);
            const u8* host =
                translation && !translation->scratchpad ? bus_.host(translation->address) : nullptr;
            std::optional<u32> word;
            if (host != nullptr) {
                word.emplace();
                std::memcpy(&*word, host, sizeof(u32));
            }
            return word;
        });
    }
    if (!loop) {
        no_loop_at_ = executing;
        return;
    }
    const auto stable = [&](const EePollLoop::Load& load) {
        const u32 address =
            load.address.value_or(state.gpr[load.base].words[0] + static_cast<u32>(load.offset));
        const auto translation = translate(state, address, EeAccess::Load, data_hint_);
        return translation && (translation->scratchpad || bus_.host(translation->address) ||
                               pollable_register(translation->address));
    };

    if (std::ranges::all_of(loop->loads, stable)) {
        loop_ = ArmedLoop{loop->start, loop->branch, loop->loads.size()};
        callee_start_ = loop->callee_end != 0 ? loop->callee_start : 1;
        callee_end_ = loop->callee_end;
        reads_.clear();
        reads_at_arm_ = remote_reads_ ? remote_reads_() : 0;
    }
}

// At an armed loop's branch: going round again would only read the same again until an event
// runs, which happens between slices, so the rest of the slice is spent at once.
void EePollSkip::branched(EeInterpreter& interpreter, EeState& state, u32 branch_address) {
    if (!loop_ || loop_->branch != branch_address) {
        return;
    }
    known_.reset();
    if (state.in_delay_slot && state.next_pc == loop_->start) {
        wake_at_ = next_change(state, reads_);
        interpreter.skip_rest(0);
        polled_remote_ = remote_reads_ && remote_reads_() != reads_at_arm_;
        ++skips_;
        if (reads_.size() == loop_->loads) {
            known_ = KnownPoll{loop_->start, loop_->branch, reads_, polled_remote_};
        }
    }
    loop_.reset();
}

// The earliest a pass's reads would answer differently with only time passing, at a timer's next
// tick, or never.
u64 EePollSkip::next_change(EeState& state, const std::vector<Read>& reads) {
    u64 earliest = IoDevice::never;
    for (const Read& read : reads) {
        const auto translation = translate(state, read.address, EeAccess::Load, data_hint_);
        if (translation && !translation->scratchpad) {
            earliest = std::min(earliest, bus_.next_change(translation->address));
        }
    }
    return earliest;
}

// A load as the poll loop would make it, without its side effects. Poll loops only read memory
// and status registers, which reading doesn't change.
std::optional<u64> EePollSkip::peek(EeState& state, u32 address, u32 bytes) {
    const auto translation = translate(state, address, EeAccess::Load, data_hint_);
    if (!translation) {
        return std::nullopt;
    }
    if (translation->scratchpad) {
        u64 value = 0;
        std::memcpy(&value, state.scratchpad.data() + translation->address, bytes);
        return value;
    }
    switch (bytes) {
    case 1: return bus_.read<u8>(translation->address);
    case 2: return bus_.read<u16>(translation->address);
    case 4: return bus_.read<u32>(translation->address);
    case 8: return bus_.read<u64>(translation->address);
    default: return std::nullopt;
    }
}

bool EePollSkip::start_run(EeInterpreter& interpreter, EeState& state, bool may_skip) {
    polled_remote_ = false;
    wake_at_ = IoDevice::never;
    no_loop_at_.reset();
    if (!known_ || !may_skip || state.stall != 0) {
        return false;
    }
    const KnownPoll& known = *known_;
    // Reading another domain a few cycles early, at the pass's start rather than its load, could
    // change what it answers and when the EE looks again, so such a loop runs its pass.
    if (known.remote) {
        known_.reset();
        return false;
    }
    if (!state.in_delay_slot || state.pc != known.branch + 4 || state.next_pc != known.start ||
        ee_interrupt_pending(state)) {
        known_.reset();
        return false;
    }

    // The pass would run the delay slot, then the loop up to its branch, ticking each, and
    // its loads would wait as they did; it must get that far without Count reaching Compare.
    const u32 instructions = 1 + (known.branch - known.start) / 4 + 1;
    u32 accelerated_line = state.accelerated_line;
    u32 waits = 0;
    for (const Read& read : known.reads) {
        const auto translation = translate(state, read.address, EeAccess::Load, data_hint_);
        if (translation && !translation->scratchpad) {
            waits += interpreter.load_wait(*translation, accelerated_line);
        }
    }
    const u32 pass = instructions + waits;
    const u32 until_compare = state.cop0[cop0::compare] - state.cop0[cop0::count] - 1;
    if (until_compare < pass) {
        known_.reset();
        return false;
    }
    const u64 reads_before = remote_reads_ ? remote_reads_() : 0;
    for (const Read& read : known.reads) {
        if (peek(state, read.address, read.bytes) != read.value) {
            known_.reset();
            return false;
        }
    }
    // Reading a device can change the budget, so this comes after.
    if (interpreter.remaining_cycles() < pass) {
        known_.reset();
        return false;
    }

    for (u32 i = 0; i < instructions; ++i) {
        tick_ee_cycle(state);
    }
    advance_ee_cycles(state, waits);
    state.accelerated_line = accelerated_line;
    wake_at_ = next_change(state, known.reads);
    interpreter.skip_rest(pass); // The pass counts as run
    ++skips_;
    ++known_skips_;
    polled_remote_ = remote_reads_ && remote_reads_() != reads_before;
    return true;
}

void EePollSkip::serialize(StateArchive& archive) {
    bool armed = loop_.has_value();
    ArmedLoop loop = loop_.value_or(ArmedLoop{});
    archive(armed, loop.start, loop.branch, loop.loads, reads_, reads_at_arm_);
    loop_ = armed ? std::optional{loop} : std::nullopt;
    if (archive.loading()) {
        callee_start_ = 1;
        callee_end_ = 0;
    }
}

void EePollSkip::serialize_none(StateArchive& archive) {
    bool armed = false;
    ArmedLoop loop{};
    std::vector<Read> reads;
    u64 reads_at_arm = 0;
    archive(armed, loop.start, loop.branch, loop.loads, reads, reads_at_arm);
}
