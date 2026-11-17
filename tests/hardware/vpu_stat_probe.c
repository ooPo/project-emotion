// What VPU_STAT says while VIF0 and VU0 work, on a real PS2: which of its bits a transfer to
// VIF0 sets, and for how long, alongside VIF0_STAT and the channel's CHCR. Loaded through
// ps2link; scripts/vpu-stat-probe runs it on the console and in the emulator and compares.
//
// Katamari Damacy waits for VIF0's channel to stop, then for VPU_STAT & 0x83 to clear, before it
// reads what VU0 left in its integer registers. Each test here starts a transfer to VIF0 as the
// game does, with CHCR 0x100, and reads VPU_STAT (through CFC2, as the game does), VIF0_STAT and
// D0_CHCR as fast as it can, with Count, until all three have stayed idle for a while. It prints
// each change as
//   vpu_stat: <test> <cycles since the start> <VPU_STAT> <VIF0_STAT> <D0_CHCR>
//
// The program runs in user mode, where the kernel maps the registers at their physical
// addresses and main memory uncached at 0x20000000 above it.

#include <kernel.h>
#include <stdio.h>
#include <tamtypes.h>

#define REG(address) (*(volatile u32*)(address))
#define VIF0_STAT REG(0x10003800)
#define VIF0_FBRST REG(0x10003810)
#define D0_CHCR REG(0x10008000)
#define D0_MADR REG(0x10008010)
#define D0_QWC REG(0x10008020)
#define VU0_CODE ((volatile u32*)0x11000000)
#define UNCACHED 0x20000000

#define SAMPLES 8192
#define QUIET 2000 // Samples in a row with nothing busy before a test ends

// VIF codes.
#define VIF_NOP 0x00000000u
#define VIF_STCYCL(wl, cl) (0x01000000u | (wl) << 8 | (cl))
#define VIF_MSCAL(address) (0x14000000u | (address))
#define VIF_UNPACK_V4_32(num, address) (0x6C000000u | ((num) & 0xFF) << 16 | (address))

// VU instructions: NOPs, and the upper one's E bit, which ends the program after the next.
#define LOWER_NOP 0x8000033Cu
#define UPPER_NOP 0x000002FFu
#define UPPER_E (1u << 30)

static u32 packet[(2 + 256) * 4] __attribute__((aligned(64)));
static u32 times[SAMPLES], vpu[SAMPLES], vif[SAMPLES], chcr[SAMPLES];

static inline u32 count(void) {
    u32 value;
    __asm__ volatile("mfc0 %0, $9\n\tsync.p" : "=r"(value));
    return value;
}

static inline u32 vpu_stat(void) {
    u32 value;
    __asm__ volatile("cfc2 %0, $29" : "=r"(value));
    return value;
}

// VU0's code: `length` instructions, NOPs, the second last with E set.
static void load_program(u32 length) {
    for (u32 i = 0; i < length; ++i) {
        VU0_CODE[i * 2] = LOWER_NOP;
        VU0_CODE[i * 2 + 1] = i == length - 2 ? UPPER_NOP | UPPER_E : UPPER_NOP;
    }
}

static void reset(void) {
    VIF0_FBRST = 1;
    __asm__ volatile("ctc2 %0, $28" ::"r"(0x2)); // FBRST: reset VU0
    for (volatile int i = 0; i < 1000; ++i) {
    }
}

// Sends `qwc` quadwords of the packet, from quadword `first`, to VIF0, or starts VU0 from the EE
// when `qwc` is 0, and records what changes until everything has been idle for a while.
static void run(const char* name, u32 first, u32 qwc) {
    reset();
    const u32 start = count();
    if (qwc != 0) {
        D0_MADR = (u32)packet + first * 16;
        D0_QWC = qwc;
        D0_CHCR = 0x100; // As Katamari Damacy starts it: normal mode, DIR clear
    } else {
        __asm__ volatile("vcallms 0");
    }
    u32 n = 0, quiet = 0, last_vpu = 0xFFFFFFFF, last_vif = 0xFFFFFFFF, last_chcr = 0xFFFFFFFF;
    while (n < SAMPLES && quiet < QUIET) {
        const u32 t = count() - start;
        const u32 v = vpu_stat(), s = VIF0_STAT, c = D0_CHCR;
        if (v != last_vpu || s != last_vif || c != last_chcr) {
            times[n] = t;
            vpu[n] = v;
            vif[n] = s;
            chcr[n] = c;
            ++n;
            last_vpu = v;
            last_vif = s;
            last_chcr = c;
        }
        quiet = (v & 0xFFFF) == 0 && (s & 0x1F000003) == 0 && (c & 0x100) == 0 ? quiet + 1 : 0;
    }
    for (u32 i = 0; i < n; ++i) {
        printf("vpu_stat: %s %u %08x %08x %08x\n", name, (unsigned)times[i], (unsigned)vpu[i],
               (unsigned)vif[i], (unsigned)chcr[i]);
    }
    if (quiet < QUIET) {
        printf("vpu_stat: %s didn't settle\n", name);
    }
}

// The packet: two NOPs, STCYCL 1,1 and UNPACK V4-32 of 256 quadwords to address 0, the data,
// then MSCAL 0 or NOPs.
static void make_packet(int call) {
    u32* const words = (u32*)((u32)packet | UNCACHED);
    words[0] = VIF_NOP;
    words[1] = VIF_NOP;
    words[2] = VIF_STCYCL(1, 1);
    words[3] = VIF_UNPACK_V4_32(0, 0);
    for (u32 i = 0; i < 256 * 4; ++i) {
        words[4 + i] = 0x3F800000u + i;
    }
    words[4 + 1024] = call ? VIF_MSCAL(0) : VIF_NOP;
    words[4 + 1025] = VIF_NOP;
    words[4 + 1026] = VIF_NOP;
    words[4 + 1027] = VIF_NOP;
}

int main(void) {
    printf("vpu_stat: starting\n");
    load_program(512); // About 512 cycles of VU0's time

    make_packet(0);
    run("unpack", 0, 258);
    make_packet(1);
    run("unpack-mscal", 0, 258);
    run("mscal", 257, 1); // The last quadword alone
    run("vcallms", 0, 0); // VU0 started from the EE, for comparison
    printf("vpu_stat finished: ok\n");
    SleepThread();
    return 0;
}
