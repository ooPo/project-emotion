// What moves GIF_CNT's upper field on a PS2: gif-dma-probe reads it 0x233, 0x236, 0x238 and on
// from test to test, with nothing touching VU1. This sends the same packets of NOP registers
// to PATH3 by DMA, as that probe does, and reads GIF_CNT under one change at a time: read
// again and again, after a wait, after resets alone, after packets of other lengths, paused
// and not. Loaded through ps2link by run.py; every loop is bounded and the GS draws nothing.
#include <kernel.h>
#include <stdio.h>
#include <tamtypes.h>

#define REG(address) (*(volatile u32*)(address))
#define GIF_CTRL REG(0x10003000)
#define GIF_STAT REG(0x10003020)
#define GIF_CNT REG(0x10003080)
#define D2_CHCR REG(0x1000A000)
#define D2_MADR REG(0x1000A010)
#define D2_QWC REG(0x1000A020)
#define T0_COUNT REG(0x10000000)
#define UNCACHED 0x20000000

static u64 memory[128] __attribute__((aligned(64)));
#define words ((u64*)((u32)memory | UNCACHED))

static void wait(int loops) {
    for (volatile int i = 0; i < loops; ++i) {
    }
}

// A packet of `loops` NOP registers by DMA, then GIF_CNT read paused, `reads` times.
static u64 eop = 0x8000;

static void send(const char* name, int loops, int before, int resets) {
    for (int i = 0; i < resets; ++i) {
        GIF_CTRL = 1;
    }
    wait(before);
    words[0] = 0x1000000000000000ull | eop | (u64)loops;
    words[1] = 0xFull;
    for (int i = 0; i < loops; ++i) {
        words[2 + i * 2] = 0;
        words[3 + i * 2] = 0;
    }
    D2_QWC = 1 + loops;
    D2_MADR = (u32)memory;
    D2_CHCR = 0x101;
    u32 polls = 0;
    while ((D2_CHCR & 0x100) && ++polls < 1000000) {
    }
    wait(10000);
    const u32 running = GIF_CNT;
    GIF_CTRL = 8;
    wait(1000);
    const u32 a = GIF_CNT, b = GIF_CNT;
    wait(100000);
    const u32 c = GIF_CNT;
    GIF_CTRL = 0;
    const u32 d = GIF_CNT;
    printf("gif_cnt: %s loops %d wait %d resets %d: running %08x paused %08x %08x later %08x resumed %08x\n",
           name, loops, before, resets, (unsigned)running, (unsigned)a, (unsigned)b, (unsigned)c,
           (unsigned)d);
}

int main(void) {
    printf("gif_cnt: starting, GIF_CNT %08x\n", (unsigned)GIF_CNT);
    GIF_CTRL = 1;
    printf("gif_cnt: after a reset %08x\n", (unsigned)GIF_CNT);
    for (int i = 0; i < 6; ++i) {
        send("same", 1, 0, 1);
    }
    send("waited", 1, 3000000, 1);
    send("waited", 1, 3000000, 1);
    send("same", 1, 0, 1);
    send("resets", 1, 0, 8);
    send("resets", 1, 0, 8);
    send("no-reset", 1, 0, 0);
    send("no-reset", 1, 0, 0);
    send("no-reset", 1, 0, 0);
    send("longer", 4, 0, 1);
    send("longer", 16, 0, 1);
    send("longer", 60, 0, 1);
    send("same", 1, 0, 1);
    send("same", 1, 0, 1);
    // Packets that don't end: what the GIF counts while it waits for a tag.
    eop = 0;
    send("open", 1, 0, 1);
    send("open", 1, 0, 1);
    send("open", 4, 0, 1);
    send("open-no-reset", 1, 0, 0);
    send("open-no-reset", 1, 0, 0);
    eop = 0x8000;
    send("after-open-no-reset", 1, 0, 0);
    send("same", 1, 0, 1);
    send("same", 1, 0, 1);
    printf("gif_cnt finished: ok\n");
    SleepThread();
    return 0;
}
