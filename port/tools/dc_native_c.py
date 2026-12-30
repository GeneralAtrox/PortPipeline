"""Compile-time native functions: a game's own C in the place of its SH-4 functions, in the dispatch table itself.

<game>/native_c/manifest.json, or the file --native-c-manifest names (its folder is then the package):
  "functions": {"8c000000": "game_start"}   guest address -> C function. It has the registry prototype's parameters (words
                                            and floats), and returns u32: what the original leaves in r0 (or f32)
  "sources":   ["*.c"]                      C files or globs inside the package (this is the default)
  "defines":   {"GAME_REGION": 1}           macros for those files, e.g. the disc region the addresses belong to
  "on_init", "on_reset"                     void name(void): before the first guest call; after a rewind or state load
  "sha256"                                  the executable the addresses belong to; another one stops the generator
  "tick_rate": {"hz": 30, "choices": [30, 50, 60, 120, 144]}   the game's own ticks a second (what a build runs at) and the
                                            ones port.exe --tick-hz may ask for (runtime/dc_rate.h)

An address in an overlay unit's ranges (overlays.json) is that unit's function: gen_overlays.py gives it to the unit as
its "native" entries, so nothing is written in overlays.json. Where units share the address, it is the one whose
workspace has a function there.

A listed function is the target of its dispatch row, of its tc_call glue and of the readable C that names it. Its
translated or readable body is not compiled, so the program has the native one only and nothing is looked up as it runs:
no hook. Host C that names the function links to the native one too (a linker alias), unless the kit defines that name.
On when there is a manifest; --native-c off (gen_port.py, build.py) writes exactly what a game without a package gets.

Nearest existing: game.json wrap and hardware - a wrap needs the replaced body compiled, a hardware function needs the
registry's own name, and neither can be switched off for a side-by-side. nativiser.py rewrites the translator's own C.
"""
import hashlib
import json
import pathlib
import re

from tx_text import COMMENT

import native_c_manifest as manifest_api
from dc_registrations import build_registrations, registrations


class NativeCError(SystemExit):
    pass


def options(parser):
    """The command line of gen_port.py and build.py."""
    parser.add_argument("--sh4-idioms", action="store_true", help="recover SH-4 call state and wait idioms")
    package_options(parser)


def overlay_fail(why):
    raise NativeCError(f"native_c: {why} (--native-c off builds without it)")


def package_options(parser):
    """The package's own, gen_overlays.py's too."""
    parser.add_argument("--native-c", default=None, choices=("on", "off"), help="the game's native_c package, its own C "
                        "compiled in the place of guest functions (default: on if there is a manifest; dc_native_c.py)")
    parser.add_argument("--native-c-manifest", default=None, help="the package's manifest (default: native_c/manifest.json)")
    return parser


def forward(a):
    """build.py's options as gen_port.py's arguments."""
    if a.no_gen and (a.native_c or a.native_c_manifest or a.sh4_idioms):
        raise NativeCError("--native-c changes the generated files: not with --no-gen")
    return (["--sh4-idioms"] * a.sh4_idioms + (["--native-c", a.native_c] if a.native_c else [])
            + (["--native-c-manifest", str(pathlib.Path(a.native_c_manifest).resolve())] if a.native_c_manifest else []))


def forward_overlays(a):
    """build.py's options as gen_overlays.py's arguments."""
    return [x for x in forward(a) if x != "--sh4-idioms"]


def give_units(cfg, options, units):
    """gen_overlays.py: each unit gets the package's functions in its ranges as its "native" entries, and in "package" what
    the worker checks them by."""
    package = NativeC(cfg, *options) if units else None
    for u in units:
        mine = package.overlays.get(u["id"], {})
        u["native"] = {**u["native"], **mine}
        u["package"] = {a: [n, package.defined(n)] for a, n in mine.items()}


