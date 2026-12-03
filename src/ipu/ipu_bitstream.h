#pragma once

#include "common/state_archive.h"
#include "common/types.h"

#include <deque>
#include <optional>

// The IPU's view of its input: a stream of bits, most significant first within each byte, with the
// bytes in memory order. A skip may run past the data received so far, and takes effect as more
// arrives.
class IpuBitstream {
public:
    void serialize(StateArchive& archive) { archive(bytes_, bit_position_, consumed_); }

    void feed(const u128& quadword);
    void clear();
    // The word a PS2's IPU_CMD and IPU_TOP show once the stream is emptied, by a reset or a
    // BCLR: the stream is taken 64 bits at a time, and it is the first 32 of the 64 two on
    // from those being read, or of the last 64 fed where the data ends sooner
    // (experiments/2026-12-02/ipu-chain/stale.c). Nothing, with no such data held.
    std::optional<u32> held_word() const;

    // Bits that can be read now.
    u32 available() const;
    // The next `count` bits, up to 32, which must be available.
    u32 peek(u32 count) const { return peek_at(0, count); }
    // The same, starting `offset` bits ahead.
    u32 peek_at(u32 offset, u32 count) const;
    void skip(u32 count);

    // Bits consumed from the current quadword.
    u32 quadword_position() const { return consumed_ % quadword_bits; }

    static constexpr u32 quadword_bits = 128;

private:
    static constexpr u32 pair_bits = 64;

    void drop_read();

    std::deque<u8> bytes_;
    u32 bit_position_ = 0;
    u32 consumed_ = 0;
};
