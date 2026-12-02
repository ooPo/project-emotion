"""The kept values-esin suite as text for the C++ searches: "x result" a line, the 480 inputs
made again as scripts/vu-probe makes them and the console's answers from its kept output.
usage: dump-esin.py > build/efu/esin.txt"""
import gzip, importlib.machinery, importlib.util, random, struct
loader = importlib.machinery.SourceFileLoader("vu_probe", "scripts/vu-probe")
spec = importlib.util.spec_from_loader("vu_probe", loader); vp = importlib.util.module_from_spec(spec); loader.exec_module(vp)
programs, see = vp.efu_values("esin")
assert gzip.decompress((vp.RESULTS / "vu-values-esin.cmd.gz").read_bytes()) == vp.commands(programs)
answers = vp.parse(gzip.decompress((vp.RESULTS / "vu-values-esin.out.gz").read_bytes()), len(programs))
rng = random.Random("efu esin")
for _, memory in answers:
    results = see(memory)
    for i in range(vp.EFU_INPUTS):
        lanes = [vp.f(rng.uniform(*vp.EFU_RANGES["esin"])) for _ in range(4)]
        print("%08x %08x" % (lanes[0], results[i]))
