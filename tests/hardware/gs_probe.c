// Runs a list of GS register writes on a real PS2 and sends back what it reads from VRAM, so the
// emulator's GS can be held to the hardware's. Loaded through ps2link, it reads host:probe.cmd
// and writes host:probe.out. scripts/gs-probe makes the commands and compares the results, and
// gs-replay runs the same commands through the emulator.
//
// probe.cmd is little-endian 64-bit words: the magic "GSPROBE1", then commands, each a kind and
// its operands, ending with kind 0:
//   1 register value               write a GS register, through PATH3 as A+D
//   2 bitbltbuf trxpos trxreg qwc  read qwc quadwords of VRAM back to the host
//                                  bitbltbuf's top two bits, which the GS has no use for, are
//                                  CHCR's TTE and TIE for the read's channel, as Gran Turismo 4
//                                  sets them
//   3 path qwc quadwords...        send GIF packets as they are, through PATH1 (VU1's XGKICK, from
//                                  its data memory), PATH2 (VIF1's DIRECT) or PATH3 (the GIF's
//                                  DMA channel), and wait for them; two words a quadword
//                                  Path 4 is PATH3 as a DMA chain: the first quadword holds
//                                  CHCR's TTE and TIE bits, the number of tags whose address
//                                  is an offset into the chain, and the number of quadwords at
//                                  the end that go to the scratchpad instead; then those tags'
//                                  indices, four to a quadword; then the chain, from its first
//                                  tag. A tag's address with bit 31 set is in the scratchpad
//                                  Path 5 is the same chain on the scratchpad's channel in
//                                  (SPR-to) instead, to the scratchpad's start, cleared first;
//                                  then the header's count of the scratchpad's quadwords sent
//                                  to the GIF as an IMAGE packet, for a transfer set up before.
//                                  Path 6 puts the packet in the scratchpad, moves it to memory
//                                  with the scratchpad's channel out (SPR-from) in normal mode, and
//                                  sends it from there Path 7 is PATH3 through the MFIFO: the first
//                                  quadword says where in a 64-quadword ring the chain goes; the
//                                  chain, of tags whose data follows them, goes from the scratchpad
//                                  into the ring on SPR-from, and the GIF's channel drains it Path
//                                  8 is PATH3 in normal mode with CHCR's TTE set, which normal mode
//                                  has no tags for, as Shadow of the Colossus sends Path 9 is the
//                                  scratchpad's channel in (SPR-to) in normal mode: the first
//                                  quadword holds CHCR's TTE bit and how many of the scratchpad's
//                                  quadwords go on to the GIF as an IMAGE after, as path 5's do;
//                                  the rest goes to the scratchpad's start, cleared first. Tekken
//                                  Tag Tournament sets TTE so
// probe.out is every read's data, one after another. scripts/gif-packet-probe sends packets.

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
#define D2_CHCR ((volatile u32*)0x1000A000)
#define D2_QWC ((volatile u32*)0x1000A020)
#define D2_TADR ((volatile u32*)0x1000A030)
#define D2_ASR0 ((volatile u32*)0x1000A040)
#define D2_ASR1 ((volatile u32*)0x1000A050)
#define SCRATCHPAD ((volatile u64*)0x70000000)
#define D2_MADR ((volatile u32*)0x1000A010)
#define D8_CHCR ((volatile u32*)0x1000D000)
#define D8_MADR ((volatile u32*)0x1000D010)
#define D8_QWC ((volatile u32*)0x1000D020)
#define D8_SADR ((volatile u32*)0x1000D080)
#define D9_CHCR ((volatile u32*)0x1000D400)
#define D9_MADR ((volatile u32*)0x1000D410)
#define D9_QWC ((volatile u32*)0x1000D420)
#define D9_TADR ((volatile u32*)0x1000D430)
#define D9_SADR ((volatile u32*)0x1000D480)
#define D_CTRL ((volatile u32*)0x1000E000)
#define D_RBSR ((volatile u32*)0x1000E040)
#define D_RBOR ((volatile u32*)0x1000E050)
#define RING_QWC 64
static u64 ring[RING_QWC * 2] __attribute__((aligned(RING_QWC * 16)));
#define GIF_STAT ((volatile u32*)0x10003020)
#define VU1_CODE ((volatile u32*)0x11008000)
#define VU1_DATA ((volatile u32*)0x1100C000)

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
    const u32 chcr_bits = (u32)(bitbltbuf >> 56) & 0xC0;
    bitbltbuf &= ~(3ull << 62);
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
    *D1_CHCR = 0x100 | chcr_bits; // To memory, normal mode, start
    asm volatile("sync.l");

    spins = 0;
    while ((*D1_CHCR & 0x100) != 0) {
        if (++spins > 100000000) {
            printf("gs_probe: read back stalled with %u quadwords left\n", (unsigned)*D1_QWC);
            *D1_CHCR = 0;
            break;
        }
    }

    if (chcr_bits != 0) {
        *(volatile u32*)0x1000E010 = 1u << 1; // The channel's flag in D_STAT
    }
    *VIF1_STAT = 0;
    *GS_BUSDIR = 0;
    *GS_CSR = CSR_FINISH;
    asm volatile("sync.l");
    InvalidDCache(into, (u8*)into + qwc * 16 - 1);
    return spins <= 100000000;
}

