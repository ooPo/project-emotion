// Sends VIF packets to VIF1 on a real PS2 and sends back VU1's data memory and VIF1's registers
// after each, so the emulator's VIF can be held to the hardware's. Loaded through ps2link, it
// reads host:probe.in and writes host:probe.out; the emulator runs the same program, with --host
// serving the same files. scripts/vif-unpack-probe makes the packets and compares the results.
//
// probe.in is the magic "VIFPROB2", then tests, each four little-endian words: the packet's
// quadwords, how many quadwords of VU1 data memory to send back, where a DMA chain starts in the
// packet, in quadwords, or 0xFFFFFFFF to send the packet in normal mode, or 0x80000000 plus a
// place in a 64-quadword ring to send it through the MFIFO from there, and how many words of the
// packet hold addresses within it; then those words' indexes; then the packet, from the next
// quadword of the file. Each of those words gets the packet's address added, so a chain's tags
// can point within it. A packet of 0 quadwords ends the list. The second word's top bits choose
// more: bit 31 runs the test on VIF0, channel 0 and VU0 instead; bit 30 sends back the VU's code
// memory instead of its data memory; bit 29 starts a chain with TTE; and bit 28 starts the
// channel with CHCR's DIR clear, in normal mode or chain, as Katamari Damacy starts VIF0; bit 27
// clears the channel's interrupt status in D_STAT first and records it, with its mask bit, in the
// spare word after; bit 26 sets ME1 in the VIF's ERR before the transfer, clearing it after; and
// bit 25 records GIF_STAT's two mask bits, M3R and M3P, in the spare word instead; bit 24 starts
// a chain with TIE clear; and bit 23 starts the scratchpad's channel with DIR set when it feeds
// the MFIFO, as Tekken Tag Tournament does. Through the MFIFO, bits 29 and 24 apply to channel 1.
//
// The third word as 0x40000000 plus four fields resumes a chain partway through a tag's data, as
// a game that had stopped it would: bits 0-7 are the quadword of the packet whose first word's
// upper half goes in CHCR's TAG field, bits 8-15 where MADR points, bits 16-23 where TADR
// points, and bits 24-27 the QWC the channel starts with.
//
// Before each test VIF1 is reset and VU1's data memory filled with a pattern, each word its own
// address with 0xA5 above it. probe.out holds, for each test, 24 words: whether the packet went
// (1) or timed out (0), then VIF1's STAT, ERR, MARK, CYCLE, MODE, NUM, MASK, CODE, ITOPS, BASE,
// OFST, TOPS, ITOP, TOP, its four ROW and four COL registers, and a spare word; then channel 1's
// CHCR, MADR, QWC, TADR, ASR0 and ASR1, as offsets from the packet's address where they're
// addresses (ASR0 and ASR1 only when not 0), and two spare words; then the data memory.

#include <kernel.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <tamtypes.h>

#define VIF1_REG(offset) ((volatile u32*)(0x10003C00 + (offset)))
#define VIF1_FBRST VIF1_REG(0x10)
#define D1_CHCR ((volatile u32*)0x10009000)
#define D1_MADR ((volatile u32*)0x10009010)
#define D1_QWC ((volatile u32*)0x10009020)
#define D1_TADR ((volatile u32*)0x10009030)
#define D1_ASR0 ((volatile u32*)0x10009040)
#define D1_ASR1 ((volatile u32*)0x10009050)
#define VU1_DATA ((volatile u32*)0x1100C000)
#define VU1_CODE ((volatile u32*)0x11008000)
#define VIF0_REG(offset) ((volatile u32*)(0x10003800 + (offset)))
#define D0_CHCR ((volatile u32*)0x10008000)
#define D0_MADR ((volatile u32*)0x10008010)
#define D0_QWC ((volatile u32*)0x10008020)
#define D0_TADR ((volatile u32*)0x10008030)
#define D0_ASR0 ((volatile u32*)0x10008040)
#define D0_ASR1 ((volatile u32*)0x10008050)
#define VU0_DATA ((volatile u32*)0x11004000)
#define VU0_CODE ((volatile u32*)0x11000000)
#define VU0_WORDS 1024
#define ON_VIF0 0x80000000u
#define DUMP_CODE 0x40000000u
#define WITH_TTE 0x20000000u
#define DIR_CLEAR 0x10000000u
#define RECORD_D_STAT 0x08000000u
#define SET_ME1 0x04000000u
#define TIE_CLEAR 0x01000000u
#define RECORD_GIF_STAT 0x02000000u
#define SPR_DIR_SET 0x00800000u
#define GIF_STAT ((volatile u32*)0x10003020)
#define D_STAT ((volatile u32*)0x1000E010)
#define D8_CHCR ((volatile u32*)0x1000D000)
#define D8_MADR ((volatile u32*)0x1000D010)
#define D8_QWC ((volatile u32*)0x1000D020)
#define D8_SADR ((volatile u32*)0x1000D080)
#define D_CTRL ((volatile u32*)0x1000E000)
#define D_RBSR ((volatile u32*)0x1000E040)
#define D_RBOR ((volatile u32*)0x1000E050)
#define SCRATCHPAD ((volatile u32*)0x70000000)
#define RING_QWC 64

