#include "iop/memory_card.h"

#include <algorithm>
#include <array>
#include <numeric>

namespace {

constexpr u8 acknowledge = 0x2B;

constexpr u8 cmd_probe = 0x11;
constexpr u8 cmd_write_erase_end = 0x12;
constexpr u8 cmd_set_erase_address = 0x21;
constexpr u8 cmd_set_write_address = 0x22;
constexpr u8 cmd_set_read_address = 0x23;
constexpr u8 cmd_get_specs = 0x26;
constexpr u8 cmd_set_terminator = 0x27;
constexpr u8 cmd_get_terminator = 0x28;
constexpr u8 cmd_write_data = 0x42;
constexpr u8 cmd_read_data = 0x43;
constexpr u8 cmd_detect_ps1 = 0x52;
constexpr u8 cmd_read_write_end = 0x81;
constexpr u8 cmd_erase_block = 0x82;
constexpr u8 cmd_auth = 0xF0;
constexpr u8 cmd_auth_reset = 0xF3;
constexpr u8 cmd_auth_end = 0xF7;
constexpr u8 cmd_boot = 0xBF; // Games send this at startup. PCSX2 answers it like a probe.

constexpr u8 xor_bytes(std::span<const u8> bytes) {
    return std::accumulate(bytes.begin(), bytes.end(), u8{0},
                           [](u8 total, u8 byte) { return static_cast<u8>(total ^ byte); });
}

// In these authentication steps the card sends data, and in the others it only acknowledges. This
// list and every reply layout come from reading SECRMAN.
constexpr bool auth_step_sends_data(u8 step) {
    constexpr std::array<u8, 6> steps{0x01, 0x02, 0x04, 0x0F, 0x11, 0x13};
    return std::ranges::find(steps, step) != steps.end();
}

} // namespace

void MemoryCard::insert(std::span<const u8> image) {
    insert_blank();
    std::ranges::copy(image.first(std::min<std::size_t>(image.size(), image_size)), image_.begin());
}

// The acknowledge and terminator close a reply, and an error would put 0x66 in the last byte. A
// reply carrying data has the acknowledge ahead of the data instead, and the data's checksum where
// the acknowledge would be.
void MemoryCard::exchange(std::span<const u8> command, std::span<u8> reply) {
    if (command.size() < 2) {
        return;
    }

    // While the command's bytes go out, the line rests at 0xFF, as a PS2 shows
    // (scripts/iop-probe).
    std::ranges::fill(reply, u8{0xFF});
    reply[reply.size() - 2] = acknowledge;
    reply.back() = terminator_;

    switch (command[1]) {
    case cmd_probe:
    case cmd_write_erase_end:
    case cmd_detect_ps1:
    case cmd_read_write_end:
    case cmd_boot:
    case cmd_auth_reset:
    case cmd_auth_end: break;
    case cmd_set_erase_address:
    case cmd_set_write_address:
    case cmd_set_read_address:
        page_ = u32{command[2]} | (u32{command[3]} << 8) | (u32{command[4]} << 16) |
                (u32{command[5]} << 24);
        address_ = (page_ % pages) * (page_size + ecc_size);
        break;
    case cmd_get_specs: write_specs(reply); break;
    case cmd_set_terminator:
        // The reply already ends with the new terminator.
        terminator_ = command[2];
        reply.back() = terminator_;
        break;
    case cmd_get_terminator:
        // The acknowledge comes right after the command, then the terminator twice.
        if (reply.size() >= 5) {
            reply[2] = acknowledge;
            reply[3] = terminator_;
        }
        break;
    case cmd_write_data: write_data(command); break;
    case cmd_read_data: read_data(command, reply); break;
    case cmd_erase_block: erase_block(); break;
    case cmd_auth:
        if (auth_step_sends_data(command[2])) {
            close_data(reply, reply.size() - 10);
        }
        break;
    default:
        if (warned_(command[1])) {
            logging::warn("memory card", "unknown command {:#04x}, {} bytes", command[1],
                          command.size());
        }
        break;
    }
}

void MemoryCard::close_data(std::span<u8> reply, std::size_t data_offset) {
    reply[data_offset - 1] = acknowledge;
    reply[reply.size() - 2] = xor_bytes(reply.subspan(data_offset, reply.size() - 2 - data_offset));
}

void MemoryCard::write_specs(std::span<u8> reply) const {
    constexpr std::size_t size = 8;

    if (reply.size() < size + 3) {
        return;
    }

    const std::size_t at = reply.size() - 2 - size;
    reply[at] = page_size & 0xFF;
    reply[at + 1] = page_size >> 8;
    reply[at + 2] = pages_per_block & 0xFF;
    reply[at + 3] = pages_per_block >> 8;
    reply[at + 4] = pages & 0xFF;
    reply[at + 5] = (pages >> 8) & 0xFF;
    reply[at + 6] = (pages >> 16) & 0xFF;
    reply[at + 7] = pages >> 24;
    close_data(reply, at);
}

void MemoryCard::read_data(std::span<const u8> command, std::span<u8> reply) {
    const std::size_t length = command[2];
    if (reply.size() < length + 3) {
        return;
    }

    const std::size_t at = reply.size() - 2 - length;
    for (u8& byte : reply.subspan(at, length)) {
        byte = image_[address_ % image_size];
        ++address_;
    }
    close_data(reply, at);
}

void MemoryCard::write_data(std::span<const u8> command) {
    constexpr std::size_t data_offset = 3;

    const std::size_t length = command[2];
    if (command.size() < data_offset + length) {
        return;
    }

    for (const u8 byte : command.subspan(data_offset, length)) {
        image_[address_ % image_size] = byte;
        ++address_;
    }
}

void MemoryCard::erase_block() {
    const std::size_t start = std::size_t{page_ % pages} * (page_size + ecc_size);
    const std::size_t size = std::size_t{pages_per_block} * (page_size + ecc_size);

    const auto block = std::span{image_}.subspan(start, std::min(size, image_.size() - start));
    std::ranges::fill(block, u8{0xFF});
}
