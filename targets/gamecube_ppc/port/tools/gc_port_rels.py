"""Stage a GameCube port workspace with the executable and REL modules selected in game.json.

Nearest existing: targets/gamecube_ppc/tools/gcrel.py links the modules at guest RAM addresses for the judge. Port
modules use translation-only addresses outside MEM1 so they can be distinguished from pointers in the live heap.
"""
import argparse
import hashlib
import json
import pathlib
import shutil
import sys
from collections import defaultdict

GC = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(GC / "tools"))

import gcdisc  # noqa: E402
import gcrel  # noqa: E402


def write_boot_config(gen, project, game):
    """Keep the selected disc file alongside the generated tables, even for runtime-only rebuilds."""
    boot = project.get("boot_dol", {})
    if game.get("boot_dol") != boot.get("path"):
        raise ValueError("game.json and workspace select different boot DOLs")
    offset, size, digest = (boot["offset"], boot["size"], boot["sha256"]) if boot else (0, 0, "")
    if boot and (len(digest) != 64 or not all(c in "0123456789abcdef" for c in digest)):
        raise ValueError("invalid boot DOL digest")
    path = gen / "boot_config.c"
    text = ('#include "gc_port.h"\n'
            f'const u32 gc_dol_offset = {int(offset)}u, gc_dol_size = {int(size)}u;\n'
            f'const char gc_dol_hash[] = "{digest}";\n')
    if not path.exists() or path.read_text(encoding="utf-8") != text:
        path.write_text(text, encoding="utf-8")


def identify_overlays(rels):
    """Assign translation-only keys to duplicate IDs, recognised in OSLink by their executable section's size."""
    groups = defaultdict(list)
    variants = {}
    for rel in rels:
        groups[rel.id].append(rel)
    for group in groups.values():
        if len(group) == 1:
            continue
        shapes = set()
        for rel in group:
            shape = next(((s[0], s[2]) for s in rel.sections if s[3]), (0, 0))
            if not shape[1] or shape in shapes:
                raise gcrel.LinkError(f"{rel.name}: module {rel.id} has no distinct executable section for OSLink lookup")
            shapes.add(shape)
            rel.key = -1 - len(variants)
            variants[rel.key] = shape
    return variants


def prs_modules(disc, files):
    """Some Sega discs store REL executables alongside assets with the same .prs suffix."""
    sys.path.insert(0, str(GC.parent / "dreamcast_sh4" / "tools"))
    import prs
    for path, offset, size in sorted(files):
        if size < gcdisc.REL_HEAD or not path.lower().endswith(".prs"):
            continue
        head = prs.head(disc.read(offset, min(size, 256)), 0x40)
        if head and len(head) >= 0x40 and gcdisc.rel_plausible(head):
            data = prs.try_decompress(disc.read(offset, size))
            if data and gcdisc.rel_info(data):
                yield path, data


def main_bodies(ws, dol):
    """Reuse a known main-DOL body map even when Ghidra's REL analysis splits a DOL function differently."""
    cfg = json.loads((ws / "project.json").read_text(encoding="utf-8"))
    sha = hashlib.sha256(dol).hexdigest()
    link = ws / "disc" / "link.json"
    if link.exists():
        cfg["binary_sha256"] = json.loads(link.read_text(encoding="utf-8"))["main_dol"]["sha256"]
    if cfg["binary_sha256"] != sha:
        raise ValueError("the main function catalogue belongs to a different DOL")
    code = [(a, a + n) for _, _, a, n in gcdisc.dol_sections(dol)["text"]]
    lines = []
    for line in (ws / "state" / "function_bodies.txt").read_text(encoding="utf-8").splitlines():
        fields = line.split()
        if len(fields) != 3:
            continue
        entry, lo, hi = (int(v, 16) for v in fields)
        if any(a <= entry < b for a, b in code) and any(a <= lo < hi <= b for a, b in code):
            lines.append(line)
    if not lines:
        raise ValueError("the main function catalogue has no main-DOL bodies")
    return "\n".join(lines) + "\n"


