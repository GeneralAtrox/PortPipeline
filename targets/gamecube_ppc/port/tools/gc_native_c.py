"""Compile-time native functions: a game's own C in the place of its translated functions, in the call table itself.

PORT_DIR/native_c/manifest.json:
  "functions": {"801dc420": "native_801dc420"}   guest address -> C thunk, void name(const TcArgs *a, GcRet *o) (a GcThunk)
  "sources":   ["*.c"]                           C files or globs inside native_c/ (this is the default)
  "on_init", "on_reset"                          void name(void): before the first guest call; after a rewind or state load
  "game_id", "sha256"                            the disc and the translated executable the addresses belong to

A listed function is a row of gc_fn_table and the target of the direct calls to it. Its translated body is not generated,
so the program has the native one only and nothing is looked up as it runs. OUT/gc_native_c.txt says which functions the
generated C was made with: a build that differs from it (--native-c, an edited manifest) makes the port form again.

Nearest existing: gc_build.py's add-ons - their C goes in through gc_hook_add, a table searched while the game runs.
"""
import hashlib
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[4]
sys.path[:0] = [str(REPO / "port/tools"), str(REPO / "tools")]
import native_c_manifest as manifest  # noqa: E402
from merge_rules import hooks  # noqa: E402
del sys.path[:2]

KEYS = {"functions", "sources", "on_init", "on_reset", "game_id", "sha256", "tick_rate"}


def _write(path, text):
    if not path.exists() or path.read_text(encoding="utf-8") != text:
        path.write_text(text, encoding="utf-8")


