// Says which console the probes' answers come from: the EE's and FPU's implementation and
// revision numbers, the GS's revision and ID from its CSR, and the BIOS's version from
// rom0:ROMVER. Loaded through ps2link; scripts/console-id runs it and prints what it says, for
// docs/hardware/README.md. It reads and writes nothing else. The model's name is the drive
// controller's to give: scripts/iop-probe --only drive-model.

#include <fcntl.h>
#include <kernel.h>
#include <stdio.h>
#include <tamtypes.h>
#include <unistd.h>

#define GS_CSR ((volatile u64*)0x12001000)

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

int main(void) {
    printf("console_id: EE PRId %#x, FPU FCR0 %#x\n", (unsigned)prid(), (unsigned)fcr0());
    const u64 csr = *GS_CSR;
    printf("console_id: GS CSR %#x: revision %#x, ID %#x\n", (unsigned)csr,
           (unsigned)((csr >> 16) & 0xFF), (unsigned)((csr >> 24) & 0xFF));
    char version[17] = {0};
    const int file = open("rom0:ROMVER", O_RDONLY);
    if (file >= 0) {
        const int got = read(file, version, 16);
        close(file);
        for (int i = 0; i < got; ++i) {
            if (version[i] < ' ' || version[i] > '~') {
                version[i] = 0;
            }
        }
        printf("console_id: rom0:ROMVER %s\n", version);
    } else {
        printf("console_id: rom0:ROMVER didn't open\n");
    }
    printf("console_id finished\n");
    return 0;
}
