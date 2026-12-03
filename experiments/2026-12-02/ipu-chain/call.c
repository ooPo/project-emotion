// What channel 4 holds after a CALL or a RET in a chain to the IPU, which a PS2 delivers
// nothing of (scripts/ipu-probe's chains): CHCR, MADR, QWC, TADR and D_STAT a while after the
// start, for a CALL first, a RET first, and a CNT and then a CALL. The IPU is reset before
// and after, every wait is a counted loop, and nothing is decoded. Loaded through ps2link by
// call.py.
#include <kernel.h>
#include <stdio.h>
#include <tamtypes.h>

#define REG(address) (*(volatile u32*)(address))
#define IPU_CTRL REG(0x10002010)
#define IPU_BP REG(0x10002020)
#define D4_CHCR REG(0x1000B400)
#define D4_MADR REG(0x1000B410)
#define D4_QWC REG(0x1000B420)
#define D4_TADR REG(0x1000B430)
#define D_STAT REG(0x1000E010)

static u64 memory[64] __attribute__((aligned(64)));
#define words ((u64*)((u32)memory | 0x20000000))
#define ADDRESS(q) ((u64)(((u32)memory & 0x0FFFFFFF) + (q) * 16))

static void wait(int loops) {
    for (volatile int i = 0; i < loops; ++i) {
    }
}

static void tag(int at, u32 id, u32 qwc, int target) {
    words[at * 2] = (u64)qwc | ((u64)id << 28) | (target < 0 ? 0 : ADDRESS(target) << 32);
    words[at * 2 + 1] = 0;
}

static void run(const char* name) {
    IPU_CTRL = 1u << 30;
    wait(10000);
    D_STAT = 1u << 4; // Clear channel 4's interrupt
    D4_CHCR = 0;
    D4_QWC = 0;
    D4_MADR = 0;
    D4_TADR = (u32)ADDRESS(0);
    D4_CHCR = 0x105;
    wait(200000);
    const u32 chcr = D4_CHCR, madr = D4_MADR, qwc = D4_QWC, tadr = D4_TADR, stat = D_STAT;
    const u32 ctrl = IPU_CTRL, bp = IPU_BP;
    D4_CHCR = 0;
    printf("ipu_call: %s: CHCR %08x MADR +%x QWC %x TADR +%x D_STAT %08x IPU_CTRL %08x BP %08x; "
           "stopped CHCR %08x\n",
           name, (unsigned)chcr, (unsigned)(madr - (u32)ADDRESS(0)), (unsigned)qwc,
           (unsigned)(tadr - (u32)ADDRESS(0)), (unsigned)stat, (unsigned)ctrl, (unsigned)bp,
           (unsigned)D4_CHCR);
    IPU_CTRL = 1u << 30;
    wait(10000);
}

int main(void) {
    for (int i = 0; i < 128; ++i) {
        words[i] = 0x1111111111111111ull * (u64)(i / 2 % 15 + 1);
    }
    // 0: CALL 1 quadword to 4; 2: END 1; 4: CNT 2; 7: RET
    tag(0, 5, 1, 4);
    tag(2, 7, 1, -1);
    tag(4, 1, 2, -1);
    tag(7, 6, 0, -1);
    run("CALL first");
    tag(0, 6, 1, -1);
    run("RET first");
    tag(0, 1, 1, -1); // CNT 1, then at 2 a CALL
    tag(2, 5, 1, 4);
    run("CNT then CALL");
    tag(2, 6, 1, -1);
    run("CNT then RET");
    tag(2, 7, 1, -1);
    run("CNT then END");
    printf("ipu_call finished: ok\n");
    SleepThread();
    return 0;
}
