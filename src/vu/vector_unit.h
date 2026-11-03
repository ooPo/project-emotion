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
    void serialize(StateArchive& archive) { archive(registers_, code_, data_); }

    explicit VectorUnit(VuConfig config) : code_{config.code_size}, data_{config.data_size} {}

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
};

// Both units, with the control registers they share. The EE reaches these through COP2.
class VectorUnits {
public:
    void serialize(StateArchive& archive) {
        archive(vu0_, vu1_, fbrst_, cmsar0_, cmsar1_, vu1_view_, vu1_running_view_);
    }

    static constexpr u32 vu0_code_address = 0x11000000;
    static constexpr u32 vu0_data_address = 0x11004000;
    static constexpr u32 vu1_code_address = 0x11008000;
    static constexpr u32 vu1_data_address = 0x1100C000;

    VectorUnit& vu0() { return vu0_; }
    VectorUnit& vu1() { return vu1_; }

    // Control registers, numbered as CTC2 and CFC2 number them.
    u32 read_control(u32 reg);
    void write_control(u32 reg, u32 value);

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

    void map(Bus& bus);

    // For VU1 in another domain. The EE then sees VU1's registers, and whether it's running, as
    // they were at the last boundary, and its own changes go out through these, to reach VU1 at
    // the next.
    struct Vu1Changes {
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

    // Takes the view the EE sees, at a boundary.
    void update_vu1_view(bool running) {
        vu1_view_ = vu1_.registers();
        vu1_running_view_ = running;
    }

private:
    bool vu1_busy();
    void write_vu1_window(VuRegisters& registers, u32 quadword, u32 lane, u32 value);

    VectorUnit vu0_{VuConfig::vu0()};
    VectorUnit vu1_{VuConfig::vu1()};
    u32 fbrst_ = 0;
    u32 cmsar0_ = 0;
    u32 cmsar1_ = 0;

    bool vu1_shared_ = false;
    Vu1Changes vu1_changes_;
    VuRegisters vu1_view_;
    bool vu1_running_view_ = false;
};
