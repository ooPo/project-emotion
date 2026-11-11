// The EE's half of the IOP probe: loads tests/hardware/iop/iop_probe.c's module from host: and
// waits for it to finish, then says so. Loaded through ps2link; scripts/iop-probe runs it.

#include <kernel.h>
#include <loadfile.h>
#include <sifrpc.h>
#include <stdio.h>

int main(void) {
    printf("iop_probe: starting\n");
    SifInitRpc(0);
    SifLoadFileInit();
    // The module transfers through SIO2MAN, which may already be loaded.
    SifLoadModule("rom0:SIO2MAN", 0, NULL);
    const int id = SifLoadModule("host:iop_probe.irx", 0, NULL);
    printf("iop_probe finished: %s, module %d\n", id >= 0 ? "ok" : "FAILED", id);
    SleepThread();
    return 0;
}