// The MFIFO's ring, aligned to its size.
static u8 ring[RING_QWC * 16] __attribute__((aligned(RING_QWC * 16)));
#define VU1_DATA_WORDS 4096
#define SPINS 4000000

static const u32 registers[] = {0x00,  0x20,  0x30,  0x40,  0x50,  0x60, 0x70,  0x80,
                                0x90,  0xA0,  0xB0,  0xC0,  0xD0,  0xE0, 0x100, 0x110,
                                0x120, 0x130, 0x140, 0x150, 0x160, 0x170};

static int run_test(const u8* packet, u32 qwc, u32 dump_word, u32 chain_start, FILE* out) {
    const int vif0 = (dump_word & ON_VIF0) != 0;
    const u32 tte = (dump_word & WITH_TTE) != 0 ? 0x40 : 0;
    const u32 dir = (dump_word & DIR_CLEAR) != 0 ? 0 : 1;
    const u32 tie = (dump_word & TIE_CLEAR) != 0 ? 0 : 0x80;
    const u32 dump_qwc = dump_word & 0xFFFF;
    const u32 channel_bit = vif0 ? 1u : 2u; // In D_STAT: CIS in the low half, CIM in the high
    volatile u32* const chcr = vif0 ? D0_CHCR : D1_CHCR;
    volatile u32* const madr = vif0 ? D0_MADR : D1_MADR;
    volatile u32* const qwc_reg = vif0 ? D0_QWC : D1_QWC;
    volatile u32* const tadr = vif0 ? D0_TADR : D1_TADR;
    volatile u32* const asr0 = vif0 ? D0_ASR0 : D1_ASR0;
    volatile u32* const asr1 = vif0 ? D0_ASR1 : D1_ASR1;
    volatile u32* const data = vif0 ? VU0_DATA : VU1_DATA;
    volatile u32* const code = vif0 ? VU0_CODE : VU1_CODE;
    const u32 data_words = vif0 ? VU0_WORDS : VU1_DATA_WORDS;
    *chcr = 0;
    *(vif0 ? VIF0_REG(0x10) : VIF1_FBRST) = 1; // Reset
    for (u32 i = 0; i < data_words; ++i) {
        data[i] = 0xA5000000 | i;
    }
    if ((dump_word & DUMP_CODE) != 0) {
        for (u32 i = 0; i < data_words; ++i) {
            code[i] = 0x5A000000 | i;
        }
    }
    if ((dump_word & SET_ME1) != 0) {
        *(vif0 ? VIF0_REG(0x20) : VIF1_REG(0x20)) = 4; // ERR's ME1
    }
    if ((dump_word & RECORD_D_STAT) != 0) {
        *D_STAT = channel_bit; // Clears only this channel's status; the others are the kernel's
    }
    FlushCache(0);
    const u32 base = (u32)packet & 0x0FFFFFFF;
    u32 reported_base = base;
    if ((chain_start & 0xFFFF0000) == 0x80000000) {
        // Through the MFIFO: the packet goes from the scratchpad into the ring on channel 8,
        // from `place`, and channel 1 drains the chain from the ring.
        const u32 place = chain_start & 0xFFFF;
        const u32 ring_base = (u32)ring & 0x0FFFFFFF;
        for (u32 i = 0; i < qwc * 4; ++i) {
            SCRATCHPAD[i] = ((const u32*)packet)[i];
        }
        memset(ring, 0, sizeof(ring));
        FlushCache(0);
        *D_RBOR = ring_base;
        *D_RBSR = RING_QWC * 16 - 16;
        *D_CTRL = (*D_CTRL & ~0xCu) | (2u << 2); // MFIFO, drained by VIF1
        *D8_SADR = 0;
        *D8_MADR = ring_base + place * 16;
        *D8_QWC = qwc;
        *D1_QWC = 0;
        *D1_TADR = ring_base + place * 16;
        asm volatile("sync.l");
        *D8_CHCR = 0x100 | ((dump_word & SPR_DIR_SET) != 0 ? 1 : 0); // Normal mode, start
        *D1_CHCR = 0x105 | tie | tte; // Chain mode, from memory, start
        reported_base = ring_base;
    } else if ((chain_start & 0xF0000000) == 0x40000000) {
        const u32 tag_field = ((const u32*)packet)[(chain_start & 0xFF) * 4] & 0xFFFF0000;
        *madr = base + (chain_start >> 8 & 0xFF) * 16;
        *tadr = base + (chain_start >> 16 & 0xFF) * 16;
        *qwc_reg = chain_start >> 24 & 0xF;
        *asr0 = 0;
        *asr1 = 0;
        asm volatile("sync.l");
        *chcr = tag_field | 0x104 | tie | dir | tte; // Chain mode, start, with data still to go
    } else if (chain_start == 0xFFFFFFFF) {
        *madr = base;
        *qwc_reg = qwc;
        asm volatile("sync.l");
        *chcr = 0x100 | dir; // Normal mode, from memory unless DIR is clear, start
    } else {
        *qwc_reg = 0;
        *tadr = base + chain_start * 16;
        *asr0 = 0;
        *asr1 = 0;
        asm volatile("sync.l");
        *chcr = 0x104 | tie | dir | tte; // Chain mode, from memory unless DIR is clear, start
    }
    u32 spins = 0;
    while ((*chcr & 0x100) != 0 && spins < SPINS) {
        ++spins;
    }
    for (u32 i = 0; i < 20000; ++i) {
        asm volatile("nop");
    }
    const int went = spins < SPINS;
    if (!went) {
        *chcr = 0;
    }
    *D8_CHCR = 0;
    *D_CTRL &= ~0xCu; // No MFIFO
    u32 record[24];
    record[0] = (u32)went;
    for (u32 i = 0; i < sizeof(registers) / sizeof(registers[0]); ++i) {
        record[1 + i] = vif0 ? *VIF0_REG(registers[i]) : *VIF1_REG(registers[i]);
    }
    record[23] = (dump_word & RECORD_D_STAT) != 0 ? *D_STAT & (channel_bit | channel_bit << 16) : 0;
    if ((dump_word & RECORD_GIF_STAT) != 0) {
        record[23] = *GIF_STAT & 3;
    }
    if ((dump_word & SET_ME1) != 0) {
        *(vif0 ? VIF0_REG(0x20) : VIF1_REG(0x20)) = 0;
    }
    fwrite(record, 4, 24, out);
    // The address stack as offsets too, unless it holds nothing.
    const u32 stack0 = *asr0, stack1 = *asr1;
    const u32 channel[8] = {*chcr,
                            *madr - reported_base,
                            *qwc_reg,
                            *tadr - reported_base,
                            stack0 ? stack0 - base : 0,
                            stack1 ? stack1 - base : 0,
                            *D8_MADR - reported_base,
                            *D8_QWC};
    fwrite(channel, 4, 8, out);
    static u32 dump[VU1_DATA_WORDS];
    volatile u32* const dumped = (dump_word & DUMP_CODE) != 0 ? code : data;
    for (u32 i = 0; i < dump_qwc * 4 && i < data_words; ++i) {
        dump[i] = dumped[i];
    }
    fwrite(dump, 16, dump_qwc, out);
    *(vif0 ? VIF0_REG(0x10) : VIF1_FBRST) = 1;
    return went;
}

