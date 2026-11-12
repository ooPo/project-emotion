// The IOP's half of the IOP probe: an IOP module that runs a list of tests of the hardware the IOP
// owns, and writes what it finds to host:probe.out. tests/hardware/iop/iop_probe_loader.c loads it
// from host: on the EE, and scripts/iop-probe makes the tests and compares the answers. It does
// everything in its start function, and doesn't stay resident.
//
// probe.in is little-endian 32-bit words: the magic "IOPPROB1", then tests, each a kind and its
// operands, ending with kind 0:
//   1 port length ctrl1 ctrl2 bytes...
//                            one SIO2 transfer: `length` bytes out to the device on `port`, with
//                            SEND1 and SEND2 set to ctrl1 and ctrl2, and as many back; the bytes
//                            follow, padded to a word
//   3 command count params...
//                            one CDVD S command: `count` parameter bytes, padded to a word, then
//                            the command, then its results read until there are none
//   4 sector count spindle pattern
//                            a read of `count` sectors from `sector` through CDVDMAN's sceCdRead,
//                            at the spindle speed and sector size given
//   5                        the disc's size in sectors, from its primary volume descriptor
//   6 media                  readies the drive: sceCdStandby to spin it up, then polls until the
//                            command ends and the disc is ready, 5 seconds at most for each.
//                            `media` is unused
//   7                        the CDVD's registers, and what CDVDMAN makes of them
//   8                        a break, and how long the drive takes to say it's ready after
//   9 command                an N command with no parameters, written straight to the drive, and
//                            how long it takes to say it's ready after
//   10                       boot certification, from rom0:ROMVER, as the BIOS's browser makes it
//   11 milliseconds          a pause, with no output
//   12 offset value          an SPU2 register written, with no output
//   13 address count halfwords...
//                            sound RAM written through core 0's data port; output is whether it
//                            finished
//   14 offset value count interval registers r0 r1 r2 r3
//                            an SPU2 register written, then up to four read `count` times,
//                            `interval` IOP cycles apart; output is the count, then each reading's
//                            time since the write and its halfwords, padded to a word
//   15 address value         a word written to an IOP register at 0xBF80xxxx, with no output
//   17 address count value   sound RAM filled with `value`; output is whether it finished
//   16 address count         sound RAM read through core 0's DMA channel, at most 8192
//                            halfwords; output is whether it finished, then the halfwords
//   18 sector count speed    a read of `count` sectors, at most 64, as a game's CDVDMAN reads a
//                            DVD: N command 0x08, 2064 bytes a sector, with `speed` as the
//                            command's speed byte, written straight to the drive, with DMA
//                            channel 3, while the CDVD's and the channel's interrupts are masked,
//                            so that the BIOS's CDVDMAN, which doesn't know the command, never
//                            sees it
//   19                       the disc's table of contents through CDVDMAN's sceCdGetToc
//   20 which sector          a seek to `sector` (1), a pause (2), a stop (3) or a standby (4),
//                            through CDVDMAN, timed until it's done
//   21 address mask          bits cleared in an IOP register at 0xBF80xxxx, with interrupts
//                            off; output is the word it held before
//   22 blocks core           an AutoDMA transfer to `core` of `blocks` blocks, at most 16, each
//                            256 left samples then 256 right, from IOP memory filled with a
//                            pattern: sample i of block b is b << 12 | i on the left, and that
//                            with 0x800 set on the right. Output: whether it finished, the time
//                            it took (two words), and the time at which the channel had taken
//                            each block, 16 words
// probe.out holds, for each test of kind 1, a word of 1, RECV1, RECV2, RECV3 and a word of 0,
// then the bytes that came back, padded to a word. For each of kind 3: whether the command
// finished, the S status before it was sent and after it finished, how many result bytes came,
// and 32 bytes of results, padded with 0xEE. For each of kind 4: what sceCdRead returned, the
// error after, the drive status before and after, the disc type, the time it took in the IOP's
// clock (two words), and an FNV-1a hash of the sectors read; never the sectors themselves.
// For each of kind 18: whether the transfer finished, the CDVD's error register, its N status
// before and after, its disc type register, the time, the hash over each sector's 2048 bytes of
// data, then the first and last sectors' 12-byte headers and 4-byte EDCs, which hold no data.
// For each of kind 19: what sceCdGetToc returned, the error, the time, and the 2064 bytes. For
// each of kind 20: what the call returned, the error, the drive status before and after, the
// time, and the CDVD's drive status and sticky status registers after.
//
// SIO2 is driven through the BIOS's SIO2MAN, which the loader loads first. The port settings are
// the tests': the BIOS's PADMAN and MCMAN each use their own, read back from SIO2 after they ran.
// The status words are SIO2MAN's copies of RECV1, RECV2 and RECV3.

