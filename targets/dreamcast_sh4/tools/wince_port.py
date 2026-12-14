"""Build an isolated native startup probe for a fixed-base Windows CE SH-4 EXE.

Run from the pipeline root with --workspace GAME/decomp --disc GAME.cue.
Uses the coverage workspace and the original executable from disc. Always
launch with --thunks off. The probe stops at the first unsupported OS call.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys

import gdrom
import wince_pe as pe

ROOT = Path(__file__).resolve().parents[3]
BRIDGE = ROOT / "targets/dreamcast_sh4/port/wince"


def program(ws, disc):
    cfg = json.loads((ws / "project.json").read_text(encoding="utf-8"))
    name = cfg["pe"]["disc_path"]
    if not cfg.get("ce_user_window") or not name.upper().endswith(".EXE"):
        raise ValueError("expected a fixed Windows CE executable")
    d = gdrom.Disc(str(disc))
    match = next(((l, n) for p, l, n in d.walk() if p == name), None)
    if not match:
        raise ValueError(f"disc has no {name}")
    lba, length = match
    obj = pe.PE(d.read(lba, length), name)
    if obj.machine != pe.SH4 or obj.base != pe.WINDOW_LO or obj.chars & pe.IS_DLL:
        raise ValueError("expected a fixed SH-4 process image at 0x10000")
    if not 0 < obj.headers <= min(len(obj.data), obj.size) or obj.size > pe.SCRATCH - pe.RAM_LOAD:
        raise ValueError("invalid PE image bounds")
    image, info = pe.load(obj)
    info["area"] = d.ip()["area"].strip()
    if info["rebased"] or not any(lo <= info["entry"] < hi for lo, hi in info["code"]):
        raise ValueError("expected a fixed entry in an executable section")
    if hashlib.sha256(image).hexdigest() != cfg["binary_sha256"]:
        raise ValueError("disc and coverage image do not match")
    src = ws / cfg["binary"]
    if src.exists() and src.read_bytes() != image:
        raise ValueError("existing workspace image differs")
    if not src.exists():
        pe.write_workspace(ws, obj)
    return obj, info


def layout(obj, info):
    # Only layout and import identifiers. The runtime always reads the original disc.
    country = {"J": 0, "U": 1, "E": 2}.get(info["area"], 2)
    lines = [f"#define CE_COUNTRY {country}u",
             f"#define CE_ENTRY 0x{info['entry']}u", f"#define CE_SIZE {info['size']}u",
             f"#define CE_FILE_SIZE {len(obj.data)}u", f"#define CE_HEADERS {obj.headers}u",
             "static const CeSection sections[] = {"]
    for _, rva, virtual, off, count, _ in obj.sections:
        size = min(virtual or count, count)
        if size and (off + size > len(obj.data) or rva + size > obj.size):
            raise ValueError("PE section outside image")
        if size:
            lines.append(f"    {{{rva}u, {off}u, {size}u}},")
    lines += ["};", "static const CeImport imports[] = {"]
    if not info["imports"]:
        raise ValueError("no Windows CE imports")
    for slot, stub, dll, name in info["imports"]:
        if not pe.RAM_LOAD <= int(slot, 16) <= pe.RAM_LOAD + obj.size - 4:
            raise ValueError("IAT outside image")
        lines.append(f"    {{0x{slot}u, 0x{stub}u, {json.dumps(dll.upper())}, {json.dumps(name)}}},")
    lines += ["};", ""]
    return "\n".join(lines)


def build(ws, disc, jobs):
    sys.path[:0] = [str(ROOT), str(ROOT / "port/tools"), str(ROOT / "tools/AutoOnboard")]
    import game_config
    import onboard_dc_rejudge as judge
    from types import SimpleNamespace

    obj, info = program(ws, disc)
    tx = ws / "translated_port"
    if not judge.results(tx) or judge.due(ROOT, tx, ws):
        # A restored coverage workspace can also have newly prepared local
        # functions. Judge those with their vectors before merging the rows.
        ctx = SimpleNamespace(tool=ROOT, project=ws.parent)
        _, only = judge.coverage_rows(ctx, ws, tx)
        if only is None or only:
            tool = ROOT / "targets/dreamcast_sh4/translator/tools/dp_judge.py"
            subprocess.run([sys.executable, tool, "--ws", ws, "--out", tx,
                            "--sp-input", "--all", "--memo", tx / "memo.jsonl",
                            "--jobs", str(jobs), *judge.keep_args(tx), *judge.only_args(ctx, only)],
                           cwd=ROOT, check=True)
            judge.merge_coverage(tx, only)
            judge.record(ROOT, tx)
    if not any(row["addr"] == info["entry"] and row["verdict"] == "PASS"
               for row in json.loads(judge.results(tx).read_text(encoding="utf-8"))):
        raise ValueError("the PE entry has no passing translation")
    game = ws.parent / ".work" / "wince-port"
    gen = game / "build" / "probe_gen"
    game.mkdir(parents=True, exist_ok=True)
    entry = "WinCE_Start"
    addr = f"{pe.RAM_LOAD:08x}"
    names = ws / "readable" / "names" / "wince.json"
    names.parent.mkdir(parents=True, exist_ok=True)
    registry = {"functions": {addr: {"proto": f"void {entry}(void)", "machine": "wince_port"}}}
    if names.exists() and json.loads(names.read_text(encoding="utf-8")) != registry:
        raise ValueError(f"existing entry file differs: {names}")
    if not names.exists():
        names.write_text(json.dumps(registry, indent=2) + "\n", encoding="utf-8")
    cfg = dict(name="WinCEProbe", id="ce_" + hashlib.sha256(obj.data).hexdigest()[:16],
               contract=".".join(map(str, game_config.contract_version())),
               decomp=str(ws), entry=dict(addr=addr, name=entry), image_base=addr,
               boot_file=obj.name, boot_sha256=[hashlib.sha256(obj.data).hexdigest()], disc=str(disc),
               pads=1, widescreen=True, sdk=[], hardware={addr: entry},
               sources=[str(BRIDGE / "startup.c")],
               translator_c=dict(dir=str(tx), mode="only", unproven=True))
    (game / "game.json").write_text(json.dumps(cfg, indent=2) + "\n", encoding="utf-8")
    run("gen_port.py", "--game", game, "--out", gen)
    if not (gen / "tx" / f"tx_{info['entry']}.c").is_file():
        raise ValueError("gen_port did not emit a translated entry")
    (gen / "include/ce_layout.h").write_text(layout(obj, info), encoding="utf-8")
    # Per-source options follow the kit's forced tc_rt_inline.h. Keep the
    # judge and every other game's translation units unchanged.
    with (gen / "port_files.cmake").open("a", encoding="utf-8") as f:
        f.write('\nset_property(SOURCE ${PORT_TX} APPEND PROPERTY COMPILE_OPTIONS '
                f'"/FI{BRIDGE.as_posix()}/window.h")\n')
    run("build.py", "--game", game, "--build-dir", "probe", "--no-build-gc", "--no-gen", "--jobs", str(jobs))


def run(tool, *args):
    subprocess.run([sys.executable, ROOT / "port/tools" / tool, *args], cwd=ROOT, check=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--workspace", required=True, type=Path)
    p.add_argument("--disc", required=True, type=Path)
    p.add_argument("--jobs", type=int, default=6)
    args = p.parse_args()
    build(args.workspace.resolve(), args.disc.resolve(), args.jobs)
