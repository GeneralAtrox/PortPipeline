"""Dreamcast boot identities and Shinobi flash settings. Nearest existing: game_config.py.

Optional game.json regions is a list of {label, boot_sha256, console}. A hash
selects a row only after the boot bytes have been checked. These are variants
of one translation, so no row can override its entry point or load address.
"""
import re

FIELDS = ("country", "language", "broadcast")


def parse(raw, number, error):
    def settings(value):
        if not isinstance(value, dict) or set(value) != set(FIELDS):
            raise error(f'game.json "console" needs exactly {list(FIELDS)}')
        return {k: number(value[k], f"console.{k}") for k in FIELDS}

    def digest(h):
        if not isinstance(h, str) or not re.fullmatch("[0-9a-fA-F]{64}", h):
            raise error("game.json boot_sha256 needs 64 hex digits per boot file")
        return h.lower()

    console = settings(raw["console"]) if raw.get("console") is not None else None
    hashes = raw.get("boot_sha256", [])
    if not isinstance(hashes, list):
        raise error("game.json boot_sha256 must be a list")
    hashes = [digest(h) for h in hashes]
    regions = raw.get("regions", [])
    if not isinstance(regions, list) or ("regions" in raw and not regions):
        raise error("game.json regions must be a nonempty list")
    rows = {}
    for row in regions:
        if not isinstance(row, dict) or set(row) - {"label", "boot_sha256", "console"}:
            raise error("game.json regions expects label, boot_sha256 and optional console")
        label = row.get("label")
        if not isinstance(label, str) or not label.strip() or not label.isprintable():
            raise error("game.json regions needs a printable label")
        h = digest(row.get("boot_sha256"))
        if h in rows:
            raise error("game.json regions repeats a boot SHA-256")
        cfg = settings(row.get("console", console))
        rows[h] = (label, cfg)
    if rows:
        if hashes and set(hashes) != rows.keys():
            raise error("game.json regions and boot_sha256 must identify the same boot files")
        hashes = list(rows)
        console = console or rows[hashes[0]][1]
    return dict(console=console, boot_sha256=hashes, regions=list(rows.values()))


def header(cfg, quote):
    lines = ["#define PORT_BOOT_SHA256 {" + ", ".join(map(quote, cfg["boot_sha256"] + [""])) + "}"]
    if cfg["console"]:
        lines += [f"#define PORT_CONSOLE_{k.upper()} 0x{v:x}" for k, v in cfg["console"].items()]
    if cfg.get("regions"):
        table = ["{" + ", ".join(str(row[k]) for k in FIELDS) + "}" for _, row in cfg["regions"]]
        labels = ", ".join(label for label, _ in cfg["regions"])
        lines += ["#define PORT_REGION_TABLE {" + ", ".join(table) + "}",
                  "#define PORT_REGION_LABELS " + quote(labels)]
    return lines