def build_counts(cfg, gen, bdir, switched):
    """Off and absent builds retain the legacy generated files byte for
    byte. Pass their counts to the compiler, including on --no-gen."""
    flags = "/DNDEBUG"
    header = gen / "include/port_config.h"
    if header.exists() and "#define PORT_DC_NATIVE_C " not in header.read_text(encoding="utf-8"):
        hooks, patches, hardware, observers = build_registrations(cfg)
        if hooks or patches:
            flags += f" /DPORT_DC_HOOKS={len(hooks)} /DPORT_DC_PATCHES={len(patches)}"
        if hardware:
            flags += f" /DPORT_DC_HARDWARE_HLE={len(hardware)}"
        if observers:
            flags += f" /DPORT_DC_OBSERVERS={len(observers)}"
    cache = bdir / "CMakeCache.txt"
    if cache.exists():
        lines = cache.read_text(encoding="utf-8", errors="replace").splitlines()
        switched.append(f"CMAKE_C_FLAGS_RELEASE:STRING={flags}" not in lines)
    return flags


DEFINITION = re.compile(r"^[ \t]*((?:\w+[\s*]+)+)(\w+)\s*\(([^()]*)\)\s*\{", re.M)


def definitions(text):
    for m in DEFINITION.finditer(COMMENT.sub(" ", text)):
        params = [p.strip() for p in m[3].split(",")]
        yield m[2], (m[1].strip(), [] if params in ([""], ["void"]) else params)


def definition(text, name):
    """(return type, [parameter types]) of name's definition in C text, or None."""
    return next((sig for symbol, sig in definitions(text) if symbol == name), None)


def kind(c):
    """'f' a float, 'L' 64 bits, 'v' nothing, 'w' an argument word (any pointer or integer)."""
    if "*" in c:
        return "w"
    words = set(re.findall(r"\w+", c))
    return "f" if words & {"f32", "float"} else "L" if words & {"u64", "s64", "double"} else "v" if "void" in words else "w"


def physical(pc):
    addr = int(pc.split("@")[0], 16)
    return 0x8c000000 | (addr & 0xffffff) if (addr >> 26) in (3, 35, 43) else addr


