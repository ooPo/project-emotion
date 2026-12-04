// Times VU1 from its start to seeing it stop, the way tests/hardware/vu_probe.c does, but many
// times in one run and after different things, to find where the 50 to 100 extra cycles come from
// that vu_probe counts when it's started by ps2mcp and not by ps2link.
//
// The program is 20 pairs of NOPs and an end. Round A times it 16 times back to back; round B
// rewrites VU1's 32 KB of memory before each, as vu_probe does for a case; round C also writes
// 16 KB to a host: file before each, as vu_probe does after a case; round D waits for a vertical
// blank's worth of time before each. The first run of all, and C's first, are also given in parts.
// "empty" is two reads of Count with nothing between.
//
// Build:  scripts/ps2dev sh -c 'mips64r5900el-ps2-elf-gcc -O2 -G0 -Wall -D_EE \
//   -I$PS2SDK/ee/include -I$PS2SDK/common/include -T$PS2SDK/ee/startup/linkfile \
//   -L$PS2SDK/ee/lib -Wl,-zmax-page-size=128 experiments/2026-12-03/ps2mcp/vu_start_timing.c \
//   -o build/ps2mcp-try/vu_start_timing.elf -lkernel'

#include <kernel.h>
#include <stdio.h>
#include <string.h>
#include <tamtypes.h>

#define VU1_CODE ((volatile u32*)0x11008000)
#define VU1_DATA ((volatile u32*)0x1100C000)
#define PAIRS 20

static u32 count(void) {
    u32 value;
    asm volatile("mfc0 %0, $9" : "=r"(value));
    return value;
}

static int vu1_busy(void) {
    u32 status;
    asm volatile("cfc2 %0, $29" : "=r"(status));
    return (status & 0x100) != 0;
}

static void vu1_reset(void) {
    asm volatile("ctc2 %0, $28" ::"r"(0x200));
    asm volatile("sync.p");
}

static void vu1_start(u32 address) {
    asm volatile("ctc2 %0, $31" ::"r"(address));
}

static void write_program(void) {
    for (u32 i = 0; i < 2048; ++i) {
        VU1_CODE[i * 2] = 0x8000033C;                                     // Lower: NOP
        VU1_CODE[i * 2 + 1] = 0x000002FF | (i == PAIRS ? 0x40000000 : 0); // Upper: NOP, or the end
    }
    for (u32 i = 0; i < 4096; ++i) {
        VU1_DATA[i] = 0;
    }
}

// What the last timed() saw: the cycles to seeing VU1 busy, and the polls before and while it was.
static u32 last_rise, last_polls_before, last_polls_busy;

static u32 timed(void) {
    vu1_reset();
    asm volatile("sync.l");
    const u32 started = count();
    vu1_start(0);
    u32 before = 0;
    while (!vu1_busy() && ++before < 1000) {
    }
    const u32 risen = count();
    u32 spins = 0;
    while (vu1_busy() && ++spins < 100000000) {
    }
    const u32 stopped = count();
    last_rise = risen - started;
    last_polls_before = before;
    last_polls_busy = spins;
    return stopped - started;
}

static u8 block[16384];

int main(void) {
    printf("vu_start: starting\n");
    u32 results[16];
    FILE* out = fopen("host:build/ps2mcp-try/vu_start.out", "wb");

    const u32 a = count();
    const u32 b = count();
    printf("vu_start: empty %u\n", (unsigned)(b - a));

    write_program();
    const u32 first = timed();
    printf("vu_start: the first of all: %u cycles, %u to busy, %u polls before, %u while busy\n",
           (unsigned)first, (unsigned)last_rise, (unsigned)last_polls_before,
           (unsigned)last_polls_busy);
    for (int i = 0; i < 16; ++i) {
        results[i] = timed();
    }
    printf("vu_start: A back to back:");
    for (int i = 0; i < 16; ++i)
        printf(" %u", (unsigned)results[i]);
    printf("\n");

    for (int i = 0; i < 8; ++i) {
        write_program();
        results[i] = timed();
    }
    printf("vu_start: B after rewriting VU1's memory:");
    for (int i = 0; i < 8; ++i)
        printf(" %u", (unsigned)results[i]);
    printf("\n");

    for (int i = 0; i < 8; ++i) {
        if (out != NULL)
            fwrite(block, 1, sizeof(block), out);
        write_program();
        results[i] = timed();
        if (i == 0) {
            results[8] = last_rise, results[9] = last_polls_before, results[10] = last_polls_busy;
        }
    }
    printf("vu_start: C's first: %u to busy, %u polls before, %u while busy\n",
           (unsigned)results[8], (unsigned)results[9], (unsigned)results[10]);
    printf("vu_start: C after a host: write and rewriting:");
    for (int i = 0; i < 8; ++i)
        printf(" %u", (unsigned)results[i]);
    printf("\n");

    for (int i = 0; i < 8; ++i) {
        const u32 from = count();
        while (count() - from < 5000000) { // 17 ms: a vertical blank passes
        }
        results[i] = timed();
    }
    printf("vu_start: D after 17 ms:");
    for (int i = 0; i < 8; ++i)
        printf(" %u", (unsigned)results[i]);
    printf("\n");

    if (out != NULL)
        fclose(out);
    printf("vu_start finished\n");
    SleepThread();
    return 0;
}
