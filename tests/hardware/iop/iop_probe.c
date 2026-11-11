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
// probe.out holds, for each test of kind 1, a word of 1, RECV1, RECV2, RECV3 and a word of 0,
// then the bytes that came back, padded to a word.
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
