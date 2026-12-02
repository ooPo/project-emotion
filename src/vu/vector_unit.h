#pragma once

#include "bus/bus.h"
#include "common/state_archive.h"
#include "common/types.h"
#include "vu/vu_arithmetic.h"

#include <array>
#include <functional>

using VuVector = std::array<u32, 4>; // X, Y, Z and W, as raw floats

// Everything a program can see in a vector unit's registers.
struct VuRegisters {
    VuRegisters() { reset(); }

    void reset();

    std::array<VuVector, 32> vf; // VF00 always reads as (0, 0, 0, 1)
    std::array<u16, 16> vi;      // VI00 always reads as 0
    VuVector acc;
    u32 q;
    u32 p;
    u32 i;
    u32 r;
    u32 status;
    u32 mac;
    u32 clipping;
    u32 tpc;

    // Timing rather than registers, kept here where compiled code reaches them, and left alone by
    // a reset: pairs run so far, and the flags as each of the last eight left them, which the flag
    // tests read four cycles late. Each is stamped with its pair's cycle plus one, so zero is
    // empty, and goes at its stamp's place in the ring.
    struct FlagSnapshot {
        u64 stamp = 0;
        u32 mac = 0;
        u32 status = 0;
        u32 clipping = 0;
        u32 unused[3] = {};
    };
    static_assert(sizeof(FlagSnapshot) == 32);
    u64 cycle = 0;
    std::array<FlagSnapshot, 8> flag_history{};

    // The cycle a pair must reach to read each field of each VF, X first, and each VI, without
    // waiting: a result is ready four cycles after its instruction issues. See vu_hazards.h.
    std::array<std::array<u64, 4>, 32> vf_ready{};
    std::array<u64, 16> vi_ready{};
};

struct VuConfig {
    u32 code_size;
    u32 data_size;

    static constexpr VuConfig vu0() { return {4 * 1024, 4 * 1024}; }
    static constexpr VuConfig vu1() { return {16 * 1024, 16 * 1024}; }
};

// One vector unit. VU0 and VU1 share all of this, and differ only by their config and their
// connections.
class VectorUnit {
public:
    void serialize(StateArchive& archive) {
        archive(registers_, code_, data_);
        if (archive.loading()) {
            note_code_written();
        }
    }

    explicit VectorUnit(VuConfig config) : code_{config.code_size}, data_{config.data_size} {}

    // Counts writes to the code memory, for compiled blocks linked to each other to see that
    // the code they were compiled from may have changed. Every writer but the EE's direct
    // mapping of VU0's calls this: VIF's MPG, VU1's port, and loading a state.
    void note_code_written() { ++code_writes_; }
    const u64* code_writes() const { return &code_writes_; }

    VuRegisters& registers() { return registers_; }
    Memory& code() { return code_; }
    Memory& data() { return data_; }

    void write_float(u32 reg, const VuVector& value);
    void write_integer(u32 reg, u16 value);

    void reset() { registers_.reset(); }

private:
    VuRegisters registers_;
    Memory code_;
    Memory data_;
    u64 code_writes_ = 0;
};

// VU1's code memory as the EE reaches it from another domain, counting its writes.
class VuCodePort : public MemoryPort {
public:
    VuCodePort(VectorUnit& unit, u32 base) : MemoryPort{unit.code(), base}, unit_{unit} {}

    void write(u32 address, unsigned bytes, u128 value) override {
        MemoryPort::write(address, bytes, value);
        unit_.note_code_written();
    }

private:
    VectorUnit& unit_;
};

// Both units, with the control registers they share. The EE reaches these through COP2.
// VU0's data memory, in quadwords, holds VU1's registers from here: VF, VI, then the controls.
inline constexpr u32 vu0_window_start = 0x400;
inline constexpr u32 vu0_window_size = 0x40;

class VectorUnits {
public:
    void serialize(StateArchive& archive) { archive(vu0_, vu1_, fbrst_, cmsar0_, cmsar1_); }

