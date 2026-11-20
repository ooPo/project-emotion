// Reads what the manuals leave open about the EE on a real PS2, and prints it, for
// docs/hardware/ee-hardware.md's list of what's open. Loaded through ps2link; scripts/ee-probe runs
// it and prints what it says.
//
// - PRId and FCR0: the implementation and revision numbers.
// - Which of Cause's IP bits INTC's interrupt, INT0, raises: with interrupts off, which rises
//   first. A handler can't tell: the kernel clears INTC's request before calling it.
// - What the registers the BIOS writes but no manual names read as.
// - How the scratchpad's channels go: a second transfer set up and started straight after a
//   first, as Final Fantasy X does, and how far a transfer of 1,000 quadwords has got when a
//   read of QWC returns, which waits for it.

#include <kernel.h>
#include <stdio.h>
#include <tamtypes.h>

#define I_STAT ((volatile u32*)0x1000F000)
#define I_MASK ((volatile u32*)0x1000F010)
#define DMAC_ENABLER ((volatile u32*)0x1000F520)
#define DMAC_INTEN ((volatile u32*)0x1000F590)

static u32 prid(void) {
    u32 value;
    asm volatile("mfc0 %0, $15" : "=r"(value));
    return value;
}

static u32 fcr0(void) {
    u32 value;
    asm volatile("cfc1 %0, $0" : "=r"(value));
    return value;
}

static u32 cause(void) {
    u32 value;
    asm volatile("mfc0 %0, $13" : "=r"(value));
    return value;
}

static u32 status(void) {
    u32 value;
    asm volatile("mfc0 %0, $12" : "=r"(value));
    return value;
}

static volatile u32 seen_cause = 0;
static volatile u32 seen_status = 0;

static int vblank(int cause_number) {
    (void)cause_number;
    if (seen_cause == 0) {
        seen_status = status();
        seen_cause = cause() | 1; // Bit 0 is always zero, so this marks it seen
    }
    ExitHandler();
    return 0;
}

static volatile u32* handled_count = 0;

static volatile u32 handler_count_at = 0; // COUNT on entering the handler
static volatile u32 last_count = 0;       // The last COUNT the program stored
static volatile u32 handler_last_count = 0; // That, as the handler found it

static int count_vblank(int cause_number) {
    (void)cause_number;
    u32 now;
    asm volatile("mfc0 %0, $9" : "=r"(now));
    handler_last_count = last_count;
    handler_count_at = now;
    if (handled_count != 0) {
        ++*handled_count;
    }
    ExitHandler();
    return 0;
}

#define D_STAT ((volatile u32*)0x1000E010)
#define D9_CHCR ((volatile u32*)0x1000D400)
#define D9_MADR ((volatile u32*)0x1000D410)
#define D9_QWC ((volatile u32*)0x1000D420)
#define D9_SADR ((volatile u32*)0x1000D480)

static volatile u32 dma_handled = 0;
static volatile u32 dma_count_at = 0;
static volatile u32 dma_last_count = 0;

static int count_dma(int channel) {
    (void)channel;
    u32 now;
    asm volatile("mfc0 %0, $9" : "=r"(now));
    dma_last_count = last_count;
    dma_count_at = now;
    ++dma_handled;
    ExitHandler();
    return 0;
}

// Starts one quadword to the scratchpad, normal mode.
static void begin_to_spr(const void* source) {
    FlushCache(0);
    *D9_MADR = (u32)source & 0x0FFFFFFF;
    *D9_SADR = 0;
    *D9_QWC = 1;
    *D9_CHCR = 0x100;
    asm volatile("sync.l");
}

// The same, waited for, with its status left set and its interrupt masked.
static void start_to_spr(const void* source) {
    if ((*D_STAT & (1u << (16 + 9))) != 0) {
        *D_STAT = 1u << (16 + 9);
    }
    *D_STAT = 1u << 9;
    begin_to_spr(source);
    while ((*D9_CHCR & 0x100) != 0) {
    }
}

#define SPR ((volatile u32*)0x70000000)
static u32 spr_source[1000 * 4] __attribute__((aligned(64)));

