"""Check ten pinned import plans without discovering, lifting or running a game.

Supply --roots pointing to a private JSON object mapping fallout, q2, igi,
halo, fable, w3, bw1, bw2 and usm to installation directories and merged to
the merged BW2 executable. Alternatively use --plans DIR containing
NAME/port.json for each of the ten names, including q2gl. Cache the synthetic
runner in a private --cache directory. Only system names cross into it.
"""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import time

import w32_build as build
from w32_discover import data_exports, directories
from w32_fixture import image
from w32_tables import Writer
from winx86 import pe

PINS = Path(__file__).with_name("w32_plans.json")
COUNTS = {"fallout": (93, 0), "q2": (331, 0), "q2gl": (331, 0), "igi": (128, 0),
          "halo": (1117, 129), "fable": (717, 219), "w3": (790, 332),
          "bw1": (1893, 678), "bw2": (849, 23), "usm": (494, 217)}
PROBE = r'''
#include "w32.h"
void xb_fn_00101000(XbCpu *c)
{
    char line[2048];
    u32 checked=0,failed=0;
    while (fgets(line,sizeof line,stdin)) {
        char *end=strchr(line,'\n'),*symbol=strchr(line,'\t');
        if (!end || !symbol) w_fail("invalid input",checked);
        *end=0;
        *symbol++=0;
        if (!w_export(w_module(line),symbol)) {
            fprintf(stderr,"unresolved %s!%s\n",line,symbol);
            ++failed;
        }
        ++checked;
    }
    fprintf(stderr,"checked=%u failed=%u\n",checked,failed);
    w_abi(c,0,0);
}
'''


def from_media(name, pins, roots):
    exports, imports = {}, []
    for rel, digest in pins.items():
        path = Path(roots["merged"]) if name == "bw2" and rel == "white.exe" else Path(roots[name])/rel
        data = path.read_bytes()
        if sha256(data).hexdigest() != digest:
            raise ValueError(f"unexpected {name} module {rel}")
        info = pe.parse(data)
        buf = pe.image(data, info)
        directories(buf, info)
        rows = pe.export_rows(buf, info) + data_exports(buf, info)
        exports[Path(rel).name.lower()] = {s for e in rows for s in [*e["names"], e["ordinal"]]}
        imports.extend(pe.imports(buf, info))
    return exports, imports


def from_plan(path, pins):
    plan = json.loads(path.read_bytes())
    if plan["hook_count"] != 0:
        raise ValueError(f"hooks in {path}")
    expected = {Path(f).name.lower(): digest for f, digest in pins.items()}
    modules = plan.get("modules", [])
    if modules:
        actual = {m["path"].lower(): m["sha256"] for m in modules}
        if actual != expected or len(modules) != len(expected):
            raise ValueError(f"unrecognized module set in {path}")
    elif list(expected.values()) != [plan["sha256"]]:
        raise ValueError(f"unrecognized image in {path}")
    return {m["path"].lower(): {v for e in m["exports"] for v in (e["name"], e["ordinal"]) if v}
            for m in modules}, plan["imports"]


def partition(name, exports, imports):
    system, guest = [], 0
    for row in imports:
        dll = row["dll"].lower()
        symbol = row["name"] or row["ordinal"]
        if dll in exports:
            if symbol not in exports[dll]:
                raise ValueError(f"{name}: missing guest {dll}!{symbol}")
            guest += 1
        else:
            key = row["name"] or "#%d" % symbol
            if any(c in dll+key for c in "\t\n\r\0"):
                raise ValueError("invalid import spelling")
            system.append(f"{dll}\t{key}\n")
    if (len(system), guest) != COUNTS[name]:
        raise ValueError(f"{name}: unexpected counts {len(system)}, {guest}")
    return system


def runner(root):
    root.mkdir(parents=True, exist_ok=True)
    env = build.environment("14.44")
    sdl = build.sdk(root)
    host = build.compile_units(root, build.host(), env, sdl)
    out = root/"verifier"
    out.mkdir(exist_ok=True)
    ws = image(out)
    media = out/"media"
    media.mkdir(exist_ok=True)
    (media/"sample.exe").write_bytes(ws.buf)
    writer = Writer(out/"src")
    writer.tables(ws, [ws.info["entry"]], Path("sample.exe"))
    probe = out/"probe.c"
    probe.write_text(PROBE, encoding="ascii")
    packs = [k for k in build.PACK_DLLS if (build.RUNTIME/k/"api.inc").exists()]
    sources = build.runtime(packs) + [probe, *(out/"src"/n for n in writer.hashes)]
    objects = build.compile_units(out, sources, env, sdl, packs=packs)+host
    # compile_units revalidates the transitive include graph and flags. Reuse
    # the link only while object bytes, library inputs and executable match.
    stamp = out/"linked.json"
    binary = out/"w32_run.exe"
    h = sha256((build.LIBS+env["LIB"]).encode())
    for f in [*objects, sdl/"lib/SDL3.lib", sdl/"bin/SDL3.dll", Path(build.__file__)]:
        h.update(sha256(f.read_bytes()).digest())

    def identity():
        return [h.hexdigest(), sha256(binary.read_bytes()).hexdigest(),
                sha256((out/"SDL3.dll").read_bytes()).hexdigest()]

    if stamp.exists() and binary.exists() and (out/"SDL3.dll").exists() and json.loads(stamp.read_bytes()) == identity():
        return binary
    build.link(out, objects, env, sdl)
    stamp.write_text(json.dumps(identity()))
    return binary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--roots", type=Path)
    source.add_argument("--plans", type=Path)
    parser.add_argument("--cache", type=Path, required=True)
    args = parser.parse_args()
    start = time.perf_counter()
    roots = json.loads(args.roots.read_bytes()) if args.roots else None
    pins = json.loads(PINS.read_bytes())
    system, parsed = [], {}
    for name, (count, guest) in COUNTS.items():
        key = "q2" if name == "q2gl" else name
        if args.plans:
            rows = from_plan(args.plans/name/"port.json", pins[key])
        else:
            if key not in parsed:
                parsed[key] = from_media(key, pins[key], roots)
            rows = parsed[key]
        system.extend(partition(name, *rows))
        print(f"{name}: {count} system, {guest} guest")
    binary = runner(args.cache.resolve())
    result = subprocess.run([binary, "--headless", "--addons", "off"], cwd=binary.parent,
                            text=True, input="".join(system), capture_output=True, timeout=30)
    if (result.returncode != 4 or "hook_count=0" not in result.stderr or
            f"checked={len(system)} failed=0" not in result.stderr):
        raise RuntimeError(result.stderr)
    total = sum(a+b for a, b in COUNTS.values())
    print(f"{total}/{total} slots, {len(system)} system, {total-len(system)} guest, "
          f"0 unresolved, 0 hooks in {time.perf_counter()-start:.3f}s")


if __name__ == "__main__":
    main()