#include "irx_imports.h"

IRX_ID("iop_probe", 1, 1);

#define MOST_BYTES 256

static u8 input[64 * 1024];

// One transfer through the BIOS's SIO2MAN, as its pad driver makes them.
static int sio2_transfer_bytes(u32 port, u32 length, u32 ctrl1, u32 ctrl2, const u8* out, u8* in,
                               u32* status) {
    static sio2_transfer_data_t td;
    memset(&td, 0, sizeof(td));
    for (u32 p = 0; p < 4; ++p) {
        td.port_ctrl1[p] = ctrl1;
        td.port_ctrl2[p] = ctrl2;
    }
    td.regdata[0] = port | 0x40 | (length << 8) | (length << 18);
    td.regdata[1] = 0;
    td.in_size = length;
    td.out_size = length;
    td.in = (u8*)out; // SIO2MAN's `in` goes to the device, and `out` comes back
    td.out = in;
    sio2_pad_transfer_init();
    sio2_transfer(&td);
    status[0] = td.stat6c;
    status[1] = td.stat70;
    status[2] = td.stat74;
    status[3] = 0;
    return 1;
}

#define CDVD_S_COMMAND (*(volatile u8*)0xBF402016)
#define CDVD_S_STATUS (*(volatile u8*)0xBF402017) // Writing it queues a parameter
#define CDVD_S_RESULT (*(volatile u8*)0xBF402018)
#define S_BUSY 0x80
#define S_NO_RESULTS 0x40
#define MOST_RESULTS 32

// One S command, as CDVDMAN sends them, with interrupts off so that it doesn't send one between.
static void s_command(u32 command, u32 count, const u8* params, u32* record, u8* results) {
    int state;
    CpuSuspendIntr(&state);
    record[1] = CDVD_S_STATUS;
    for (u32 i = 0; i < count; ++i) {
        CDVD_S_STATUS = params[i];
    }
    CDVD_S_COMMAND = (u8)command;
    u32 spins = 0;
    while ((CDVD_S_STATUS & S_BUSY) != 0 && spins < 1000000) {
        ++spins;
    }
    record[0] = spins < 1000000;
    u32 got = 0;
    while ((CDVD_S_STATUS & S_NO_RESULTS) == 0 && got < MOST_RESULTS) {
        results[got++] = CDVD_S_RESULT;
    }
    record[2] = CDVD_S_STATUS;
    record[3] = got;
    for (u32 i = got; i < MOST_RESULTS; ++i) {
        results[i] = 0xEE;
    }
    CpuResumeIntr(state);
}

#define MOST_SECTORS 256
static u8 sectors[MOST_SECTORS * 2048] __attribute__((aligned(64)));

static u32 fnv1a_from(u32 hash, const u8* bytes, u32 size) {
    for (u32 i = 0; i < size; ++i) {
        hash = (hash ^ bytes[i]) * 16777619u;
    }
    return hash;
}

static u32 fnv1a(const u8* bytes, u32 size) {
    u32 hash = 2166136261u;
    for (u32 i = 0; i < size; ++i) {
        hash = (hash ^ bytes[i]) * 16777619u;
    }
    return hash;
}

#define SPU2_REG(offset) (*(volatile u16*)(0xBF900000 + (offset)))
#define SPU2_ATTR 0x19A
#define SPU2_TSA 0x1A8
#define SPU2_STD 0x1AC
#define SPU2_STATX 0x344
#define SPU2_TRANSFER_MODE 0x30
#define SPU2_TRANSFER_IO 0x10
#define SPU2_IO_BUSY 0x400

