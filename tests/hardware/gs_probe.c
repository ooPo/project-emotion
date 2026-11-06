// Runs a list of GS register writes on a real PS2 and sends back what it reads from VRAM, so the
// emulator's GS can be held to the hardware's. Loaded through ps2link, it reads host:probe.cmd
// and writes host:probe.out. scripts/gs-probe makes the commands and compares the results, and
// gs-replay runs the same commands through the emulator.
//
// probe.cmd is little-endian 64-bit words: the magic "GSPROBE1", then commands, each a kind and
// its operands, ending with kind 0:
//   1 register value               write a GS register, through PATH3 as A+D
//   2 bitbltbuf trxpos trxreg qwc  read qwc quadwords of VRAM back to the host
// probe.out is every read's data, one after another.

#include <dma.h>
#include <kernel.h>
#include <libgs.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tamtypes.h>

#define GS_PMODE ((volatile u64*)0x12000000)
#define GS_DISPFB1 ((volatile u64*)0x12000070)
#define GS_DISPLAY1 ((volatile u64*)0x12000080)
#define GS_BGCOLOR ((volatile u64*)0x120000E0)
#define GS_CSR ((volatile u64*)0x12001000)
#define GS_BUSDIR ((volatile u64*)0x12001040)
#define VIF1_STAT ((volatile u32*)0x10003C00)
#define D1_CHCR ((volatile u32*)0x10009000)
#define D1_MADR ((volatile u32*)0x10009010)
#define D1_QWC ((volatile u32*)0x10009020)

#define CSR_FINISH 2
#define REG_BITBLTBUF 0x50
#define REG_TRXPOS 0x51
#define REG_TRXREG 0x52
#define REG_TRXDIR 0x53
#define REG_FINISH 0x61

// Register writes wait here until a read or the end sends them.
#define MOST_WRITES 4000
static u64 packet[(MOST_WRITES + 1) * 2] __attribute__((aligned(64)));
static int pending = 0;

static void send_writes(void) {
    if (pending == 0) {
        return;
    }
    // One GIF tag: PACKED, one register, A+D, as many loops as writes, ending the packet.
    packet[0] = (u64)pending | ((u64)1 << 15) | ((u64)1 << 60);
    packet[1] = 0xE;
    FlushCache(0);
    dma_channel_send_normal(DMA_CHANNEL_GIF, packet, pending + 1, 0, 0);
    dma_channel_wait(DMA_CHANNEL_GIF, 0);
    pending = 0;
}

static void write_register(u64 reg, u64 value) {
    if (pending == MOST_WRITES) {
        send_writes();
    }
    packet[2 + pending * 2] = value;
    packet[3 + pending * 2] = reg;
    ++pending;
}

// Waits for everything drawn so far, then turns the bus around and reads the area back through
// VIF1's DMA channel, as the GS User's Manual describes for transfers from local memory.
static int read_back(u64 bitbltbuf, u64 trxpos, u64 trxreg, u32 qwc, void* into) {
    *GS_CSR = CSR_FINISH;
    write_register(REG_BITBLTBUF, bitbltbuf);
    write_register(REG_TRXPOS, trxpos);
    write_register(REG_TRXREG, trxreg);
    write_register(REG_FINISH, 0);
    write_register(REG_TRXDIR, 1);
    send_writes();

    int spins = 0;
    while ((*GS_CSR & CSR_FINISH) == 0) {
        if (++spins > 100000000) {
            printf("gs_probe: drawing never finished\n");
            return 0;
        }
    }

    FlushCache(0);
    *VIF1_STAT = 1 << 23; // VIF1's FIFO runs from the GS to memory
    *GS_BUSDIR = 1;
    asm volatile("sync.l");

    *D1_MADR = (u32)into & 0x0FFFFFFF;
    *D1_QWC = qwc;
    *D1_CHCR = 0x100; // To memory, normal mode, start
    asm volatile("sync.l");

    spins = 0;
    while ((*D1_CHCR & 0x100) != 0) {
        if (++spins > 100000000) {
            printf("gs_probe: read back stalled with %u quadwords left\n", (unsigned)*D1_QWC);
            *D1_CHCR = 0;
            break;
        }
    }

    *VIF1_STAT = 0;
    *GS_BUSDIR = 0;
    *GS_CSR = CSR_FINISH;
    asm volatile("sync.l");
    InvalidDCache(into, (u8*)into + qwc * 16 - 1);
    return spins <= 100000000;
}

static u8* read_file(const char* name, int* size) {
    FILE* file = fopen(name, "rb");
    if (file == NULL) {
        printf("gs_probe: can't open %s\n", name);
        return NULL;
    }
    fseek(file, 0, SEEK_END);
    *size = (int)ftell(file);
    fseek(file, 0, SEEK_SET);
    u8* bytes = memalign(64, *size);
    const size_t got = bytes != NULL ? fread(bytes, 1, *size, file) : 0;
    if (got != (size_t)*size) {
        printf("gs_probe: read %d of %d bytes of %s\n", (int)got, *size, name);
        free(bytes);
        bytes = NULL;
    }
    fclose(file);
    return bytes;
}

int main(void) {
    printf("gs_probe: starting\n");
    dma_channel_initialize(DMA_CHANNEL_GIF, NULL, 0);
    dma_channel_fast_waits(DMA_CHANNEL_GIF);
    GsResetGraph(GS_INIT_RESET, GS_INTERLACED, GS_MODE_NTSC, GS_FFMD_FIELD);

    // Shows the probes' 512x256 frame at the start of VRAM on read circuit 1, so what they draw
    // can be watched. Nothing they read back depends on it.
    *GS_PMODE = 1 | (1 << 2) | (1 << 5) | (0xFF << 8);
    *GS_DISPFB1 = (u64)(512 / 64) << 9;
    *GS_DISPLAY1 = 652 | (50 << 12) | (4 << 23) | ((u64)2559 << 32) | ((u64)255 << 44);
    *GS_BGCOLOR = 0x402020;

    int size = 0;
    u8* commands = read_file("host:probe.cmd", &size);
    if (commands == NULL || size < 8 || memcmp(commands, "GSPROBE1", 8) != 0) {
        printf("gs_probe: no commands in host:probe.cmd\n");
        SleepThread();
    }

    FILE* out = fopen("host:probe.out", "wb");
    if (out == NULL) {
        printf("gs_probe: can't write host:probe.out\n");
        SleepThread();
    }

    const u64* word = (const u64*)(commands + 8);
    const u64* end = (const u64*)(commands + size);
    int reads = 0;
    int ok = 1;
    while (word < end && *word != 0) {
        const u64 kind = *word++;
        if (kind == 1) {
            write_register(word[0], word[1]);
            word += 2;
        } else if (kind == 2) {
            const u32 qwc = (u32)word[3];
            void* data = memalign(64, qwc * 16);
            memset(data, 0xCD, qwc * 16);
            ok = read_back(word[0], word[1], word[2], qwc, data) && ok;
            fwrite(data, 16, qwc, out);
            free(data);
            word += 4;
            ++reads;
        } else {
            printf("gs_probe: unknown command %u\n", (unsigned)kind);
            ok = 0;
            break;
        }
    }
    send_writes();
    fclose(out);
    printf("gs_probe finished: %s, %d reads\n", ok ? "ok" : "FAILED", reads);
    SleepThread();
    return 0;
}
