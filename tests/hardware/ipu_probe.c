// Runs a list of IPU commands on a real PS2 and sends back everything each one gives, so the
// emulator's IPU can be held to the hardware's. Loaded through ps2link, it reads host:probe.in
// and writes host:probe.out; the emulator runs the same program, with --host serving the same
// files. scripts/ipu-probe makes the commands and compares the results.
//
// probe.in is little-endian 32-bit words: the magic "IPUPROB1", then commands, each a kind and its
// operands, ending with kind 0:
//   1                    reset the IPU, which empties its FIFOs, and stop feeding it
//   2 control            write IPU_CTRL
//   3 qwc data...        start feeding qwc quadwords of data to the IPU, through DMA channel 4;
//                        the data starts at the next quadword of the file
//   4 command out_qwc    write IPU_CMD, take out_qwc quadwords from the IPU through channel 3,
//                        and wait for both to end
//   5 qwc count indices... data...
//                        start feeding the IPU a DMA chain through channel 4: `count` indices of
//                        tags whose address is an offset into the chain, which the probe
//                        relocates, then the chain, from the next quadword of the file
//   6 chcr               stop channel 4, then start it again with CHCR as given, leaving its
//                        other registers as they were: resuming, as games do
//   7 command out_qwc limit
//                        as 4, but waiting only for IPU_CTRL to show the IPU idle, at most
//                        `limit` EE cycles, timed with Count, whatever channel 3 does; then
//                        channel 3 is stopped. Its record's first word says whether the IPU went
//                        idle, and its last how many cycles that took, or the limit
//   8 normal qwc chcr    stop channel 4 and keep its MADR and QWC, empty the IPU's input, send
//                        `qwc` quadwords (8 at most) of filler through the channel with CHCR as
//                        `normal`, empty the input again, put MADR and QWC back and start the
//                        channel with CHCR as `chcr`: what a game does to convert a picture's
//                        colours between two stretches of a stream it feeds by a chain. Its
//                        record's first word says whether the filler all went, its second and
//                        third are CHCR as read when the channel was stopped and after the
//                        filler, and the rest are 0
// probe.out holds, for each kind 4, six words: whether it finished (1) or timed out (0), IPU_CMD
// as two words, IPU_CTRL, IPU_BP, and how many quadwords channel 4 has fed since the last reset;
// then what channel 3 brought, out_qwc quadwords, with any it didn't bring left as 0xCDCDCDCD.

#include <kernel.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <tamtypes.h>

#define IPU_CMD ((volatile u64*)0x10002000)
#define IPU_CTRL ((volatile u32*)0x10002010)
#define IPU_BP ((volatile u32*)0x10002020)
#define D3_CHCR ((volatile u32*)0x1000B000) // From the IPU
#define D3_MADR ((volatile u32*)0x1000B010)
#define D3_QWC ((volatile u32*)0x1000B020)
#define D4_CHCR ((volatile u32*)0x1000B400) // To the IPU
#define D4_MADR ((volatile u32*)0x1000B410)
#define D4_QWC ((volatile u32*)0x1000B420)
#define D4_TADR ((volatile u32*)0x1000B430)

#define CTRL_BUSY (1u << 31)
#define CTRL_RESET (1u << 30)
#define CHCR_START 0x100
#define SPINS 20000000

static u8 output[0x10000 * 16] __attribute__((aligned(64)));
static u32 feeding = 0; // Quadwords the last kind 3 asked channel 4 for

static inline u32 count(void) {
    u32 value;
    asm volatile("mfc0 %0, $9\n\tsync.p" : "=r"(value));
    return value;
}