// Writes `count` halfwords of sound RAM from halfword `address`, 32 at a time, each piece pushed
// with the attributes' IO mode and waited for. Returns 1 if every piece finished.
static u32 spu2_write_ram(u32 address, const u16* data, u32 count) {
    u32 finished = 1;
    SPU2_REG(SPU2_TSA) = (u16)(address >> 16);
    SPU2_REG(SPU2_TSA + 2) = (u16)address;
    for (u32 at = 0; at < count; at += 32) {
        const u32 piece = count - at < 32 ? count - at : 32;
        for (u32 i = 0; i < piece; ++i) {
            SPU2_REG(SPU2_STD) = data[at + i];
        }
        SPU2_REG(SPU2_ATTR) = (SPU2_REG(SPU2_ATTR) & ~SPU2_TRANSFER_MODE) | SPU2_TRANSFER_IO;
        u32 spins = 0;
        while ((SPU2_REG(SPU2_STATX) & SPU2_IO_BUSY) != 0 && spins < 1000000) {
            ++spins;
        }
        finished &= spins < 1000000;
    }
    SPU2_REG(SPU2_ATTR) &= ~SPU2_TRANSFER_MODE;
    return finished;
}

// Reads `count` halfwords of sound RAM from halfword `address` through core 0's DMA channel, as
// libsd's sceSdVoiceTrans does: the attributes' DMA-read mode, the SSBUS's read timing, and IOP
// DMA channel 4 in blocks of 16 words. Returns 1 if the transfer finished.
static u32 spu2_read_ram(u32 address, u16* data, u32 count) {
    volatile u32* dpcr = (volatile u32*)0xBF8010F0;
    volatile u32* timing = (volatile u32*)0xBF801014;
    volatile u32* madr = (volatile u32*)0xBF8010C0;
    volatile u32* bcr = (volatile u32*)0xBF8010C4;
    volatile u32* chcr = (volatile u32*)0xBF8010C8;
    volatile u32* dicr = (volatile u32*)0xBF8010F4;
    // Channel 4's interrupt is masked while the probe reads, and its flag cleared after: nothing
    // here handles it, as libsd would.
    int state;
    CpuSuspendIntr(&state);
    const u32 old_dicr = *dicr;
    *dicr = old_dicr & ~((1u << 20) | 0x7F000000u);
    CpuResumeIntr(state);
    *dpcr |= 0x80000;
    const u32 old_timing = *timing;
    *timing = (old_timing & 0xF0FFFFFF) | 0x22000000;
    SPU2_REG(SPU2_TSA) = (u16)(address >> 16);
    SPU2_REG(SPU2_TSA + 2) = (u16)address;
    SPU2_REG(SPU2_ATTR) = (SPU2_REG(SPU2_ATTR) & ~SPU2_TRANSFER_MODE) | SPU2_TRANSFER_MODE;
    *madr = (u32)data & 0x1FFFFF;
    *bcr = ((count * 2 + 63) / 64) << 16 | 0x10;
    *chcr = 0x01000200;
    u32 spins = 0;
    while ((*chcr & 0x01000000) != 0 && spins < 2000000) {
        ++spins;
    }
    const u32 finished = spins < 2000000;
    if (!finished) {
        *chcr = 0;
    }
    SPU2_REG(SPU2_ATTR) &= ~SPU2_TRANSFER_MODE;
    *timing = old_timing;
    CpuSuspendIntr(&state);
    *dicr = (old_dicr & ~0x7F000000u) | (1u << 28);
    CpuResumeIntr(state);
    return finished;
}

static u64 now(void);

// An AutoDMA transfer to core 0, as libsd's sceSdBlockTrans starts one: AutoDMA set in the
// core's register, then IOP DMA channel 4 from memory in blocks of 16 words. The channel's
// interrupt is masked, and its flag cleared after, as for reads.
static u16 autodma_data[16 * 512] __attribute__((aligned(64)));

