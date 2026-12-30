"""Compile a game's native_c/manifest.json directly into the PPC port.

expected_xex_sha256 is the hash of image.bin emitted as xb_expected_sha256.
functions maps hexadecimal guest PCs to {symbol, tier?, keep_tx_fallback?, vmx_in?, vmx_out?}.
Use the exact signature emitted at the end of gen/fn_PC.c. The optional void(void)
on_init runs before guest entry. xb_native_c_reset is available to a state loader.
Mutable state belongs in guest RAM or synchronized storage reset by on_reset.

Nearest existing: xbp_native_c.py uses one x86 CPU argument. Xenon has a distinct
typed signature and a register thunk per function, including mixed FP/GPR returns.
"""
import hashlib
import json
from pathlib import Path
import re
import sys

import handover

ROOT = Path(__file__).resolve().parents[4]
sys.path[:0] = [str(ROOT / "port/tools"), str(ROOT / "tools")]
import native_c_manifest as manifest_api
from xb_registrations import registrations


def write(path, text):
    if not path.exists() or path.read_text(encoding="utf-8") != text:
        path.write_text(text, encoding="utf-8")
    return path


def symbol(name):
    if not isinstance(name, str) or not re.fullmatch(r"[a-zA-Z_]\w*", name, re.ASCII):
        raise SystemExit(f"native_c: invalid C symbol {name!r}")
    return name


def wrapper(source, entry):
    """Reuse the translator's actual register unpacking and result conversion."""
    body = source.read_text(encoding="utf-8")
    fn = source.stem
    match = re.search(rf"^(\w+) {fn}\(([^)\n]*)\);\n(?=void xg_{fn[3:]}\()", body, re.M)
    if not match:
        raise SystemExit(f"native_c: missing translated ABI in {source}")
    proto = match[0].rstrip(";\n")
    name = symbol(entry.get("symbol"))
    args = ", ".join(p.split()[-1] for p in match[2].split(",") if p != "void")
    facts = handover.text_facts(body)
    for field, key in (("vmx_in", "ld"), ("vmx_out", "vst")):
        actual = {int(r[1:]) for r in facts[key] if r.startswith("v")}
        regs = entry.get(field, [])
        if not isinstance(regs, list) or any(type(v) != int or not 0 <= v < 128 for v in regs) or set(regs) != actual:
            raise SystemExit(f"native_c: {fn} needs {field} {sorted(actual)}")
    declaration = proto.replace(fn, name) + ";"
    if entry.get("keep_tx_fallback"):
        declaration += "\n" + proto.replace(fn, fn + "_tx") + ";"
    code = proto + "\n{\n    " + ("" if match[1] == "void" else "return ") + name + "(" + args + ");\n}\n"
    return declaration, code + body[match.end():].replace(fn + "(", name + "(")


