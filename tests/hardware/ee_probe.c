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

    printf("ee_probe finished: ok\n");
    SleepThread();
    return 0;
}
