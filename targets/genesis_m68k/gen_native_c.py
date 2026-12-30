"""Compile a game's own C in the place of 68000 routines, by native_c/manifest.json.

The shared schema and digest are port/tools/native_c_manifest.py's. A Mega Drive package also has to give
  "sha256"                 the cartridge image its addresses belong to
  "defines"                per function SYMBOL, in the shared integer defines so every tool reads one schema:
    SYMBOL_BYTES           the routine's length: [PC, PC+BYTES) leaves the dispatch table
    SYMBOL_CYCLES          its exact 68000 clocks, first instruction through return, or
    SYMBOL_CYCLES_MIN/MAX  the bounds when they depend on the data. The body then charges the exact number
    SYMBOL_DEFER_VINT      optional 1: the body differs from the original, so never run the original for an
                           interrupt due inside the routine. It is taken at the return, every clock still charged
    SYMBOL_DEVICE          optional 1: the body reads or writes a device, so it must fit before the next line
    SYMBOL_NONLEAF         optional 1: the body calls the guest or waits, by gen_native.h's steps (native_nest.h).
                           Its clocks are its own instructions', without those of the subroutines
    SYMBOL_PIECES          optional 1: the body calls the guest, and is undone up to its last call when an interrupt
                           falls between two (native_piece.h). Clocks as for NONLEAF
    SYMBOL_LOOPS           optional 1, for a non-leaf that runs on without end: only its single steps are bounded
    SYMBOL_ENTRY_n         another address the body starts at, told apart by m68k.pc
    SYMBOL_SPAN_n          another piece of the routine, SYMBOL_SPAN_n_BYTES long
    SYMBOL_OBSERVE_n       an instruction in the routine at which the package's gen_observer(pc) is called
Other defines go to the package's C alone. gen_native.h is what that C may use.

Nearest existing: port/tools/native_c_manifest.py - console-neutral, it knows no clocks, extents or dispatch.
"""
import hashlib
from pathlib import Path
import re
import sys

sys.path.append(str(Path(__file__).resolve().parents[2] / "port/tools"))
import native_c_manifest as shared  # noqa: E402

DEFAULT = Path("port/native_c/manifest.json")
NOTES = {"BYTES", "CYCLES", "CYCLES_MIN", "CYCLES_MAX", "DEFER_VINT", "DEVICE", "NONLEAF", "LOOPS", "PIECES"}
NUMBERED = re.compile(r"(ENTRY|OBSERVE|SPAN)_(\d+)(_BYTES)?")
RETURN = 16                 # RTS, the least a routine costs
FIELD = 262 * 488           # clocks in the shorter field
FIXED_ROM = 0x80000         # the window no mapper moves


