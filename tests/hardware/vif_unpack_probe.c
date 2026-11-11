// Sends VIF packets to VIF1 on a real PS2 and sends back VU1's data memory and VIF1's registers
// after each, so the emulator's VIF can be held to the hardware's. Loaded through ps2link, it
// reads host:probe.in and writes host:probe.out; the emulator runs the same program, with --host
// serving the same files. scripts/vif-unpack-probe makes the packets and compares the results.
//
// probe.in is the magic "VIFPROB2", then tests, each four little-endian words: the packet's
// quadwords, how many quadwords of VU1 data memory to send back, where a DMA chain starts in the
// packet, in quadwords, or 0xFFFFFFFF to send the packet in normal mode, and how many words of the
// packet hold addresses within it; then those words' indexes; then the packet, from the next
// quadword of the file. Each of those words gets the packet's address added, so a chain's tags
// can point within it. A packet of 0 quadwords ends the list.
//
// Before each test VIF1 is reset and VU1's data memory filled with a pattern, each word its own
// address with 0xA5 above it. probe.out holds, for each test, 24 words: whether the packet went
// (1) or timed out (0), then VIF1's STAT, ERR, MARK, CYCLE, MODE, NUM, MASK, CODE, ITOPS, BASE,
// OFST, TOPS, ITOP, TOP, its four ROW and four COL registers, and a spare word; then channel 1's
// CHCR, MADR, QWC, TADR, ASR0 and ASR1, as offsets from the packet's address where they're
// addresses, and two spare words; then the data memory.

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
#define VU1_DATA_WORDS 4096
#define SPINS 4000000

static const u32 registers[] = {0x00, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80, 0x90, 0xA0, 0xB0,
                                0xC0, 0xD0, 0xE0, 0x100, 0x110, 0x120, 0x130, 0x140, 0x150, 0x160,
                                0x170};

static int run_test(const u8* packet, u32 qwc, u32 dump_qwc, u32 chain_start, FILE* out) {
    *D1_CHCR = 0;
    *VIF1_FBRST = 1; // Reset
    for (u32 i = 0; i < VU1_DATA_WORDS; ++i) {
        VU1_DATA[i] = 0xA5000000 | i;
    }
    FlushCache(0);
    const u32 base = (u32)packet & 0x0FFFFFFF;
    if (chain_start == 0xFFFFFFFF) {
        *D1_MADR = base;
        *D1_QWC = qwc;
        asm volatile("sync.l");
        *D1_CHCR = 0x101; // Normal mode, from memory, start
    } else {
        *D1_QWC = 0;
        *D1_TADR = base + chain_start * 16;
        *D1_ASR0 = 0;
        *D1_ASR1 = 0;
        asm volatile("sync.l");
        *D1_CHCR = 0x185; // Chain mode, from memory, TIE, start
    }
    u32 spins = 0;
    while ((*D1_CHCR & 0x100) != 0 && spins < SPINS) {
        ++spins;
    }
    for (u32 i = 0; i < 20000; ++i) {
        asm volatile("nop");
    }
    const int went = spins < SPINS;
    if (!went) {
        *D1_CHCR = 0;
    }
    u32 record[24];
    record[0] = (u32)went;
    for (u32 i = 0; i < sizeof(registers) / sizeof(registers[0]); ++i) {
        record[1 + i] = *VIF1_REG(registers[i]);
    }
    record[23] = 0;
    fwrite(record, 4, 24, out);
    const u32 channel[8] = {*D1_CHCR, *D1_MADR - base, *D1_QWC, *D1_TADR - base, *D1_ASR0 - base,
                            *D1_ASR1 - base, 0, 0};
    fwrite(channel, 4, 8, out);
    static u32 dump[VU1_DATA_WORDS];
    for (u32 i = 0; i < dump_qwc * 4 && i < VU1_DATA_WORDS; ++i) {
        dump[i] = VU1_DATA[i];
    }
    fwrite(dump, 16, dump_qwc, out);
    *VIF1_FBRST = 1;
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