class NativeC:
    def __init__(self, game, mode, game_id, binary, ws=None):
        """mode: None (on if the game has a manifest), "on" or "off". Everything stays empty when it is off."""
        self.root = game / "native_c" if game else None
        self.functions, self.sources, self.spec = {}, [], {}
        self.unit01 = None
        self.digest = bytes(32)
        self.hook_count = self.patch_count = 0
        path = self.root / "manifest.json" if game else None
        if mode == "off" or not (path and path.is_file()):
            if mode == "on":
                raise ValueError(f"--native-c on needs {path or '--game-dir'}")
            return
        try:
            spec = manifest.load(path, check_sources=False, alignment=4)
            if set(spec) - KEYS or any("@" in pc or not isinstance(fn, str) for pc, fn in spec["functions"].items()):
                raise ValueError("expected flat PCs and C symbols for this kit")
            self.spec = manifest.validate(spec, game_id=game_id, binary_sha256=hashlib.sha256(binary.read_bytes()).hexdigest() if "sha256" in spec else None)
            self.functions = {int(pc, 16): fn for pc, fn in self.spec["functions"].items()}
            self.sources = manifest.sources(self.root, self.spec)
            self.digest = manifest.digest(self.spec)
            if ws is not None:
                from gc_sdk import psmtx_concat
                found = psmtx_concat(ws)
                # Explicit manifest owners win. Register before auditing so all
                # static and dynamic hook checks also protect this SDK entry.
                if found and found[0] not in self.functions:
                    if "gc_sdk_psmtx_concat" in self.functions.values():
                        raise ValueError("native_c symbol collision: gc_sdk_psmtx_concat")
                    pc, self.unit01 = found
                    self.functions[pc] = "gc_sdk_psmtx_concat"
            self.audit(self.sources + list(self.root.rglob("*.h")) + list(self.root.rglob("*.inl")))
        except ValueError as error:
            raise ValueError(f"{path}: {error}") from error

    def audit(self, sources):
        """Build registrations only. Optional add-ons register at run time, guarded in gc_hook.c."""
        counts, errors = hooks.scan({p.as_posix(): p.read_text(encoding="utf-8-sig") for p in sources})
        if errors:
            raise ValueError("; ".join(errors))
        for (_, call, pcs), count in counts.items():
            if call.startswith(("gc_hook_add(", "port_hook_call(")):
                self.check_hooks(pcs)
                self.hook_count += count
            elif not call.split("(")[0].endswith("_hook_add"):
                self.patch_count += count

    def check_hooks(self, addresses):
        for pc in addresses:
            if pc in self.functions:
                raise ValueError(f"native_c collision at 0x{pc:08x}")

    def declared_hooks(self, rows):
        """Enabled game.json hook PCs. Runtime selections are checked again on registration."""
        for row in rows:
            if isinstance(row, dict):
                if not row.get("enabled", True):
                    continue
                row = row.get("address", row.get("fn"))
            pc = row if type(row) is int else manifest.address(row)[0]
            self.check_hooks([pc])
            self.hook_count += 1

    def contract(self):
        version = f"\\nhook_count: {self.hook_count}\\npatch_count: {self.patch_count}"
        text = f'#define GC_COUNTS "{version}"\n'
        rate = self.spec.get("tick_rate")
        rates = manifest.simulation_rates(rate, 30, manifest.RATES) if rate else [30, 60, 120, 144]
        text += f"#define GC_NATIVE_HZ {rates[0]}u\n#define GC_SIM_RATES {', '.join(map(str, rates))}, 0\n"
        if self.functions:
            values = ", ".join(str(b) for b in self.digest)
            text += f"static const unsigned char gc_digest[32] = {{{values}}};\n"
            text += f"#define GC_DIGEST gc_digest\n"
            text += "static inline int gc_is_native(unsigned pc) {\n    switch (pc) {\n"
            text += "".join(f"    case 0x{pc:08x}u:\n" for pc in sorted(self.functions))
            text += "        return 1;\n    default: return 0;\n    }\n}\n"
        else:
            text += "#define GC_DIGEST 0\n"
        return text

    # ---- the port form
    def symbol(self, a):
        return self.functions.get(a, f"gx_{a:08x}")

    def place(self, fns, bodies, roles, refused):
        """The table's functions with the native ones among them: also those the translator refused."""
        bad = [f"{a:08x}" for a in self.functions if a not in bodies or a in roles]
        if bad:
            raise ValueError(f"native_c: not a function of the game, or one the host answers: {' '.join(sorted(bad))}")
        for a in self.functions:
            refused.pop(f"{a:08x}", None)
        return sorted({*fns, *self.functions})

    def _stamp(self):
        return "".join(f"{a:08x} {name}\n" for a, name in sorted(self.functions.items())) or "off\n"

    def stale(self, out):
        """Whether the generated C was made with other native functions. A folder older than the stamp had none."""
        path = out / "gc_native_c.txt"
        return (path.read_text(encoding="utf-8") if path.exists() else "off\n") != self._stamp()

    def mark(self, out):
        _write(out / "gc_native_c.txt", self._stamp())

    # ---- the build
    def units(self, obj, runtime, deps):
        """The files to compile, one #include each so that objects have names of their own, and gc_main.c's header."""
        header, text = obj / "gc_native_c.h", "/* No native functions. */\n"
        if self.functions:
            calls = {k: self.spec.get(f"on_{k}") for k in ("init", "reset")}
            text = f"#define GC_NATIVE_C {len(self.functions)}u\n"
            text += "".join(f"void {name}(void);\n" for name in sorted({n for n in calls.values() if n}))
            pcm = self.functions.get(0x8027383c) == "gc_b2_pcm_data_get_sample"
            if pcm:
                text += "#define GC_B2_PCM 1\nvoid gc_b2_pcm_reset(void);\n"
            for key, name in calls.items():
                body = "gc_b2_pcm_reset();" if pcm else ""
                if name:
                    body += f"{name}();"
                text += f"static __forceinline void gc_native_c_{key}(void) {{ {body} }}\n"
        _write(header, self.contract() + text)
        for user in ("gc_main.c", "gc_hook.c", "console_gc.c", "gc_musyx_dsp.c"):
            deps[runtime / user] = max(deps.get(runtime / user, 0), header.stat().st_mtime)
        units = []
        if self.unit01 is not None:
            unit = obj / "gc_sdk_psmtx.c"
            _write(unit, f'#define GC_UNIT01 0x{self.unit01:08x}u\n#include "gc_psmtx.h"\n')
            units.append(unit)
        if not self.sources:
            return units
        headers = [p.stat().st_mtime for p in self.root.rglob("*") if p.suffix in (".h", ".inl")]
        for source in self.sources:
            unit = obj / ("native_c_" + "_".join(source.relative_to(self.root.resolve()).parts))
            if unit in units:
                raise ValueError(f"native_c: {source} has the object name of another source")
            _write(unit, f'#include "{source.as_posix()}"\n')
            deps[unit] = max([source.stat().st_mtime, *headers])
            units.append(unit)
        return units
