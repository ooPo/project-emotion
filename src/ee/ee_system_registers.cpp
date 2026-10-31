#include "ee/ee_system_registers.h"

#include "common/bits.h"

namespace {

constexpr u32 console_output = 0x1000F180;
constexpr u32 d_enabler = 0x1000F520;
constexpr u32 d_enablew = 0x1000F590;
constexpr u32 mch_ricm = 0x1000F430;
constexpr u32 mch_drd = 0x1000F440;

constexpr u32 rdram_devices = 2; // Two chips make up the 32 MB of a retail console

constexpr u32 sa_serial_device_id = 0x21;
constexpr u32 sa_device_info = 0x23;
constexpr u32 sa_device_config = 0x24;
constexpr u32 sa_echo = 0x40;

constexpr u32 serial_address(u32 command) {
    return bits(command, 27, 16);
}

constexpr u32 serial_operation(u32 command) {
    return bits(command, 9, 6);
}

} // namespace

u128 EeBootStatusRegisters::read(u32 address, unsigned) {
    constexpr u32 status_address = base_address + 6;
    constexpr u32 status_cycle = 3;

    u128 value{};
    if (address == status_address) {
        status_ = (status_ + 1) % status_cycle;
        value.words[0] = status_;
    }
    return value;
}

u32 EeSystemRegisters::read_rdram_response() {
    if (serial_operation(rdram_command_) != 0) {
        return 0;
    }

    switch (serial_address(rdram_command_)) {
    case sa_serial_device_id:
        if (rdram_devices_found_ < rdram_devices) {
            ++rdram_devices_found_;
            return 0x1F;
        }
        return 0;
    case sa_device_info: return 0x0D0D;
    case sa_device_config: return 0x0090;
    case sa_echo: return rdram_command_ & 0x1F;
    default: return 0;
    }
}

void EeSystemRegisters::write_rdram_command(u32 value) {
    constexpr u32 serial_init = 1;

    if (serial_address(value) == sa_serial_device_id && serial_operation(value) == serial_init &&
        !bit(rdram_data_, 7)) {
        rdram_devices_found_ = 0;
    }
    rdram_command_ = value & 0x7FFFFFFF;
}

void EeSystemRegisters::write_console(char character) {
    if (character == '\n') {
        logging::info("console", "{}", console_line_);
        console_line_.clear();
    } else if (character != '\r') {
        console_line_ += character;
    }
}

u128 EeSystemRegisters::read(u32 address, unsigned bytes) {
    u128 value{};

    if (address >= Sif::ee_base && address < Sif::ee_end) {
        value.words[0] = sif_.read(address - Sif::ee_base);
        return value;
    }

    switch (address) {
    case EeIntc::stat_address:
    case EeIntc::mask_address: return intc_.read(address, bytes);
    case d_enabler: value.words[0] = dma_enable_; break;
    case mch_ricm: break;
    case mch_drd: value.words[0] = read_rdram_response(); break;
    default:
        if (warned_(address)) {
            logging::warn("system", "unknown register read at {:#010x}", address);
        }
        break;
    }
    return value;
}

void EeSystemRegisters::write(u32 address, unsigned bytes, u128 value) {
    if (address >= Sif::ee_base && address < Sif::ee_end) {
        sif_.write_from_ee(address - Sif::ee_base, value.words[0]);
        return;
    }

    switch (address) {
    case EeIntc::stat_address:
    case EeIntc::mask_address: intc_.write(address, bytes, value); break;
    case console_output: write_console(static_cast<char>(value.bytes[0])); break;
    case d_enablew: dma_enable_ = value.words[0]; break;
    case mch_ricm: write_rdram_command(value.words[0]); break;
    case mch_drd: rdram_data_ = value.words[0]; break;
    default:
        if (warned_(address)) {
            logging::warn("system", "unknown register write at {:#010x}", address);
        }
        break;
    }
}
