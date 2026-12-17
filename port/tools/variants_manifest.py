"""variants.json for a release ZIP that holds a build per region (Phangrade docs/port-contract.md, "Region builds in one
package"): {"schema": 2, "variants": {ID: {region, label, executable, product}}}, each build at runtime/<ID>/port.exe.
Phangrade tries the build whose product or region matches the player's disc first and moves on only after exit code 5.

Each entry comes from the game.json found above that build's port.exe (the nearest of up to four folders): a Dreamcast
game's first `regions` row (region, product; the label joins every row's, since one build may accept several discs),
a Saturn game's `saturn` region, region_label and product. A build made outside its game folder names its game.json
(package_release.py --variant-game ID=GAME.JSON).

Nearest existing: package_release.py - it zips one build; this only describes several, and lives apart for the 400-line cap.
"""
import json
import pathlib
import re

REGIONS = ("PAL", "NTSC-U", "NTSC-J")
ID = re.compile(r"[A-Za-z0-9][A-Za-z0-9_-]{0,31}")


def game_json(exe, game=None):
    """The game.json that configured this build: game, else the nearest one in the four folders above port.exe."""
    if game:
        return json.loads(pathlib.Path(game).read_text(encoding="utf-8"))
    for folder in list(pathlib.Path(exe).resolve().parents)[:4]:
        for candidate in (folder / "game.json", folder / "port" / "game.json"):
            if candidate.is_file():
                return json.loads(candidate.read_text(encoding="utf-8"))
    raise ValueError(f"no game.json above {exe}: name it with --variant-game ID=GAME.JSON")


def describe(variant, exe, game=None):
    """One build's variants.json entry."""
    raw = game_json(exe, game)
    sat = raw.get("saturn")
    if isinstance(sat, dict):
        label, region, product = sat.get("region_label") or variant, sat.get("region", ""), sat.get("product", "")
    else:
        rows = raw.get("regions") or []
        if not rows:
            raise ValueError(f"{exe}: its game.json has no regions rows to describe it")
        label = " / ".join(r["label"] for r in rows)
        region, product = rows[0].get("region", ""), rows[0].get("product", "")
    if region and region not in REGIONS:
        raise ValueError(f"{exe}: region {region!r} is not one of {', '.join(REGIONS)}")
    entry = {"label": label, "executable": f"runtime/{variant}/{pathlib.Path(exe).name}"}
    if region:
        entry["region"] = region
    if product.strip():
        entry["product"] = product.strip()
    return entry


def manifest(variants, games=None):
    """variants: [(id, exe)], the best default first; games: {id: game.json} for builds made outside their game folder.
    Raises ValueError on a bad or repeated id."""
    games = games or {}
    if set(games) - {v for v, _ in variants}:
        raise ValueError("--variant-game names an id no --variant has")
    if len(variants) < 2:
        raise ValueError("--variant: a region package needs at least two builds")
    out = {}
    for variant, exe in variants:
        if not ID.fullmatch(variant) or variant.lower() in (v.lower() for v in out):
            raise ValueError(f"--variant id {variant!r}: letters, digits, _ or -, and each id once")
        out[variant] = describe(variant, exe, games.get(variant))
    return {"schema": 2, "variants": out}
