#include "ipu/ipu_bitstream.h"

#include <cassert>

void IpuBitstream::feed(const u128& quadword) {
    bytes_.insert(bytes_.end(), quadword.bytes.begin(), quadword.bytes.end());
    drop_read();
}

// Bytes read are dropped 64 bits at a time, and the last 64 kept: what a PS2's registers show
// once the stream is emptied can lie behind where it had read to (see `held_word`).
void IpuBitstream::drop_read() {
    while (bit_position_ >= 2 * pair_bits && bytes_.size() >= pair_bits / 8) {
        bytes_.erase(bytes_.begin(), bytes_.begin() + pair_bits / 8);
        bit_position_ -= pair_bits;
    }
}

std::optional<u32> IpuBitstream::held_word() const {
    const s32 held = static_cast<s32>(bytes_.size()) * 8;
    const s32 pair = static_cast<s32>(bit_position_ - consumed_ % pair_bits);
    s32 at = pair + 2 * static_cast<s32>(pair_bits);

    if (at + 32 > held) {
        at = held - static_cast<s32>(pair_bits);
    }
    if (at < 0 || at + 32 > held || bit_position_ < consumed_ % pair_bits) {
        return std::nullopt;
    }
    u32 value = 0;
    for (s32 byte = at / 8; byte < at / 8 + 4; ++byte) {
        value = value << 8 | bytes_[static_cast<std::size_t>(byte)];
    }
    return value;
}

void IpuBitstream::clear() {
    bytes_.clear();
    bit_position_ = 0;
    consumed_ = 0;
}

u32 IpuBitstream::available() const {
    const u32 held = static_cast<u32>(bytes_.size()) * 8;

    return held > bit_position_ ? held - bit_position_ : 0;
}

u32 IpuBitstream::peek_at(u32 offset, u32 count) const {
    assert(count <= 32 && offset + count <= available());

    u64 value = 0;
    const u32 first = bit_position_ + offset;

    for (u32 bit = first; bit < first + count; ++bit) {
        value = value << 1 | ((bytes_[bit / 8] >> (7 - bit % 8)) & 1);
    }
    return static_cast<u32>(value);
}

void IpuBitstream::skip(u32 count) {
    bit_position_ += count;
    consumed_ += count;
    drop_read();
}