static int vu1_busy(void) {
    u32 status;
    asm volatile("cfc2 %0, $29" : "=r"(status));
    return (status & 0x100) != 0;
}

// Waits for a DMA channel's start bit to fall; whether it did.
static int wait_channel(volatile u32* chcr) {
    for (int spins = 0; spins < 100000000; ++spins) {
        if ((*chcr & 0x100) == 0) {
            return 1;
        }
    }
    return 0;
}

#define MOST_PACKET 4096
static u64 path_buffer[(MOST_PACKET + 1) * 2] __attribute__((aligned(64)));

// GIF packets through one path, as they are. PATH1 copies them to VU1's data memory and runs a
// microprogram that kicks from address 0 and ends; PATH2 sends them behind a DIRECT through VIF1;
// PATH3 sends them through the GIF's own channel. Each waits for its path to finish.
static int send_path(u32 path, const u64* quadwords, u32 qwc) {
    send_writes();
    if (qwc > MOST_PACKET) {
        return 0;
    }
    int ok = 1;
    if (path == 8) {
        memcpy(path_buffer, quadwords, qwc * 16);
        FlushCache(0);
        *D2_MADR = (u32)path_buffer & 0x0FFFFFFF;
        *D2_QWC = qwc;
        asm volatile("sync.l");
        *D2_CHCR = 0x141; // Normal mode, from memory, TTE, start
        ok = wait_channel(D2_CHCR);
        if (!ok) {
            *D2_CHCR = 0;
        }
    } else if (path == 9) {
        const u32 bits = (u32)quadwords[0];
        const u32 carried = (u32)(quadwords[0] >> 32);
        memcpy(path_buffer, quadwords + 2, (qwc - 1) * 16);
        for (u32 i = 0; i < 1024; ++i) {
            SCRATCHPAD[i] = 0;
        }
        FlushCache(0);
        *D9_MADR = (u32)path_buffer & 0x0FFFFFFF;
        *D9_QWC = qwc - 1;
        *D9_SADR = 0;
        *D9_CHCR = 0x101 | (bits & 0x40); // Normal mode, from memory, start
        asm volatile("sync.l");
        ok = wait_channel(D9_CHCR);
        if (ok && carried != 0) {
            static u64 image_tag[2] __attribute__((aligned(16)));
            image_tag[0] = carried | 1ull << 15 | 2ull << 58;
            image_tag[1] = 0;
            FlushCache(0);
            dma_channel_send_normal(DMA_CHANNEL_GIF, image_tag, 1, 0, 0);
            dma_channel_wait(DMA_CHANNEL_GIF, 0);
            *D2_MADR = 0x80000000;
            *D2_QWC = carried;
            *D2_CHCR = 0x101;
            asm volatile("sync.l");
            ok = wait_channel(D2_CHCR);
        }
        if (!ok) {
            *D2_CHCR = 0;
            *D9_CHCR = 0;
        }
        *(volatile u32*)0x1000E010 = 1u << 9 | 1u << 2;
    } else if (path == 3) {
        memcpy(path_buffer, quadwords, qwc * 16);
        FlushCache(0);
        dma_channel_send_normal(DMA_CHANNEL_GIF, path_buffer, qwc, 0, 0);
        dma_channel_wait(DMA_CHANNEL_GIF, 0);
    } else if (path == 7) {
        const u32 place = (u32)quadwords[0];
        const u32 chain_qwc = qwc - 1;
        if (chain_qwc > RING_QWC - 1) {
            return 0;
        }
        for (u32 i = 0; i < chain_qwc * 2; ++i) {
            SCRATCHPAD[i] = quadwords[2 + i];
        }
        memset(ring, 0, sizeof(ring));
        FlushCache(0);
        const u32 ring_base = (u32)ring & 0x0FFFFFFF;
        *D_RBOR = ring_base;
        *D_RBSR = RING_QWC * 16 - 16;
        *D_CTRL = (*D_CTRL & ~0xCu) | (3u << 2); // MFIFO, drained by the GIF
        *D8_SADR = 0;
        *D8_MADR = ring_base + place * 16;
        *D8_QWC = chain_qwc;
        *D2_QWC = 0;
        *D2_TADR = ring_base + place * 16;
        asm volatile("sync.l");
        *D8_CHCR = 0x100; // SPR-from: normal mode, to memory, start
        *D2_CHCR = 0x105; // Chain mode, from memory, start
        ok = wait_channel(D2_CHCR);
        if (!ok) {
            *D2_CHCR = 0;
        }
        *D8_CHCR = 0;
        *D_CTRL &= ~0xCu; // No MFIFO
    } else if (path == 6) {
        // Into the scratchpad by hand, out through SPR-from to memory, then to the GIF.
        for (u32 i = 0; i < qwc * 2; ++i) {
            SCRATCHPAD[i] = quadwords[i];
        }
        memset(path_buffer, 0, qwc * 16);
        FlushCache(0);
        *D8_SADR = 0;
        *D8_MADR = (u32)path_buffer & 0x0FFFFFFF;
        *D8_QWC = qwc;
        *D8_CHCR = 0x100; // To memory, normal mode, start
        asm volatile("sync.l");
        ok = wait_channel(D8_CHCR);
        FlushCache(0);
        if (ok) {
            dma_channel_send_normal(DMA_CHANNEL_GIF, path_buffer, qwc, 0, 0);
            dma_channel_wait(DMA_CHANNEL_GIF, 0);
        }
    } else if (path == 4 || path == 5) {
        const u32 bits = (u32)quadwords[0];
        const u32 relocated = (u32)(quadwords[0] >> 32);
        const u32 in_scratchpad = (u32)quadwords[1];
        const u32 index_qwc = (relocated + 3) / 4;
        const u32* indices = (const u32*)(quadwords + 2);
        const u64* chain = quadwords + 2 + index_qwc * 2;
        const u32 chain_qwc = qwc - 1 - index_qwc - in_scratchpad;
        memcpy(path_buffer, chain, chain_qwc * 16);
        for (u32 i = 0; i < in_scratchpad * 2; ++i) {
            SCRATCHPAD[i] = chain[chain_qwc * 2 + i];
        }
        const u32 base = (u32)path_buffer & 0x0FFFFFFF;
        for (u32 i = 0; i < relocated; ++i) {
            u32* tag = (u32*)(path_buffer + indices[i] * 2);
            tag[1] += base;
        }
        FlushCache(0);
        if (path == 5) {
            // SPR-to fills the scratchpad from its start; what it carried then goes on to the
            // GIF from there.
            for (u32 i = 0; i < 1024; ++i) {
                SCRATCHPAD[i] = 0;
            }
            *D9_QWC = 0;
            *D9_TADR = base;
            *D9_SADR = 0;
            *D9_CHCR = 0x105 | (bits & 0xC0);
            asm volatile("sync.l");
            ok = wait_channel(D9_CHCR);
            const u32 carried = (u32)(quadwords[1] >> 32);
            if (ok && carried != 0) {
                // An IMAGE tag, then the scratchpad as its data.
                static u64 image_tag[2] __attribute__((aligned(16)));
                image_tag[0] = carried | 1ull << 15 | 2ull << 58;
                image_tag[1] = 0;
                FlushCache(0);
                dma_channel_send_normal(DMA_CHANNEL_GIF, image_tag, 1, 0, 0);
                dma_channel_wait(DMA_CHANNEL_GIF, 0);
                *D2_MADR = 0x80000000;
                *D2_QWC = carried;
                *D2_CHCR = 0x101;
                asm volatile("sync.l");
                ok = wait_channel(D2_CHCR);
            }
            *(volatile u32*)0x1000E010 = 1u << 9;
        } else {
            *D2_QWC = 0;
            *D2_TADR = base;
            *D2_ASR0 = 0;
            *D2_ASR1 = 0;
            *D2_CHCR = 0x105 | (bits & 0xC0); // From memory, chain mode, start, with TTE and TIE
            asm volatile("sync.l");
            ok = wait_channel(D2_CHCR);
        }
        if (!ok) {
            *D2_CHCR = 0;
            *D9_CHCR = 0;
        }
        *(volatile u32*)0x1000E010 = 1u << 2; // The channel's flag in D_STAT, which TIE raises
    } else if (path == 2) {
        u32* codes = (u32*)path_buffer;
        codes[0] = 0; // NOP
        codes[1] = 0;
        codes[2] = 0;
        codes[3] = 0x50000000 | qwc; // DIRECT, qwc quadwords
        memcpy(path_buffer + 2, quadwords, qwc * 16);
        FlushCache(0);
        *D1_MADR = (u32)path_buffer & 0x0FFFFFFF;
        *D1_QWC = qwc + 1;
        *D1_CHCR = 0x101; // From memory, normal mode, start
        asm volatile("sync.l");
        ok = wait_channel(D1_CHCR);
    } else if (path == 1) {
        if (qwc > 1000) {
            return 0;
        }
        asm volatile("ctc2 %0, $28" ::"r"(0x200)); // FBRST: reset VU1
        asm volatile("sync.p");
        // XGKICK vi00, then the E bit's NOP and the one after it.
        static const u32 code[6] = {0x800006FC, 0x000002FF, 0x8000033C,
                                    0x400002FF, 0x8000033C, 0x000002FF};
        for (u32 i = 0; i < 6; ++i) {
            VU1_CODE[i] = code[i];
        }
        const u32* words = (const u32*)quadwords;
        for (u32 i = 0; i < qwc * 4; ++i) {
            VU1_DATA[i] = words[i];
        }
        asm volatile("sync.l");
        asm volatile("ctc2 %0, $31" ::"r"(0)); // CMSAR1: start VU1 at 0
        u32 spins = 0;
        while (!vu1_busy() && ++spins < 1000) {
        }
        spins = 0;
        while (vu1_busy() && ++spins < 100000000) {
        }
        ok = spins < 100000000;
    } else {
        return 0;
    }
    // The GIF's PATH1 to PATH3 activity bits, until it has passed everything on.
    for (int spins = 0; spins < 100000000; ++spins) {
        if ((*GIF_STAT & 0xC00) == 0) {
            return ok;
        }
    }
    return 0;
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
        } else if (kind == 3) {
            const u32 path = (u32)word[0];
            const u32 qwc = (u32)word[1];
            if (!send_path(path, word + 2, qwc)) {
                printf("gs_probe: a packet through PATH%u didn't finish\n", (unsigned)path);
                ok = 0;
            }
            word += 2 + qwc * 2;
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
