// The EE's half of the IOP probe: loads tests/hardware/iop/iop_probe.c's module from host: and
// waits for it to finish, then says so. Loaded through ps2link; scripts/iop-probe runs it.
//
// First it has the BIOS's MCMAN look at both memory card slots: a card answers nothing but
// MagicGate's authentication until MCMAN has authenticated it, which it does then.

#include <kernel.h>
#include <libmc.h>
#include <loadfile.h>
#include <sifrpc.h>
#include <stdio.h>

int main(void) {
    printf("iop_probe: starting\n");
    SifInitRpc(0);
    SifLoadFileInit();
    // The module transfers through SIO2MAN, which may already be loaded.
    SifLoadModule("rom0:SIO2MAN", 0, NULL);
    SifLoadModule("rom0:MCMAN", 0, NULL);
    SifLoadModule("rom0:MCSERV", 0, NULL);
    mcInit(MC_TYPE_MC);
    for (int slot = 0; slot < 2; ++slot) {
        int type = 0;
        int free = 0;
        int format = 0;
        int result = 0;
        mcGetInfo(slot, 0, &type, &free, &format);
        mcSync(0, NULL, &result);
        printf("iop_probe: memory card slot %d: type %d\n", slot, type);
    }
    const int id = SifLoadModule("host:iop_probe.irx", 0, NULL);
    printf("iop_probe finished: %s, module %d\n", id >= 0 ? "ok" : "FAILED", id);
    SleepThread();
    return 0;
}
