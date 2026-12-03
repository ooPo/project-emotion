#include "ipu/ipu_macroblock.h"

#include "ipu/ipu_tables.h"

#include <algorithm>
#include <memory>
#include <vector>

namespace {

constexpr u32 lookup_bits = 16;
constexpr u32 block_size = 8;
constexpr u32 coefficients = 64;
constexpr u32 luma_blocks = 4;
constexpr u32 block_count = 6;
constexpr u32 luma_size = 16;
constexpr s32 coefficient_limit = 2047;
constexpr u32 start_code_zero_bits = 8;
constexpr u32 all_blocks = 0x3F;

constexpr std::array<u8, coefficients> zigzag_scan{
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
    41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
    30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

constexpr std::array<u8, coefficients> alternate_scan{
    0,  8,  16, 24, 1,  9,  2,  10, 17, 25, 32, 40, 48, 56, 57, 49, 41, 33, 26, 18, 3,  11,
    4,  12, 19, 27, 34, 42, 50, 58, 35, 43, 51, 59, 20, 28, 5,  13, 6,  14, 21, 29, 36, 44,
    52, 60, 37, 45, 53, 61, 22, 30, 7,  15, 23, 31, 38, 46, 54, 62, 39, 47, 55, 63};

// Where each coefficient, in raster order, comes in the zigzag scan: the order the matrices are
// loaded in, whatever scan the coefficients come in.
constexpr std::array<u8, coefficients> zigzag_position = [] {
    std::array<u8, coefficients> position{};
    for (u32 i = 0; i < coefficients; ++i) {
        position[zigzag_scan[i]] = static_cast<u8>(i);
    }
    return position;
}();

constexpr std::array<u8, 32> nonlinear_scales{0,  1,  2,  3,  4,  5,  6,  7,  8,   10, 12,
                                              14, 16, 18, 20, 22, 24, 28, 32, 36,  40, 44,
                                              48, 52, 56, 64, 72, 80, 88, 96, 104, 112};

struct Lookup {
    u8 length = 0;
    s8 run = 0;
    u8 level = 0;
};

// Finding a code means looking up the next 16 bits, so every value of those bits that starts with
// a code gets that code's entry.
void add_code(std::vector<Lookup>& table, std::string_view text, Lookup entry) {
    u32 code = 0;
    u32 length = 0;

    for (const char digit : text) {
        if (digit != ' ') {
            code = code << 1 | (digit == '1' ? 1u : 0u);
            ++length;
        }
    }

    entry.length = static_cast<u8>(length);

    const u32 free_bits = lookup_bits - length;

    std::fill_n(table.begin() + (code << free_bits), 1u << free_bits, entry);
}

const std::vector<Lookup>& coefficient_lookup(bool table_one) {
    static const auto build = [](bool one) {
        std::vector<Lookup> table(1u << lookup_bits);
        for (const IpuCoefficientCode& code : ipu_coefficient_codes(one)) {
            add_code(table, code.bits, {0, code.run, code.level});
        }
        return table;
    };
    static const std::array tables{build(false), build(true)};

    return tables[table_one ? 1 : 0];
}

const std::vector<Lookup>& pattern_lookup() {
    static const auto table = [] {
        std::vector<Lookup> entries(1u << lookup_bits);
        for (const IpuPatternCode& code : ipu_coded_block_pattern_codes()) {
            add_code(entries, code.bits, {0, 0, code.pattern});
        }
        return entries;
    }();

    return table;
}

const std::vector<Lookup>& dc_lookup(bool chroma) {
    static const auto build = [](bool is_chroma) {
        std::vector<Lookup> table(1u << lookup_bits);
        for (const IpuDcSizeCode& code : ipu_dc_size_codes(is_chroma)) {
            add_code(table, code.bits, {0, 0, code.size});
        }
        return table;
    };
    static const std::array tables{build(false), build(true)};

    return tables[chroma ? 1 : 0];
}

// Reads ahead in the stream, and notes when it runs out instead of stopping. The caller checks
// `failed` once per block, because a block's length is bounded.
class Reader {
public:
    explicit Reader(const IpuBitstream& stream) : stream_{stream} {}

    u32 bits(u32 count) {
        const u32 value = peek(count);
        position_ += count;
        return value;
    }

    u32 peek(u32 count) {
        if (position_ + count > stream_.available()) {
            failed_ = true;
            return 0;
        }
        return stream_.peek_at(position_, count);
    }

    void skip(u32 count) { position_ += count; }

    bool failed() const { return failed_; }
    void mark_error() { error_ = true; }
    // An error found some way into a code leaves the stream at the code's start.
    void mark_error_at(u32 position) {
        error_ = true;
        position_ = position;
    }
    bool error() const { return error_; }
    u32 position() const { return position_; }

private:
    const IpuBitstream& stream_;
    u32 position_ = 0;
    bool failed_ = false;
    bool error_ = false;
};

// The inverse DCT as a PS2's IPU does it, which scripts/ipu-probe's idct- suites took apart
// (docs/hardware/ipu-hardware.md, "The inverse DCT"): the same sample for every one of five
// million a console has given. It isn't the exact transform rounded, nor any integer transform in
// print, but distributed arithmetic: no multiplier, only tables of sums of the weights, read a
// bit of the inputs at a time.
//
// A pass turns eight inputs into eight outputs. For each output x of 0 to 3 there are two tables
// of 16 words, one for the even inputs (0, 2, 4, 6) and one for the odd (1, 3, 5, 7). The entry
// for a set of inputs is the sum of their weights, cos((2x + 1) u pi / 16) / sqrt(2) and a half
// for input 0, rounded to 14 fraction bits after it's summed, which is why two inputs together
// don't give what each gives alone; the odd tables of outputs 1 and 3 hold it negated.
// experiments/models/ipu-idct-model.py makes them.
constexpr u32 idct_tables = 8; // Two for each of four outputs
constexpr u32 idct_inputs = 4;
constexpr u32 idct_weight_bits = 14;
// clang-format off
constexpr std::array<std::array<s32, 1u << idct_inputs>, idct_tables> idct_sums = {{
    {{     0,   8192,  10703,  18895,   8192,  16384,  18895,  27087,
        4433,  12625,  15137,  23329,  12625,  20817,  23329,  31521}},
    {{     0,  11363,   9633,  20995,   6436,  17799,  16069,  27432,
        2260,  13623,  11893,  23256,   8697,  20059,  18329,  29692}},
    {{     0,   8192,   4433,  12625,  -8192,      0,  -3759,   4433,
      -10703,  -2511,  -6270,   1922, -18895, -10703, -14462,  -6270}},
    {{     0,  -9633,   2260,  -7373,  11363,   1730,  13623,   3990,
        6436,  -3196,   8697,   -936,  17799,   8166,  20059,  10426}},
    {{     0,   8192,  -4433,   3759,  -8192,      0, -12625,  -4433,
       10703,  18895,   6270,  14462,   2511,  10703,  -1922,   6270}},
    {{     0,   6436, -11363,  -4926,   2260,   8697,  -9102,  -2666,
        9633,  16069,  -1730,   4707,  11893,  18329,    530,   6967}},
    {{     0,   8192, -10703,  -2511,   8192,  16384,  -2511,   5681,
       -4433,   3759, -15137,  -6945,   3759,  11951,  -6945,   1247}},
    {{     0,  -2260,   6436,   4176,  -9633, -11893,  -3196,  -5457,
       11363,   9102,  17799,  15539,   1730,   -530,   8166,   5906}},
}};
// clang-format on

// One table's sum over four inputs, each 16 bits in two's complement: for each bit, the entry
// for the inputs that have it set, the sign bits' entry taken away.
s64 idct_sum(const std::array<s32, 1u << idct_inputs>& sums, std::span<const s32, idct_inputs> in) {
    constexpr u32 input_bits = 16;
    s64 total = 0;

    for (u32 bit = 0; bit < input_bits; ++bit) {
        u32 set = 0;
        for (u32 i = 0; i < idct_inputs; ++i) {
            set |= ((static_cast<u32>(in[i]) >> bit) & 1) << i;
        }
        const s64 term = s64{sums[set]} << bit;
        total += bit == input_bits - 1 ? -term : term;
    }
    return total;
}

// A pass. The even inputs' sum and the odd inputs' are each cut, toward minus infinity, to 6
// fraction bits (`in_fraction` says how many the inputs have), and outputs x and 7 - x are their
// sum and difference, the other way round where the odd sum was negated. That is then rounded,
// halves up, to `out_fraction` bits; -1 halves it as well.
void idct_pass(std::span<const s32, block_size> in, u32 in_fraction, s32 out_fraction,
               std::span<s32, block_size> out) {
    constexpr u32 kept_fraction = 6;
    const u32 cut = idct_weight_bits + in_fraction - kept_fraction;
    const u32 last = static_cast<u32>(static_cast<s32>(kept_fraction) - out_fraction);
    const std::array<s32, idct_inputs> even = {in[0], in[2], in[4], in[6]};
    const std::array<s32, idct_inputs> odd = {in[1], in[3], in[5], in[7]};

    for (u32 x = 0; x < block_size / 2; ++x) {
        const s64 e = idct_sum(idct_sums[x * 2], even) >> cut;
        const s64 o = idct_sum(idct_sums[x * 2 + 1], odd) >> cut;
        const bool negated = (x & 1) != 0;
        const s64 half = s64{1} << (last - 1);

        out[x] = static_cast<s32>(((negated ? e - o : e + o) + half) >> last);
        out[block_size - 1 - x] = static_cast<s32>(((negated ? e + o : e - o) + half) >> last);
    }
}

// The columns go first. What they give has 4 fraction bits, in 17 bits, which a value past them
// wraps in, and is then held to 16: a column of large coefficients can pass either. The rows
// follow, and give whole numbers.
void inverse_dct(std::span<const s32, coefficients> input, std::span<s32, coefficients> output) {
    constexpr u32 between_fraction = 4;
    constexpr s32 between_limit = 1 << 15; // What's kept
    constexpr s32 between_wrap = 1 << 16;  // What the sum has room for

    std::array<s32, coefficients> between;

    for (u32 u = 0; u < block_size; ++u) {
        std::array<s32, block_size> column;
        std::array<s32, block_size> result;

        for (u32 v = 0; v < block_size; ++v) {
            column[v] = input[v * block_size + u];
        }
        idct_pass(column, 0, between_fraction, result);
        for (u32 y = 0; y < block_size; ++y) {
            const s32 wrapped =
                ((result[y] + between_wrap) & (2 * between_wrap - 1)) - between_wrap;
            between[y * block_size + u] = std::clamp(wrapped, -between_limit, between_limit - 1);
        }
    }

    for (u32 y = 0; y < block_size; ++y) {
        idct_pass(std::span<const s32, block_size>{&between[y * block_size], block_size},
                  between_fraction, -1,
                  std::span<s32, block_size>{&output[y * block_size], block_size});
    }
}

s32 sign_extend_level(u32 value, u32 width) {
    const s32 shift = 32 - static_cast<s32>(width);

    return static_cast<s32>(value << shift) >> shift;
}

class BlockDecoder {
public:
    BlockDecoder(Reader& reader, const IpuBlockSettings& settings)
        : reader_{reader}, settings_{settings},
          scan_{settings.alternate_scan ? alternate_scan : zigzag_scan},
          lookup_{coefficient_lookup(settings.intra && settings.table_one)},
          matrix_{settings.intra ? settings.intra_matrix : settings.non_intra_matrix},
          quantiser_{settings.nonlinear_scale ? s32{nonlinear_scales[settings.quantiser_code]}
                                              : static_cast<s32>(settings.quantiser_code * 2)} {}

    using Block = std::array<s32, coefficients>;

    // Fills `own`, and `after` with a block for every time the coefficients ran 128 past
    // where their block began (see below).
    void decode(bool chroma, s32& predictor, Block& own, std::vector<Block>& after) {
        Block* into = &own;
        std::span<s32, coefficients> block{*into};
        std::fill(block.begin(), block.end(), 0);
        sum_ = 0;
        after.clear();

        u32 index = 0;
        bool first = !settings_.intra;

        if (settings_.intra) {
            // A PS2 keeps the DC value in 12 bits, which an out-of-range difference wraps.
            predictor = sign_extend_level(
                static_cast<u32>(predictor + read_dc_difference(chroma)) & 0xFFF, 12);
            store(block, 0, predictor << (3 - settings_.dc_precision));
        }

        while (!reader_.failed() && !reader_.error()) {
            u32 run = 0;
            s32 level = 0;

            if (first && reader_.peek(1) != 0) {
                // A non-intra block's first coefficient can't be the end of the block.
                reader_.skip(1);
                level = reader_.bits(1) != 0 ? -1 : 1;
            } else {
                const Lookup entry = lookup_[reader_.peek(lookup_bits)];

                if (entry.length == 0) {
                    reader_.mark_error();
                    break;
                }
                const u32 code_at = reader_.position();
                reader_.skip(entry.length);

                if (entry.run == IpuCoefficientCode::end_of_block) {
                    break;
                }

                if (entry.run == IpuCoefficientCode::escape) {
                    run = reader_.bits(6);
                    level = read_escape_level();
                    // A forbidden level stops a PS2 before the escape, not after it
                    // (scripts/ipu-probe's bdec-edges).
                    if (reader_.error()) {
                        reader_.mark_error_at(code_at);
                        break;
                    }
                } else {
                    run = static_cast<u32>(entry.run);
                    level = reader_.bits(1) != 0 ? -s32{entry.level} : s32{entry.level};
                }
            }

            index = first ? run : index + run + 1;
            first = false;

            // Past the block's 64th coefficient, a PS2 reads on to the end of the block, or to a
            // code no table has, and drops what's past it; it isn't an error
            // (scripts/ipu-probe's bdec-overflow suite, and Gran Turismo 4 decoding padding).
            // It counts the place in 7 bits and drops the upper half: 128 past the block's
            // start is the first coefficient of the block after, and so on from there
            // (experiments/2026-12-02/ipu-past/past.py).
            if (index >= 2 * coefficients) {
                index -= 2 * coefficients;
                control_mismatch(block);
                block = std::span<s32, coefficients>{after.emplace_back()};
                std::fill(block.begin(), block.end(), 0);
                sum_ = 0;
            }
            if (index >= coefficients) {
                continue;
            }
            store(block, scan_[index], quantise(level, index));
        }
        control_mismatch(block);
    }

private:
    s32 read_dc_difference(bool chroma) {
        const Lookup entry = dc_lookup(chroma)[reader_.peek(lookup_bits)];

        if (entry.length == 0) {
            reader_.mark_error();
            return 0;
        }
        const u32 size = entry.level;

        // MPEG-1's DC sizes stop at 8, and a PS2 calls the longer codes errors, stopping at them.
        if (settings_.mpeg1 && size > 8) {
            reader_.mark_error();
            return 0;
        }
        reader_.skip(entry.length);

        if (size == 0) {
            return 0;
        }

        const u32 value = reader_.bits(size);

        return (value >> (size - 1)) != 0
                   ? static_cast<s32>(value)
                   : static_cast<s32>(value) - static_cast<s32>((1u << size) - 1);
    }

    s32 read_escape_level() {
        if (!settings_.mpeg1) {
            // A level of 0 is forbidden, and a PS2 calls it an error.
            const s32 level = sign_extend_level(reader_.bits(12), 12);
            if (level == 0) {
                reader_.mark_error();
            }
            return level;
        }

        const s32 level = sign_extend_level(reader_.bits(8), 8);

        if (level == 0) {
            return static_cast<s32>(reader_.bits(8));
        }
        return level == -128 ? static_cast<s32>(reader_.bits(8)) - 256 : level;
    }

    // A coefficient's weight is the matrix's for its place in the block, as the standard has it:
    // the matrix is loaded in zigzag order, so with the alternate scan a coefficient's weight isn't
    // the one at its place in the scan (scripts/ipu-probe's alternate-scan tests).
    s32 quantise(s32 level, u32 index) const {
        const s32 weight = matrix_[zigzag_position[scan_[index]]];
        const s32 sign = level < 0 ? -1 : level > 0 ? 1 : 0;
        const s32 doubled = settings_.intra ? 2 * level : 2 * level + sign;
        const s32 value = doubled * weight * quantiser_ / 32;

        if (!settings_.mpeg1 || value == 0) {
            return value;
        }

        // MPEG-1 forces every value odd, instead of adjusting the last coefficient.
        return (value & 1) != 0 ? value : value - sign;
    }

    void control_mismatch(std::span<s32, coefficients> block) const {
        if (!settings_.mpeg1 && (sum_ & 1) == 0) {
            block[coefficients - 1] ^= 1;
        }
    }

    void store(std::span<s32, coefficients> block, u32 position, s32 value) {
        block[position] = std::clamp(value, -coefficient_limit - 1, coefficient_limit);
        sum_ += block[position];
    }

    Reader& reader_;
    const IpuBlockSettings& settings_;
    const std::array<u8, coefficients>& scan_;
    const std::vector<Lookup>& lookup_;
    std::span<const u8, coefficients> matrix_;
    s32 quantiser_;
    s32 sum_ = 0;
};

// A sample as a PS2 gives it: the inverse DCT's result wraps at 10 bits, signed, before it's
// held to -256..255, so far out of range it can come out at the other end (scripts/ipu-probe).
s16 sample_of(s32 value) {
    const s32 wrapped = ((value + 512) & 1023) - 512;
    return static_cast<s16>(std::clamp(wrapped, -256, 255));
}

void place_luma(IpuMacroblock& samples, std::span<const s32, coefficients> pixels, u32 index,
                bool field_dct) {
    const u32 left = (index & 1) * block_size;
    const u32 top = field_dct ? index >> 1 : (index >> 1) * block_size;
    const u32 stride = field_dct ? 2 : 1;

    for (u32 y = 0; y < block_size; ++y) {
        for (u32 x = 0; x < block_size; ++x) {
            samples[(top + y * stride) * luma_size + left + x] =
                sample_of(pixels[y * block_size + x]);
        }
    }
}

void place_chroma(IpuMacroblock& samples, std::span<const s32, coefficients> pixels, u32 plane) {
    const u32 base = luma_size * luma_size + plane * coefficients;

    for (u32 i = 0; i < coefficients; ++i) {
        samples[base + i] = sample_of(pixels[i]);
    }
}

// Decodes the blocks of a macroblock whose header has been read. Returns false to ask for more
// data.
bool decode_blocks(Reader& reader, const IpuBlockSettings& settings, IpuDecoded& decoded) {
    BlockDecoder decoder{reader, settings};
    std::vector<BlockDecoder::Block> after;
    // A block that ran into the one after moves every later block of the macroblock one place
    // on, and those past the sixth are lost, as on a PS2.
    u32 moved = 0;
    const auto place = [&](const BlockDecoder::Block& frequencies, u32 at, bool field_dct) {
        std::array<s32, coefficients> pixels;

        if (at >= block_count) {
            return;
        }
        inverse_dct(frequencies, pixels);
        if (at >= luma_blocks) {
            place_chroma(decoded.samples, pixels, at - luma_blocks);
        } else {
            place_luma(decoded.samples, pixels, at, field_dct);
        }
    };

    for (u32 index = 0; index < block_count; ++index) {
        const bool chroma = index >= luma_blocks;

        if (((decoded.coded_blocks >> (block_count - 1 - index)) & 1) == 0) {
            continue;
        }

        const u32 plane = chroma ? index - luma_blocks + 1 : 0;
        BlockDecoder::Block frequencies;

        decoder.decode(chroma, decoded.predictors[plane], frequencies, after);
        if (reader.failed()) {
            return false;
        }
        if (reader.error()) {
            // A PS2 sends the luma once its four blocks are done, and the chroma after both of
            // its blocks, so an error in chroma still sends the luma.
            decoded.error = true;
            decoded.error_block = static_cast<s32>(index);
            decoded.samples_before_error = chroma ? luma_size * luma_size : 0;
            decoded.bits = reader.position();
            return true;
        }

        place(frequencies, index + moved, settings.field_dct);
        for (const BlockDecoder::Block& block : after) {
            ++moved;
            place(block, index + moved, settings.field_dct);
        }
    }
    decoded.blocks_run_into = moved;

    decoded.start_code = reader.peek(start_code_zero_bits) == 0;
    decoded.bits = reader.position();
    return !reader.failed();
}

} // namespace

std::optional<IpuDecoded> ipu_decode_slice_macroblock(const IpuBitstream& stream,
                                                      IpuBlockSettings settings,
                                                      const IpuDcPredictors& predictors, bool first,
                                                      bool decode_dct_type) {
    Reader reader{stream};
    IpuDecoded decoded;

    decoded.predictors = predictors;
    decoded.coded_blocks = all_blocks;
    decoded.quantiser_code = settings.quantiser_code;
    settings.intra = true;

    // After the first macroblock, an address increment of anything but 1 is an error.
    if (!first) {
        decoded.error = reader.peek(1) == 0 && !reader.failed();
        reader.skip(1);
    }

    // The type is 1 for intra, and 01 for intra with a new quantiser.
    const u32 type = decoded.error ? 0 : reader.peek(2);
    const bool new_quantiser = (type >> 1) == 0 && type != 0;

    if (reader.failed()) {
        return std::nullopt;
    }
    if (decoded.error || type == 0) {
        decoded.error = true;
        decoded.bits = 0;
        return decoded;
    }
    reader.skip(new_quantiser ? 2 : 1);

    if (decode_dct_type) {
        settings.field_dct = reader.bits(1) != 0;
    }
    if (new_quantiser) {
        settings.quantiser_code = reader.bits(5);
        decoded.quantiser_code = settings.quantiser_code;
    }

    if (reader.failed() || !decode_blocks(reader, settings, decoded)) {
        return std::nullopt;
    }
    return decoded;
}

std::optional<IpuDecoded> ipu_decode_macroblock(const IpuBitstream& stream,
                                                const IpuBlockSettings& settings,
                                                const IpuDcPredictors& predictors) {
    Reader reader{stream};
    IpuDecoded decoded;

    decoded.predictors = predictors;
    decoded.coded_blocks = all_blocks;

    if (!settings.intra) {
        const Lookup entry = pattern_lookup()[reader.peek(lookup_bits)];

        if (reader.failed()) {
            return std::nullopt;
        }
        if (entry.length == 0) {
            decoded.error = true;
            return decoded;
        }
        // MPEG-1 has no code for a pattern of 0: a PS2 takes it as an error, reads nothing, and
        // shows a CBP of 0 (scripts/ipu-probe's bdec-empty).
        if (settings.mpeg1 && entry.level == 0) {
            decoded.error = true;
            decoded.coded_blocks = 0;
            return decoded;
        }
        reader.skip(entry.length);
        decoded.coded_blocks = entry.level;
    }

    if (!decode_blocks(reader, settings, decoded)) {
        return std::nullopt;
    }
    return decoded;
}
