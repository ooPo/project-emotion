#include "iop/pad.h"

#include <algorithm>
#include <cstddef>
#include <initializer_list>

namespace {

constexpr u8 mode_digital = 0x41;
constexpr u8 mode_analog = 0x73;
constexpr u8 mode_pressure = 0x79;
constexpr u8 mode_config = 0xF3;

constexpr u8 reply_hi_z = 0xFF;
constexpr u8 reply_ready = 0x5A;
constexpr u8 pressure_full = 0xFF;
constexpr u8 model_dualshock2 = 3;

constexpr std::size_t header_size = 3;
constexpr std::size_t buttons_size = 2;

constexpr u8 cmd_query_mask = 0x41;
constexpr u8 cmd_read_data = 0x42;
constexpr u8 cmd_config = 0x43;
constexpr u8 cmd_set_mode = 0x44;
constexpr u8 cmd_query_model = 0x45;
constexpr u8 cmd_query_act = 0x46;
constexpr u8 cmd_query_comb = 0x47;
constexpr u8 cmd_query_mode = 0x4C;
constexpr u8 cmd_set_pressures = 0x4F;
// Sent in configuration mode by PADMAN's setup: 0x40 once for each pressure button after 0x4F,
// and 0x4D to map the motors. A pad that answers neither looks broken to it, and Gran Turismo 4
// retried the whole setup and then ignored every button.
constexpr u8 cmd_set_vref = 0x40;
constexpr u8 cmd_map_motors = 0x4D;
// Commands no driver is known to send, with what a DualShock 2 answers to them in config mode.
constexpr u8 cmd_unknown_48 = 0x48;
constexpr u8 cmd_unknown_4e = 0x4E; // As 0x41

// How many bytes a pad answers: a read's in each mode, and anything in config mode.
constexpr u32 answer_digital = 5;
constexpr u32 answer_analog = 9;
constexpr u32 answer_pressure = 21;
constexpr u32 answer_config = 9;
constexpr u32 answer_ignored = 2;

// Copies a fixed reply after the header, as far as the command is long.
void write_body(std::span<u8> reply, std::initializer_list<u8> body) {
    if (reply.size() > header_size) {
        std::ranges::copy_n(
            body.begin(),
            static_cast<std::ptrdiff_t>(std::min(body.size(), reply.size() - header_size)),
            reply.begin() + header_size);
    }
}

} // namespace

void Pad::set_button(Button button, bool pressed) {
    const u16 mask = static_cast<u16>(1u << static_cast<u32>(button));
    buttons_ = pressed ? buttons_ & ~mask : buttons_ | mask;
}

u8 Pad::mode_byte() const {
    if (config_) {
        return mode_config;
    }
    if (!analog_) {
        return mode_digital;
    }
    return pressures_ ? mode_pressure : mode_analog;
}

void Pad::set_stick(Stick stick, u8 x, u8 y) {
    const auto first = static_cast<std::size_t>(stick);

    sticks_[first] = x;
    sticks_[first + 1] = y;
}

void Pad::write_buttons(std::span<u8> reply) const {
    const std::array<u8, 2> state = {static_cast<u8>(buttons_), static_cast<u8>(buttons_ >> 8)};
    std::size_t at = header_size;

    for (const u8 byte : state) {
        if (at < reply.size()) {
            reply[at++] = byte;
        }
    }
    if (!analog_) {
        return;
    }
    for (std::size_t i = 0; i < sticks_.size() && at < reply.size(); ++i) {
        reply[at++] = sticks_[i];
    }
    if (!pressures_) {
        return;
    }

    // The twelve pressure bytes run in a different order from the button bits.
    constexpr std::array<Button, 12> order = {
        Button::Right, Button::Left,   Button::Up, Button::Down, Button::Triangle, Button::Circle,
        Button::Cross, Button::Square, Button::L1, Button::R1,   Button::L2,       Button::R2,
    };
    for (const Button button : order) {
        if (at < reply.size()) {
            const bool held = (buttons_ & (1u << static_cast<u32>(button))) == 0;
            reply[at++] = held ? pressure_full : 0;
        }
    }
}

u32 Pad::exchange(std::span<const u8> command, std::span<u8> reply) {
    std::ranges::fill(reply, reply_hi_z);

    // A transfer too short for a whole header still gets each of its bytes answered.
    if (command.size() < header_size) {
        if (reply.size() > 1) {
            reply[1] = mode_byte();
        }
        return static_cast<u32>(command.size());
    }

    const u8 op = command[1];
    const u8 argument = command.size() > header_size ? command[header_size] : u8{0};
    const bool config_only = op != cmd_read_data && op != cmd_config;

    // A config command outside config mode gets only the mode byte back.
    reply[1] = mode_byte();
    if (config_only && !config_) {
        return answer_ignored;
    }

    const u32 answered = config_      ? answer_config
                         : !analog_   ? answer_digital
                         : pressures_ ? answer_pressure
                                      : answer_analog;
    std::fill(reply.begin() + 2, reply.begin() + std::min<std::size_t>(answered, reply.size()), 0);
    reply[2] = reply_ready;

    switch (op) {
    case cmd_read_data: write_buttons(reply); break;
    case cmd_config:
        if (!config_) {
            write_buttons(reply);
        }
        config_ = argument == 1;
        break;
    case cmd_query_mask:
    case cmd_unknown_4e:
        if (analog_) {
            write_body(reply, {0xFF, 0xFF, 0x03, 0x00, 0x00, reply_ready});
        }
        break;
    case cmd_unknown_48: write_body(reply, {0x00, 0x00, 0x00, 0x00, 0x01, 0x00}); break;
    case cmd_set_mode:
        analog_ = argument == 1;
        pressures_ = pressures_ && analog_;
        break;
    case cmd_query_model:
        write_body(reply,
                   {model_dualshock2, 0x02, static_cast<u8>(analog_ ? 1 : 0), 0x02, 0x01, 0x00});
        break;
    case cmd_query_act:
        if (argument == 0) {
            write_body(reply, {0x00, 0x00, 0x01, 0x02, 0x00, 0x0A});
        } else {
            write_body(reply, {0x00, 0x00, 0x01, 0x01, 0x01, 0x14});
        }
        break;
    case cmd_query_comb: write_body(reply, {0x00, 0x00, 0x02, 0x00, 0x01, 0x00}); break;
    case cmd_query_mode:
        write_body(reply, {0x00, 0x00, 0x00, static_cast<u8>(argument == 0 ? 4 : 7), 0x00, 0x00});
        break;
    case cmd_set_vref: write_body(reply, {0x00, 0x00, 0x02, 0x00, 0x00, reply_ready}); break;
    case cmd_map_motors: write_body(reply, {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}); break;
    case cmd_set_pressures:
        pressures_ = true;
        analog_ = true;
        write_body(reply, {0x00, 0x00, 0x00, 0x00, 0x00, reply_ready});
        break;
    default: break;
    }
    return answered;
}
