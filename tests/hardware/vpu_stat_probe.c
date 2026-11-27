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
// (A read of D0_CHCR takes 9 to 11 cycles, of VIF0_STAT 8 or 9, of VPU_STAT 7 to 11.) Each
// transfer also runs as <test>-vif, polling only VPU_STAT and VIF0_STAT, with D0_CHCR shown as 0.
// And time-vif0-stat and time-vpu-stat time every read of one register during a long transfer,
// printed as <cycles> <the value read> <how long the read took> 0.
//
// Besides Katamari's transfers, UNPACKs of 64 vectors in six formats and of V4-32 at three
// lengths show how fast VIF0 writes each and how long it works on once its channel has stopped,
// and quadwords of NOPs alone whether codes with no data set VPU_STAT's bit 7.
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

#define SAMPLES 1000 // Four arrays of them in the scratchpad's 16 KB
#define QUIET 2000 // Samples in a row with nothing busy before a test ends

// VIF codes.
#define VIF_NOP 0x00000000u
#define VIF_STCYCL(wl, cl) (0x01000000u | (wl) << 8 | (cl))
#define VIF_MSCAL(address) (0x14000000u | (address))
#define VIF_UNPACK(format, num, address) ((0x60u | (format)) << 24 | ((num) & 0xFF) << 16 | (address))
#define V4_32 0xC
#define V3_32 0x8
#define V2_32 0x4
#define S_32 0x0
#define V4_16 0xD
#define V4_8 0xE

// VU instructions: NOPs, and the upper one's E bit, which ends the program after the next.
#define LOWER_NOP 0x8000033Cu
#define UPPER_NOP 0x000002FFu
#define UPPER_E (1u << 30)
// The lower instructions of the loop VU0 runs while VIF0 feeds it: VI1 counted down to 0.
#define LOWER_IADDIU(it, is, imm) (0x08u << 25 | ((imm) >> 11 & 0xF) << 21 | (it) << 16 | (is) << 11 | ((imm) & 0x7FF))
#define LOWER_ISUBIU(it, is, imm) (0x09u << 25 | ((imm) >> 11 & 0xF) << 21 | (it) << 16 | (is) << 11 | ((imm) & 0x7FF))
#define LOWER_IBNE(it, is, offset) (0x29u << 25 | (it) << 16 | (is) << 11 | ((offset) & 0x7FF))

static u32 packet[(2 + 256) * 4] __attribute__((aligned(64)));
// The samples go in the scratchpad, so that keeping one doesn't touch the bus: in main memory,
// each store missed the cache and waited behind the transfer being watched, and the loop took a
// sample only every 130 to 400 cycles.
#define SCRATCHPAD 0x70000000u
static u32* const times = (u32*)SCRATCHPAD;
static u32* const vpu = (u32*)SCRATCHPAD + SAMPLES;
static u32* const vif = (u32*)SCRATCHPAD + 2 * SAMPLES;
static u32* const chcr = (u32*)SCRATCHPAD + 3 * SAMPLES;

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