class Routine:
    """One manifest entry with its extent and clocks."""

    def __init__(self, pc, symbol, defines):
        def note(name, default=None):
            value = defines.get(f"{symbol}_{name}", default)
            if type(value) is not int:
                raise ValueError(f"native_c: {symbol} needs an integer define {symbol}_{name}")
            return value

        self.pc, self.symbol = pc, symbol
        size = note("BYTES")
        self.end = pc + size
        if size < 2 or size & 1:
            raise ValueError(f"native_c: {symbol}_BYTES {size} is not a routine's length")
        ranged = f"{symbol}_CYCLES" not in defines and f"{symbol}_CYCLES_MIN" in defines
        if ranged:
            self.low, self.high = note("CYCLES_MIN"), note("CYCLES_MAX")
        else:
            self.low = self.high = note("CYCLES")
            if any(f"{symbol}_{n}" in defines for n in ("CYCLES_MIN", "CYCLES_MAX")):
                raise ValueError(f"native_c: {symbol} gives both exact and ranged cycles")
        # Every 68000 instruction takes an even number of clocks.
        if (self.low | self.high) & 1 or not RETURN <= self.low <= self.high <= FIELD or ranged and self.low == self.high:
            raise ValueError(f"native_c: {symbol} cycles {self.low}..{self.high} are not a 68000 routine's")
        flags = [note(name, 0) for name in ("DEFER_VINT", "DEVICE", "NONLEAF", "LOOPS", "PIECES")]
        if set(flags) - {0, 1}:
            raise ValueError(f"native_c: {symbol} flags are 0 or 1")
        self.defer, self.device, self.nonleaf, self.loops, pieces = flags
        if pieces and any(flags[:4]):
            raise ValueError(f"native_c: {symbol} has PIECES and another kind's flag")
        self.nonleaf += 2*pieces
        if self.nonleaf == 1 and (self.defer or self.device) or self.loops and not self.nonleaf:
            raise ValueError(f"native_c: {symbol} is a leaf with DEFER_VINT and DEVICE, or a NONLEAF with LOOPS")
        self.entries, self.spans, self.observed = [pc], [(pc, self.end)], []
        for name in sorted(defines):
            if not name.startswith(symbol + "_") or name[len(symbol)+1:] in NOTES:
                continue
            kind = NUMBERED.fullmatch(name[len(symbol)+1:])
            if not kind or kind[3] and (kind[1] != "SPAN" or name[:-6] not in defines):
                raise ValueError(f"native_c: unknown annotation {name}")
            if kind[1] == "SPAN" and not kind[3]:
                start, size = defines[name], note(name[len(symbol)+1:] + "_BYTES")
                if type(start) is not int or start & 1 or size < 2 or size & 1:
                    raise ValueError(f"native_c: {name} is not a piece of a routine")
                self.spans.append((start, start + size))
            elif not kind[3]:
                (self.entries if kind[1] == "ENTRY" else self.observed).append(note(name[len(symbol)+1:]))
        for at in (self.entries, self.observed):
            if len(set(at)) != len(at) or any(x & 1 or not self.owns(x) for x in at):
                raise ValueError(f"native_c: {symbol} has an ENTRY or OBSERVE twice or outside its pieces")

    def owns(self, pc):
        return any(start <= pc < end for start, end in self.spans)


