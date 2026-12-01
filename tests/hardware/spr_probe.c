// The scratchpad's DMA channels on a real PS2: which bits of SADR and MADR they keep, and where
// a transfer goes when either was written with more. Loaded through ps2link, it prints its
// answers a line each, "spr: <what> <value>", for scripts/fpu-probe --set scratchpad to compare
// with the emulator's. Every transfer here is one or two quadwords in normal mode, which a PS2
// finishes within the write that starts it.

#include <kernel.h>
#include <stdio.h>
#include <string.h>
#include <tamtypes.h>

#define D8_CHCR ((volatile u32*)0x1000D000) // From the scratchpad
#define D8_MADR ((volatile u32*)0x1000D010)
#define D8_QWC ((volatile u32*)0x1000D020)
#define D8_SADR ((volatile u32*)0x1000D080)
#define D9_CHCR ((volatile u32*)0x1000D400) // To the scratchpad
#define D9_MADR ((volatile u32*)0x1000D410)
#define D9_QWC ((volatile u32*)0x1000D420)
#define D9_SADR ((volatile u32*)0x1000D480)
#define SCRATCHPAD ((volatile u32*)0x70000000)
#define SCRATCHPAD_WORDS 4096

static u32 buffer[64 * 4] __attribute__((aligned(4096)));

static void wait_for(volatile u32* chcr) {
    for (u32 spins = 0; (*chcr & 0x100) != 0 && spins < 1000000; ++spins) {
    }
    *chcr = 0;
}

static void fill_scratchpad(void) {
    for (u32 i = 0; i < SCRATCHPAD_WORDS; ++i) {
        SCRATCHPAD[i] = 0x5C000000 | i;
    }
}

static void fill_buffer(void) {
    for (u32 i = 0; i < 64 * 4; ++i) {
        ((volatile u32*)((u32)buffer | 0x20000000))[i] = 0xB0000000 | i; // Past the cache
    }
}

// The first scratchpad word that isn't its fill, or -1.
static int first_changed(void) {
    for (u32 i = 0; i < SCRATCHPAD_WORDS; ++i) {
        if (SCRATCHPAD[i] != (0x5C000000 | i)) {
            return (int)i;
        }
    }
    return -1;
}

int main(void) {
    printf("spr_probe: starting\n");
    const u32 base = (u32)buffer & 0x0FFFFFFF;

    static const u32 addresses[] = {0x00000024, 0x00000028, 0x0000002C, 0x00003FF4, 0x00003FFF,
                                    0x00004000, 0x00004010, 0x81234028, 0x6703802C, 0xFFFFFFFF};
    for (u32 i = 0; i < sizeof(addresses) / sizeof(addresses[0]); ++i) {
        *D8_SADR = addresses[i];
        *D9_SADR = addresses[i];
        printf("spr: from-sadr-written %08x %08x\n", (unsigned)addresses[i], (unsigned)*D8_SADR);
        printf("spr: to-sadr-written %08x %08x\n", (unsigned)addresses[i], (unsigned)*D9_SADR);
    }

    // One quadword to the scratchpad from an SADR written between quadwords: where it lands.
    static const u32 starts[] = {0x20, 0x24, 0x2C, 0x3FF4, 0x4010};
    for (u32 i = 0; i < sizeof(starts) / sizeof(starts[0]); ++i) {
        fill_scratchpad();
        fill_buffer();
        *D9_SADR = starts[i];
        *D9_MADR = base;
        *D9_QWC = 1;
        *D9_CHCR = 0x100;
        wait_for(D9_CHCR);
        printf("spr: to-from-sadr %04x-lands-at-word %d\n", (unsigned)starts[i], first_changed());
        printf("spr: to-from-sadr %04x-sadr-after %08x\n", (unsigned)starts[i], (unsigned)*D9_SADR);

        // And one from it: which scratchpad quadword arrives.
        fill_scratchpad();
        fill_buffer();
        *D8_SADR = starts[i];
        *D8_MADR = base;
        *D8_QWC = 1;
        *D8_CHCR = 0x100;
        wait_for(D8_CHCR);
        printf("spr: from-from-sadr %04x-first-word %08x\n", (unsigned)starts[i],
               (unsigned)((volatile u32*)((u32)buffer | 0x20000000))[0]);
        printf("spr: from-from-sadr %04x-sadr-after %08x\n", (unsigned)starts[i],
               (unsigned)*D8_SADR);
    }

    // MADR with its top bit, which on other channels means the scratchpad.
    static const u32 tops[] = {0x80000000, 0x80000100, 0xF0000000, 0x7FFFFFF0, 0x10000004};
    for (u32 i = 0; i < sizeof(tops) / sizeof(tops[0]); ++i) {
        *D8_MADR = tops[i];
        *D9_MADR = tops[i];
        printf("spr: from-madr-written %08x %08x\n", (unsigned)tops[i], (unsigned)*D8_MADR);
        printf("spr: to-madr-written %08x %08x\n", (unsigned)tops[i], (unsigned)*D9_MADR);
    }
    // A transfer with it set: the buffer's address in memory, and the same offset in the
    // scratchpad, hold different words, so what arrives says which was read.
    fill_scratchpad();
    fill_buffer();
    *D9_SADR = 0x100;
    *D9_MADR = base | 0x80000000;
    *D9_QWC = 1;
    *D9_CHCR = 0x100;
    wait_for(D9_CHCR);
    printf("spr: to-with-madr-top arrived %08x\n", (unsigned)SCRATCHPAD[0x100 / 4]);
    printf("spr: to-with-madr-top madr-after-less-base %08x\n", (unsigned)(*D9_MADR - base));

    fill_scratchpad();
    fill_buffer();
    *D8_SADR = 0x200;
    *D8_MADR = base | 0x80000000;
    *D8_QWC = 1;
    *D8_CHCR = 0x100;
    wait_for(D8_CHCR);
    printf("spr: from-with-madr-top in-memory %08x\n",
           (unsigned)((volatile u32*)((u32)buffer | 0x20000000))[0]);
    printf("spr: from-with-madr-top in-scratchpad-at-its-offset %08x\n",
           (unsigned)SCRATCHPAD[(base & 0x3FF0) / 4]);
    printf("spr: from-with-madr-top madr-after-less-base %08x\n", (unsigned)(*D8_MADR - base));

    // Two quadwords across the scratchpad's end.
    fill_scratchpad();
    fill_buffer();
    *D9_SADR = 0x3FF0;
    *D9_MADR = base;
    *D9_QWC = 2;
    *D9_CHCR = 0x100;
    wait_for(D9_CHCR);
    printf("spr: to-across-the-end last-quadword %08x\n", (unsigned)SCRATCHPAD[0x3FF0 / 4]);
    printf("spr: to-across-the-end first-quadword %08x\n", (unsigned)SCRATCHPAD[0]);
    printf("spr: to-across-the-end sadr-after %08x\n", (unsigned)*D9_SADR);

    *D8_SADR = 0;
    *D9_SADR = 0;
    printf("spr_probe finished: ok\n");
    SleepThread();
    return 0;
}
