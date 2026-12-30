"""Compile-time native functions: a game's own C in the place of its translated functions, in the call table itself.

PORT_DIR/native_c/manifest.json:
  "functions": {"0001f280": "native_0001f280"}   guest address -> C function, void name(XbCpu *c)
  "sources":   ["*.c"]                           C files or globs inside native_c/ (this is the default)
  "on_init", "on_reset"                          void name(void): before the first guest call; after a rewind or state load
  "game_id", "sha256"                            the title (game.json "id") and the XBE the addresses belong to
  "tick_rate"                                    optional simulation rates, validated and hashed by native_c_manifest

A native function keeps the guest's calling convention: arguments on the guest stack, the return address and the
arguments its callee pops taken off before it returns, callee-saved registers as they were. It is a row of xbp_fn_table
and the target of the direct calls to it, and its translated body is not compiled, so nothing is looked up or hooked as
the game runs. The kit's own changes to a title that are run-time hooks otherwise are compiled in too: a tick_rate row on
a native function is that function's work (xbp_rate_cfg.py; it asks xbp_rate.h), and a hidden menu item is cleared by a
call in the translated method (xbp_hide_cfg.py). OUT/xbp_native_c.txt says which functions gen/ was made with: a
build that differs from it (--native-c, an edited manifest) makes the tables again.

Nearest existing: targets/gamecube_ppc/port/tools/gc_native_c.py - the same manifest for a DOL's word-aligned functions
and argument records; an XBE's functions start at any byte, take the whole register file and have host roles beside them.
"""
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[4]
sys.path[:0] = [str(REPO / "port/tools"), str(REPO / "tools")]
import native_c_manifest as manifest  # noqa: E402
from merge_rules import hooks  # noqa: E402
del sys.path[:2]

KEYS = {"functions", "sources", "on_init", "on_reset", "game_id", "sha256", "tick_rate"}


def write(path, text):
    if not path.exists() or path.read_text(encoding="utf-8") != text:
        path.write_text(text, encoding="utf-8")