class NativeC:
    def __init__(self, game, digest, mode=None, manifest=None):
        self.entries, self.sources, self.spec = {}, [], {}
        self.stamp, self.digest = "off", None
        path = Path(manifest) if manifest else game / "native_c/manifest.json"
        self.reserved = set()
        if mode is None and not manifest and not path.exists():
            return
        if not path.is_file():
            if mode == "off":
                return
            raise SystemExit(f"--native-c needs {path}")
        try:
            data = path.read_bytes()
            text = data.decode("utf-8-sig")
            if mode == "off":
                # Disabled replacements still reserve their PCs, but need no
                # matching image or sources. Rate-only metadata remains active.
                raw = json.loads(text)
                if raw.get("functions") not in ({}, []):
                    for key in raw.get("functions", {}):
                        if isinstance(key, str) and manifest_api.ADDRESS.fullmatch(key):
                            self.reserved.add(manifest_api.address(key)[0])
                    return
            spec = self.spec = manifest_api.loads(text, alignment=4, binary_sha256=digest)
            if not ("expected_xex_sha256" in spec or "sha256" in spec):
                raise ValueError("missing expected_xex_sha256 for image.bin")
            if "game_id" in spec:
                title = json.loads((game / "game.json").read_text(encoding="utf-8-sig"))
                if title.get("id") != spec["game_id"]:
                    raise ValueError("game_id mismatch")
            if mode == "off":
                # check_run must distinguish changed rates from an ordinary off build.
                self.stamp = "off-" + manifest_api.digest(spec).hex()
                return
            for key, entry in spec["functions"].items():
                if "@" in key:
                    raise ValueError("Xbox 360 requires untagged PCs")
                self.entries[int(key, 16)] = {"symbol": entry} if isinstance(entry, str) else entry
            root = path.parent.resolve()
            self.sources = manifest_api.sources(root, spec)
            self.digest = manifest_api.digest(spec)
        except (OSError, ValueError, AttributeError, TypeError) as exc:
            raise SystemExit(f"{path}: {exc}") from exc
        files = set(self.sources)
        h = hashlib.sha256(data)
        for p in sorted(files | {p for p in root.rglob("*") if p.suffix in (".h", ".inl") and p.is_file()}):
            h.update(p.relative_to(root).as_posix().encode() + b"\0" + hashlib.sha256(p.read_bytes()).digest())
        self.stamp = h.hexdigest()

    def identity(self, game):
        self.occupied = self.reserved.union(self.entries)
        hooks, patches, observers = registrations(game, self.sources, self.occupied.copy(), self.occupied)
        version = f"xbox360 kit 1\nhook_count: {hooks}\npatch_count: {patches}"
        rate = self.spec.get("tick_rate")
        rates = manifest_api.simulation_rates(rate, 60) if rate else [60, 30, 50, 120, 144]
        hz = ",".join(map(str, rates))
        cli = (f"{version}\nnative_c_count: {len(self.entries)}\nnative_c_digest: {(self.digest or bytes(32)).hex()}"
               f"\nobserver_count: {observers}\nsim_hz: {hz}")
        out = [f"const char xb_cli_version[] = {json.dumps(cli)};",
               f"char xb_build_version[sizeof xb_cli_version] = {json.dumps(version)};",
               f"const unsigned xb_manifest_rates[] = {{{hz},0}};"]
        if self.digest:
            values = ", ".join(map(str, self.digest))
            out.append(f"const u8 xb_manifest_digest[32] = {{{values}}};")
            if not self.entries:
                out.extend(["void xb_native_c_init(void) {}", "void xb_native_c_reset(void) {}"])
        return out

    def generate(self, kit, fns, imports):
        self.units = []
        self.omit = {kit.gen / f"fn_{a:08x}.c" for a in self.entries}
        self.marker = kit.out / "build-native-c.txt"
        previous = (self.marker.read_text() if self.marker.exists() else "off").split()
        self.restore = set(previous[1:])
        self.changed = not previous or self.stamp != previous[0]
        self.glue = kit.gen / "native_c_glue.c"
        if not self.entries:
            self.glue.unlink(missing_ok=True)
            if self.digest:
                # compile_groups enables the console digest and startup ABI
                # only with a native unit. Reuse the generated identity table.
                self.units.append(kit.gen / "tables.c")
            return
        folder = kit.out / "native_c"
        folder.mkdir(exist_ok=True)
        decl = ['#include "xb_native_c_rt.h"']
        decl.extend(f"#define {k} {v}" for k, v in self.spec.get("defines", {}).items())
        glue = ['#include "native_c_abi.h"']
        for a, entry in self.entries.items():
            if a not in fns or a in imports or kit.replaced(a):
                raise SystemExit(f"native_c: {a:08x} needs a translated, non-host guest function")
            src = kit.gen / f"fn_{a:08x}.c"
            proto, code = wrapper(src, entry)
            decl.append(proto)
            glue.append(code)
            if entry.get("keep_tx_fallback"):
                pc = f"{a:08x}"
                self.units.append(write(folder / f"nc_tx_{pc}.c",
                                        f'#define fn_{pc} fn_{pc}_tx\n#define xg_{pc} xg_{pc}_tx\n#include "../gen/{src.name}"\n'))
        for key in ("init", "reset"):
            name = symbol(self.spec["on_" + key]) if "on_" + key in self.spec else None
            if name:
                decl.append(f"void {name}(void);")
            glue.append(f"void xb_native_c_{key}(void) {{ " + (name + "();" if name else "") + " }")
        header = write(kit.gen / "native_c_abi.h", "\n".join(decl) + "\n")
        self.units.append(write(self.glue, "\n".join(glue) + "\n"))
        for i, src in enumerate(self.sources):
            self.units.append(write(folder / f"nc_unit_{i}.c", f'#include "native_c_abi.h"\n#include "{src.as_posix()}"\n'))
        self.changed |= any(not (o := kit.obj / (s.stem + ".obj")).exists() or
                            o.stat().st_mtime_ns < header.stat().st_mtime_ns for s in self.units)
        if self.marker.exists():
            self.changed |= any(s.stat().st_mtime_ns > self.marker.stat().st_mtime_ns for s in self.omit)

    def select(self, sources, overrides):
        if self.omit & overrides:
            raise SystemExit("native_c: PC also supplied by native.json")
        excluded = self.omit.union(self.units)
        return [s for s in sources if s not in excluded]

    def prepare(self, srcs, stale):
        if self.changed:
            # A disabled PC may have an object from a different nativiser configuration.
            self.restore.update(p.stem for p in self.omit)
            self.marker.write_text("building " + " ".join(sorted(self.restore)))
            already = set(stale)
            stale.extend(p for p in srcs if p.stem in self.restore and p not in already)
            stale.extend(s for s in [*self.units, *(p for p in srcs if p.name in ("xb_main.c", "console_x360.c"))] if s not in stale)

    def mark(self):
        if self.changed:
            self.marker.write_text(" ".join([self.stamp, *sorted(p.stem for p in self.omit)]))


def check_run(kit):
    path = kit.out / "build-native-c.txt"
    built = path.read_text().partition(" ")[0] if path.exists() else "off"
    if built == "building":
        raise SystemExit("interrupted native_c build, rebuild before run")
    if kit.native_mode or kit.native_manifest:
        with (kit.wsdir / "image.bin").open("rb") as image:
            digest = hashlib.file_digest(image, "sha256").hexdigest()
        if NativeC(kit.game, digest, kit.native_mode, kit.native_manifest).stamp != built:
            raise SystemExit("--native-c differs from the executable, rebuild before run")
