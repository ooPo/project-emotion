// The scratchpad's DMA channels in interleave mode on a real PS2: D_SQWC's TQWC quadwords moved,
// then its SQWC skipped, until QWC are done. Loaded through ps2link, it prints its answers a
// line each, "spri: <what> <value>", for scripts/fpu-probe --set interleave to compare with the
// emulator's: the registers after, and which quadword landed where.
//
// Only cases whose QWC is a multiple of a TQWC of 1 or more are here. ps2autotests' source says
// a TQWC of 0, or one over QWC, never ends on a PS2, and a scratchpad transfer holds the bus, so
// nothing could stop it but a reset.

#include <kernel.h>
#include <stdio.h>
#include <string.h>
#include <tamtypes.h>

#define D8_CHCR ((volatile u32*)0x1000D000) // From the scratchpad
#define D9_CHCR ((volatile u32*)0x1000D400) // To the scratchpad
#define MADR(chcr) ((chcr) + 4)
#define QWC(chcr) ((chcr) + 8)
#define SADR(chcr) ((chcr) + 32)
#define D_SQWC ((volatile u32*)0x1000E030)
#define SCRATCHPAD ((volatile u32*)0x70000000)
#define SCRATCHPAD_QWC 1024
#define BUFFER_QWC 1100

static u32 buffer[BUFFER_QWC * 4] __attribute__((aligned(4096)));
#define UNCACHED ((volatile u32*)((u32)buffer | 0x20000000))

static void fill(void) {
    for (u32 i = 0; i < SCRATCHPAD_QWC; ++i) {
        SCRATCHPAD[i * 4] = 0x5C000000 | i;
    }
    for (u32 i = 0; i < BUFFER_QWC; ++i) {
        UNCACHED[i * 4] = 0xB0000000 | i;
    }
}

// Which quadwords of `words` hold the other side's marker, as "place=source" pairs, 12 a line.
static void report(const char* name, const volatile u32* words, u32 count, u32 marker) {
    char line[200];
    u32 used = 0, part = 0, found = 0;
    for (u32 i = 0; i < count; ++i) {
        const u32 word = words[i * 4];
        if ((word & 0xFF000000) != marker) {
            continue;
        }
        used += (u32)sprintf(line + used, "%s%u=%u", used ? "," : "", (unsigned)i,
                             (unsigned)(word & 0xFFFFFF));
        if (++found % 12 == 0) {
            printf("spri: %s landed-%u %s\n", name, (unsigned)part++, line);
            used = 0;
        }
    }
    if (used != 0) {
        printf("spri: %s landed-%u %s\n", name, (unsigned)part, line);
    }
    printf("spri: %s landed-count %u\n", name, (unsigned)found);
}

static void run(int to, u32 mode, u32 skip, u32 transfer, u32 qwc) {
    volatile u32* const chcr = to ? D9_CHCR : D8_CHCR;
    const u32 base = (u32)buffer & 0x0FFFFFFF;
    char name[64];
    sprintf(name, "%s-%s-skip%u-transfer%u-qwc%u", to ? "to" : "from",
            mode == 2 ? "interleave" : "normal", (unsigned)skip, (unsigned)transfer, (unsigned)qwc);
    fill();
    *D_SQWC = skip | (transfer << 16);
    *SADR(chcr) = 0;
    *MADR(chcr) = base;
    *QWC(chcr) = qwc;
    asm volatile("sync.l");
    *chcr = 0x100 | (mode << 2);
    u32 spins = 0;
    while ((*chcr & 0x100) != 0 && spins < 1000000) {
        ++spins;
    }
    const u32 chcr_after = *chcr;
    *chcr = 0;
    *D_SQWC = 0;
    printf("spri: %s chcr %08x\n", name, (unsigned)chcr_after);
    printf("spri: %s qwc %08x\n", name, (unsigned)*QWC(chcr));
    printf("spri: %s sadr %08x\n", name, (unsigned)*SADR(chcr));
    printf("spri: %s madr-less-base %08x\n", name, (unsigned)(*MADR(chcr) - base));
    if (to) {
        report(name, SCRATCHPAD, SCRATCHPAD_QWC, 0xB0000000);
    } else {
        report(name, UNCACHED, BUFFER_QWC, 0x5C000000);
    }
}

int main(void) {
    printf("spr_interleave_probe: starting\n");
    static const u32 cases[][3] = {{0, 1, 3},  {1, 1, 3},   {2, 1, 3},   {3, 1, 3},
                                   {1, 2, 4},  {1, 3, 6},   {2, 2, 6},   {3, 3, 9},
                                   {14, 1, 2}, {128, 1, 2}, {255, 1, 4}, {1, 128, 128}};
    for (int to = 1; to >= 0; --to) {
        run(to, 0, 1, 1, 3); // Normal mode, with D_SQWC set all the same
        for (u32 i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
            printf("spr_interleave_probe: next is %s skip %u transfer %u qwc %u\n",
                   to ? "to" : "from", (unsigned)cases[i][0], (unsigned)cases[i][1],
                   (unsigned)cases[i][2]);
            run(to, 2, cases[i][0], cases[i][1], cases[i][2]);
        }
    }
    printf("spr_interleave_probe finished: ok\n");
    SleepThread();
    return 0;
}
