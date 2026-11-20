// The EE's half of the IOP timing probe: loads tests/hardware/iop_timing/iop_timing.c's module
// from host:, which times the IOP and prints what it finds before its loading returns. Loaded
// through ps2link; scripts/iop-timing runs it.

#include <kernel.h>
#include <loadfile.h>
#include <sifrpc.h>
#include <stdio.h>

int main(void) {
    printf("iop_timing: loading\n");
    SifInitRpc(0);
    SifLoadFileInit();
    const int id = SifLoadModule("host:iop_timing.irx", 0, NULL);
    if (id < 0) {
        printf("iop_timing finished: FAILED, module %d\n", id);
    }
    SleepThread();
    return 0;
}