// VU0's code: a loop of `passes` passes, three pairs each, then the end, at quadword 0: VU0 busy
// about three cycles a pass.
static void load_loop(u32 passes) {
    const u32 lowers[] = {LOWER_IADDIU(1, 0, passes), LOWER_ISUBIU(1, 1, 1),
                          LOWER_IBNE(0, 1, 0x7FE), LOWER_NOP, LOWER_NOP, LOWER_NOP};
    for (u32 i = 0; i < 6; ++i) {
        VU0_CODE[i * 2] = lowers[i];
        VU0_CODE[i * 2 + 1] = i == 4 ? UPPER_NOP | UPPER_E : UPPER_NOP;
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
enum Poll { POLL_ALL, POLL_VIF };
static u32 printf_start; // Cycles from the start until the channel's three registers were written

static u32 start_chcr = 0x100; // How each transfer starts its channel

static void run_polling(const char* name, u32 first, u32 qwc, enum Poll poll, int busy) {
    reset();
    if (busy) {
        __asm__ volatile("vcallms 0"); // VU0 running its loop while VIF0 is fed
    }
    const u32 start = count();
    if (qwc != 0) {
        D0_MADR = (u32)packet + first * 16;
        D0_QWC = qwc;
        D0_CHCR = start_chcr; // 0x100 as Katamari Damacy starts it: normal mode, DIR clear
        printf_start = count() - start;
    } else {
        __asm__ volatile("vcallms 0");
    }
    u32 n = 0, quiet = 0, last_vpu = 0xFFFFFFFF, last_vif = 0xFFFFFFFF, last_chcr = 0xFFFFFFFF;
    while (n < SAMPLES && quiet < QUIET) {
        const u32 t = count() - start;
        const u32 v = vpu_stat();
        u32 s, c;
        if (poll == POLL_VIF) {
            s = VIF0_STAT;
            c = 0;
        } else {
            s = VIF0_STAT;
            c = D0_CHCR;
        }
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
    printf("vpu_stat-started: %s %u\n", name, (unsigned)printf_start);
    for (u32 i = 0; i < n; ++i) {
        printf("vpu_stat: %s %u %08x %08x %08x\n", name, (unsigned)times[i], (unsigned)vpu[i],
               (unsigned)vif[i], (unsigned)chcr[i]);
    }
    if (quiet < QUIET) {
        printf("vpu_stat: %s didn't settle\n", name);
    }
}

// Every read of VIF0_STAT, or of VPU_STAT through CFC2, during a transfer of `qwc` quadwords,
// with how long each took, until the register has read idle 64 times running.
static void time_reads(const char* name, u32 qwc, int of_vpu) {
    reset();
    const u32 start = count();
    D0_MADR = (u32)packet;
    D0_QWC = qwc;
    D0_CHCR = 0x100;
    u32 n = 0, idle = 0;
    while (n < SAMPLES && idle < 64) {
        const u32 before = count();
        const u32 value = of_vpu ? vpu_stat() : VIF0_STAT;
        const u32 after = count();
        times[n] = before - start;
        vpu[n] = value;
        vif[n] = after - before;
        ++n;
        idle = (of_vpu ? (value & 0x83) == 0 : (value & 0x1F000003) == 0) ? idle + 1 : 0;
    }
    for (u32 i = 0; i < n; ++i) {
        printf("vpu_stat: %s %u %08x %08x 00000000\n", name, (unsigned)times[i], (unsigned)vpu[i],
               (unsigned)vif[i]);
    }
}

// Each transfer two ways: polling everything, and polling only VIF0's side.
static void run(const char* name, u32 first, u32 qwc) {
    static char named[64];
    run_polling(name, first, qwc, POLL_ALL, 0);
    if (qwc == 0) {
        return;
    }
    snprintf(named, sizeof named, "%s-vif", name);
    run_polling(named, first, qwc, POLL_VIF, 0);
}

// A transfer with VU0 running a loop longer than it throughout, polling everything.
static void run_busy(const char* name, u32 qwc) {
    run_polling(name, 0, qwc, POLL_ALL, 1);
}

// The packet: two NOPs, STCYCL 1,1 and an UNPACK of `vectors` in `format` to address 0, the data
// padded to a quadword, then MSCAL 0 or NOPs. Returns its length in quadwords.
static u32 make_packet(u32 format, u32 vectors, int call) {
    static const u32 bytes[16] = {[V4_32] = 16, [V3_32] = 12, [V2_32] = 8, [S_32] = 4,
                                  [V4_16] = 8, [V4_8] = 4};
    u32* const words = (u32*)((u32)packet | UNCACHED);
    words[0] = VIF_NOP;
    words[1] = VIF_NOP;
    words[2] = VIF_STCYCL(1, 1);
    words[3] = VIF_UNPACK(format, vectors, 0);
    const u32 data = (vectors * bytes[format] + 15) / 16; // Quadwords
    for (u32 i = 0; i < data * 4; ++i) {
        words[4 + i] = 0x3F800000u + i;
    }
    u32* const end = words + 4 + data * 4;
    end[0] = call ? VIF_MSCAL(0) : VIF_NOP;
    end[1] = VIF_NOP;
    end[2] = VIF_NOP;
    end[3] = VIF_NOP;
    return data + 2;
}

// Only NOPs, `qwc` quadwords of them.
static void make_nops(u32 qwc) {
    u32* const words = (u32*)((u32)packet | UNCACHED);
    for (u32 i = 0; i < qwc * 4; ++i) {
        words[i] = VIF_NOP;
    }
}

int main(void) {
    printf("vpu_stat: starting\n");
    load_program(512); // About 512 cycles of VU0's time

    run("unpack", 0, make_packet(V4_32, 256, 0));
    const u32 with_call = make_packet(V4_32, 256, 1);
    run("unpack-mscal", 0, with_call);
    run("mscal", with_call - 1, 1); // The last quadword alone
    run("vcallms", 0, 0);           // VU0 started from the EE, for comparison

    // Each format, 64 vectors.
    run("v4-32-64", 0, make_packet(V4_32, 64, 0));
    run("v3-32-64", 0, make_packet(V3_32, 64, 0));
    run("v2-32-64", 0, make_packet(V2_32, 64, 0));
    run("s-32-64", 0, make_packet(S_32, 64, 0));
    run("v4-16-64", 0, make_packet(V4_16, 64, 0));
    run("v4-8-64", 0, make_packet(V4_8, 64, 0));
    // V4-32 at other lengths: whether the tail after the channel stops grows with it.
    run("v4-32-16", 0, make_packet(V4_32, 16, 0));
    run("v4-32-128", 0, make_packet(V4_32, 128, 0));
    // How long single reads take while VIF0 works.
    const u32 long_packet = make_packet(V4_32, 256, 0);
    time_reads("time-vif0-stat", long_packet, 0);
    time_reads("time-vpu-stat", long_packet, 1);
    // Codes alone.
    make_nops(1);
    run("nops-1", 0, 1);
    make_nops(16);
    run("nops-16", 0, 16);
    // V4-32 at each length with VU0 idle and with it running a loop longer than the transfer,
    // to see whether VU0 running is what slows VIF0's unpacking (vif-hardware.md, Open).
    run("v4-32-32", 0, make_packet(V4_32, 32, 0));
    load_loop(2000);
    run_busy("busy-v4-32-16", make_packet(V4_32, 16, 0));
    run_busy("busy-v4-32-32", make_packet(V4_32, 32, 0));
    run_busy("busy-v4-32-64", make_packet(V4_32, 64, 0));
    run_busy("busy-v4-32-128", make_packet(V4_32, 128, 0));
    run_busy("busy-v4-32-256", make_packet(V4_32, 256, 0));
    // The same with DIR set, as the vif-timing suites start the channel: whether DIR clear is
    // what makes a long transfer faster than a model of the DMA's bursts fitted to those.
    load_program(512);
    start_chcr = 0x101;
    run_polling("dir-v4-32-16", 0, make_packet(V4_32, 16, 0), POLL_ALL, 0);
    run_polling("dir-v4-32-32", 0, make_packet(V4_32, 32, 0), POLL_ALL, 0);
    run_polling("dir-v4-32-64", 0, make_packet(V4_32, 64, 0), POLL_ALL, 0);
    run_polling("dir-v4-32-128", 0, make_packet(V4_32, 128, 0), POLL_ALL, 0);
    run_polling("dir-v4-32-256", 0, make_packet(V4_32, 256, 0), POLL_ALL, 0);
    start_chcr = 0x100;
    printf("vpu_stat finished: ok\n");
    SleepThread();
    return 0;
}
