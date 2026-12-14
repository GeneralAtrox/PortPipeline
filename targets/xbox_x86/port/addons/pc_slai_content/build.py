"""European v4 Phantom Crash add-ons and offline conversion of the user's CHIP tables."""
from hashlib import sha256
import json
from pathlib import Path
import struct

XBE = "bdbe2c3eb2361395babfe6095d1a2da72f6581dccb34812b8d45e084c6c903c6"
EXTRA_ADDONS = ("pc_custom_chips", "pc_supply_boxes", "pc_full_refunds", "pc_skip_talk",
                "pc_money", "pc_mouse_aim", "pc_shop_stats", "pc_no_blur",
                "pc_no_distortion", "pc_no_tint")


def generate(out):
    return ""


def read(path):
    return json.loads(path.read_bytes())


def text(value, size):
    # Guest UI uses full-width CP932. Leave room for the terminator.
    wide = "".join(chr(ord(c) + 0xfee0) if "!" <= c <= "~" else "\u3000" for c in value)
    raw = wide.encode("cp932")
    if len(raw) >= size:
        raise ValueError(value)
    return raw.ljust(size, b"\0")


def record(name, stats, chatter, face):
    # See the integration's parts.py. Preserve the Cat I template's undocumented
    # bytes at +4 and +34. Neither a pointer nor any guest code comes from disk.
    data = bytearray(124)
    for field, offset, fmt in (("weight", 8, "f"), ("inner_value", 30, "h"),
                               ("outer_value", 42, "h"), ("critical_percent", 60, "f"),
                               ("dodge_percent", 76, "f"), ("knockdown_resistance", 92, "f"),
                               ("price", 108, "i")):
        curve = stats[field]
        struct.pack_into("<3" + fmt + "bb", data, offset,
                         *(curve[k] for k in ("base", "mid", "top", "knee", "low_scale")))
    struct.pack_into("<hhB", data, 24, chatter, face, stats["inner_shape"])
    struct.pack_into("<hB", data, 38, stats["track"], stats["outer_shape"])
    struct.pack_into("<h", data, 50, stats["lock_frames"])
    desc = f"{name}   Aim {stats['track']}   Lock {stats['lock_frames']}   Shield {stats['dodge_percent']['base']:g}%"
    # 26331 copies the default name into stock +6 before name entry.
    # Eight glyphs plus the terminator exactly fill that 18-byte field.
    short = name.removesuffix(" I") if len(name) > 8 else name
    if len(short) > 8:
        raise ValueError(name)
    return data + text(short, 24) + text(" " * 30 + desc, 160)


def export(folder, filename, body):
    folder.mkdir(parents=True, exist_ok=True)
    path = folder / filename
    path.write_bytes(body)
    print(filename, len(body), sha256(body).hexdigest())


def convert(root, folder):
    added = read(root / "data/tables/added_chips.json")
    families = added["families"][:10]
    names = [x["name"] for x in families]
    # The retail menu has nine slots with eight populated. Alternate the
    # additional cat and specialist, using their legacy day assignments.
    offers = [names.index([s for s in added["shop"] if s["day"] == day][day % 2]["chip"])
              for day in range(24)]
    assert set(offers) == set(range(10))
    records = [record(row["name"], row["stats"], row["chatter"][i % 5], face)
               for i, (row, face) in enumerate(zip(families, (4, 5, 6, 3, 1, 13, 2, 8, 14, 9)))]
    export(folder, "custom.chips", b"".join(records) + bytes(offers))

    tables = root / "artifacts/slai/assets/tables"
    if not (tables / "slai_shops.json").exists():
        return
    shops = read(tables / "slai_shops.json")
    chips = read(tables / "parts.json")["chips"]
    stock = read(tables / "garage.json")["chip_lineups"]
    # One stable guest ID per family. The Xbox help and inventory code indexes
    # fixed-size arrays by that ID. Never insert a PS2 part index there.
    first = {}
    for lineup in stock[shops["bases"]["chip_lineups"]:]:
        for item in lineup:
            row = chips[item["id"]]
            first.setdefault(row["name"], row)
    assert len(first) == 48
    names = sorted(first)

    def portrait(name):
        animal, _, number = name.partition("-")
        if animal in ("Dog", "Cat", "Bird", "Rabbit", "Wolf", "Rat"):
            base, count = {"Dog": (0, 4), "Cat": (4, 4), "Bird": (8, 2), "Rabbit": (10, 2),
                           "Wolf": (12, 2), "Rat": (14, 2)}[animal]
            return base + (int(number) - 1) % count
        return 4 if animal in ("Tiger", "Lion") else 0

    records = [record(name, first[name], first[name]["chatter"], portrait(name)) for name in names]
    offers = bytearray()
    for item in shops["days"]:
        for city in item["city_days"]:
            lineup = stock[shops["city_days"][city]["chips"]]
            assert len(lineup) == 10
            offers.extend(11 + names.index(chips[v["id"]]["name"]) for v in lineup)
    assert len(offers) == 7000
    export(folder, "slai.chips", b"".join(records) + offers)


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("integration", type=Path)
    parser.add_argument("mods", type=Path, help="the play data folder's mods/slai directory")
    args = parser.parse_args()
    convert(args.integration, args.mods)
