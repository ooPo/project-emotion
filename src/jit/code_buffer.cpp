#include "jit/code_buffer.h"

#include "jit/ir_x64.h"

#include <sys/mman.h>

#include <array>
#include <cstring>
#include <new>
#include <utility>

// libgcc's unwinder learns about generated code from these.
extern "C" void __register_frame(void* eh_frame);
extern "C" void __deregister_frame(void* eh_frame);

namespace ir {

namespace {

// Little-endian writers for the unwind tables.
void put(std::vector<u8>& out, u64 value, int bytes) {
    for (int i = 0; i < bytes; ++i) {
        out.push_back(static_cast<u8>(value >> (i * 8)));
    }
}
void put_uleb(std::vector<u8>& out, u32 value) {
    do {
        u8 byte = value & 0x7F;
        value >>= 7;
        if (value != 0) {
            byte |= 0x80;
        }
        out.push_back(byte);
    } while (value != 0);
}
void pad_record(std::vector<u8>& out, std::size_t start) {
    while ((out.size() - start) % 8 != 0) {
        out.push_back(0); // DW_CFA_nop
    }
    const auto length = static_cast<u32>(out.size() - start - 4);
    std::memcpy(out.data() + start, &length, sizeof(length));
}

// The frame every block runs in, as the routines set it up: a CIE describing it, and one FDE
// covering `size` bytes of code from `start`.
std::vector<u8> unwind_info(const u8* start, std::size_t size) {
    std::vector<u8> out;
    const std::size_t cie = out.size();
    put(out, 0, 4); // Length, filled in later
    put(out, 0, 4); // CIE id
    out.push_back(1);
    out.insert(out.end(), {'z', 'R', 0});
#if defined(__aarch64__)
    // X29 and X30 then X19 to X24 in the 64 bytes at the top, and the blocks' room below them.
    put_uleb(out, 4);    // Code alignment
    out.push_back(0x78); // Data alignment, -8
    put_uleb(out, 30);   // The return address is in X30
    put_uleb(out, 1);    // Augmentation data length
    out.push_back(0);    // Addresses are absolute
    out.push_back(0x0C); // DW_CFA_def_cfa: SP + the frame
    put_uleb(out, 31);
    put_uleb(out, 64 + routines_room_a64);
    // DW_CFA_offset for each saved register, in units of 8 below the CFA.
    constexpr std::array<std::pair<u8, u8>, 8> saved{
        {{29, 8}, {30, 7}, {19, 6}, {20, 5}, {21, 4}, {22, 3}, {23, 2}, {24, 1}}};
#else
    put_uleb(out, 1);    // Code alignment
    out.push_back(0x78); // Data alignment, -8
    put_uleb(out, 16);   // The return address is in "register" 16, RIP
    put_uleb(out, 1);    // Augmentation data length
    out.push_back(0);    // Addresses are absolute
    out.push_back(0x0C); // DW_CFA_def_cfa: RSP + the frame
    put_uleb(out, 7);
    // The return address, six pushes and 8 + frame_bytes below them.
    put_uleb(out, 64 + frame_bytes);
    // DW_CFA_offset for each saved register, in units of 8 below the CFA: RIP, then RBX, RBP
    // and R12 to R15, as the routines push them.
    constexpr std::array<std::pair<u8, u8>, 7> saved{
        {{16, 1}, {3, 2}, {6, 3}, {12, 4}, {13, 5}, {14, 6}, {15, 7}}};
#endif
    for (const auto& [dwarf, slot] : saved) {
        out.push_back(static_cast<u8>(0x80 | dwarf));
        put_uleb(out, slot);
    }
    pad_record(out, cie);

    const std::size_t fde = out.size();
    put(out, 0, 4);
    put(out, fde + 4 - cie, 4); // Back to the CIE
    put(out, reinterpret_cast<u64>(start), 8);
    put(out, size, 8);
    put_uleb(out, 0);
    pad_record(out, fde);

    put(out, 0, 4); // The end
    return out;
}

} // namespace

CodeBuffer::CodeBuffer(std::size_t size) {
    void* memory = mmap(nullptr, size, PROT_READ | PROT_WRITE | PROT_EXEC,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED) {
        throw std::bad_alloc{};
    }
    memory_ = {static_cast<u8*>(memory), size};
}

CodeBuffer::~CodeBuffer() {
    if (!unwind_info_.empty()) {
        __deregister_frame(unwind_info_.data());
    }
    munmap(memory_.data(), memory_.size());
}

void CodeBuffer::start_blocks(std::size_t offset) {
    flush(memory_.data(), offset);
    blocks_start_ = (offset + 15) & ~std::size_t{15};
    used_ = blocks_start_;
    unwind_info_ = unwind_info(memory_.data() + blocks_start_, memory_.size() - blocks_start_);
    __register_frame(unwind_info_.data());
}

const u8* CodeBuffer::place(std::size_t bytes) {
    const u8* at = memory_.data() + used_;
    flush(at, bytes);
    used_ = (used_ + bytes + 15) & ~std::size_t{15};
    return at;
}

void CodeBuffer::flush(const u8* code, std::size_t size) {
#if defined(__aarch64__)
    auto* begin = const_cast<char*>(reinterpret_cast<const char*>(code));
    __builtin___clear_cache(begin, begin + size);
#else
    (void)code;
    (void)size;
#endif
}

} // namespace ir
