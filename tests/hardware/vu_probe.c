// Runs VU1 microprograms on a real PS2 and sends back VU1's data memory after each, with how long
// it ran, so the emulator's VU can be held to the hardware's. Loaded through ps2link, it reads
// host:probe.cmd and writes host:probe.out. scripts/vu-probe makes the programs and compares the
// results, and vu-replay runs the same programs through the emulator.
//
// probe.cmd, little-endian: the magic "VUPROBE1", a 32-bit count of cases and a 32-bit zero, then
// each case: its start address in 8-byte units, the bytes of code and of data, a zero, then the
// code, written to micro memory from 0, and the data, written to data memory from 0, each padded
// to 16 bytes. The header's last word has bit 0 set for VU0, and bit 1 for a case that kicks
// to the GS: the GIF is reset before it, and after it the GIF is waited for, to go idle, and
// SIGLBLID read. probe.out has, for each case, the EE cycles from starting VU1 to seeing it stop,
// as a 64-bit number, then SIGLBLID for a kicking case and zero for the rest, then all 16 KB of
// data memory.

#include <kernel.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tamtypes.h>

#define VU1_CODE ((volatile u32*)0x11008000)
#define VU1_DATA ((volatile u32*)0x1100C000)
#define VU1_MEMORY_BYTES 16384
#define VU0_CODE ((volatile u32*)0x11000000)
#define VU0_DATA ((volatile u32*)0x11004000)
#define VU0_MEMORY_BYTES 4096
#define GIF_CTRL ((volatile u32*)0x10003000)
#define GIF_STAT ((volatile u32*)0x10003020)
#define GS_SIGLBLID ((volatile u64*)0x12001080)

// Waits, a while at most, for the GIF to have no path active and nothing in its FIFO.
static int gif_idle(void) {
    for (u32 spins = 0; spins < 10000000; ++spins) {
        if ((*GIF_STAT & 0x1F000C00) == 0) {
            return 1;
        }
    }
    return 0;
}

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
    asm volatile("ctc2 %0, $28" ::"r"(0x200)); // FBRST: reset VU1
    asm volatile("sync.p");
}

static void vu1_start(u32 address) {
    asm volatile("ctc2 %0, $31" ::"r"(address)); // CMSAR1
}

// VU0, for a case whose header's last word has bit 0 set: its own reset, start and busy bit.
static int vu0_busy(void) {
    u32 status;
    asm volatile("cfc2 %0, $29" : "=r"(status));
    return (status & 0x1) != 0;
}

static void vu0_reset(void) {
    asm volatile("ctc2 %0, $28" ::"r"(0x2)); // FBRST: reset VU0
    asm volatile("sync.p");
}

static void vu0_start(u32 address) {
    asm volatile("ctc2 %0, $27\n\tvcallmsr $vi27" ::"r"(address)); // CMSAR0, then start there
}

static u8* read_file(const char* name, int* size) {
    FILE* file = fopen(name, "rb");
    if (file == NULL) {
        printf("vu_probe: can't open %s\n", name);
        return NULL;
    }
    fseek(file, 0, SEEK_END);
    *size = (int)ftell(file);
    fseek(file, 0, SEEK_SET);
    u8* bytes = memalign(64, *size);
    const size_t got = bytes != NULL ? fread(bytes, 1, *size, file) : 0;
    if (got != (size_t)*size) {
        printf("vu_probe: read %d of %d bytes of %s\n", (int)got, *size, name);
        free(bytes);
        bytes = NULL;
    }
    fclose(file);
    return bytes;
}

static void fill(volatile u32* to, const u8* from, u32 bytes, u32 size) {
    for (u32 i = 0; i < size / 4; ++i) {
        u32 word = 0;
        if (i * 4 < bytes) {
            memcpy(&word, from + i * 4, 4);
        }
        to[i] = word;
    }
}

int main(void) {
    printf("vu_probe: starting\n");

    int size = 0;
    u8* commands = read_file("host:probe.cmd", &size);
    if (commands == NULL || size < 16 || memcmp(commands, "VUPROBE1", 8) != 0) {
        printf("vu_probe: no programs in host:probe.cmd\n");
        SleepThread();
    }
    FILE* out = fopen("host:probe.out", "wb");
    if (out == NULL) {
        printf("vu_probe: can't write host:probe.out\n");
        SleepThread();
    }

    u32 cases;
    memcpy(&cases, commands + 8, 4);
    const u8* at = commands + 16;
    static u32 memory[VU1_MEMORY_BYTES / 4] __attribute__((aligned(64)));
    int ok = 1;
    for (u32 n = 0; n < cases; ++n) {
        u32 header[4];
        memcpy(header, at, 16);
        at += 16;
        const u32 start = header[0];
        const u32 code_bytes = header[1];
        const u32 data_bytes = header[2];
        const int vu0 = (header[3] & 1) != 0;
        const int kicks = (header[3] & 2) != 0;
        const u32 memory_bytes = vu0 ? VU0_MEMORY_BYTES : VU1_MEMORY_BYTES;

        if (vu0) {
            vu0_reset();
        } else {
            vu1_reset();
        }
        if (kicks) {
            *GIF_CTRL = 1; // Reset
            asm volatile("sync.l");
        }
        fill(vu0 ? VU0_CODE : VU1_CODE, at, code_bytes, memory_bytes);
        at += (code_bytes + 15) & ~15u;
        fill(vu0 ? VU0_DATA : VU1_DATA, at, data_bytes, memory_bytes);
        at += (data_bytes + 15) & ~15u;
        asm volatile("sync.l");

        // VPU_STAT says VU1 is busy a moment after the start, so the wait first sees it rise.
        const u32 started = count();
        if (vu0) {
            vu0_start(start);
        } else {
            vu1_start(start);
        }
        u32 spins = 0;
        while (!(vu0 ? vu0_busy() : vu1_busy()) && ++spins < 1000) {
        }
        spins = 0;
        while ((vu0 ? vu0_busy() : vu1_busy()) && ++spins < 100000000) {
        }
        const u32 stopped = count();
        if (spins >= 100000000) {
            printf("vu_probe: case %u never stopped\n", (unsigned)n);
            ok = 0;
        }
        u64 label = 0;
        if (kicks) {
            if (!gif_idle()) {
                printf("vu_probe: case %u: the GIF never went idle, GIF_STAT %08x\n", (unsigned)n,
                       (unsigned)*GIF_STAT);
                ok = 0;
            }
            label = *GS_SIGLBLID;
        }

        // VU0's 4 KB, padded with zeros, so every case's answer is the same size.
        for (u32 i = 0; i < VU1_MEMORY_BYTES / 4; ++i) {
            memory[i] = i < memory_bytes / 4 ? (vu0 ? VU0_DATA : VU1_DATA)[i] : 0;
        }
        const u64 cycles[2] = {(u64)(stopped - started), label};
        fwrite(cycles, 8, 2, out);
        fwrite(memory, 1, VU1_MEMORY_BYTES, out);
    }
    fclose(out);
    printf("vu_probe finished: %s, %u cases\n", ok ? "ok" : "FAILED", (unsigned)cases);
    SleepThread();
    return 0;
}