// Kind 7: a command, timed until the IPU shows idle.
static void run_timed(u64 command, u32 out_qwc, u32 limit, FILE* out) {
    memset(output, 0xCD, out_qwc * 16);
    FlushCache(0);
    if (out_qwc != 0) {
        *D3_CHCR = 0;
        *D3_MADR = (u32)output & 0x0FFFFFFF;
        *D3_QWC = out_qwc;
        asm volatile("sync.l");
        *D3_CHCR = 0x100;
    }
    const u32 start = count();
    *IPU_CMD = command;
    asm volatile("sync.l");
    u32 took = 0;
    int idle = 0;
    while ((took = count() - start) < limit) {
        if ((*IPU_CTRL & CTRL_BUSY) == 0) {
            idle = 1;
            break;
        }
    }
    *D3_CHCR = 0;
    asm volatile("sync.l");
    const u64 result = *IPU_CMD;
    u32 record[6] = {(u32)idle, (u32)result, (u32)(result >> 32), *IPU_CTRL, *IPU_BP, took};
    InvalidDCache(output, output + out_qwc * 16 - 1);
    fwrite(record, 4, 6, out);
    fwrite(output, 16, out_qwc, out);
}

static void stop_feeding(void) {
    *D4_CHCR = 0;
    *D3_CHCR = 0;
    asm volatile("sync.l");
}

static void reset_ipu(void) {
    stop_feeding();
    feeding = 0;
    *IPU_CTRL = CTRL_RESET;
    asm volatile("sync.l");
    *IPU_CMD = 0; // BCLR, to empty the input FIFO
    for (u32 spins = 0; (*IPU_CTRL & CTRL_BUSY) != 0 && spins < SPINS; ++spins) {
    }
}

static void empty_input(void) {
    *IPU_CMD = 0; // BCLR
    asm volatile("sync.l");
    for (u32 spins = 0; (*IPU_CTRL & CTRL_BUSY) != 0 && spins < SPINS; ++spins) {
    }
}

// Kind 8: another transfer on channel 4 between two stretches of a chain.
static void interlude(u32 normal, u32 qwc, u32 chcr, FILE* out) {
    static u8 filler[8 * 16] __attribute__((aligned(64)));
    memset(filler, 0xEE, sizeof(filler));
    FlushCache(0);
    *D4_CHCR = 0;
    asm volatile("sync.l");
    const u32 stopped = *D4_CHCR;
    const u32 madr = *D4_MADR;
    const u32 left = *D4_QWC;
    empty_input();
    *D4_MADR = (u32)filler & 0x0FFFFFFF;
    *D4_QWC = qwc > 8 ? 8 : qwc;
    asm volatile("sync.l");
    *D4_CHCR = normal;
    asm volatile("sync.l");
    u32 spins = 0;
    while ((*D4_CHCR & CHCR_START) != 0 && spins < SPINS) {
        ++spins;
    }
    const u32 after = *D4_CHCR;
    *D4_CHCR = 0;
    asm volatile("sync.l");
    empty_input();
    *D4_MADR = madr;
    *D4_QWC = left;
    asm volatile("sync.l");
    *D4_CHCR = chcr;
    asm volatile("sync.l");
    u32 record[6] = {(u32)(spins < SPINS), stopped, after, 0, 0, 0};
    fwrite(record, 4, 6, out);
}

static void feed(const u8* data, u32 qwc) {
    FlushCache(0); // The data came through the cache, and DMA reads memory
    *D4_CHCR = 0;
    *D4_MADR = (u32)data & 0x0FFFFFFF;
    *D4_QWC = qwc;
    feeding = qwc;
    asm volatile("sync.l");
    *D4_CHCR = 0x101; // Normal mode, from memory, start
}

static int run_command(u32 command, u32 out_qwc, FILE* out) {
    memset(output, 0xCD, out_qwc * 16);
    FlushCache(0);
    if (out_qwc != 0) {
        *D3_CHCR = 0;
        *D3_MADR = (u32)output & 0x0FFFFFFF;
        *D3_QWC = out_qwc;
        asm volatile("sync.l");
        *D3_CHCR = 0x100; // Normal mode, to memory, start
    }
    *IPU_CMD = command;
    asm volatile("sync.l");

    u32 spins = 0;
    while (((*IPU_CTRL & CTRL_BUSY) != 0 || (*D3_CHCR & CHCR_START) != 0) && spins < SPINS) {
        ++spins;
    }
    const int finished = spins < SPINS;
    if (!finished) {
        *D3_CHCR = 0; // A command that wants more input than it was given waits for it forever
    }
    const u64 result = *IPU_CMD;
    u32 record[6] = {(u32)finished, (u32)result, (u32)(result >> 32),
                     *IPU_CTRL,     *IPU_BP,     feeding != 0 ? feeding - *D4_QWC : 0};
    InvalidDCache(output, output + out_qwc * 16 - 1);
    fwrite(record, 4, 6, out);
    fwrite(output, 16, out_qwc, out);
    return finished;
}