class NativeC:
    """The routines of one cartridge. Empty when native C is off, and then nothing is generated for it."""

    def __init__(self, path=None, data=b""):
        self.path, self.spec, self.routines, self.sources, self.digest = path, {}, [], [], b""
        self.rates = []
        if path is None:
            return
        self.spec = spec = shared.load(path, alignment=2, binary_sha256=hashlib.sha256(data).hexdigest())
        if "sha256" not in spec:
            raise ValueError(f"native_c: {path} needs the cartridge's sha256")
        if rate := spec.get("tick_rate"):
            own = rate.get("native_hz", rate["hz"] if rate["hz"] <= 60 else 60)
            allowed = (50, 100, 120, 144) if own == 50 else (60, 120, 144)
            self.rates = shared.simulation_rates(rate, own, allowed)
        defines = spec.get("defines", {})
        for key, entry in spec["functions"].items():
            pc, tag = shared.address(key)
            if tag or not isinstance(entry, str):
                raise ValueError(f"native_c: {key} needs a plain ROM address and C name")
            self.routines.append(Routine(pc, entry, defines))
        self.routines.sort(key=lambda r: r.pc)
        if len({r.symbol for r in self.routines}) != len(self.routines):
            raise ValueError("native_c: two addresses share one C name, so one extent and cycle count")
        limit = FIXED_ROM if len(data) > 0x400000 else len(data)
        self.spans = sorted((start, end, r.symbol) for r in self.routines for start, end in r.spans)
        for (start, end, symbol), after in zip(self.spans, [s[0] for s in self.spans[1:]] + [limit]):
            if start < 512 or end > min(after, limit):
                raise ValueError(f"native_c: {symbol} 0x{start:x}..0x{end:x} overlaps another routine or leaves fixed ROM")
        self.sources = shared.sources(path.parent, spec)
        self.digest = shared.digest(spec)

    def __len__(self):
        return len(self.routines)

    def owner(self, pc):
        return next((r for r in self.routines if r.owns(pc)), None)

    def refuse_hooks(self, pcs):
        """A hook inside a compiled routine would never be reached, so it cannot be built."""
        bad = [f"0x{pc:x} in {r.symbol}" for pc in pcs if (r := self.owner(pc))]
        if bad:
            raise ValueError("native_c: hook collision at " + ", ".join(bad) +
                             ". Leave out the add-on (--addons off) or build with --native-c off")

    def keep(self, cases):
        """The traced instructions that are still translated."""
        return [x for x in cases if not self.owner(x.pc)] if self.routines else list(cases)

    def flags(self):
        flags = [f"/DGEN_NATIVE_C={len(self)}"] if self.routines else []
        if self.routines and self.rates:
            flags += [f"/DGEN_NATIVE_HZ={self.rates[0]}", "/DGEN_SIM_RATES=" + ",".join(map(str, self.rates))]
        return flags

    def cases(self):
        """(pc, C) for the dispatch switch: entries start the C. An observed instruction is only told of, then interpreted."""
        rows = []
        for i, r in enumerate(self.routines):
            for pc in r.entries:
                call = f"if (gen_native_call({i}u)) return 1; gen_observer({pc}u); return 0;"
                rows.append((pc, call if pc in r.observed else f"return gen_native_call({i}u);"))
            rows += [(pc, f"gen_observer({pc}u); return 0;") for pc in r.observed if pc not in r.entries]
        return rows

    def table(self):
        """C for native_table.inc: native_c.h's rows, the callbacks and the simulation identity."""
        if not self.routines:
            return ""
        calls = {k: self.spec.get(f"on_{k}") for k in ("init", "reset")}
        names = sorted({*(r.symbol for r in self.routines), *filter(None, calls.values())})
        lines = [f"void {name}(void);" for name in names]
        lines.append("static const GenNativeFn gen_native_fns[GEN_NATIVE_C] = {")
        lines += [f"{{{r.pc}u, {r.end}u, {r.low}u, {r.high}u, {r.defer}, {r.device}, {r.nonleaf}, {r.loops}, "
                  f"{r.symbol}, \"{r.symbol}\"}}," for r in self.routines]
        lines += ["};", "static const GenNativeSpan gen_native_spans[] = {"]
        lines += [f"{{{start}u, {end}u}}, /* {symbol} */" for start, end, symbol in self.spans]
        lines.append("};")
        lines += [f"static void gen_native_on_{k}(void) {{ {name + '();' if name else ''} }}" for k, name in calls.items()]
        lines.append(f"const u8 gen_native_digest[32] = {{{','.join(map(str, self.digest))}}};")
        return "\n".join(lines) + "\n"

    def units(self):
        """One unit per source in the build directory, compiled with the shards. Defines stay the package's."""
        names = []
        defines = "".join(f"#define {k} {v}\n" for k, v in self.spec.get("defines", {}).items())
        for source in self.sources:
            name = "native_c_" + "_".join(source.relative_to(self.path.parent.resolve()).parts)
            if name in names:
                raise ValueError(f"native_c: {source} has another source's object name")
            Path(name).write_text(f'{defines}#include "{source.as_posix()}"\n', encoding="utf-8")
            names.append(name)
        return names

    def record(self):
        """What a build says it was made with."""
        tree = hashlib.sha256()
        for source in self.sources:
            tree.update(source.name.encode() + b"\0" + hashlib.sha256(source.read_bytes()).digest())
        return {"functions": len(self), "digest": self.digest.hex(), "sources_sha256": tree.hexdigest()}


def arguments(parser):
    parser.add_argument("--native-c", choices=["on", "off"], default=None,
                        help="the package's C in place of the routines it lists (default: on if there is a manifest)")
    parser.add_argument("--native-c-manifest", type=Path, action="append", metavar="PATH",
                        help=f"default {DEFAULT.as_posix()}. Repeat it for one manifest per cartridge")


def select(mode, paths, data):
    """The package for this cartridge. mode None is on when a manifest is there."""
    if mode == "off":
        return NativeC()
    paths = [p.resolve() for p in paths or [DEFAULT]]
    if paths == [DEFAULT.resolve()] and not DEFAULT.is_file():
        if mode == "on":
            raise ValueError(f"--native-c on needs {DEFAULT.as_posix()} or --native-c-manifest PATH")
        return NativeC()
    if len(paths) > 1:
        want = hashlib.sha256(data).hexdigest()
        match = [p for p in paths if shared.load(p, alignment=2).get("sha256") == want]
        if len(match) != 1:
            raise ValueError(f"native_c: {len(match)} manifests are for cartridge {want}. --native-c off builds without one")
        paths = match
    return NativeC(paths[0], data)


def check_trace(recorded, output, native):
    """Without native C the traces are equal. With it, some guest instructions are no longer visited but none is new."""
    if not native.routines:
        return recorded == output
    def pcs(raw):
        return {raw[i:i+4] for i in range(0, len(raw), 4)}
    return pcs(output) <= pcs(recorded)
