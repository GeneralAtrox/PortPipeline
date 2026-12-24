"""The build-time gate on stubs: every function a build would answer with a stub (port_stub, which ends the run at its
first call), less the ones game.json "allow_stubs" declares. The ones for hardware no port has (port_dead_hw, dead_hw.py)
answer "no device" in play: they are counted on a line of their own and never fail the gate.

    python port/tools/stub_gate.py --game DIR [--gen DIR]     (default: <game>/build/gen; exit 1 when any is undeclared)
    python port/tools/build.py --game DIR --strict-stubs      (the same, before the compile)

It reads what the compiler will read: the generated stubs_NN.c and dispatch_NN.c, and each compiled overlay's stubs.c
(overlays/overlays.cmake), so it is right also when gen_port.py was skipped because nothing it reads had changed. The
reasons come from gen_report.txt and overlay_report.txt. The whole list goes to <gen>/stub_gate.txt.

"allow_stubs": ["name" or "8-digit hex address", ...]. A declared stub returns 0 in play; nothing else does. A game that
only links library code it never calls has many stubs that no run reaches: --strict-stubs is therefore asked for, and a
game's allow_stubs does not turn it on.

Nearest existing: build_steps.py - its steps change or time a build; this only judges what gen_port.py wrote, and also
holds the game.json key's one parser, for game_config.py and gen_saturn_image.py (both at the line cap).
"""
import argparse
import pathlib
import re
import sys

CALL = re.compile(r'port_stub\(0x([0-9a-f]{8})u, "(\w+)"\)')
DEAD = re.compile(r'port_dead_hw\(0x([0-9a-f]{8})u, "([a-z-]+)"\)')
REASON = re.compile(r"^  (?:(\S+) )?tx ([0-9a-f]{8}): (.+)$", re.M)
OVERLAY_STUBS = re.compile(r'^\s*"([^"]*/([^"/]+)/stubs\.c)"', re.M)
ROW = re.compile(r"\{0x([0-9a-f]{8})u, \(PortFn\)")
ADDR, NAME = re.compile(r"(?:0x)?([0-9a-f]{8})", re.I), re.compile(r"[A-Za-z_]\w*")
SHOWN = 60


def config(value, error, names=True):
    """game.json allow_stubs, checked: lower-case 8-digit addresses, and names as they are."""
    out = []
    for x in value if isinstance(value, list) else [None] if value is not None else []:
        m = ADDR.fullmatch(x) if isinstance(x, str) else None
        if not m and not (names and isinstance(x, str) and NAME.fullmatch(x)):
            raise error(f"game.json allow_stubs: {x!r} (a list of " + ("function names or " if names else "")
                        + "8-digit hex guest addresses: the stubs this game may call, each returning 0)")
        out.append(m.group(1).lower() if m else x)
    return out


def keys(raw, game_dir, error):
    """The game.json keys on what stands in for a missing function: allow_stubs, dead_hw and sdk_auto."""
    import dead_hw
    import sdk_auto
    return {"allow_stubs": config(raw.get("allow_stubs"), error), "dead_hw": dead_hw.config(raw.get("dead_hw"), error),
            "sdk_auto": sdk_auto.config(raw.get("sdk_auto"), game_dir, error)}


def defines(cfg):
    """port_config.h's line for runtime/port_stub.c ([] without the key)."""
    names = cfg.get("allow_stubs")
    return ["#define PORT_ALLOW_STUBS " + " ".join(f'"{n}",' for n in names) + " /* game.json allow_stubs */"] if names else []


def saturn_defines(value, error):
    """sat_game.h's line for saturn/sat_call_cpu.h: addresses only, as a Saturn call has no name."""
    got = config(value, error, names=False)
    return ["#define SAT_ALLOW_STUBS " + " ".join(f"0x{a}u," for a in got)] if got else []


def _read(path):
    return path.read_text(encoding="utf-8", errors="replace") if path.is_file() else ""


