// What VIF1 takes of a DMA tag that its channel transfers (D1_CHCR's TTE bit), on a real PS2,
// when an UNPACK's data runs on through the tag. Loaded through ps2link; scripts/vif-probe runs
// it and prints what it says.
//
// The chain: a CNT tag whose upper half sets CYCLE and starts an S-32 UNPACK of 16 words, 12
// words of data, a CNT tag whose upper half holds two more words, 4 words of data, and an END
// tag. If the VIF takes only a tag's upper half, VU1's memory gets the 12 words, the tag's two,
// and the first two of the last 4. If it took the whole tag, it would get the tag's lower words
// instead of the last two. Every data word is also a harmless VIF code (a NOP), whatever the VIF
// makes of it. Without TTE, the VIF sees no tags at all, so not the UNPACK either, and VU1's
// memory is left as it was.
//
// A PS2 says the VIF takes only the upper half, even in the middle of an UNPACK.

#include <kernel.h>
#include <stdio.h>
#include <string.h>
#include <tamtypes.h>

#define VIF1_STAT ((volatile u32*)0x10003C00)
#define VIF1_FBRST ((volatile u32*)0x10003C10)
#define D1_CHCR ((volatile u32*)0x10009000)
#define D1_MADR ((volatile u32*)0x10009010)
#define D1_QWC ((volatile u32*)0x10009020)
#define D1_TADR ((volatile u32*)0x10009030)
#define VU1_DATA ((volatile u32*)0x1100C000)

#define VECTORS 18

static u32 chain[7 * 4] __attribute__((aligned(64)));

static void build(void) {
    u32* q = chain;
    // CNT, 3 quadwords: CYCLE 1,1 and UNPACK S-32, 16 words to address 0.
    q[0] = 0x10000003;
    q[1] = 0;
    q[2] = 0x01000101;
    q[3] = 0x60100000;
    for (u32 i = 0; i < 12; ++i) {
        q[4 + i] = 0x0100 + i;
    }
    q += 16;
    // CNT, 1 quadword, with two words in its upper half.
    q[0] = 0x10000001;
    q[1] = 0;
    q[2] = 0xAA02;
    q[3] = 0xAA03;
    for (u32 i = 0; i < 4; ++i) {
        q[4 + i] = 0xEE00 + i;
    }
    q += 8;
    // END, nothing more.
    q[0] = 0x70000000;
    q[1] = 0;
    q[2] = 0;
    q[3] = 0;
}

static void round_with(u32 tte) {
    *VIF1_FBRST = 1; // Reset
    for (u32 i = 0; i < VECTORS * 4; ++i) {
        VU1_DATA[i] = 0xDEAD;
    }
    build();
    FlushCache(0);

    *D1_QWC = 0;
    *D1_TADR = (u32)chain & 0x0FFFFFFF;
    *D1_CHCR = 0x105 | (tte ? 0x40 : 0); // Chain mode, from memory, start
    u32 spins = 0;
    while ((*D1_CHCR & 0x100) != 0 && spins < 2000000) {
        ++spins;
    }
    for (u32 i = 0; i < 10000; ++i) {
        asm volatile("nop");
    }

    printf("vif_probe: TTE %u: ended %d, VIF1_STAT %08x, x of each vector:", (unsigned)tte,
           (*D1_CHCR & 0x100) == 0, (unsigned)*VIF1_STAT);
    for (u32 i = 0; i < VECTORS; ++i) {
        printf(" %x", (unsigned)VU1_DATA[i * 4]);
    }
    printf("\n");
}

int main(void) {
    printf("vif_probe: starting\n");
    round_with(1);
    round_with(0);
    *VIF1_FBRST = 1;
    printf("vif_probe finished: ok\n");
    SleepThread();
    return 0;
}
