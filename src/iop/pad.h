#pragma once

#include "common/types.h"

#include <array>
#include <span>

// A DualShock 2 on the far end of SIO2. It exchanges one byte for each byte sent, and its replies
// depend on a small state: digital or analog, whether pressures are on, and config mode.
class Pad {
public:
    // Bit positions in the two button bytes of a poll, which are active low.
    enum class Button : u32 {
        Select = 0,
        L3 = 1,
        R3 = 2,
        Start = 3,
        Up = 4,
        Right = 5,
        Down = 6,
        Left = 7,
        L2 = 8,
        R2 = 9,
        L1 = 10,
        R1 = 11,
        Triangle = 12,
        Circle = 13,
        Cross = 14,
        Square = 15,
    };

    void set_button(Button button, bool pressed);

    // `reply` is as long as `command`, whose first byte is the peripheral byte.
    void exchange(std::span<const u8> command, std::span<u8> reply);

private:
    u8 mode_byte() const;
    void write_buttons(std::span<u8> reply) const;

    u16 buttons_ = 0xFFFF;
    bool analog_ = false;
    bool pressures_ = false;
    bool config_ = false;
};
