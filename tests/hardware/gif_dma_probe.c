// What the GIF makes of a DMA to PATH3 on a real PS2: whether a chain with TTE passes its tags
// on, and what GIF_STAT says once a transfer ends inside a GIF packet. Loaded through ps2link;
// scripts/gif-dma-probe runs it on the console and in the emulator and compares what each prints.
//
// Every packet writes only NOP descriptors, so the GS draws nothing. After each transfer the
// program reads GIF_STAT, then pauses the GIF and reads the tag it holds (GIF_TAG0 to 3), GIF_CNT,
// GIF_P3CNT and GIF_P3TAG, and prints them as
//   gif_dma: <test> <stat> <tag0> <tag1> <tag2> <tag3> <cnt> <p3cnt> <p3tag>
// A reset of the GIF comes between tests.
//
// The program runs in user mode, where the kernel maps the registers at their physical
// addresses and main memory uncached at 0x20000000 above it.

#include <kernel.h>
#include <stdio.h>
#include <tamtypes.h>

#define REG(address) (*(volatile u32*)(address))
#define GIF_CTRL REG(0x10003000)
#define GIF_STAT REG(0x10003020)
#define GIF_TAG(i) REG(0x10003040 + (i) * 0x10)
#define GIF_CNT REG(0x10003080)
#define GIF_P3CNT REG(0x10003090)
#define GIF_P3TAG REG(0x100030A0)
#define D2_CHCR REG(0x1000A000)
#define D2_MADR REG(0x1000A010)
#define D2_QWC REG(0x1000A020)
#define D2_TADR REG(0x1000A030)

#define UNCACHED 0x20000000
#define CHCR_NORMAL 0x101 // From memory, started
#define CHCR_CHAIN 0x105
#define CHCR_TTE 0x40

// GIFtags of one NOP register a loop, ending the packet or not.
#define PACKET_EOP 0x1000000000008001ull
#define PACKET_OPEN 0x1000000000000001ull
#define NOP_REGS 0xFull

// DMA tags.
#define DMA_CNT(qwc) ((1ull << 28) | (qwc))
#define DMA_END(qwc) ((7ull << 28) | (qwc))

static u64 memory[64] __attribute__((aligned(64)));
#define words ((u64*)((u32)memory | UNCACHED))

static void put(int quadword, u64 low, u64 high) {
    words[quadword * 2] = low;
    words[quadword * 2 + 1] = high;
}

static void run(const char* name, u32 chcr, u32 qwc) {
    GIF_CTRL = 1; // Reset
    D2_QWC = qwc;
    D2_MADR = (u32)memory;
    D2_TADR = (u32)memory;
    D2_CHCR = chcr;
    u32 polls = 0;
    while ((D2_CHCR & 0x100) && ++polls < 1000000) {
    }
    for (volatile int i = 0; i < 10000; ++i) {
    }
    const u32 stat = GIF_STAT;
    GIF_CTRL = 8; // Pause, so the tag registers can be read
    for (volatile int i = 0; i < 1000; ++i) {
    }
    const u32 tag0 = GIF_TAG(0), tag1 = GIF_TAG(1), tag2 = GIF_TAG(2), tag3 = GIF_TAG(3);
    const u32 cnt = GIF_CNT, p3cnt = GIF_P3CNT, p3tag = GIF_P3TAG;
    GIF_CTRL = 0;
    GIF_CTRL = 1;
    printf("gif_dma: %s %08x %08x %08x %08x %08x %08x %08x %08x%s\n", name, (unsigned)stat,
           (unsigned)tag0, (unsigned)tag1, (unsigned)tag2, (unsigned)tag3, (unsigned)cnt,
           (unsigned)p3cnt, (unsigned)p3tag, polls == 1000000 ? " (the DMA didn't end)" : "");
}

// A chain: a CNT carrying one packet, then an END with no data, with the upper halves given,
// which TTE would send on. Zero there reads as a GIFtag of no loops that doesn't end its
// packet.
static void chain(u64 eop, u64 first_upper, u64 end_upper) {
    put(0, DMA_CNT(2), first_upper);
    put(1, eop, NOP_REGS);
    put(2, 0, 0);
    put(3, DMA_END(0), end_upper);
}

int main(void) {
    printf("gif_dma: starting\n");

    // Normal transfers of a packet that ends, and of one that doesn't.
    put(0, PACKET_EOP, NOP_REGS);
    put(1, 0, 0);
    run("normal-eop", CHCR_NORMAL, 2);
    put(0, PACKET_OPEN, NOP_REGS);
    run("normal-open", CHCR_NORMAL, 2);

    // Chains without TTE, and with it, tags' upper halves zero.
    chain(PACKET_EOP, 0, 0);
    run("chain-eop", CHCR_CHAIN, 0);
    run("chain-tte-zero", CHCR_CHAIN | CHCR_TTE, 0);
    chain(PACKET_OPEN, 0, 0);
    run("chain-open", CHCR_CHAIN, 0);

    // With TTE, each upper half a GIFtag of no loops that ends its packet, marked in PRIM's
    // bits (PRE clear, so it sets nothing), to tell which the GIF read last.
    chain(PACKET_EOP, 0x8000ull | (1ull << 47), 0x8000ull | (2ull << 47));
    run("chain-tte-tags", CHCR_CHAIN | CHCR_TTE, 0);
    // The same, upper halves that open a packet of one NOP loop each: if the GIF takes them, the
    // END's leaves it waiting for data.
    chain(PACKET_EOP, PACKET_OPEN, PACKET_OPEN);
    run("chain-tte-open", CHCR_CHAIN | CHCR_TTE, 0);

    printf("gif_dma finished: ok\n");
    SleepThread();
    return 0;
}
