"""Differential gate for a proposed emitted leaf and a real call to it.

Nearest existing: xb_prepare and slice_compare. Use the same interpreter,
vector repair, runner and bit masks, but never a scripted callee result.
"""
from pathlib import Path
import subprocess
import sys
import tempfile

from ..decode import decode
from .. import func

CORE = Path(__file__).resolve().parents[3]
CALLER = 0x70000000


def composition(result, purge):
    """Copy four incoming words as arguments, CALL, undo the remaining stack delta and RET."""
    code = bytes.fromhex("ff742410" * 4 + "e8")
    code += ((result.addr - CALLER - len(code) - 4) & 0xffffffff).to_bytes(4, "little")
    code += bytes.fromhex("8da424") + (16 - purge).to_bytes(4, "little", signed=True) + b"\xc3"
    insns, lines, pos = dict(result.walk.insns), [], 0
    while pos < len(code):
        i = decode(code, pos, CALLER + pos)
        insns[i.addr] = i
        pos += i.size
        if i.mn == "call":
            i.inline = True  # xbref pushes the return PC and executes the actual instructions.
            lines.append(f"wr32(esp - 4u, 0x{CALLER + pos:x}u); esp -= 4u; XB_SAVE(c); INVOKE(c); XB_LOAD(c);")
        elif i.mn == "ret":
            lines.append("esp += 4u; XB_SAVE(c);")
        else:
            lines.append(func.lift_one(i)[0])
    return insns, "\n".join(lines)


class Trace(dict):
    """Record edges as well as instructions (hitting both ends does not prove an edge)."""
    def get(self, pc, default=None):
        self.path.append(pc)
        return super().get(pc, default)


def _suite(m, fn, summary, seed):
    from xbref import vectors
    fn.insns.path = []
    vs, _ = vectors.generate(m, fn, seed, xmm=True, fp=True, n=48)
    if len(vs) < 48:
        raise ValueError("short vector set")
    seen, edges, job, expected = set(), set(), [], []
    for n, v in enumerate(vs):
        if n % 2 and summary.x87_peak < 8:
            v.fpu[1].append((0x3fff, 0x8000000000000000))
        fn.insns.path = []
        m.run(fn, v)
        if m.calls:
            raise ValueError("mocked call")
        seen.update(m.hit)
        edges.update(zip(fn.insns.path, fn.insns.path[1:]))
        job.extend(v.lines(n))
        expected.extend(m.result(n))
    if seen != set(fn.insns) or any((a, b) not in edges for a, dest in summary.edges.items() for b in dest):
        raise ValueError("missing edge coverage")
    return job, expected


def cases(ws, result, summary):
    """Generate independent dev and hidden sets for standalone and composed execution."""
    if str(CORE) not in sys.path:
        sys.path.insert(0, str(CORE))
    from xbref import machine, vectors
    if not hasattr(machine.Machine, "from_workspace"):
        raise ValueError("requires read-only-aware xbref")
    machine.place(ws.base, len(ws.buf))
    mem = vectors.mem_image()
    m = machine.Machine.from_workspace(ws, mem)
    joined, body = composition(result, summary.purge)
    job, expected = [], []
    for group, (pc, insns) in enumerate(((result.addr, result.walk.insns), (CALLER, joined))):
        fn = machine.Fn(pc, Trace(insns), {}, {}, end=ws.limit(result.addr))
        for hidden in (0, 1):
            try:
                inputs, outputs = _suite(m, fn, summary, (result.addr & 0x7fffffff) ^ (hidden * 0x48494445))
            except machine.Fault as exc:
                raise ValueError(str(exc)) from exc
            for variant in (0, 1):
                tag = f"F {1 + group * 4 + hidden * 2 + variant:08x}"
                job.extend([tag, *inputs])
                expected.extend([tag, *outputs])
    return body, mem, job, expected, machine.SCR_BASE


def compare(expected, actual):
    if str(CORE / "tools") not in sys.path:
        sys.path.insert(0, str(CORE / "tools"))
    import slice_compare
    try:
        ref, got = slice_compare.parse_lines(expected), slice_compare.parse_lines(actual)
    except (TypeError, IndexError, KeyError) as exc:
        raise ValueError("invalid runner record") from exc
    if len(ref) != 8 or ref.keys() != got.keys():
        raise ValueError("missing suite")
    for group in ref:
        want, have = ref[group]["v"], got[group]["v"]
        if len(want) < 48 or want.keys() != have.keys():
            raise ValueError("missing vector")
        for n, v in want.items():
            g = have[n]
            if not g["ok"] or len(g["regs"]) != 8 or len(g["x"] or ()) != 33 or len(g.get("y", ())) != 11:
                raise ValueError(f"{group}/{n}: incomplete CPU state")
            if why := slice_compare.diff(v, g):
                raise ValueError(f"{group}/{n}: {why}")


def check(ws, result, summary, source, include, compiler, env, extra=()):
    """source(caller_body) returns a TU defining the four entry points and xb_table."""
    body, mem, job, expected, scratch = cases(ws, result, summary)
    runtime = CORE / "runtime"
    with tempfile.TemporaryDirectory(prefix="xb-leaf-") as tmp:
        root = Path(tmp)
        (root / "leaf.c").write_text(source(body), encoding="utf-8")
        (root / "mem.bin").write_bytes(mem)
        (root / "job.txt").write_text("\n".join(job) + "\n", encoding="ascii")
        args = [compiler, "/nologo", "/O2", "/fp:strict", "/W4", "/WX", "/utf-8",
                f"/I{runtime}", f"/I{include}", *extra, "leaf.c", runtime / "xb_runner.c",
                *(runtime / f"xb_x87{s}.c" for s in ("", "_num", "_conv", "_trans")), "/Feleaf.exe"]
        for command in (args, [root / "leaf.exe", ws.root / "image.bin", f"{ws.base:x}",
                               "job.txt", "mem.bin", "out.txt", f"{scratch:x}"]):
            run = subprocess.run(command, cwd=root, env=dict(env, TEMP=tmp, TMP=tmp),
                                 capture_output=True, text=True, timeout=90)
            if run.returncode:
                raise ValueError((run.stdout + run.stderr)[-1500:] or f"runner exit {run.returncode}")
        compare(expected, (root / "out.txt").read_text(encoding="ascii").splitlines())
    return len([line for line in expected if line.startswith("V ")])
