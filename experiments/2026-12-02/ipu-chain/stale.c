// What IPU_CMD and IPU_TOP read after the stream is emptied: n words of `fed` quadwords are
// read with FDEC, then the IPU is reset (CTRL's bit 30), or given a BCLR, or both as
// scripts/ipu-probe does, and the registers read; last an FDEC is left waiting for data that
// never comes and they are read again. Word i of the data reads as 0xA0 + i in the top byte.
// Every wait is a counted loop. Loaded through ps2link by stale.py.
#include <kernel.h>
#include <stdio.h>
#include <tamtypes.h>

#define REG(address) (*(volatile u32*)(address))
#define IPU_CMD (*(volatile u64*)0x10002000)
#define IPU_CMD_W REG(0x10002000)
#define IPU_CTRL REG(0x10002010)
#define IPU_BP REG(0x10002020)
#define IPU_TOP (*(volatile u64*)0x10002030)
#define D4_CHCR REG(0x1000B400)
#define D4_MADR REG(0x1000B410)
#define D4_QWC REG(0x1000B420)

static u32 memory[64] __attribute__((aligned(64)));

static void wait_idle(void) {
    for (volatile int i = 0; i < 200000 && (IPU_CTRL & 0x80000000u) != 0; ++i) {
    }
}

static void wait(int loops) {
    for (volatile int i = 0; i < loops; ++i) {
    }
}

static void clean(void) {
    D4_CHCR = 0;
    IPU_CTRL = 1u << 30;
    wait(10000);
    IPU_CMD_W = 0;
    wait_idle();
}

int main(void) {
    u32* words = (u32*)((u32)memory | 0x20000000);
    for (int i = 0; i < 64; ++i) {
        words[i] = 0xA0 + i;
    }
    static const char* const modes[] = {"reset and BCLR", "BCLR", "reset"};
    static const int feeds[] = {2, 4, 12};
    for (int mode = 0; mode < 3; ++mode) {
        for (int f = 0; f < 3; ++f) {
            const int fed = feeds[f];
            printf("ipu_stale: %s, %d quadwords fed; after n words: emptied CMD/TOP, waiting "
                   "CMD/TOP\n",
                   modes[mode], fed);
            for (int n = 1; n <= fed * 4 && n <= 20; ++n) {
                clean();
                D4_MADR = (u32)memory & 0x0FFFFFFF;
                D4_QWC = fed;
                D4_CHCR = 0x101;
                for (int i = 0; i < n; ++i) {
                    IPU_CMD_W = 0x40000000u | (i != 0 ? 32 : 0);
                    wait_idle();
                }
                wait(2000);
                D4_CHCR = 0;
                if (mode != 1) {
                    IPU_CTRL = 1u << 30;
                    wait(10000);
                }
                if (mode != 2) {
                    IPU_CMD_W = 0;
                    wait_idle();
                }
                const u64 cmd0 = IPU_CMD, top0 = IPU_TOP;
                IPU_CMD_W = 0x40000000u;
                wait(50000);
                const u64 cmd1 = IPU_CMD, top1 = IPU_TOP;
                printf("ipu_stale:  %2d: %x%02x/%x%02x %x%02x/%x%02x\n", n, (unsigned)(cmd0 >> 63),
                       (unsigned)cmd0 >> 24, (unsigned)(top0 >> 63), (unsigned)top0 >> 24,
                       (unsigned)(cmd1 >> 63), (unsigned)cmd1 >> 24, (unsigned)(top1 >> 63),
                       (unsigned)top1 >> 24);
            }
        }
    }
    clean();
    printf("ipu_stale finished: ok\n");
    SleepThread();
    return 0;
}
