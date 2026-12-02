// Loads host:test.irx on the IOP, as ps2link's "execiop" does on a console: the EE's half of
// running ps2autotests' IOP tests, which are modules. scripts/autotests builds this and gives
// each test a folder with its module under that name. What the module prints comes out of the
// IOP's console.

#include <kernel.h>
#include <loadfile.h>
#include <sifrpc.h>
#include <stdio.h>

int main(void) {
    SifInitRpc(0);
    SifLoadFileInit();
    const int id = SifLoadModule("host:test.irx", 0, NULL);
    printf("irx_loader finished: module %d\n", id);
    SleepThread();
    return 0;
}