static u8* read_file(const char* name, int* size) {
    FILE* file = fopen(name, "rb");
    if (file == NULL) {
        printf("vif_unpack_probe: can't open %s\n", name);
        return NULL;
    }
    fseek(file, 0, SEEK_END);
    *size = (int)ftell(file);
    fseek(file, 0, SEEK_SET);
    u8* bytes = memalign(64, *size);
    const size_t got = bytes != NULL ? fread(bytes, 1, *size, file) : 0;
    if (got != (size_t)*size) {
        printf("vif_unpack_probe: read %d of %d bytes of %s\n", (int)got, *size, name);
        free(bytes);
        bytes = NULL;
    }
    fclose(file);
    return bytes;
}

int main(void) {
    printf("vif_unpack_probe: starting\n");
    int size = 0;
    u8* tests = read_file("host:probe.in", &size);
    if (tests == NULL || size < 8 || memcmp(tests, "VIFPROB2", 8) != 0) {
        printf("vif_unpack_probe: no tests in host:probe.in\n");
        SleepThread();
    }
    FILE* out = fopen("host:probe.out", "wb");
    if (out == NULL) {
        printf("vif_unpack_probe: can't write host:probe.out\n");
        SleepThread();
    }
    const u32* word = (const u32*)(tests + 8);
    const u32* end = (const u32*)(tests + size);
    int ran = 0;
    int timed_out = 0;
    while (word + 4 <= end && word[0] != 0) {
        const u32 qwc = word[0];
        const u32 dump_qwc = word[1];
        const u32 chain_start = word[2];
        const u32 relocations = word[3];
        const u32* indexes = word + 4;
        word += 4 + relocations;
        word = (const u32*)(((u32)word + 15) & ~15u);
        u32* packet = (u32*)word;
        for (u32 i = 0; i < relocations; ++i) {
            packet[indexes[i]] += (u32)packet & 0x0FFFFFFF;
        }
        timed_out += !run_test((const u8*)word, qwc, dump_qwc, chain_start, out);
        word += qwc * 4;
        ++ran;
    }
    fclose(out);
    printf("vif_unpack_probe finished: ok, %d tests, %d timed out\n", ran, timed_out);
    SleepThread();
    return 0;
}