static u8* read_file(const char* name, int* size) {
    FILE* file = fopen(name, "rb");
    if (file == NULL) {
        printf("ipu_probe: can't open %s\n", name);
        return NULL;
    }
    fseek(file, 0, SEEK_END);
    *size = (int)ftell(file);
    fseek(file, 0, SEEK_SET);
    u8* bytes = memalign(64, *size);
    const size_t got = bytes != NULL ? fread(bytes, 1, *size, file) : 0;
    if (got != (size_t)*size) {
        printf("ipu_probe: read %d of %d bytes of %s\n", (int)got, *size, name);
        free(bytes);
        bytes = NULL;
    }
    fclose(file);
    return bytes;
}

int main(void) {
    printf("ipu_probe: starting\n");

    int size = 0;
    u8* commands = read_file("host:probe.in", &size);
    if (commands == NULL || size < 8 || memcmp(commands, "IPUPROB1", 8) != 0) {
        printf("ipu_probe: no commands in host:probe.in\n");
        SleepThread();
    }
    FILE* out = fopen("host:probe.out", "wb");
    if (out == NULL) {
        printf("ipu_probe: can't write host:probe.out\n");
        SleepThread();
    }

    const u32* word = (const u32*)(commands + 8);
    const u32* end = (const u32*)(commands + size);
    int ran = 0;
    int timed_out = 0;
    int ok = 1;
    reset_ipu();
    while (word < end && *word != 0) {
        const u32 kind = *word++;
        if (kind == 1) {
            reset_ipu();
        } else if (kind == 2) {
            *IPU_CTRL = *word++;
            asm volatile("sync.l");
        } else if (kind == 3) {
            const u32 qwc = *word++;
            word = (const u32*)(((u32)word + 15) & ~15u); // The file's buffer is aligned
            feed((const u8*)word, qwc);
            word += qwc * 4;
        } else if (kind == 5) {
            const u32 qwc = *word++;
            const u32 count = *word++;
            const u32* indices = word;
            word = (const u32*)(((u32)(word + count) + 15) & ~15u);
            u32* chain = (u32*)word;
            const u32 base = (u32)chain & 0x0FFFFFFF;
            for (u32 i = 0; i < count; ++i) {
                chain[indices[i] * 4 + 1] += base;
            }
            FlushCache(0);
            *D4_CHCR = 0;
            *D4_QWC = 0;
            *D4_TADR = base;
            feeding = 0;
            asm volatile("sync.l");
            *D4_CHCR = 0x105; // Chain mode, from memory, start
            word += qwc * 4;
        } else if (kind == 6) {
            *D4_CHCR = 0;
            asm volatile("sync.l");
            *D4_CHCR = *word++;
            asm volatile("sync.l");
        } else if (kind == 8) {
            interlude(word[0], word[1], word[2], out);
            word += 3;
            ++ran;
        } else if (kind == 4) {
            timed_out += !run_command(word[0], word[1], out);
            word += 2;
            ++ran;
        } else if (kind == 7) {
            run_timed(word[0], word[1], word[2], out);
            word += 3;
            ++ran;
        } else {
            printf("ipu_probe: unknown command %u\n", (unsigned)kind);
            ok = 0;
            break;
        }
    }
    reset_ipu();
    fclose(out);
    printf("ipu_probe finished: %s, %d commands, %d timed out\n", ok ? "ok" : "FAILED", ran,
           timed_out);
    SleepThread();
    return 0;
}