// Two transfers into the scratchpad, the second's registers written and started while the first
// runs, as Final Fantasy X does: what lands where. A is 96 quadwords to quadword 0, B 96 to
// quadword 128; each source quadword holds its source and index.
static u32 spr_source_b[96 * 4] __attribute__((aligned(64)));

static void spr_to_overlap(u32 gap) {
    for (u32 i = 0; i < 96 * 4; ++i) {
        spr_source[i] = 0xA0000000 | i / 4;
        spr_source_b[i] = 0xB0000000 | i / 4;
    }
    for (u32 i = 0; i < 256 * 4; ++i) {
        SPR[i] = 0;
    }
    FlushCache(0);
    *D9_MADR = (u32)spr_source & 0x0FFFFFFF;
    *D9_SADR = 0;
    *D9_QWC = 96;
    asm volatile("sync.l");
    asm volatile("di; sync.p");
    *D9_CHCR = 0x101;
    for (volatile u32 i = 0; i < gap; ++i) {
    }
    const u32 qwc_then = *D9_QWC, madr_then = *D9_MADR;
    *D9_MADR = (u32)spr_source_b & 0x0FFFFFFF;
    *D9_SADR = 128 * 16;
    *D9_QWC = 96;
    *D9_CHCR = 0x101;
    while ((*D9_CHCR & 0x100) != 0) {
    }
    asm volatile("ei");
    // Runs of what each scratchpad quadword holds: A's, B's, or nothing.
    printf("ee_probe: overlap after %u loops (QWC %u, MADR %+d then):", (unsigned)gap,
           (unsigned)qwc_then, (int)(madr_then - ((u32)spr_source & 0x0FFFFFFF)));
    u32 last = 0xFFFFFFFF, from = 0;
    for (u32 q = 0; q <= 256; ++q) {
        const u32 word = q < 256 ? SPR[q * 4] : 0xFFFFFFFE;
        const u32 kind = word >> 28;
        const u32 index = word & 0xFFFF;
        const u32 key = word == 0 ? 0 : kind << 16 | ((index - q) & 0xFFFF);
        if (key != last) {
            if (q != 0) {
                printf(" [%u-%u]%s", (unsigned)from, (unsigned)(q - 1),
                       last == 0 ? "0" : (last >> 16) == 0xA ? "A" : (last >> 16) == 0xB ? "B" : "?");
                if (last != 0) {
                    printf("@%d", (int)(s16)(last & 0xFFFF));
                }
            }
            last = key;
            from = q;
        }
    }
    printf("\n");
}

// How far a 1000-quadword transfer into the scratchpad has got after a delay, read from QWC once,
// with the cycles from the start to the read, touching nothing else meanwhile.
static void spr_to_rate(u32 gap, u32 channel_base) {
    volatile u32* chcr = (volatile u32*)channel_base;
    volatile u32* madr = (volatile u32*)(channel_base + 0x10);
    volatile u32* qwc = (volatile u32*)(channel_base + 0x20);
    volatile u32* sadr = (volatile u32*)(channel_base + 0x80);
    FlushCache(0);
    *madr = (u32)spr_source & 0x0FFFFFFF;
    *sadr = 0;
    *qwc = 1000;
    asm volatile("sync.l");
    u32 start, now;
    asm volatile("di; sync.p");
    asm volatile("mfc0 %0, $9" : "=r"(start));
    *chcr = channel_base == 0x1000D400 ? 0x101 : 0x100;
    for (volatile u32 i = 0; i < gap; ++i) {
    }
    u32 before;
    asm volatile("mfc0 %0, $9" : "=r"(before));
    const u32 left = *qwc;
    // The load's result used before the clock is read, so that the read waits for it.
    asm volatile("addu %0, %1, $0\n\tmfc0 %0, $9" : "=&r"(now) : "r"(left));
    asm volatile("ei");
    while ((*chcr & 0x100) != 0) {
    }
    printf("ee_probe: %s of 1000: %u left, read from %u cycles to %u\n",
           channel_base == 0x1000D400 ? "SPR-to" : "SPR-from", (unsigned)left,
           (unsigned)(before - start), (unsigned)(now - start));
}

