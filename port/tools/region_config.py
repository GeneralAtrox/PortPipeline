"""Dreamcast boot identities and Shinobi flash settings. Nearest existing: game_config.py.

Optional game.json regions is a list of {label, boot_sha256, console, region, product}: every retail disc one build
accepts. A row is chosen only after the boot bytes have been checked, by its boot SHA-256 and, when it names one, the
IP.BIN product number (so two regions with a byte-identical boot file, Hydro Thunder's Europe and USA, still get their
own console settings). These are variants of one translation, so no row can override its entry point or load address.
A disc no row accepts is refused with exit code 5, and the message names every row's label and product.
Optional region_siblings names the discs the package's other builds take (a build per region, package_release.py --variant), so
a refusal names every supported disc of the game, not only this build's.

region is the launcher's word (PAL, NTSC-U, NTSC-J) and product the disc header's code; package_release.py --variant
copies the first row's into variants.json (Phangrade docs/port-contract.md "Region builds in one package").
"""
import re

FIELDS = ("country", "language", "broadcast")
REGIONS = ("PAL", "NTSC-U", "NTSC-J")
ROW_KEYS = {"label", "boot_sha256", "console", "region", "product"}


def parse(raw, number, error):
    def settings(value):
        if not isinstance(value, dict) or set(value) != set(FIELDS):
            raise error(f'game.json "console" needs exactly {list(FIELDS)}')
        return {k: number(value[k], f"console.{k}") for k in FIELDS}

    def digest(h):
        if not isinstance(h, str) or not re.fullmatch("[0-9a-fA-F]{64}", h):
            raise error("game.json boot_sha256 needs 64 hex digits per boot file")
        return h.lower()

    def text(row, key, pattern, why):
        value = row.get(key, "")
        if not isinstance(value, str) or (value and not re.fullmatch(pattern, value)):
            raise error(f"game.json regions {key}: {why}")
        return value

    console = settings(raw["console"]) if raw.get("console") is not None else None
    hashes = raw.get("boot_sha256", [])
    if not isinstance(hashes, list):
        raise error("game.json boot_sha256 must be a list")
    hashes = [digest(h) for h in hashes]
    regions = raw.get("regions", [])
    if not isinstance(regions, list) or ("regions" in raw and not regions):
        raise error("game.json regions must be a nonempty list")
    rows, seen = [], set()
    for row in regions:
        if not isinstance(row, dict) or set(row) - ROW_KEYS:
            raise error("game.json regions expects label, boot_sha256 and optional console, region, product")
        label = row.get("label")
        if not isinstance(label, str) or not label.strip() or not label.isprintable() or '"' in label:
            raise error("game.json regions needs a printable label without quotes")
        h = digest(row.get("boot_sha256"))
        product = " ".join(text(row, "product", r"[ -~]{1,10}", "the IP.BIN product number, 1 to 10 printable characters").split())
        region = text(row, "region", "|".join(REGIONS), f"one of {', '.join(REGIONS)}")
        if (h, product) in seen or (h, "") in seen or (product == "" and any(s[0] == h for s in seen)):
            raise error("game.json regions repeats a boot SHA-256: rows sharing one need different products")
        seen.add((h, product))
        rows.append(dict(label=label.strip(), boot_sha256=h, product=product, region=region,
                         console=settings(row.get("console", console))))
    siblings = raw.get("region_siblings", [])
    if not isinstance(siblings, list) or (siblings and not rows) or not all(
            isinstance(s, str) and s.strip() and s.isprintable() and '"' not in s for s in siblings):
        raise error("game.json region_siblings: printable names (no quotes) of the discs other builds of the package take, with regions")
    if rows:
        if hashes and set(hashes) != {r["boot_sha256"] for r in rows}:
            raise error("game.json regions and boot_sha256 must identify the same boot files")
        hashes = [r["boot_sha256"] for r in rows]
        console = console or rows[0]["console"]
    return dict(console=console, boot_sha256=hashes, regions=rows, siblings=[s.strip() for s in siblings])


def shown(row):
    """A row as a refusal names it: the label, then the product when the label doesn't already hold it."""
    return row["label"] + (f" {row['product']}" if row["product"] and row["product"] not in row["label"] else "")


def sibling_note(cfg):
    """The refusal's tail naming discs that only another build of the same package takes (game.json region_siblings)."""
    sibs = cfg.get("siblings") or []
    return f"; this package's other builds take {', '.join(sibs)}" if sibs else ""


def header(cfg, quote):
    lines = ["#define PORT_BOOT_SHA256 {" + ", ".join(map(quote, cfg["boot_sha256"] + [""])) + "}"]
    if cfg["console"]:
        lines += [f"#define PORT_CONSOLE_{k.upper()} 0x{v:x}" for k, v in cfg["console"].items()]
    rows = cfg.get("regions")
    if rows:
        table = ["{" + ", ".join(str(row["console"][k]) for k in FIELDS) + "}" for row in rows]
        lines += ["#define PORT_REGION_TABLE {" + ", ".join(table) + "}",
                  "#define PORT_REGION_NAMES {" + ", ".join(quote(r["label"]) for r in rows) + "}",
                  "#define PORT_REGION_LABELS " + quote(", ".join(shown(r) for r in rows) + sibling_note(cfg))]
        if any(r["product"] for r in rows):
            lines.append("#define PORT_REGION_PRODUCTS {" + ", ".join(quote(r["product"]) for r in rows) + "}")
    return lines
