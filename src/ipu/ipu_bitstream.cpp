#include "ipu/ipu_bitstream.h"

#include <cassert>

void IpuBitstream::feed(const u128& quadword) {
    bytes_.insert(bytes_.end(), quadword.bytes.begin(), quadword.bytes.end());
    while (bit_position_ >= 8 && !bytes_.empty()) {
        bytes_.pop_front();
        bit_position_ -= 8;
    }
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
    while (bit_position_ >= 8 && !bytes_.empty()) {
        bytes_.pop_front();
        bit_position_ -= 8;
    }
}