#define D_CTRL ((volatile u32*)0x1000E000)
#define D_RBSR ((volatile u32*)0x1000E040)
#define D_RBOR ((volatile u32*)0x1000E050)
#define D1_TADR ((volatile u32*)0x10009030)
static u32 mfifo_ring[256 * 4] __attribute__((aligned(4096)));

// The same from the scratchpad, but feeding the MFIFO: D_CTRL set for VIF1 to drain a ring of
// 256 quadwords, its read position at the ring's start, and VIF1's channel not started. 32
// quadwords can't fill the ring, so the source never has to wait for room: whether reading QWC
// waits for it as for any scratchpad transfer.
static void spr_from_mfifo_rate(u32 gap) {
    const u32 ctrl = *D_CTRL;
    *D_RBOR = (u32)mfifo_ring & 0x0FFFFFFF;
    *D_RBSR = 256 * 16 - 16;
    *D1_TADR = (u32)mfifo_ring & 0x0FFFFFFF;
    *D_CTRL = (ctrl & ~0xCu) | (2u << 2);
    volatile u32* chcr = (volatile u32*)0x1000D000;
    volatile u32* madr = (volatile u32*)0x1000D010;
    volatile u32* qwc = (volatile u32*)0x1000D020;
    volatile u32* sadr = (volatile u32*)0x1000D080;
    *madr = (u32)mfifo_ring & 0x0FFFFFFF;
    *sadr = 0;
    *qwc = 32;
    asm volatile("sync.l");
    u32 start, before, now;
    asm volatile("di; sync.p");
    asm volatile("mfc0 %0, $9" : "=r"(start));
    *chcr = 0x100;
    for (volatile u32 i = 0; i < gap; ++i) {
    }
    asm volatile("mfc0 %0, $9" : "=r"(before));
    const u32 left = *qwc;
    asm volatile("addu %0, %1, $0\n\tmfc0 %0, $9" : "=&r"(now) : "r"(left));
    asm volatile("ei");
    while ((*chcr & 0x100) != 0) {
    }
    const u32 written = *madr - ((u32)mfifo_ring & 0x0FFFFFFF);
    *D_CTRL = ctrl;
    printf("ee_probe: SPR-from into the MFIFO, 32: %u left, read from %u cycles to %u, MADR +%u\n",
           (unsigned)left, (unsigned)(before - start), (unsigned)(now - start), (unsigned)written);
}

