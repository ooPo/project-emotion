#pragma once

#include "bus/bus.h"
#include "common/state_archive.h"
#include "common/types.h"
#include "iop/iop_timing.h"
#include "sim/process.h"

#include <algorithm>
#include <array>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

// Thrown for IOP behaviour the emulator can't handle yet.
class IopFault : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

namespace iop_cop0 {

inline constexpr unsigned bad_vaddr = 8;
inline constexpr unsigned status = 12;
inline constexpr unsigned cause = 13;
inline constexpr unsigned epc = 14;
inline constexpr unsigned prid = 15;

inline constexpr u32 status_interrupt_enable = 1u << 0;
inline constexpr u32 status_isolate_cache = 1u << 16;
inline constexpr u32 status_bev = 1u << 22;

inline constexpr u32 interrupt_mask = 0xFF00;
inline constexpr u32 cause_hardware_interrupt = 1u << 10;
inline constexpr u32 cause_bd = 1u << 31;

// The BIOS runs on both CPUs, and takes the IOP path for anything below 0x59. The exact value is
// from memory of PCSX2.
inline constexpr u32 prid_value = 0x1F;

} // namespace iop_cop0

// Everything software can see in the IOP core.
struct IopState {
    IopState() { reset(); }

    void reset();

    void jump_to(u32 address) {
        pc = address;
        next_pc = address + 4;
        in_delay_slot = false;
    }

    std::array<u32, 32> gpr;
    u32 hi;
    u32 lo;
    u32 pc;
    u32 next_pc;
    bool in_delay_slot;

    // A load's result reaches its register one instruction late.
    u32 pending_load_register;
    u32 pending_load_value;

    std::array<u32, 32> cop0;
};

// Executes R3000A instructions one at a time, each costing a cycle and the waits IopTiming
// charges, as measured.
class IopInterpreter {
public:
    void serialize(StateArchive& archive) {
        archive(written_register_, arriving_register_, arriving_value_, timing_, owed_cycles_);
    }

    // Called before an instruction at a watched address, compared without the segment bits.
    // Watching only some addresses keeps the rest at full speed, idle loops included.
    // A hook may move the IOP on, as --console-takes-writes does past the BIOS's console write.
    using WatchHook = std::function<void(IopState&)>;

    // Called when a module calls another through an import stub. Returning true means the call was
    // answered, so it returns to its caller without running the real function.
    using ImportHook = std::function<bool(IopState&, std::string_view module, u32 index)>;

    explicit IopInterpreter(Bus& bus) : bus_{bus} {}

    // Whether instructions cost what IopTiming says, as both machines have them, or a cycle each,
    // for tests of what instructions do.
    void use_timing(bool timed) { timed_ = timed; }

    u64 run(IopState& state, u64 max_cycles);
    // Whether the last run ended in an idle loop.
    bool ended_idle() const { return ended_idle_; }
    // How much of the last run an idle loop skipped, rather than ran.
    u64 skipped_cycles() const { return skipped_cycles_; }
    u64 take_elapsed_cycles();
    u64 elapsed_cycles() const { return elapsed_cycles_; } // Not yet taken
    void set_remaining_cycles(u64 cycles) { remaining_cycles_ = cycles; }
    void watch(std::vector<u32> addresses, WatchHook hook) {
        watched_ = std::move(addresses);
        watch_hook_ = std::move(hook);
    }
    void set_import_hook(ImportHook hook) { import_hook_ = std::move(hook); }

private:
    void step(IopState& state);
    void charge(u32 cycles);
    void run_import_hook(IopState& state, u32 address, u32 index);
    void note_import(IopState& state, u32 table, const char* library, u32 index);
    void skip_idle_loop(IopState& state, u32 jump_address);
    void execute(IopState& state, u32 raw, u32 address);
    void write_register(IopState& state, u32 reg, u32 value);

    template <class T> T load(IopState& state, u32 address);
    template <class T> void store(IopState& state, u32 address, T value);

    u32 load_merge_base(const IopState& state, u32 reg) const;

    Bus& bus_;
    bool watched(u32 address) const {
        return std::ranges::find(watched_, address & 0x1FFFFFFF) != watched_.end();
    }

    std::vector<u32> watched_;
    WatchHook watch_hook_;
    ImportHook import_hook_;
    u64 elapsed_cycles_ = 0;
    u64 skipped_cycles_ = 0;
    u64 remaining_cycles_ = 0;
    bool ended_idle_ = false;
    u32 written_register_ = 0;
    u32 arriving_register_ = 0;
    u32 arriving_value_ = 0;
    IopTiming timing_;
    bool timed_ = true;
    // Waits charged beyond the last run's budget, which the next run spends first.
    u64 owed_cycles_ = 0;
};

class Iop : public Process {
public:
    void serialize(StateArchive& archive) { archive(state_, interpreter_); }

    Iop(Scheduler& scheduler, Bus& bus);

    IopState& state() { return state_; }

    void set_interrupt_line(bool asserted);
    void watch(std::vector<u32> addresses, IopInterpreter::WatchHook hook) {
        interpreter_.watch(std::move(addresses), std::move(hook));
    }
    void set_import_hook(IopInterpreter::ImportHook hook) {
        interpreter_.set_import_hook(std::move(hook));
    }

    // These bring guest time up to date around a device access, like the EE's.
    void catch_up();
    void update_budget();

    // The running instruction's time, where now() may still be where the run began. It doesn't
    // depend on where runs stop, as now() does between device accesses.
    Tick exact_time() const { return now() + interpreter_.elapsed_cycles() * ticks_per_iop_cycle; }

private:
    void main() override;
    void limit_lowered() override;

    IopState state_;
    IopInterpreter interpreter_;
};