static void spu2_auto_dma(u32 blocks, u32 core, u32* record) {
    // Core 0 is IOP DMA channel 4, core 1 channel 7, whose enable and interrupt are in the
    // second DPCR and DICR.
    core &= 1;
    volatile u32* dpcr = (volatile u32*)(core ? 0xBF801570 : 0xBF8010F0);
    volatile u32* madr = (volatile u32*)(core ? 0xBF801500 : 0xBF8010C0);
    volatile u32* bcr = (volatile u32*)(core ? 0xBF801504 : 0xBF8010C4);
    volatile u32* chcr = (volatile u32*)(core ? 0xBF801508 : 0xBF8010C8);
    volatile u32* dicr = (volatile u32*)(core ? 0xBF801574 : 0xBF8010F4);
    const u32 enable = core ? 1u << 16 : 1u << 20;
    const u32 flag = core ? 1u << 24 : 1u << 28;
    const u32 c = core * 0x400;
    if (blocks > 16) {
        blocks = 16;
    }
    for (u32 b = 0; b < blocks; ++b) {
        for (u32 i = 0; i < 256; ++i) {
            autodma_data[b * 512 + i] = (u16)(b << 12 | i);
            autodma_data[b * 512 + 256 + i] = (u16)(b << 12 | 0x800 | i);
        }
    }
    int state;
    CpuSuspendIntr(&state);
    const u32 old_dicr = *dicr;
    *dicr = old_dicr & ~(enable | 0x7F000000u);
    CpuResumeIntr(state);
    *dpcr |= core ? 0x8u : 0x80000u;
    volatile u32* timing = (volatile u32*)(core ? 0xBF801414 : 0xBF801014);
    const u32 old_timing = *timing;
    *timing = (old_timing & 0xF0FFFFFF) | 0x20000000;
    // As libsd's BlockTransWrite: the transfer mode cleared, the transfer address 0, then
    // AutoDMA.
    SPU2_REG(c + SPU2_ATTR) &= ~SPU2_TRANSFER_MODE;
    SPU2_REG(c + SPU2_TSA) = 0;
    SPU2_REG(c + SPU2_TSA + 2) = 0;
    SPU2_REG(c + 0x1B0) = (u16)(1u << core);
    const u32 base = (u32)autodma_data & 0x1FFFFF;
    *madr = base;
    *bcr = (blocks * 16) << 16 | 16; // A block is 256 words, in 16-word pieces as libsd sends
    const u64 start = now();
    *chcr = 0x01000201;
    u32 taken = 0;
    const u32 most = (blocks + 4) * 6 * 36864; // A block plays in 5.3 ms
    while ((*chcr & 0x01000000) != 0 && (u32)(now() - start) < most) {
        const u32 done = (*madr - base) / 1024;
        while (taken < done && taken < 16) {
            record[3 + taken++] = (u32)(now() - start);
        }
    }
    const u64 elapsed = now() - start;
    record[0] = (*chcr & 0x01000000) == 0;
    if (!record[0]) {
        *chcr = 0;
    }
    while (taken < blocks && taken < 16) {
        record[3 + taken++] = (u32)elapsed;
    }
    record[1] = (u32)elapsed;
    record[2] = (u32)(elapsed >> 32);
    *timing = old_timing;
    CpuSuspendIntr(&state);
    *dicr = (old_dicr & ~0x7F000000u) | flag;
    CpuResumeIntr(state);
}

// A watch: `write_offset write_value count interval registers r0 r1 r2 r3`. Writes the register
// first, unless the offset is 0xFFFF, then reads up to four SPU2 registers `count` times,
// `interval` IOP cycles apart from the write. With intervals under a millisecond, interrupts are
// off throughout, so that nothing comes between. Output: the count, then for each reading the
// IOP cycles since the write and the registers' halfwords, padded to a word. Returns the words
// of operands it took.
static u32 spu2_watch(const u32* operands, int out) {
    static u8 buffer[16 * 1024];
    const u32 write_offset = operands[0];
    const u32 count = operands[2];
    const u32 interval = operands[3];
    const u32 registers = operands[4] < 4 ? operands[4] : 4;
    const u32 record = 4 + ((registers * 2 + 3) & ~3u);
    const u32 most = sizeof(buffer) / record;
    const u32 readings = count < most ? count : most;
    int state = 0;
    const int quiet = interval < 36864;
    if (quiet) {
        CpuSuspendIntr(&state);
    }
    const u64 start = now();
    if (write_offset != 0xFFFF) {
        SPU2_REG(write_offset) = (u16)operands[1];
    }
    for (u32 i = 0; i < readings; ++i) {
        const u64 due = start + (u64)i * interval;
        u64 t;
        while ((t = now()) < due) {
        }
        u8* at = buffer + i * record;
        *(u32*)at = (u32)(t - start);
        for (u32 r = 0; r < registers; ++r) {
            ((u16*)(at + 4))[r] = SPU2_REG(operands[5 + r]);
        }
    }
    if (quiet) {
        CpuResumeIntr(state);
    }
    u32 written = readings;
    write(out, &written, sizeof(written));
    write(out, buffer, readings * record);
    return 9;
}

