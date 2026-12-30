"""The integer and multimedia instructions, one at a time, in this target's reference and in Ghidra's p-code.

    py -3.12 targets/ps2_ee/tools/pcode.py --work FOLDER [--cases 40]

The reference and the translator were written by one hand; the Ghidra language was not. Registers, HI and LO are
compared in full. Memory, floats, VU0 and flow are not covered: Ghidra computes floats as IEEE."""
import argparse
from collections import defaultdict
import json
import os
from pathlib import Path
import random
import struct
import subprocess
import sys

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO))
sys.path.insert(0, str(Path(__file__).resolve().parent))

import corpus  # noqa: E402
from targets.ps2_ee.eeref.cpu import CPU  # noqa: E402
from targets.ps2_ee.eeref.memory import Fault, Memory  # noqa: E402
from targets.ps2_ee.eetranslate.decode import decode  # noqa: E402

AT = 0x100000
EDGES = (0, 1, 0x7f, 0x80, 0xff, 0x7fff, 0x8000, 0xffff, 0x7fffffff, 0x80000000, 0xffffffff, 0x00010001, 0x80008000)


def value(rnd):
    return sum((rnd.choice(EDGES) if rnd.random() < .5 else rnd.getrandbits(32)) << 32*k for k in range(4))


def covered(w):
    ins, op = decode(w, AT), w >> 26
    return op in (0, 8, 9, 10, 11, 12, 13, 14, 15, 24, 25, 28) and not ins.control and ins.name not in ("syscall", "break") \
        and not ins.name.startswith(("sync", "t")) and ins.name not in ("phmadh", "phmsbh", "mfsa")


class Words:
    def __init__(self, word):
        self.w = word

    def word(self, _):
        return self.w


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--work", type=Path, required=True)
    p.add_argument("--cases", type=int, default=40)
    args = p.parse_args()
    cfg = json.loads((REPO/"config.local.json").read_text())
    work = args.work.resolve()
    work.mkdir(parents=True, exist_ok=True)
    rnd, lines, wanted, names = random.Random(5), [], [], []
    for name, base in corpus.encodings().items():
        for _ in range(args.cases if covered(base) else 0):
            w = corpus.filled(rnd, base)
            regs = {i: value(rnd) for i in range(1, 32)}
            cpu = CPU(Memory(Words(w), 0), AT)
            cpu.r = [0] + [regs[i] for i in range(1, 32)]
            cpu.hi, cpu.lo, cpu.sa = value(rnd), value(rnd), rnd.randrange(16)
            s, t, d = w >> 21 & 31, w >> 16 & 31, w >> 11 & 31
            line = f"{w:08x} {cpu.r[s]:x} {cpu.r[t]:x} {cpu.r[d]:x} {cpu.hi:x} {cpu.lo:x} {cpu.sa:x}"
            try:
                cpu.step()
            except Fault:
                continue
            lines.append(line)
            wanted.append([cpu.r[s], cpu.r[t], cpu.r[d], cpu.hi, cpu.lo])
            names.append(name)
    (work/"cases.txt").write_text("\n".join(lines) + "\n")
    head = struct.pack("<16sHHIIIIIHHHHHH", b"\x7fELF\x01\x01\x01".ljust(16, b"\0"), 2, 8, 1, AT, 52, 0, 0x20924001, 52,
                       32, 1, 40, 0, 0)
    (work/"tiny.elf").write_bytes(head + struct.pack("<8I", 1, 128, AT, AT, 64, 64, 7, 16) + bytes(128 - 84 + 64))
    (work/"project.json").write_text(json.dumps(dict(target="ps2_ee", name="pcode", ghidra_name="pcode",
                                                     binary="tiny.elf")))
    os.environ["DECOMP_PROJECT"] = str(work)
    from core.paths import ghidra_link                 # Ghidra refuses a path with ".work" in it
    env = dict(os.environ, JAVA_HOME=cfg["java_home"], TEMP=str(work), TMP=str(work))
    proc = subprocess.run(
        [str(Path(cfg["ghidra_home"])/"support/analyzeHeadless.bat"), str(ghidra_link(work, "pcode")), "tiny", "-import", str(work/"tiny.elf"),
         "-overwrite", "-processor", "r5900:LE:32:default", "-noanalysis", "-deleteProject", "-scriptPath",
         str(REPO/"targets/ps2_ee/ghidra_scripts"), "-postScript", "TcPcode.java", str(work/"cases.txt"), str(work/"out.txt")],
        env=env, capture_output=True, text=True, errors="replace", timeout=900)
    (work/"ghidra.log").write_text(proc.stdout + proc.stderr)
    got = [x for x in (work/"out.txt").read_text().splitlines() if not x.startswith("#")]
    if len(got) != len(wanted):
        raise SystemExit(f"{len(got)} answers for {len(wanted)} cases")
    tally = defaultdict(lambda: [0, 0, ""])
    for name, line, want, answer in zip(names, lines, wanted, got):
        fields = answer.split()
        same = fields[0] != "!" and [int(x, 16) for x in fields[1:]] == want
        tally[name][0 if same else 1] += 1
        if not same and not tally[name][2]:
            tally[name][2] = f"{line} | want {' '.join(f'{v:x}' for v in want)} | got {answer}"
    opaque = sorted(n for n, row in tally.items() if "userop" in row[2])
    print(f"{len(opaque)} instructions have no meaning in Ghidra's language (named operations): {' '.join(opaque)}")
    for name in opaque:
        del tally[name]
    bad = {n: row for n, row in tally.items() if row[1]}
    print(f"{len(tally)} other instructions, {args.cases} cases each: {len(tally) - len(bad)} agree fully, {len(bad)} differ")
    for name, (good, wrong, first) in bad.items():
        print(f"  {name}: {good} same, {wrong} differ; {first}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
