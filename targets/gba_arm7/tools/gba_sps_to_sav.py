"""Convert GameShark Advance / Action Replay SharkPortSave (.sps) snapshots into raw GBA .sav images.

Nearest existing: targets/gba_arm7/port/tools/gba_port_build.py - links translated GBA ports; does not unpack donor .sps saves.
"""
import argparse
import json
from pathlib import Path
import struct
import sys

MAGIC = b"SharkPortSave"
INNER_HDR = 0x1C
MARKERS = (
    (b"FLASH1M_V", "flash128"),
    (b"FLASH512_V", "flash64"),
    (b"FLASH_V", "flash64"),
    (b"EEPROM_V", "eeprom"),
    (b"SRAM_V", "sram"),
    (b"SRAM_F_V", "sram"),
)
SIZES = {
    "sram": 0x8000,
    "flash64": 0x10000,
    "flash128": 0x20000,
    "eeprom512": 0x200,
    "eeprom8k": 0x2000,
}


def detect_rom_save(rom_bytes: bytes) -> tuple[str, str]:
    if len(rom_bytes) < 0xC0:
        raise ValueError("ROM image is shorter than the 192-byte GBA header")
    code_u32 = struct.unpack_from("<I", rom_bytes, 0xAC)[0]
    save_name = f"gba-{code_u32:08x}.sav"
    for marker, kind in MARKERS:
        if marker in rom_bytes:
            return kind, save_name
    raise ValueError("no standard GBA save library marker found in ROM")


def parse_sps(data: bytes) -> dict:
    if len(data) < 32:
        raise ValueError("file too short to be a SharkPortSave image")
    off = 0
    magic_len = struct.unpack_from("<I", data, off)[0]
    off += 4
    if data[off : off + magic_len] != MAGIC:
        raise ValueError(f"unexpected SPS magic: {data[off : off + magic_len]!r}")
    off += magic_len
    dev_type = struct.unpack_from("<I", data, off)[0]
    off += 4
    fields = []
    for _ in range(3):
        ln = struct.unpack_from("<I", data, off)[0]
        off += 4
        fields.append(data[off : off + ln].rstrip(b"\x00").decode("latin-1", "replace"))
        off += ln
    plen = struct.unpack_from("<I", data, off)[0]
    off += 4
    if plen < INNER_HDR or off + plen + 4 > len(data):
        raise ValueError(f"invalid SPS payload length {plen} for {len(data)}-byte file")
    inner = data[off : off + INNER_HDR]
    raw = data[off + INNER_HDR : off + plen]
    crc = struct.unpack_from("<I", data, off + plen)[0]
    return {
        "device_type": dev_type,
        "title": fields[0],
        "date": fields[1],
        "notes": fields[2],
        "rom_title": inner[:12].rstrip(b"\x00").decode("ascii", "replace"),
        "game_code": inner[12:16].rstrip(b"\x00").decode("ascii", "replace"),
        "checksum": crc,
        "raw": raw,
    }


def _swap_eeprom_words(buf: bytes) -> bytes:
    return b"".join(buf[i : i + 8][::-1] for i in range(0, len(buf), 8))


def normalize_save(raw: bytes, kind: str, *, swap_eeprom: bool = True) -> bytes:
    if kind == "eeprom":
        tail = raw[0x200:0x2000]
        kind = "eeprom512" if len(raw) <= 0x200 or all(b in (0, 0xFF) for b in tail) else "eeprom8k"
    if kind in ("eeprom512", "eeprom8k"):
        n = SIZES[kind]
        trimmed = raw[:n].ljust(n, b"\xff")
        return _swap_eeprom_words(trimmed) if swap_eeprom else trimmed
    n = SIZES[kind]
    if len(raw) >= n:
        return raw[:n]
    return raw + b"\xff" * (n - len(raw))


def convert_file(sps_path: Path, out_path: Path, *, rom_path: Path | None = None,
                 kind: str | None = None, no_eeprom_swap: bool = False) -> dict:
    info = parse_sps(sps_path.read_bytes())
    save_name = out_path.name
    if rom_path is not None:
        rom_kind, save_name = detect_rom_save(rom_path.read_bytes())
        kind = kind or rom_kind
    if not kind:
        kind = "flash128" if len(info["raw"]) > 0x10000 else "flash64"
    out_file = out_path / save_name if out_path.is_dir() or not out_path.suffix else out_path
    out_file.parent.mkdir(parents=True, exist_ok=True)
    sav = normalize_save(info["raw"], kind, swap_eeprom=not no_eeprom_swap)
    out_file.write_bytes(sav)
    return {
        "sps": str(sps_path),
        "sav": str(out_file),
        "kind": kind,
        "raw_bytes": len(info["raw"]),
        "sav_bytes": len(sav),
        "sps_game_code": info["game_code"],
        "sps_rom_title": info["rom_title"],
        "title": info["title"],
        "date": info["date"],
        "notes": info["notes"],
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("sps", type=Path, help="input GameShark .sps file")
    ap.add_argument("--out", type=Path, required=True, help="output .sav file or save directory")
    ap.add_argument("--rom", type=Path, help="GBA ROM used to infer save type and gba-XXXXXXXX.sav filename")
    ap.add_argument("--type", choices=("sram", "flash64", "flash128", "eeprom", "eeprom512", "eeprom8k"))
    ap.add_argument("--no-eeprom-swap", action="store_true", help="keep EEPROM 8-byte words unswapped")
    ap.add_argument("--json", action="store_true", help="print conversion metadata as JSON")
    args = ap.parse_args(argv)
    meta = convert_file(args.sps, args.out, rom_path=args.rom, kind=args.type,
                        no_eeprom_swap=args.no_eeprom_swap)
    if args.json:
        print(json.dumps(meta, indent=2))
    else:
        print(f"{meta['sps']} -> {meta['sav']} ({meta['kind']}, {meta['sav_bytes']} bytes, code={meta['sps_game_code']})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