static u64 now(void) {
    iop_sys_clock_t clock;
    GetSystemTime(&clock);
    return (u64)clock.hi << 32 | clock.lo;
}

// Waits for CDVDMAN's command to end, for at most `limit` milliseconds, and returns how many it
// took. It polls without sleeping, so that the time is exact: CDVDMAN ends the command in its
// interrupt handler, which still runs, but no other thread does meanwhile.
static u32 wait_for_drive(u32 limit) {
    const u64 start = now();
    const u32 most = limit * 36864; // Under 2^32 for up to 116 seconds
    while (sceCdSync(1) != 0 && (u32)(now() - start) < most) {
    }
    return (u32)(now() - start) / 36864;
}

// One read through CDVDMAN, as a game's loader makes it, timed.
static void disc_read(const u32* test, u32* record) {
    const u32 count = test[1] < MOST_SECTORS ? test[1] : MOST_SECTORS;
    sceCdRMode mode;
    mode.trycount = 0;
    mode.spindlctrl = (u8)test[2];
    mode.datapattern = (u8)test[3];
    memset(sectors, 0xEE, sizeof(sectors));
    record[3] = (u32)sceCdStatus();
    const u64 start = now();
    record[0] = (u32)sceCdRead(test[0], count, sectors, &mode);
    wait_for_drive(10000);
    const u64 elapsed = now() - start;
    record[1] = (u32)sceCdGetError();
    record[2] = (u32)sceCdStatus();
    record[4] = (u32)sceCdGetDiskType();
    record[5] = (u32)elapsed;
    record[6] = (u32)(elapsed >> 32);
    record[7] = fnv1a(sectors, count * 2048);
}

#define CDVD_REG(offset) (*(volatile u8*)(0xBF402000 + (offset)))
#define N_READY(status) (((status) & 0xC0) == 0x40)

// A DVD read as a game's CDVDMAN makes it: N command 0x08 written straight to the drive, whole
// 2064-byte sectors through DMA channel 3, timed from the command to the transfer's end.
static void dvd_read(const u32* test, u32* record) {
    const u32 count = test[1] < 64 ? test[1] : 64;
    volatile u32* i_stat = (volatile u32*)0xBF801070;
    volatile u32* i_mask = (volatile u32*)0xBF801074;
    volatile u32* dpcr = (volatile u32*)0xBF8010F0;
    volatile u32* dicr = (volatile u32*)0xBF8010F4;
    volatile u32* madr = (volatile u32*)0xBF8010B0;
    volatile u32* bcr = (volatile u32*)0xBF8010B4;
    volatile u32* chcr = (volatile u32*)0xBF8010B8;
    memset(record, 0, 16 * 4);
    memset(sectors, 0xEE, count * 2064);
    wait_for_drive(10000);
    record[3] = CDVD_REG(5);

    int state;
    CpuSuspendIntr(&state);
    const u32 old_mask = *i_mask;
    *i_mask = old_mask & ~(1u << 2);
    const u32 old_dicr = *dicr;
    *dicr = old_dicr & ~((1u << 19) | 0x7F000000u);
    CpuResumeIntr(state);

    u8 params[11];
    memcpy(params, &test[0], 4);
    memcpy(params + 4, &count, 4);
    params[8] = 0;             // tries
    params[9] = (u8)test[2];   // speed
    params[10] = 0;            // sector size
    u32 spins = 0;
    while (!N_READY(CDVD_REG(5)) && spins < 5000000) {
        ++spins;
    }
    for (u32 i = 0; i < sizeof(params); ++i) {
        CDVD_REG(5) = params[i];
    }
    CDVD_REG(6) = 0x8C;
    *dpcr |= 0x8000;
    *madr = (u32)sectors & 0x1FFFFF;
    *bcr = (43 * count) << 16 | 12;
    *chcr = 0x41000200;
    const u64 start = now();
    CDVD_REG(4) = 0x08;
    const u32 most = 10000 * 36864;
    while ((*chcr & 0x01000000) != 0 && (u32)(now() - start) < most) {
    }
    const u32 finished = (*chcr & 0x01000000) == 0;
    while (!N_READY(CDVD_REG(5)) && (u32)(now() - start) < most) {
    }
    const u64 elapsed = now() - start;
    if (!finished) {
        *chcr = 0;
        CDVD_REG(7) = 1; // A break
    }
    record[0] = finished;
    record[1] = CDVD_REG(6);
    record[2] = CDVD_REG(5);
    record[4] = CDVD_REG(0xF);

    // The interrupts the read raised, cleared before CDVDMAN can see them.
    CpuSuspendIntr(&state);
    CDVD_REG(8) = CDVD_REG(8);
    *i_stat = ~(1u << 2);
    *dicr = (old_dicr & ~0x7F000000u) | (1u << 27);
    *i_mask = old_mask;
    CpuResumeIntr(state);

    record[5] = (u32)elapsed;
    record[6] = (u32)(elapsed >> 32);
    u32 hash = 2166136261u;
    for (u32 i = 0; i < count; ++i) {
        hash = fnv1a_from(hash, sectors + i * 2064 + 12, 2048);
    }
    record[7] = hash;
    const u8* last = sectors + (count ? count - 1 : 0) * 2064;
    memcpy(record + 8, sectors, 12);
    memcpy(record + 11, sectors + 2060, 4);
    memcpy(record + 12, last, 12);
    memcpy(record + 15, last + 2060, 4);
}