class NativeC:
    def __init__(self, cfg, mode=None, manifest=None):
        """mode: None (on if there is a manifest), "on" or "off". Everything stays empty when it is off."""
        self.path = pathlib.Path(manifest).resolve() if manifest else pathlib.Path(cfg["dir"]) / "native_c" / "manifest.json"
        self.root, self.functions, self.sources, self.spec = self.path.parent.resolve(), {}, [], {}
        self._definitions = {}
        self.every, self.overlays = {}, {}  # all of them; {unit id: {addr: C name}}. functions: main's
        self.digest = bytes(32)
        self.hooks, self.patches, self.hardware, self.observers = build_registrations(cfg)
        if mode == "off" or not self.path.is_file():
            if mode == "on" or (manifest and mode != "off"):
                self.fail("there is no such file")
            return
        try:
            spec = manifest_api.load(self.path, alignment=2, game_id=cfg.get("id"), check_sources=False)
            self.sources = manifest_api.sources(self.root, spec)
        except (ValueError, OSError) as exc:
            self.fail(str(exc))
        self.spec, self.functions, self.digest = spec, spec["functions"], manifest_api.digest(spec)
        if self.hooks or self.patches or self.hardware:
            cfg["dc_registrations"] = self.config()  # invalidate whole-output cache on count changes
        package = {"dir": self.root, "sources": self.sources}
        if any(registrations(package)):
            self.fail("native sources cannot register hooks or patches")
        if "expected_xex_sha256" in spec or any("@" in pc or not isinstance(fn, str)
                                                for pc, fn in self.functions.items()):
            self.fail("Dreamcast requires flat addresses and C symbols")
        for pc in self.functions:
            if self.collides(pc):
                self.fail(f"{pc} collides with hardware, a hook, wrap or edit")
        if len(set(map(physical, self.functions))) != len(self.functions):
            self.fail("one physical function is listed in two address spaces")
        if len(set(self.functions.values())) != len(self.functions):
            self.fail("one C function is listed for two addresses")
        self.rate = self.tick_rate()
        self.check_binary(cfg)
        self.every = self.functions
        self.place_overlays(cfg["dir"])
        # One index per package load (root and ordered source set). A new load sees edits.
        for source in self.sources:
            for name, sig in definitions(source.read_text(encoding="utf-8", errors="replace")):
                self._definitions.setdefault(name, sig)  # first definition wins, as in definition()
        cfg["native_c"] = {**spec, "from": str(self.path), "files": [str(p) for p in self.sources],  # gen_whole's key
                           "defined": [self.defined(n) for n in self.every.values()],
                           **({"overlays": self.overlays} if self.overlays else {})}  # overlays.json moves them

    def fail(self, why):
        raise NativeCError(f"native_c: {self.path}: {why} (--native-c off builds without it)")

    def collides(self, pc):
        return ("00000000" in self.hooks or  # wildcard observer
                any(physical(pc) == physical(other) for other in self.hooks + self.patches + self.hardware if other))

    def place_overlays(self, game_dir):
        """functions keeps main's; overlays has each unit's."""
        import gen_overlays  # it reads this module's package too
        units = gen_overlays.load_units(pathlib.Path(game_dir))
        starts = {}
        for a in self.every:
            pc = physical(a)
            near = [u for u in units if any(lo <= pc < hi for lo, hi in u["ranges"])]
            if not near:
                continue
            for ws in {u["ws"] for u in near} - set(starts):
                bodies = ws / "state" / "function_bodies.txt"
                starts[ws] = {ln.split()[0] for ln in bodies.read_text(encoding="utf-8").splitlines() if ln.strip()}
            own = [u for u in near if f"{pc:08x}" in starts[u["ws"]]] or near
            if len(own) != 1:
                self.fail(f"{a} is in the overlay units {', '.join(u['id'] for u in own)}")
            if a in own[0]["native"] or a in own[0]["wrap"]:
                self.fail(f"{a} is also in overlays.json native or wrap")
            self.overlays.setdefault(own[0]["id"], {})[a] = self.every[a]
        placed = {a for unit in self.overlays.values() for a in unit}
        self.functions = {a: n for a, n in self.every.items() if a not in placed}

    def config(self):
        if not self.every:
            return ""  # preserve legacy output even with add-ons (build.py supplies counts)
        flags = {"PORT_DC_HOOKS": len(self.hooks), "PORT_DC_PATCHES": len(self.patches),
                 "PORT_DC_HARDWARE_HLE": len(self.hardware), "PORT_DC_OBSERVERS": len(self.observers),
                 "PORT_DC_NATIVE_C": len(self.every)}
        return "".join(f"#define {name} {n}\n" for name, n in flags.items() if n)

    def defined(self, name):
        """definition() of a C function in the package's sources."""
        return self._definitions.get(name)

    def tick_rate(self):
        """Default and native-first choices, or (0, ()) when --tick-hz is unavailable."""
        r = self.spec.get("tick_rate")
        if r is None:
            return 0, ()
        hz, choices = r["hz"], manifest_api.simulation_rates(r, 60)
        return hz, tuple(choices)

    def check_binary(self, cfg):
        """The manifest's sha256 is the decomp workspace's executable, or a boot file game.json accepts."""
        want = str(self.spec.get("sha256", "")).lower()
        if not want or want in json.dumps(cfg.get("boot_sha256") or "").lower():
            return
        project = pathlib.Path(cfg["decomp"]) / "project.json"
        binary = project.parent / json.loads(project.read_text(encoding="utf-8"))["binary"]
        if hashlib.sha256(binary.read_bytes()).hexdigest() != want:
            self.fail(f"it is for another executable than {binary}")

    # ---- gen_port.py
    def place(self, files, txs, why):
        """The readable and translated functions without the replaced ones."""
        for a in self.functions:
            why.pop(a, None)
        return [x for x in files if x not in self.functions], [x for x in txs if x not in self.functions]

    def wire(self, wrap, hardware, protos, catalog, not_code=()):
        """(wrap, hardware) with the native functions in them: gen_port's rows, glue and readable callers follow wrap, and an
        address the registry and the workspace declare nothing for is a hardware row, called by argument words."""
        for a in self.functions:
            if any(physical(a) == physical(b) for b in (*wrap, *hardware)):
                self.fail(f"{a} is also in game.json wrap, wide_cull or hardware")
            if (a not in protos and a not in catalog) or a in not_code:
                self.fail(f"{a} is not a function of the game")
        return ({**wrap, **{a: n for a, n in self.functions.items() if a in protos}},
                {**hardware, **{a: n for a, n in self.functions.items() if a not in protos}})

    def check_definitions(self, readable, protos):
        """Each function is defined, with the parameters the callers pass and a value in r0 (or fr0)."""
        self.check({a: (n, self.defined(n)) for a, n in self.functions.items()}, readable, protos, self.fail)

    @staticmethod
    def check(functions, readable, protos, fail):
        """The same for {addr: (C name, its definition)}, an overlay unit's too; everything that is wrong at once."""
        wrong = []
        for a, (name, got) in functions.items():
            if not got:
                wrong.append(f"no source defines {name} ({a})")
                continue
            ret, _, params = readable.parse_proto(protos.get(a, f"u32 {name}(void)"))
            want = [kind(ret) if kind(ret) != "v" else "w", *(kind(t) for t, _ in params)]
            have = [kind(got[0]), *(kind(p) for p in got[1])]
            if have != want or "static" in got[0].split():
                wrong.append(f"{name} ({a}) is {got[0]}({', '.join(got[1]) or 'void'}); its callers use "
                             f"{protos.get(a, 'no arguments')}, and it returns what the original leaves in r0 (u32)")
        if wrong:
            fail("; ".join(wrong))

    def write(self, out, readable, protos, names, kit_names, write_if_changed):
        """OUT/native_c: one unit a source (its #defines and #include) and the table the runtime reads."""
        folder = pathlib.Path(out) / "native_c"
        units = {}
        if self.every:
            self.check_definitions(readable, protos)
            head = "/* Generated by port/tools/dc_native_c.py: do not edit. */\n"
            defines = "".join(f"#define {k} {v}\n" for k, v in sorted(self.spec.get("defines", {}).items()))
            for p in self.sources:
                name = "native_" + "_".join(p.relative_to(self.root).parts)
                if name in units:
                    self.fail(f"{p} has the object name of another source")
                units[name] = f'{head}{defines}#include "{p.as_posix()}"\n'
            units["native_c_table.c"] = head + self.table(names, kit_names)
            folder.mkdir(exist_ok=True)
            for name, text in units.items():
                write_if_changed(folder / name, text)
        for old in folder.glob("*.c"):
            if old.name not in units:
                old.unlink()
        return [folder / name for name in units]

    def table(self, names, kit_names):
        calls = [self.spec.get(k) for k in ("on_init", "on_reset")]
        hz, choices = self.rate
        alias = [f'#pragma comment(linker, "/alternatename:_{names[a]}=_{n}")' for a, n in sorted(self.functions.items())
                 if a in names and names[a] not in kit_names and names[a] != n]
        digest = ", ".join(f"0x{b:02x}" for b in self.digest)
        pcs = ", ".join(f"0x{a}u" for a in sorted(self.every))
        return "\n".join(['#include "dc_native_c.h"', f"static const unsigned pcs[] = {{{pcs}}};", *(f"void {n}(void);" for n in sorted({c for c in calls if c})),
                          "/* host C that names a replaced function */", *alias,
                          f"const DcNativeC port_native_c = {{{len(self.every)}u, {calls[0] or 0}, {calls[1] or 0}, "
                          f"{hz}u, {{{', '.join(f'{c}u' for c in choices) or '0u'}}}, {{{digest}}}, pcs, {choices[0] if choices else 0}u}};"]) + "\n"

    def cmake(self, units, tc_rt):
        """The units see the judged runtime's header (tc_rt.h, through runtime/dc_native.h), as the translated C does."""
        if not units:
            return ""
        return (f'set_source_files_properties({" ".join(chr(34) + p.as_posix() + chr(34) for p in units)} PROPERTIES '
                f'INCLUDE_DIRECTORIES "{pathlib.Path(tc_rt).as_posix()};{self.root.as_posix()}")\n')

    def report(self, names):
        rows = ", ".join(f"{a}={n}" + (f" (for {names[a]})" if a in names else "") for a, n in sorted(self.every.items()))
        counts = (f"hook_count: {len(self.hooks)}, patch_count: {len(self.patches)}, "
                  f"hardware_hle_count: {len(self.hardware)}, observer_count: {len(self.observers)}")
        return [f"native C (native_c, {counts}): {len(self.every)} functions in {len(self.sources)} file(s): {rows}"] if rows else []