def found(gen):
    """[(unit, address, name, reason)] of the stubs a build of gen compiles; unit is "" for the main program."""
    gen = pathlib.Path(gen)
    main = sorted(gen.glob("dispatch_[0-9]*.c"))
    if not main:
        raise SystemExit(f"stub gate: no generated dispatch tables in {gen}: generate the port first")
    files = [("", f) for f in sorted(gen.glob("stubs_[0-9]*.c")) + main]
    ovl = gen / "overlays"
    files += [(unit, pathlib.Path(f)) for f, unit in OVERLAY_STUBS.findall(_read(ovl / "overlays.cmake"))]
    why = {(u, a): w for u, a, w in REASON.findall(_read(gen / "gen_report.txt") + "\n" + _read(ovl / "overlay_report.txt"))}
    rows = {}
    for unit, f in files:
        if not f.is_file():
            raise SystemExit(f"stub gate: {f} is in the build but does not exist: generate the port again")
        bare = f.name.startswith("dispatch_")
        for a, n in CALL.findall(_read(f)):
            rows.setdefault((unit, a, n), why.get((unit, a)) or (
                "in the catalog with no declaration and no judged C" if bare else "no judged C, kit module or game source has it"))
    return [(*k, w) for k, w in sorted(rows.items())]


def dead(gen):
    """{address: family} of the main program's functions a build of gen answers with port_dead_hw."""
    gen = pathlib.Path(gen)
    return {a: fam for f in [*gen.glob("stubs_[0-9]*.c"), *gen.glob("dispatch_[0-9]*.c")] for a, fam in DEAD.findall(_read(f))}


def no_row(gen, addrs):
    """Those of addrs with no dispatch row in gen, main program or overlay: allow_stubs lets a call there go on too."""
    gen = pathlib.Path(gen)
    left = {a for a in addrs if ADDR.fullmatch(a)}
    for f in [*gen.glob("dispatch_[0-9]*.c"), *(gen / "overlays").rglob("*.c")] if left else ():
        left -= set(ROW.findall(_read(f)))
    return left


def check(cfg, gen):
    """Prints the verdict and writes <gen>/stub_gate.txt; True when every stub is declared."""
    allow, rows = set(cfg.get("allow_stubs") or ()), found(gen)
    bad = [r for r in rows if not {r[1], r[2]} & allow]
    stale = allow - {x for r in rows for x in r[1:3]}
    bare = no_row(gen, stale)
    stale = sorted(stale - bare)
    lines = [f"  {a} {n}{f' [{unit}]' if unit else ''}: {w}" for unit, a, n, w in bad]
    import dead_hw
    gone = dead(gen)
    print(f"stub gate: {dead_hw.summary(gone.values())}")
    out = pathlib.Path(gen) / "stub_gate.txt"
    out.write_text("\n".join([f"{len(bad)} undeclared stub(s) of {len(rows)}", *lines, dead_hw.summary(gone.values()),
                              *(f"  {a}: {fam}" for a, fam in sorted(gone.items()))]) + "\n", encoding="utf-8")
    if bare:
        print(f"stub gate: allow_stubs lets calls to {len(bare)} address(es) with no function go on: {', '.join(sorted(bare))}")
    if stale:
        print(f"stub gate: allow_stubs names {len(stale)} function(s) that are no longer stubs, take them out: {', '.join(stale)}")
    if not bad:
        print(f"stub gate: PASS, {len(rows)} stub(s), all in game.json allow_stubs")
        return True
    print(f"stub gate: FAIL, {len(bad)} function(s) are stubs that game.json allow_stubs does not declare "
          f"({len(rows) - len(bad)} declared). A run ends at the first one it calls.")
    print("\n".join(lines[:SHOWN]))
    if len(lines) > SHOWN:
        print(f"  ... {len(lines) - SHOWN} more")
    print(f"  the whole list: {out}")
    return False


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--game", default=None, help="the folder with game.json (default: the current folder)")
    ap.add_argument("--gen", default=None, help="the generated files (default: <game>/build/gen)")
    a = ap.parse_args(argv)
    import game_config  # noqa: E402  (here: game_config imports this module)
    cfg = game_config.load(game_config.find_game(a.game))
    return 0 if check(cfg, a.gen or cfg["dir"] / "build" / "gen") else 1


if __name__ == "__main__":
    sys.exit(main())