def stage(project, game, iso, out, main_ws=None):
    config = json.loads(project.read_text(encoding="utf-8"))
    game_config = json.loads(game.read_text(encoding="utf-8"))
    wanted = game_config.get("rels")
    boot = game_config.get("boot_dol")
    every = wanted == "all"
    names = set() if every else set(wanted or [])
    if not (boot or every or names) or config["target"] != "gamecube_ppc":
        raise ValueError("expected a GameCube project and a boot_dol or REL path in game.json")
    if (out / "project.json").exists():
        raise ValueError(f"{out} already holds a workspace")
    disc = gcdisc.Disc(iso)
    try:
        dol = disc.dol()
        if hashlib.sha256(dol).hexdigest() != config["binary_sha256"]:
            raise ValueError("the disc's main DOL does not match the project")
        if disc.header()["game_id"] != game_config["id"]:
            raise ValueError("the disc ID does not match game.json")
        # Preserve the physical main DOL even when the translation uses a different payload.
        config["disc_identity"] = dict(version=disc.head[7], size=len(dol), sha256=gcdisc.sha(dol))
        if boot:
            matches = [f for f in disc.walk() if f[0] == boot]
            if len(matches) != 1:
                raise ValueError(f"expected exactly one executable at {boot}")
            _, offset, size = matches[0]
            dol = disc.read(offset, size)
            sections = gcdisc.dol_sections(dol) if size >= 0x100 else {}
            if not any(addr <= sections["entry"] < addr + n for _, _, addr, n in sections.get("text", [])):
                raise ValueError(f"no executable entry at {boot}")
            if gcdisc.dol_size(dol) > size:
                raise ValueError(f"incomplete DOL at {boot}")
            config.update(gcdisc.layout(dol)["project"])
            config["boot_dol"] = dict(path=boot, offset=offset, size=size, sha256=gcdisc.sha(dol))
            config["ghidra_name"] += "_payload"
        # A name is a disc path or an archive member ("/ARCHIVE.arc:folder/x.rel", as gcdisc.modules names it).
        holders = {n.split(":")[0] for n in names}
        files = [f for f in disc.walk() if every or f[0] in holders]
        found = gcdisc.modules(disc, files) if files else []
        modules = [(name, b) for name, _how, _info, b in found if every or name in names]
        modules.extend((name, b) for name, b in prs_modules(disc, files) if every or name in names)
    finally:
        disc.close()
    if not (names or every):
        (out / "disc").mkdir(parents=True, exist_ok=True)
        (out / "oracle").mkdir(exist_ok=True)
        (out / "disc" / "main.dol").write_bytes(dol)
        shutil.copyfile(GC / "template" / "TcInputs.java", out / "oracle" / "TcInputs.java")
        config.update(binary="disc/main.dol", binary_sha256=gcdisc.sha(dol))
        (out / "project.json").write_text(json.dumps(config, indent=2) + "\n", encoding="utf-8")
        print(f"staged {boot} in {out}")
        return
    missing = names - {name for name, _ in modules} if modules else names or {"any REL"}
    if missing:
        raise ValueError(f"REL paths absent from the disc: {', '.join(sorted(missing))}")
    # A disc-sized overlay set can exceed the space above MEM1 reachable by a REL24 branch from the DOL.
    # Place its text just below MEM1, and keep its non-executable sections above the ordinary port range.
    rels = (gcrel.Rel(data, name) for name, data in modules)
    module_size = sum(gcrel.align_up(s[2], max(r.align, r.bss_align)) for r in rels for s in r.sections)
    layout = (dict(start=0x7E800000, data_start=0x82000000, end=0x88000000) if module_size > 0x007F0000
              else dict(start=0x81800000, end=0x82000000))
    linked, record, seeds = gcrel.link(dol, modules, [], overlays=identify_overlays, **layout)
    known_main = main_bodies(main_ws, dol) if main_ws else None
    staged_disc = out / "disc"
    staged_oracle = out / "oracle"
    staged_disc.mkdir(parents=True, exist_ok=True)
    staged_oracle.mkdir(exist_ok=True)
    gcrel.write_outputs(staged_disc, linked, record, seeds)
    if known_main:
        (staged_disc / "port_main_bodies.txt").write_text(known_main, encoding="utf-8")
    shutil.copyfile(GC / "template" / "TcInputs.java", staged_oracle / "TcInputs.java")
    config.update(record["project"])
    config.update(binary="disc/linked.dol", binary_sha256=record["linked_sha256"],
                  seed_entries="disc/seeds.txt", ghidra_name=config["ghidra_name"] + "_rels")
    (out / "project.json").write_text(json.dumps(config, indent=2) + "\n", encoding="utf-8")
    print(f"staged {len(modules)} REL modules and {len(seeds)} function seeds in {out}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for flag in ("project", "game", "iso", "out"):
        parser.add_argument(f"--{flag}", type=pathlib.Path, required=True)
    parser.add_argument("--main-workspace", type=pathlib.Path, help="reuse the main DOL function bodies from this workspace")
    args = parser.parse_args()
    try:
        stage(args.project, args.game, args.iso, args.out, args.main_workspace)
    except ValueError as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
