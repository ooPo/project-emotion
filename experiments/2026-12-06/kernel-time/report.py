"""Where the EE's instructions go, the game's or the kernel's, from the counts that
kernel-time.patch makes ps2emu write (PS2EMU_KERNEL_TIME=<file>), a file a scene in build/kernel-time.
Names are PS2SDK's for the numbers, from memory, and 5 is what the kernel's interrupt path calls
to get back from a handler."""
import pathlib, sys
NAMES = {5: "back from a handler", 0x29: "ChangeThreadPriority", 0x2A: "iChangeThreadPriority",
         0x2B: "RotateThreadReadyQueue", 0x2C: "iRotateThreadReadyQueue", 0x2F: "GetThreadId",
         0x30: "ReferThreadStatus", 0x32: "SleepThread", 0x33: "WakeupThread", 0x34: "iWakeupThread",
         0x35: "CancelWakeupThread", 0x37: "SuspendThread", 0x39: "ResumeThread", 0x20: "CreateThread",
         0x22: "StartThread", 0x23: "ExitThread", 0x24: "ExitDeleteThread",
         0x40: "CreateSema", 0x41: "DeleteSema", 0x42: "SignalSema", 0x43: "iSignalSema",
         0x44: "WaitSema", 0x45: "PollSema", 0x46: "iPollSema", 0x47: "ReferSemaStatus",
         0x64: "FlushCache", 0x68: "iFlushCache", 0x70: "GsGetIMR", 0x71: "GsPutIMR",
         0x77: "SifSetDma", 0x78: "SifSetDChain", 0x79: "SifSetReg", 0x7A: "SifGetReg",
         0x14: "EnableIntc", 0x15: "DisableIntc", 0x16: "EnableDmac", 0x17: "DisableDmac",
         0x18: "SetAlarm", 0x19: "ReleaseAlarm", 0x1E: "iSetAlarm", 0x1F: "iReleaseAlarm",
         0x10: "AddIntcHandler", 0x12: "AddDmacHandler", 0x1A: "iEnableIntc", 0x1B: "iDisableIntc",
         256: "interrupt, to the handler", 257: "TLB refill", 258: "other exception"}
SECONDS = {"ttt": 30}
folder = pathlib.Path(__file__).resolve().parents[3] / "build/kernel-time"
total_by = {}
for path in sorted(folder.glob("*.tsv")):
    rows = [line.split("\t") for line in path.read_text().splitlines()]
    plain = {r[0]: int(r[2]) for r in rows if not r[0].isdigit()}
    causes = {int(r[0]): (int(r[1]), int(r[2]) + int(r[3])) for r in rows if r[0].isdigit()}
    kernel = sum(k for _, k in causes.values()) + plain["kernel-outside"] + plain["loader"]
    ran = kernel + plain["user"] + plain["rom"]
    seconds = SECONDS.get(path.stem, 20)
    print(f"\n{path.stem}: {ran / seconds / 1e6:.0f} million instructions a guest second run "
          f"({100 * ran / (seconds * 294.912e6):.0f}% of the EE's cycles, the rest idle and skipped); "
          f"the kernel's {100 * kernel / ran:.2f}% of them")
    print(f"  {'low-megabyte code outside an exception':40} {'':>9} {'':>7} {100 * plain['loader'] / ran:6.2f}%")
    for n, (entries, k) in sorted(causes.items(), key=lambda c: -c[1][1]):
        name = NAMES.get(n, f"syscall {n:#x}")
        print(f"  {name:40} {entries / seconds:9.0f}/s {k / entries:6.0f} each {100 * k / ran:6.2f}%")
        t = total_by.setdefault(name, [0, 0]); t[0] += entries; t[1] += k
print("\nall scenes, by instructions:")
for name, (entries, k) in sorted(total_by.items(), key=lambda c: -c[1][1])[:14]:
    print(f"  {name:40} {entries:9} calls {k / entries:6.0f} each")