int main(void) {
    printf("ee_probe: starting\n");
    for (u32 gap = 0; gap <= 100; gap += 50) {
        spr_from_mfifo_rate(gap);
    }
    for (u32 gap = 0; gap <= 400; gap += 50) {
        spr_to_rate(gap, 0x1000D400);
    }
    for (u32 gap = 0; gap <= 400; gap += 100) {
        spr_to_rate(gap, 0x1000D000);
    }
    spr_to_overlap(0);
    spr_to_overlap(5);
    spr_to_overlap(20);
    spr_to_overlap(60);
    spr_to_overlap(200);
    printf("ee_probe: PRId = %08x\n", (unsigned)prid());
    printf("ee_probe: FCR0 = %08x\n", (unsigned)fcr0());

    printf("ee_probe: D_ENABLER = %08x, DMACINTEN (0x1000F590) = %08x\n", (unsigned)*DMAC_ENABLER,
           (unsigned)*DMAC_INTEN);
    for (u32 address = 0x1000F100; address <= 0x1000F150; address += 0x10) {
        printf("ee_probe: %08x = %08x\n", (unsigned)address, (unsigned)*(volatile u32*)address);
    }
    for (u32 address = 0x1000F400; address <= 0x1000F490; address += 0x10) {
        printf("ee_probe: %08x = %08x\n", (unsigned)address, (unsigned)*(volatile u32*)address);
    }
    printf("ee_probe: 1000f500 = %08x\n", (unsigned)*(volatile u32*)0x1000F500);
    // INT0: inside a VBLANK start handler, INTC's request is still asserted, so Cause shows which
    // IP bit it comes in on.
    const int handler = AddIntcHandler(INTC_VBLANK_S, vblank, 0);
    EnableIntc(INTC_VBLANK_S);
    while (seen_cause == 0) {
    }
    DisableIntc(INTC_VBLANK_S);
    RemoveIntcHandler(INTC_VBLANK_S, handler);
    printf("ee_probe: in a VBLANK start handler, Cause = %08x (IP2 %u, IP3 %u), Status = %08x\n",
           (unsigned)seen_cause, (unsigned)((seen_cause >> 10) & 1),
           (unsigned)((seen_cause >> 11) & 1), (unsigned)seen_status);

    // And with interrupts off, without touching INTC: whichever IP bit rises first, within two
    // fields, while VBLANK's handler is enabled.
    const int again = AddIntcHandler(INTC_VBLANK_S, vblank, 0);
    EnableIntc(INTC_VBLANK_S);
    printf("ee_probe: I_MASK = %08x before waiting with interrupts off\n", (unsigned)*I_MASK);
    u32 risen = 0;
    u32 started;
    asm volatile("mfc0 %0, $9" : "=r"(started));
    asm volatile("di; sync.p");
    for (;;) {
        u32 now;
        asm volatile("mfc0 %0, $9" : "=r"(now));
        risen = cause() & 0x0C00;
        if (risen != 0 || now - started > 294912000 / 30) {
            break;
        }
    }
    const u32 pending = *I_STAT;
    asm volatile("ei; sync.p");
    DisableIntc(INTC_VBLANK_S);
    RemoveIntcHandler(INTC_VBLANK_S, again);
    printf("ee_probe: with interrupts off, Cause's IP bits rose to %03x with I_STAT = %08x\n",
           (unsigned)risen, (unsigned)pending);

    // Jak and Daxter's wait for VBLANK start: clear the request in I_STAT, then poll for it with
    // interrupts on, while a handler for it is enabled. Does the poll ever see it, or does the
    // kernel take and clear it first?
    {
        static volatile u32 handled = 0;
        const int counter = AddIntcHandler(INTC_VBLANK_S, count_vblank, 0);
        EnableIntc(INTC_VBLANK_S);
        handled_count = &handled;
        u32 seen_polls = 0;
        u32 seen_after_handler = 0; // The handler had run for this field already
        u32 still_set = 0;          // And the bit was still there a millisecond later
        for (int field = 0; field < 64; ++field) {
            *I_STAT = 4;
            asm volatile("sync");
            const u32 handled_before = handled;
            u32 begun;
            asm volatile("mfc0 %0, $9" : "=r"(begun));
            for (;;) {
                u32 now;
                asm volatile("mfc0 %0, $9" : "=r"(now));
                if ((*I_STAT & 4) != 0) {
                    ++seen_polls;
                    seen_after_handler += handled != handled_before ? 1 : 0;
                    u32 waited;
                    asm volatile("mfc0 %0, $9" : "=r"(waited));
                    for (;;) {
                        asm volatile("mfc0 %0, $9" : "=r"(now));
                        if (now - waited > 294912) {
                            break;
                        }
                    }
                    still_set += (*I_STAT & 4) != 0 ? 1 : 0;
                    break;
                }
                if (now - begun > 294912000 / 30) {
                    break;
                }
            }
        }
        DisableIntc(INTC_VBLANK_S);
        RemoveIntcHandler(INTC_VBLANK_S, counter);
        printf("ee_probe: polling I_STAT for VBLANK start with its handler on: seen in %u of 64 "
               "fields, %u of them after the handler had run, %u still set 1 ms later; the "
               "handler ran %u times\n", (unsigned)seen_polls, (unsigned)seen_after_handler,
               (unsigned)still_set, (unsigned)handled);
    }

    // The same request with no handler and VBLANK start masked off, so only this program touches
    // it: once it's seen, it's cleared, and read back at once, then after SYNC.L, then watched for
    // two milliseconds to see whether it comes back.
    {
        DisableIntc(INTC_VBLANK_S);
        u32 at_once = 0, after_sync = 0, came_back = 0, fields = 0;
        for (int field = 0; field < 16; ++field) {
            *I_STAT = 4;
            asm volatile("sync.l");
            u32 begun, now;
            asm volatile("mfc0 %0, $9" : "=r"(begun));
            do {
                asm volatile("mfc0 %0, $9" : "=r"(now));
            } while ((*I_STAT & 4) == 0 && now - begun < 294912000 / 30);
            if ((*I_STAT & 4) == 0) {
                continue;
            }
            ++fields;
            *I_STAT = 4;
            at_once += (*I_STAT & 4) != 0 ? 1 : 0;
            asm volatile("sync.l");
            after_sync += (*I_STAT & 4) != 0 ? 1 : 0;
            asm volatile("mfc0 %0, $9" : "=r"(begun));
            u32 back = 0;
            do {
                asm volatile("mfc0 %0, $9" : "=r"(now));
                back |= *I_STAT & 4;
            } while (now - begun < 294912 * 2);
            came_back += back != 0 ? 1 : 0;
        }
        printf("ee_probe: VBLANK start masked, cleared once seen, in %u fields: still set at once "
               "%u, after SYNC.L %u, came back within 2 ms %u\n", (unsigned)fields,
               (unsigned)at_once, (unsigned)after_sync, (unsigned)came_back);
    }

    // How long from the poll seeing VBLANK start to the handler starting: COUNT at each, with the
    // handler on and interrupts on, over 32 fields.
    {
        const int timer = AddIntcHandler(INTC_VBLANK_S, count_vblank, 0);
        EnableIntc(INTC_VBLANK_S);
        s32 least = 0x7FFFFFFF, most = -0x7FFFFFFF;
        u32 measured = 0, period_least = 0xFFFFFFFF;
        for (int field = 0; field < 32; ++field) {
            *I_STAT = 4;
            asm volatile("sync.l");
            handler_count_at = 0;
            u32 seen_at = 0, previous = 0;
            for (;;) {
                u32 now;
                asm volatile("mfc0 %0, $9" : "=r"(now));
                if (previous != 0 && now - previous < period_least) {
                    period_least = now - previous;
                }
                previous = now;
                if ((*I_STAT & 4) != 0) {
                    seen_at = now;
                    break;
                }
            }
            u32 waited, now;
            asm volatile("mfc0 %0, $9" : "=r"(waited));
            do {
                asm volatile("mfc0 %0, $9" : "=r"(now));
            } while (handler_count_at == 0 && now - waited < 294912);
            if (handler_count_at != 0) {
                const s32 delta = (s32)(handler_count_at - seen_at);
                least = delta < least ? delta : least;
                most = delta > most ? delta : most;
                ++measured;
            }
        }
        DisableIntc(INTC_VBLANK_S);
        RemoveIntcHandler(INTC_VBLANK_S, timer);
        printf("ee_probe: from the poll's COUNT before seeing VBLANK start to the handler's: %d to %d "
               "cycles in %u fields; a pass of the poll takes at least %u\n", (int)least,
               (int)most, (unsigned)measured, (unsigned)period_least);
    }

    // The delay itself: VBLANK start pending but masked, then unmasked by a write to I_MASK at a
    // known COUNT, while the program keeps storing COUNT, until the handler runs. The last COUNT
    // the program stored before the exception, less the write's, is the delay to the exception;
    // the handler's own COUNT, less that, is the kernel's way to it.
    {
        const int timer = AddIntcHandler(INTC_VBLANK_S, count_vblank, 0);
        s32 delay_least = 0x7FFFFFFF, delay_most = -0x7FFFFFFF, kernel_least = 0x7FFFFFFF;
        u32 measured = 0;
        for (int field = 0; field < 16; ++field) {
            DisableIntc(INTC_VBLANK_S);
            *I_STAT = 4;
            asm volatile("sync.l");
            u32 begun, now;
            asm volatile("mfc0 %0, $9" : "=r"(begun));
            do {
                asm volatile("mfc0 %0, $9" : "=r"(now));
            } while ((*I_STAT & 4) == 0 && now - begun < 294912000 / 15);
            handler_count_at = 0;
            u32 written;
            asm volatile("mfc0 %0, $9" : "=r"(written));
            *I_MASK = 4; // Unmasks it: a 1 toggles the bit
            for (;;) {
                asm volatile("mfc0 %0, $9" : "=r"(now));
                last_count = now;
                if (handler_count_at != 0 || now - written > 294912) {
                    break;
                }
            }
            if (handler_count_at != 0) {
                const s32 delay = (s32)(handler_last_count - written);
                const s32 kernel = (s32)(handler_count_at - handler_last_count);
                delay_least = delay < delay_least ? delay : delay_least;
                delay_most = delay > delay_most ? delay : delay_most;
                kernel_least = kernel < kernel_least ? kernel : kernel_least;
                ++measured;
            }
        }
        DisableIntc(INTC_VBLANK_S);
        RemoveIntcHandler(INTC_VBLANK_S, timer);
        printf("ee_probe: from unmasking a pending VBLANK start to the exception: %d to %d cycles, "
               "then %d or more to the handler, in %u fields\n", (int)delay_least, (int)delay_most,
               (int)kernel_least, (unsigned)measured);
    }

    // INT1, the DMAC's, the same two ways, with the scratchpad's channel 9 moving one quadword.
    {
        static u128 source __attribute__((aligned(64)));
        const int dma_handler = AddDmacHandler(DMAC_TO_SPR, count_dma, 0);
        handled_count = &dma_handled;

        // The delay: a finished transfer's status pending but masked, then unmasked by a write
        // to D_STAT, which toggles a mask bit with a 1.
        s32 delay_least = 0x7FFFFFFF, delay_most = -0x7FFFFFFF, kernel_least = 0x7FFFFFFF;
        u32 measured = 0;
        for (int round = 0; round < 16; ++round) {
            DisableDmac(DMAC_TO_SPR);
            start_to_spr(&source);
            dma_count_at = 0;
            u32 written, now;
            asm volatile("mfc0 %0, $9" : "=r"(written));
            *D_STAT = 1u << (16 + 9);
            for (;;) {
                asm volatile("mfc0 %0, $9" : "=r"(now));
                last_count = now;
                if (dma_count_at != 0 || now - written > 294912) {
                    break;
                }
            }
            if (dma_count_at != 0) {
                const s32 delay = (s32)(dma_last_count - written);
                const s32 kernel = (s32)(dma_count_at - dma_last_count);
                delay_least = delay < delay_least ? delay : delay_least;
                delay_most = delay > delay_most ? delay : delay_most;
                kernel_least = kernel < kernel_least ? kernel : kernel_least;
                ++measured;
            }
        }
        printf("ee_probe: from unmasking a finished DMA's interrupt to the exception: %d to %d "
               "cycles, then %d or more to the handler, in %u rounds\n", (int)delay_least,
               (int)delay_most, (int)kernel_least, (unsigned)measured);

        // The poll: the handler on, a transfer started, and D_STAT polled for its status.
        EnableDmac(DMAC_TO_SPR);
        u32 seen = 0;
        dma_handled = 0;
        for (int round = 0; round < 64; ++round) {
            *D_STAT = 1u << 9; // Clears the status: a 1 clears it
            begin_to_spr(&source);
            u32 begun, now;
            asm volatile("mfc0 %0, $9" : "=r"(begun));
            for (;;) {
                asm volatile("mfc0 %0, $9" : "=r"(now));
                if ((*D_STAT & (1u << 9)) != 0) {
                    ++seen;
                    break;
                }
                if (now - begun > 294912) {
                    break;
                }
            }
            asm volatile("mfc0 %0, $9" : "=r"(begun));
            do {
                asm volatile("mfc0 %0, $9" : "=r"(now));
            } while (now - begun < 29491);
        }
        DisableDmac(DMAC_TO_SPR);
        RemoveDmacHandler(DMAC_TO_SPR, dma_handler);
        printf("ee_probe: polling D_STAT for a DMA's end with its handler on: seen in %u of 64, "
               "the handler ran %u times\n", (unsigned)seen, (unsigned)dma_handled);
    }

    printf("ee_probe finished: ok\n");
    SleepThread();
    return 0;
}
