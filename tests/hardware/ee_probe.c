// Reads what the manuals leave open about the EE on a real PS2, and prints it, for
// docs/discoveries.md's list of what's unexplained. Loaded through ps2link; scripts/ee-probe runs
// it and prints what it says.
//
// - PRId and FCR0: the implementation and revision numbers.
// - Which of Cause's IP bits INTC's interrupt, INT0, raises: with interrupts off, which rises
//   first. A handler can't tell: the kernel clears INTC's request before calling it.
// - What the registers the BIOS writes but no manual names read as.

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

int main(void) {
    printf("ee_probe: starting\n");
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
