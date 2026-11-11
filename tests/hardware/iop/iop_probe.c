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
// probe.out holds, for each test of kind 1, a word of 1, RECV1, RECV2, RECV3 and a word of 0,
// then the bytes that came back, padded to a word. For each of kind 3: whether the command
// finished, the S status before it was sent and after it finished, how many result bytes came,
// and 32 bytes of results, padded with 0xEE. For each of kind 4: what sceCdRead returned, the
// error after, the drive status before and after, the disc type, the time it took in the IOP's
// clock (two words), and an FNV-1a hash of the sectors read; never the sectors themselves.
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

#define MOST_SECTORS 16
static u8 sectors[MOST_SECTORS * 2048];

static u32 fnv1a(const u8* bytes, u32 size) {
    u32 hash = 2166136261u;
    for (u32 i = 0; i < size; ++i) {
        hash = (hash ^ bytes[i]) * 16777619u;
    }
    return hash;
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
    iop_sys_clock_t start;
    iop_sys_clock_t end;
    GetSystemTime(&start);
    record[0] = (u32)sceCdRead(test[0], count, sectors, &mode);
    sceCdSync(0);
    GetSystemTime(&end);
    record[1] = (u32)sceCdGetError();
    record[2] = (u32)sceCdStatus();
    record[4] = (u32)sceCdGetDiskType();
    const u64 elapsed = ((u64)end.hi << 32 | end.lo) - ((u64)start.hi << 32 | start.lo);
    record[5] = (u32)elapsed;
    record[6] = (u32)(elapsed >> 32);
    record[7] = fnv1a(sectors, count * 2048);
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