    static constexpr u32 vu0_code_address = 0x11000000;
    static constexpr u32 vu0_data_address = 0x11004000;
    static constexpr u32 vu1_code_address = 0x11008000;
    static constexpr u32 vu1_data_address = 0x1100C000;

    VectorUnit& vu0() { return vu0_; }
    VectorUnit& vu1() { return vu1_; }

    // Control registers, numbered as CTC2 and CFC2 number them.
    // `pc` is the address of the EE's CFC2 or CTC2 and `now` its cycle: a reset through FBRST
    // shows late, by the EE's count of instructions.
    u32 read_control(u32 reg, u32 pc = 0, u64 now = 0);
    void write_control(u32 reg, u32 value, u32 pc = 0, u64 now = 0);
    // A control register past VI that CFC2 reads, or CTC2 writes, as plain memory, with nothing
    // else to it, for a JIT to reach directly; null for the rest.
    u32* plain_control(u32 reg, bool write);

    // VU0's data space, by quadword address and lane. Past its memory, a window holds VU1's
    // registers.
    u32 read_vu0_data(u32 quadword, u32 lane);
    void write_vu0_data(u32 quadword, u32 lane, u32 value);

    // Runs a COP2 macro instruction, and returns false for one that isn't implemented yet.
    bool execute_macro(u32 raw);

    // A macro instruction decoded as VU0's arithmetic, if that's what execute_macro() would run
    // it as, so a JIT can decode it once. `run` is null for any other.
    static VuUpperOp decode_macro_arithmetic(u32 raw);

    // The condition that BC2 tests: whether VU0 is running.
    bool vu0_busy() const { return busy && busy(0); }

    // The cores that run microprograms, by unit index and byte address.
    std::function<void(u32 unit, u32 address)> on_start;
    std::function<bool(u32 unit)> busy;
    // Whether VIF0 is working through a transfer, for VPU_STAT.
    std::function<bool()> vif0_working;
    // Brings the units up to the EE's time. COP2 reaches them without the bus, which does this
    // for every other device, so whatever starts a program or reads VPU_STAT calls it first.
    std::function<void()> catch_up;
    // Runs VU0's microprogram to its end, for an instruction that waits for it.
    std::function<void()> finish_vu0;
    void wait_for_vu0() {
        if (finish_vu0 && vu0_busy()) {
            finish_vu0();
        }
    }

    void map(Bus& bus);

    // For VU1 in another domain. The EE reads VU1's registers, and whether it's running, through
    // `synchronize`, which runs what it's given with VU1's domain standing at the EE's time. Its
    // changes go out through the rest, to reach VU1 as messages.
    struct Vu1Changes {
        std::function<void(const std::function<void()>&)> synchronize;
        std::function<void(u32 quadword, u32 lane, u32 value)> write_window;
        std::function<void(u32 address)> start;
        std::function<void()> reset;
    };
    void share_vu1(Vu1Changes changes) {
        vu1_changes_ = std::move(changes);
        vu1_shared_ = true;
    }

    // A write through VU0's window into VU1's registers, as it lands in VU1.
    void write_vu1_window(u32 quadword, u32 lane, u32 value) {
        write_vu1_window(vu1_.registers(), quadword, lane, value);
    }

private:
    bool vu1_busy();
    u32 read_vu1_window(u32 quadword, u32 lane);
    void write_vu1_window(VuRegisters& registers, u32 quadword, u32 lane, u32 value);

    VectorUnit vu0_{VuConfig::vu0()};
    VectorUnit vu1_{VuConfig::vu1()};
    u32 fbrst_ = 0;
    // The enables a reset has cleared that the EE still reads as written, and for which of
    // its instructions. Not kept in a saved state: it lasts five instructions.
    u32 fbrst_late_ = 0;
    u32 fbrst_written_at_ = 0;
    u32 fbrst_late_until_ = 0;
    u64 fbrst_written_cycle_ = 0;
    u32 cmsar0_ = 0;
    u32 cmsar1_ = 0;

    bool vu1_shared_ = false;
    Vu1Changes vu1_changes_;
};
