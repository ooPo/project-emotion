// How the GIF arbitrates between PATH3 and PATH2 when PATH3 stops in the middle of an IMAGE
// packet, on a real PS2, with GIF_MODE's IMT bit off and on. Loaded through ps2link;
// scripts/gif-probe runs it and prints what it says.
//
// Each round: PATH3, through the GIF's DMA channel, gets an IMAGE tag for some quadwords and only
// part of them: four and two, or twenty and twelve, which is more than one of IMT's slices of
// eight. Then PATH2, through VIF1's DIRECT, gets a packet writing SIGNAL, which sets GS_CSR's
// SIGNAL flag if the GIF lets it through. Then PATH3 gets its last two quadwords. GIF_STAT and the
// flag are read after each step.

#include <kernel.h>
#include <stdio.h>
#include <string.h>
#include <tamtypes.h>

#define GIF_CTRL ((volatile u32*)0x10003000)
#define GIF_MODE ((volatile u32*)0x10003010)
#define GIF_STAT ((volatile u32*)0x10003020)
#define VIF1_STAT ((volatile u32*)0x10003C00)
#define VIF1_FBRST ((volatile u32*)0x10003C10)
#define D1_CHCR ((volatile u32*)0x10009000)
#define D1_MADR ((volatile u32*)0x10009010)
#define D1_QWC ((volatile u32*)0x10009020)
#define D2_CHCR ((volatile u32*)0x1000A000)
#define D2_MADR ((volatile u32*)0x1000A010)
#define D2_QWC ((volatile u32*)0x1000A020)
#define GS_CSR ((volatile u64*)0x12001000)

static u64 path3_first[2 + 2 * 12] __attribute__((aligned(64)));
static u64 path3_rest[2 * 8] __attribute__((aligned(64)));
static u32 path2[12] __attribute__((aligned(64)));

static void send(volatile u32* chcr, volatile u32* madr, volatile u32* qwc, const void* data,
                 u32 quadwords) {
    FlushCache(0);
    *madr = (u32)data & 0x0FFFFFFF;
    *qwc = quadwords;
    *chcr = 0x101; // Normal mode, from memory, start
}

// Waits a while for a channel to end; whether it did.
static int ended(volatile u32* chcr) {
    for (u32 spins = 0; spins < 2000000; ++spins) {
        if ((*chcr & 0x100) == 0) {
            return 1;
        }
    }
    return 0;
}

static int signalled(void) {
    return (int)(*GS_CSR & 1);
}

static void round_with(u32 mode, u32 total, u32 first) {
    // A clean start: the GIF and VIF1 reset, SIGNAL clear.
    *GIF_CTRL = 1;
    *VIF1_FBRST = 1;
    *GS_CSR = 1;
    *GIF_MODE = mode;
    asm volatile("sync.l");

    // PATH3: an IMAGE tag for `total` quadwords, EOP, and `first` of them.
    path3_first[0] = total | ((u64)1 << 15) | ((u64)2 << 58);
    path3_first[1] = 0;
    memset(&path3_first[2], 0x11, first * 16);
    send(D2_CHCR, D2_MADR, D2_QWC, path3_first, 1 + first);
    const int first_ended = ended(D2_CHCR);
    const u32 stat_after_first = *GIF_STAT;

    // PATH2: VIF1's DIRECT with a PACKED A+D packet writing SIGNAL.
    path2[0] = 0;
    path2[1] = 0;
    path2[2] = 0;
    path2[3] = 0x50000002; // DIRECT, two quadwords
    const u64 tag = 1 | ((u64)1 << 15) | ((u64)1 << 60);
    memcpy(&path2[4], &tag, 8);
    const u64 registers = 0xE;
    memcpy(&path2[6], &registers, 8);
    const u64 signal = 0xFFFFFFFF00000001ull;
    memcpy(&path2[8], &signal, 8);
    const u64 address = 0x60;
    memcpy(&path2[10], &address, 8);
    send(D1_CHCR, D1_MADR, D1_QWC, path2, 3);
    const int second_ended = ended(D1_CHCR);
    const int signal_before_rest = signalled();
    const u32 stat_after_second = *GIF_STAT;

    // PATH3's last quadwords.
    memset(path3_rest, 0x22, (total - first) * 16);
    send(D2_CHCR, D2_MADR, D2_QWC, path3_rest, total - first);
    const int rest_ended = ended(D2_CHCR);
    const int vif_ended = ended(D1_CHCR);
    const int signal_after_rest = signalled();

    printf("gif_probe: GIF_MODE %x, IMAGE %u of %u: PATH3's first part ended %d, GIF_STAT %08x; VIF1's DIRECT "
           "ended %d, SIGNAL %d, GIF_STAT %08x; PATH3's rest ended %d, VIF1 then %d, SIGNAL %d, "
           "GIF_STAT %08x, VIF1_STAT %08x\n",
           (unsigned)mode, (unsigned)first, (unsigned)total, first_ended, (unsigned)stat_after_first, second_ended,
           signal_before_rest, (unsigned)stat_after_second, rest_ended, vif_ended,
           signal_after_rest, (unsigned)*GIF_STAT, (unsigned)*VIF1_STAT);
}

int main(void) {
    printf("gif_probe: starting\n");
    round_with(0, 4, 2);
    round_with(4, 4, 2);
    round_with(0, 20, 12);
    round_with(4, 20, 12);
    *GIF_CTRL = 1;
    *VIF1_FBRST = 1;
    printf("gif_probe finished: ok\n");
    SleepThread();
    return 0;
}
