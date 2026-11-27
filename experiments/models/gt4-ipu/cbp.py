import runpy, sys
sys.argv = ["replay.py", "--offline"]
import io, contextlib
buf = io.StringIO()
with contextlib.redirect_stdout(buf):
    g = runpy.run_path(str(__import__("pathlib").Path(__file__).with_name("replay.py")))
ps2, emu, cmds = g["ps2"], g["emulated"], g["probe"].commands
for i in range(98, 112):
    label = cmds[i][0]
    print(f"{label:16} PS2 cbp {(ps2[i]['ctrl'] >> 8) & 0x3F:02x}  here {(emu[i]['ctrl'] >> 8) & 0x3F:02x}")
