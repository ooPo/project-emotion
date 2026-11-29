#pragma once

#include "bus/bus.h"
#include "common/state_archive.h"
#include "common/types.h"
#include "ee/ee_engine.h"
#include "ee/ee_mmu.h"
#include "ee/ee_poll_loop.h"
#include "ee/ee_state.h"

#include <array>
#include <optional>
#include <unordered_map>
#include <vector>

class EeInterpreter;

// Skips loops that poll a status register, a shortcut of the playable emulator's, not the
// reference's (docs/layers.md). A loop such as
//
//     loop: lw   v0, 0(v1)     ; INTC_STAT
//           andi v0, v0, 4
//           beqz v0, loop
//
// only reads the same again until an event runs, which happens between time slices, so once it
// goes round, the rest of the slice is spent at once. The interpreter tells it what runs, through
// the calls below, and it ends the interpreter's run when the loop goes round.
class EePollSkip {
public:
    explicit EePollSkip(Bus& bus) : bus_{bus} {}

    // At the start of a run. If `may_skip`, skips the rest of the slice at once if the run starts
    // where a poll loop was just skipped, and every load it makes would read what the last pass
    // did, so that the pass would go the same way again. Returns whether it did.
    bool start_run(EeInterpreter& interpreter, EeState& state, bool may_skip);
    // Before each instruction: a loop is only armed while it's running.
    void fetched(u32 address) {
        if (loop_ && (address < loop_->start || address > loop_->branch + 4) &&
            (address < callee_start_ || address > callee_end_)) {
            loop_.reset();
        }
    }
    // A load at `executing` read a status register that only changes when an event runs, so it
    // may be a poll loop's.
    void read_status(EeState& state, u32 executing);
    // Every load's value, which the armed loop's next pass must read again to go the same way.
    void loaded(u32 address, u32 bytes, u64 value) {
        if (loop_) {
            reads_.push_back({address, bytes, value});
        }
    }
    // A branch at `branch_address` has just run; if the armed loop goes round, the rest of the
    // run is skipped.
    void branched(EeInterpreter& interpreter, EeState& state, u32 branch_address);

    // Whether a loop is armed, which the interpreter must run until it goes round or leaves.
    bool armed() const { return loop_.has_value(); }
    // Whether the pass that ended the last run read another domain, where a change can't wake it.
    bool polled_remote() const { return polled_remote_; }
    // When the pass that ended the last run would read differently with only time passing, as
    // at a timer's next tick, in ticks, or IoDevice::never: the EE wakes by then.
    u64 wake_at() const { return wake_at_; }
    void watch_remote_reads(EeEngine::ReadCount count) { remote_reads_ = std::move(count); }
    // The realtime machine's licence: loops that ask through a call (find_ee_call_poll_loop)
    // are skipped too. Where such a loop leaves depends on where a pass was when the wait
    // ended, by a few cycles, which the playable machine's frames show.
    void follow_calls(bool follow) { follow_calls_ = follow; }

    // A pass can span runs, so the armed loop goes into saved states.
    void serialize(StateArchive& archive);
    // The same record, for an interpreter with no poll skipping: nothing armed.
    static void serialize_none(StateArchive& archive);

    EeEngine::Counts counts() const {
        return {{"poll loops skipped", skips_}, {"of them without a pass", known_skips_}};
    }

private:
    struct ArmedLoop {
        u32 start;
        u32 branch;
        u64 loads;
    };
    // What the armed loop's pass has read, and, once it goes round, the loop it was. A skipped
    // pass leaves the next run in the branch's delay slot.
    struct Read {
        u32 address;
        u32 bytes;
        u64 value;
    };
    struct KnownPoll {
        u32 start;
        u32 branch;
        std::vector<Read> reads;
        bool remote; // It read another domain, where when it reads matters
    };

    std::optional<EePollLoop> find(EeState& state, u32 executing);
    std::optional<u64> peek(EeState& state, u32 address, u32 bytes);
    u64 next_change(EeState& state, const std::vector<Read>& reads);
    std::optional<EeTranslation> translate(EeState& state, u32 address, EeAccess access, u32& hint);

    Bus& bus_;
    std::optional<ArmedLoop> loop_;
    // The routine an armed loop calls, if it waits through a call; not saved, so a loop armed
    // when a state was taken is dropped at the call and found again on its next pass.
    bool follow_calls_ = false;
    u32 callee_start_ = 1;
    u32 callee_end_ = 0;
    std::vector<Read> reads_;
    std::optional<KnownPoll> known_;
    EeEngine::ReadCount remote_reads_;
    u64 reads_at_arm_ = 0;       // The count when the armed loop's pass began
    bool polled_remote_ = false; // Whether the pass that ended the run read another domain
    u64 wake_at_ = IoDevice::never;
    u64 skips_ = 0;
    u64 known_skips_ = 0;
    u32 fetch_hint_ = 0;
    u32 data_hint_ = 0;

    // What find_ee_poll_loop() said about each load, with the words it could have looked at,
    // since a loop is looked for again each time it comes round. While those words stay the
    // same, so does the answer, whatever the addresses map to.
    struct Answer {
        std::array<u32, 34> words;
        std::optional<EePollLoop> loop;
    };
    std::unordered_map<u32, Answer> answers_;

    // A load with no poll loop around it, for the rest of the run, so that a loop that counts
    // as it polls isn't looked at on every pass. That answer comes from the code alone, so
    // remembering it can't change what happens, wherever a run stops. A loop whose loads aren't
    // stable just now is looked at again each time.
    std::optional<u32> no_loop_at_;
};

// Registers a poll loop can be skipped on, which reading doesn't change: status registers that
// only change when an event runs (the INTC's, SIF's, DMAC's, GIF's and VIFs', and the GS's CSR),
// and the timers' counts, which change with time but at known ticks, up to which a loop is
// skipped (IoDevice::next_change()). A FIFO's reads take data, so none is here.
bool pollable_register(u32 address);