class NativeC:
    def __init__(self, game, mode, game_id, digest):
        """mode: None (on if the game has a manifest), "on" or "off". Everything stays empty when it is off."""
        self.root = game / "native_c" if game else None
        self.functions, self.sources, self.spec = {}, [], {}
        self.digest = bytes(32)
        self.sdk, self.hook_sites = set(), set()
        self.game_rate = None
        self.hook_count = self.patch_count = 0
        path = self.root / "manifest.json" if game else None
        if mode == "off" or not (path and path.is_file()):
            if mode == "on":
                raise SystemExit(f"--native-c on needs {path or '--game-dir'}")
            return
        try:
            spec = manifest.load(path, check_sources=False, alignment=1)
            if set(spec) - KEYS or any("@" in pc or not isinstance(fn, str) for pc, fn in spec["functions"].items()):
                raise ValueError("expected flat PCs and C symbols for this kit")
            self.spec = manifest.validate(spec, game_id=game_id, binary_sha256=digest)
            self.functions = {int(pc, 16): fn for pc, fn in self.spec["functions"].items()}
            self.sources = manifest.sources(self.root, self.spec)
            self.digest = manifest.digest(self.spec)
            self.audit(self.sources + list(self.root.rglob("*.h")) + list(self.root.rglob("*.inl")))
        except ValueError as error:
            raise SystemExit(f"{path}: {error}") from error

    def audit(self, sources):
        """Build registrations only. Optional add-ons register at run time, guarded in xbp_hook.c."""
        counts, errors = hooks.scan({p.as_posix(): p.read_text(encoding="utf-8-sig") for p in sources})
        if errors:
            raise ValueError("; ".join(errors))
        for (_, call, pcs), count in counts.items():
            if call.startswith(("xbp_hook_add(", "port_hook_call(")):
                self.check_hooks(pcs)
                self.hook_count += count
            elif not call.split("(")[0].endswith("_hook_add"):
                self.patch_count += count

    def reserve_sdk(self, addresses):
        """Shared compile-time specializations own their call sites, never a hook slot."""
        pcs = set(addresses)
        if bad := sorted(pcs & (self.functions.keys() | self.hook_sites)):
            raise ValueError(f"SDK collision with native_c or hook at 0x{bad[0]:08x}")
        self.sdk = pcs

    def check_hooks(self, addresses):
        for pc in addresses:
            self.hook_sites.add(pc)
            if pc in self.functions or pc in self.sdk:
                raise SystemExit(f"native_c collision at 0x{pc:08x}")

    def configured_sites(self, game):
        # Native rows have fn=0 in xbp_rate_cfg. Only surviving rows install hooks.
        self.declared_hooks(game.get("hooks", ()))
        rate = game.get("tick_rate") or {}
        rows = [int(str(row["fn"]), 0) for key in ("pokes", "ms_carry", "hold") for row in rate.get(key, [])]
        self.hook_sites.update(rows)
        self.hook_sites.update(int(str(row["fn"]), 0) for row in game.get("hidden_menu_items", []))
        self.hook_count += sum(pc not in self.functions for pc in rows)
        if not self.functions:
            self.hook_count += len(game.get("hidden_menu_items", []))

    def configure(self, game, workspace):
        self.game_rate = game.get("tick_rate")
        self.configured_sites(game)
        # Count byte edits, not inferred function starts in the translation catalogue.
        import json
        patches = json.loads((workspace / "port_patches.json").read_text(encoding="utf-8"))
        self.patch_count += sum(row["kind"] == "noreturn-int3" for row in patches)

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
        text = f'#define XBP_COUNTS "{version}"\n'
        if self.functions:
            values = ", ".join(str(b) for b in self.digest)
            text += f"static const unsigned char xbp_digest[32] = {{{values}}};\n"
            text += f"#define XBP_DIGEST xbp_digest\n"
            text += "static inline int xbp_is_native(unsigned pc) {\n    switch (pc) {\n"
            text += "".join(f"    case 0x{pc:08x}u:\n" for pc in sorted(self.functions))
            text += "        return 1;\n    default: return 0;\n    }\n}\n"
        else:
            text += "#define XBP_DIGEST 0\n"
        if self.sdk:
            text += "#define XBP_SDK 1\nstatic inline int xbp_is_sdk(unsigned pc) {\n    switch (pc) {\n"
            text += "".join(f"    case 0x{pc:08x}u:\n" for pc in sorted(self.sdk))
            text += "        return 1;\n    default: return 0;\n    }\n}\n"
        return text

    # ---- the tables
    def symbol(self, a):
        return self.functions.get(a, f"xb_fn_{a:08x}")

    def place(self, ents, refused):
        """The table's rows with the native functions translated-like: also those the translator refused."""
        if not self.functions:
            return ents
        from xbp_bound import ROLE_IDS
        free = {e[0] for e in ents if e[2] in (0, ROLE_IDS["refused"])}
        if bad := sorted(f"{a:08x}" for a in self.functions if a not in free):
            raise SystemExit(f"native_c: not a function of the game, or one the host answers: {' '.join(bad)}")
        for a in self.functions:
            refused.pop(f"{a:08x}", None)
        return [(e[0], True, 0, 0, None) if e[0] in self.functions else e for e in ents]

    def _stamp(self):
        import json
        # Older tables lack XBP_NATIVE_HZ. Refresh them even on a build
        # without replacements, and on a rate-only edit to either file.
        rates = json.dumps([self.game_rate, self.spec.get("tick_rate")], sort_keys=True)
        return f"rates-v1 {rates}\n" + "".join(f"{a:08x} {name}\n" for a, name in sorted(self.functions.items()))

    def stale(self, out):
        """Whether the tables were made with other native functions or clocks."""
        path = out / "xbp_native_c.txt"
        return (path.read_text(encoding="utf-8") if path.exists() else "off\n") != self._stamp()

    def mark(self, out):
        write(out / "xbp_native_c.txt", self._stamp())

    # ---- the build
    def units(self, obj, users, deps):
        """The files to compile, one #include each so that objects have names of their own, and the header `users` take."""
        header, text = obj / "xbp_native_c.h", "/* No native functions. */\n"
        if self.functions:
            calls = {k: self.spec.get(f"on_{k}") for k in ("init", "reset")}
            text = f"#define XBP_NATIVE_C {len(self.functions)}u\n"
            text += "".join(f"void {name}(void);\n" for name in sorted({n for n in calls.values() if n}))
            text += "".join(f"static __forceinline void xbp_native_c_{k}(void) {{ {f'{n}();' if n else ''} }}\n"
                            for k, n in calls.items())
        write(header, self.contract() + text)
        for user in users:
            deps[user] = max(deps.get(user, 0), header.stat().st_mtime)
        if not self.sources:
            return []
        headers = [p.stat().st_mtime for p in self.root.rglob("*") if p.suffix in (".h", ".inl")]
        units = []
        for source in self.sources:
            unit = obj / ("native_c_" + "_".join(source.relative_to(self.root.resolve()).parts))
            if unit in units:
                raise SystemExit(f"native_c: {source} has the object name of another source")
            write(unit, '#define XBP_MUTABLE_BORROW 1\n#include "xbp_inline_mem.h"\n#define XBP_NATIVE_DISPATCH 1\n'
                        f'#include "xbp_direct_call.h"\n#include "{source.as_posix()}"\n')
            deps[unit] = max([source.stat().st_mtime, *headers])
            units.append(unit)
        return units
