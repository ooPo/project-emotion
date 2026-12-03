"""Builds ipu_call.c and runs it on the console (or, with --emulator, in the reference), printing
its lines. usage: run.py [--emulator]"""
import pathlib, subprocess, sys
ROOT = pathlib.Path(__file__).resolve().parents[3]; WORK = ROOT / "build/ipucall"; WORK.mkdir(parents=True, exist_ok=True)
subprocess.run([ROOT / "scripts/ps2dev", "sh", "-c",
                "mips64r5900el-ps2-elf-gcc -O2 -G0 -Wall -D_EE -I$PS2SDK/ee/include -I$PS2SDK/common/include "
                "-T$PS2SDK/ee/startup/linkfile -L$PS2SDK/ee/lib -Wl,-zmax-page-size=128 "
                "experiments/2026-12-02/ipu-chain/call.c -o build/ipucall/ipu_call.elf -lkernel"], cwd=ROOT, check=True)
if "--emulator" in sys.argv:
    r = subprocess.run([ROOT / "build/release/src/ps2emu", "--reference", "--stop-on", "ipu_call finished", "--bios",
                        ROOT / "bios/SCPH-39001_BIOS_V7_USA_160.BIN", "--elf", WORK / "ipu_call.elf", str(294_912_000 * 20)],
                       cwd=WORK, capture_output=True, text=True)
else:
    r = subprocess.run([ROOT / "scripts/ps2link", "--reset", "--host", "192.168.1.251", "--root", WORK, "--marker",
                        "ipu_call finished", "--timeout", "60", "ipu_call.elf"], capture_output=True, text=True)
print("\n".join(line[line.index("ipu_call"):] for line in (r.stdout + r.stderr).splitlines() if "ipu_call" in line))