int _start(int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    const int file = open("host:probe.in", O_RDONLY);
    if (file < 0) {
        printf("iop_probe: can't open host:probe.in\n");
        return MODULE_NO_RESIDENT_END;
    }
    const int size = read(file, input, sizeof(input));
    close(file);
    if (size < 8 || memcmp(input, "IOPPROB1", 8) != 0) {
        printf("iop_probe: no tests in host:probe.in\n");
        return MODULE_NO_RESIDENT_END;
    }
    const int out = open("host:probe.out", O_WRONLY | O_CREAT | O_TRUNC);
    if (out < 0) {
        printf("iop_probe: can't write host:probe.out\n");
        return MODULE_NO_RESIDENT_END;
    }

    const u32* word = (const u32*)(input + 8);
    const u32* end = (const u32*)(input + size);
    int ran = 0;
    while (word < end && *word != 0) {
        const u32 kind = *word++;
        if (kind == 1) {
            const u32 port = word[0];
            const u32 length = word[1] < MOST_BYTES ? word[1] : MOST_BYTES;
            const u8* bytes = (const u8*)(word + 4);
            u8 reply[MOST_BYTES];
            u32 record[5];
            record[0] = (u32)sio2_transfer_bytes(port, length, word[2], word[3], bytes, reply,
                                                 record + 1);
            write(out, record, sizeof(record));
            write(out, reply, (length + 3) & ~3u);
            word += 4 + (word[1] + 3) / 4;
            ++ran;
        } else if (kind == 3) {
            u32 record[4];
            u8 results[MOST_RESULTS];
            s_command(word[0], word[1], (const u8*)(word + 2), record, results);
            write(out, record, sizeof(record));
            write(out, results, sizeof(results));
            word += 2 + (word[1] + 3) / 4;
            ++ran;
        } else if (kind == 4) {
            u32 record[8];
            disc_read(word, record);
            write(out, record, sizeof(record));
            word += 4;
            ++ran;
        } else if (kind == 18) {
            u32 record[16];
            dvd_read(word, record);
            write(out, record, sizeof(record));
            word += 3;
            ++ran;
        } else if (kind == 19) {
            static u8 toc[2064];
            u32 record[4];
            memset(toc, 0xEE, sizeof(toc));
            wait_for_drive(10000);
            const u64 start = now();
            record[0] = (u32)sceCdGetToc(toc);
            wait_for_drive(10000);
            record[2] = (u32)(now() - start);
            record[1] = (u32)sceCdGetError();
            record[3] = 0;
            write(out, record, sizeof(record));
            write(out, toc, sizeof(toc));
            ++ran;
        } else if (kind == 20) {
            u32 record[8] = {0};
            wait_for_drive(10000);
            record[2] = (u32)sceCdStatus();
            const u64 start = now();
            switch (word[0]) {
            case 1: record[0] = (u32)sceCdSeek(word[1]); break;
            case 2: record[0] = (u32)sceCdPause(); break;
            case 3: record[0] = (u32)sceCdStop(); break;
            case 4: record[0] = (u32)sceCdStandby(); break;
            }
            wait_for_drive(10000);
            record[4] = (u32)(now() - start);
            record[1] = (u32)sceCdGetError();
            record[3] = (u32)sceCdStatus();
            record[5] = CDVD_REG(0xA);
            record[6] = CDVD_REG(0xB);
            write(out, record, sizeof(record));
            word += 2;
            ++ran;
        } else if (kind == 6) {
            // Standby's result, tenths of a second it took, the last readiness, tenths waiting for
            // it, the drive status and the disc type.
            u32 record[8] = {0};
            record[0] = (u32)sceCdStandby();
            record[1] = wait_for_drive(5000);
            u32 waited = 0;
            while ((record[2] = (u32)sceCdDiskReady(1)) != SCECdComplete && waited < 50) {
                DelayThread(100000);
                ++waited;
            }
            record[5] = waited;
            record[3] = (u32)sceCdStatus();
            record[4] = (u32)sceCdGetDiskType();
            write(out, record, sizeof(record));
            word += 1;
            ++ran;
        } else if (kind == 5) {
            // The volume's size, a field of the primary volume descriptor at sector 16.
            u32 record[8];
            const u32 test[4] = {16, 1, 0, 0};
            disc_read(test, record);
            record[7] = (u32)sectors[80] | (u32)sectors[81] << 8 | (u32)sectors[82] << 16 |
                        (u32)sectors[83] << 24;
            write(out, record, sizeof(record));
            ++ran;
        } else if (kind == 7) {
            // The CDVD's registers that read without side effects: 0x04 to 0x0F, then 0x16 and
            // 0x17, a byte each, then the same again after CDVDMAN's view of them.
            u8 registers[32];
            for (u32 i = 0; i < 12; ++i) {
                registers[i] = *(volatile u8*)(0xBF402004 + i);
            }
            registers[12] = *(volatile u8*)0xBF402016;
            registers[13] = *(volatile u8*)0xBF402017;
            registers[14] = 0;
            registers[15] = 0;
            u32* words = (u32*)(registers + 16);
            words[0] = (u32)sceCdDiskReady(1);
            words[1] = (u32)sceCdStatus();
            words[2] = (u32)sceCdGetError();
            words[3] = (u32)sceCdSync(1);
            write(out, registers, sizeof(registers));
            ++ran;
        } else if (kind == 8 || kind == 9) {
            // A break, written to the drive as sceCdBreak does (8), or an N command with no
            // parameters written straight to the drive (9), then the N status register polled
            // each millisecond until it says ready, for 2 seconds at most: the status before and
            // after, the milliseconds it took, and the status each time it changed, up to 5.
            u32 record[8] = {0};
            record[0] = *(volatile u8*)0xBF402005;
            if (kind == 8) {
                *(volatile u8*)0xBF402007 = 1;
            } else {
                *(volatile u8*)0xBF402004 = (u8)*word++;
            }
            u32 last = record[0];
            u32 changes = 0;
            u32 waited = 0;
            while (waited < 2000) {
                const u32 now = *(volatile u8*)0xBF402005;
                if (now != last && changes < 5) {
                    record[3 + changes++] = now | waited << 8;
                    last = now;
                }
                if ((now & 0xC0) == 0x40) {
                    break;
                }
                DelayThread(1000);
                ++waited;
            }
            record[1] = *(volatile u8*)0xBF402005;
            record[2] = waited;
            write(out, record, sizeof(record));
            ++ran;
        } else if (kind == 10) {
            // Boot certification, as the BIOS's browser makes it at power-on: S command 0x1A with
            // the version and region from rom0:ROMVER. Recorded as an S command is. Until it's
            // made, a drive answers S commands but never says it's ready for N commands.
            char romver[16];
            memset(romver, 0, sizeof(romver));
            const int file = open("rom0:ROMVER", O_RDONLY);
            if (file >= 0) {
                read(file, romver, sizeof(romver));
                close(file);
            }
            u8 name[4];
            name[0] = (u8)((romver[0] - '0') * 10 + (romver[1] - '0'));
            name[1] = (u8)((romver[2] - '0') * 10 + (romver[3] - '0'));
            name[2] = (u8)romver[4];
            name[3] = (u8)romver[5];
            u32 record[4];
            u8 results[MOST_RESULTS];
            s_command(0x1A, 4, name, record, results);
            write(out, record, sizeof(record));
            write(out, results, sizeof(results));
            ++ran;
        } else if (kind == 11) {
            // A pause of `milliseconds`, for what the drive does while it's left alone. No output.
            DelayThread(word[0] * 1000);
            word += 1;
        } else if (kind == 12) {
            // An SPU2 register, written. No output.
            SPU2_REG(word[0]) = (u16)word[1];
            word += 2;
        } else if (kind == 22) {
            u32 record[19] = {0};
            spu2_auto_dma(word[0], word[1], record);
            write(out, record, sizeof(record));
            word += 2;
            ++ran;
        } else if (kind == 21) {
            u32 before = 0;
            if ((word[0] & 0xFFFF0000) == 0xBF800000) {
                int state;
                CpuSuspendIntr(&state);
                before = *(volatile u32*)word[0];
                *(volatile u32*)word[0] = before & ~word[1];
                CpuResumeIntr(state);
            }
            write(out, &before, sizeof(before));
            word += 2;
            ++ran;
        } else if (kind == 15) {
            // A word written to an IOP register, for the SSBUS's settings for the SPU2. No output.
            if ((word[0] & 0xFFFF0000) == 0xBF800000) {
                *(volatile u32*)word[0] = word[1];
            }
            word += 2;
        } else if (kind == 13) {
            // Sound RAM written through core 0's data port, as libsd's sceSdVoiceTrans does in
            // its IO mode. Output: whether each piece finished.
            const u32 count = word[1];
            u32 finished = spu2_write_ram(word[0], (const u16*)(word + 2), count);
            write(out, &finished, sizeof(finished));
            word += 2 + (count + 1) / 2;
            ++ran;
        } else if (kind == 17) {
            // Sound RAM filled with one halfword, 32 at a time. Output: whether it finished.
            static u16 fill[32];
            for (u32 i = 0; i < 32; ++i) {
                fill[i] = (u16)word[2];
            }
            u32 finished = 1;
            for (u32 at = 0; at < word[1]; at += 32) {
                const u32 piece = word[1] - at < 32 ? word[1] - at : 32;
                finished &= spu2_write_ram(word[0] + at, fill, piece);
            }
            write(out, &finished, sizeof(finished));
            word += 3;
            ++ran;
        } else if (kind == 16) {
            // Sound RAM read back: whether it finished, then the halfwords, padded to a word.
            static u16 halfwords[8192] __attribute__((aligned(64)));
            const u32 count = word[1] < 8192 ? word[1] : 8192;
            u32 finished = spu2_read_ram(word[0], halfwords, count);
            write(out, &finished, sizeof(finished));
            write(out, halfwords, (count * 2 + 3) & ~3u);
            word += 2;
            ++ran;
        } else if (kind == 14) {
            u32 used = spu2_watch(word, out);
            word += used;
            ++ran;
        } else if (kind == 2) {
            // SIO2's registers as whatever ran last left them: SEND3 0-15, SEND1 and SEND2 for
            // each port, CTRL, RECV1, RECV2, RECV3.
            u32 registers[28];
            for (u32 i = 0; i < 16; ++i) {
                registers[i] = *(volatile u32*)(0xBF808200 + i * 4);
            }
            for (u32 i = 0; i < 8; ++i) {
                registers[16 + i] = *(volatile u32*)(0xBF808240 + i * 4);
            }
            registers[24] = *(volatile u32*)0xBF808268;
            registers[25] = *(volatile u32*)0xBF80826C;
            registers[26] = *(volatile u32*)0xBF808270;
            registers[27] = *(volatile u32*)0xBF808274;
            write(out, registers, sizeof(registers));
            ++ran;
        } else {
            printf("iop_probe: unknown test kind %u\n", (unsigned)kind);
            break;
        }
    }
    close(out);
    printf("iop_probe: %d tests\n", ran);
    return MODULE_NO_RESIDENT_END;
}
