"""Identify a cart by bytes, normalize to big endian and describe the IPL3 handoff."""
import argparse
import json
from pathlib import Path
from zlib import crc32

MAGIC = {bytes.fromhex(m): n for m, n in (("80371240", 1), ("37804012", 2), ("40123780", 4))}
CIC = {0x6170A4A1: 6101, 0x90BB6CB5: 6102, 0x0B050EE0: 6103,
       0x98BC2C86: 6105, 0xACC8580A: 6106}
SAVE = {"NPW": "EEPROM4K", "NSM": "EEPROM4K", "NKT": "EEPROM4K", "NFX": "EEPROM4K", "NGE": "EEPROM4K",
        "NZL": "SRAM32K", "CZL": "SRAM32K", "NYW": "SRAM32K", "NAL": "SRAM32K",
        "NBK": "EEPROM4K", "NMQ": "FlashRAM128K", "NB7": "EEPROM16K",
        "NZS": "FlashRAM128K", "NDO": "EEPROM16K", "NPO": "FlashRAM128K"}


def normalize(data):
    width = MAGIC.get(bytes(data[:4]))
    if not width or len(data) % 4:
        raise ValueError("invalid cart magic or partial word")
    if width == 1:
        return bytes(data)
    out = bytearray(len(data))
    for i in range(width):
        out[i::width] = data[width - i - 1::width]
    return bytes(out)


def metadata(data):
    rom = normalize(data)
    if len(rom) < 4096:
        raise ValueError("truncated IPL3")
    cart = rom[59:63].decode("ascii", "replace")
    checksum = crc32(rom[64:4096])
    cic = CIC.get(checksum)
    pc = int.from_bytes(rom[8:12], "big")
    entry = (pc - {6103: 0x100000, 6106: 0x200000}.get(cic, 0)) & 0xffffffff
    return dict(id=cart, cic=cic, ipl3_crc=f"{checksum:08x}", header_pc=pc, entry=entry,
                save=SAVE.get(cart[:3], "unknown"), swap=MAGIC[bytes(data[:4])])


def load(path):
    data = Path(path).read_bytes()
    return normalize(data), metadata(data[:4096])


def main_image(path, base=None):
    """Accept a cart by magic, or an explicitly based, pre-normalized main segment."""
    data = Path(path).read_bytes()
    if data[:4] in MAGIC:
        info = metadata(data[:4096])
        if not info["cic"]:
            raise ValueError("unrecognized IPL3")
        return normalize(data)[4096:4096+2**20],info["entry"]
    if base is None:
        raise ValueError("raw segment needs image_base")
    return data,base


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cart", type=Path)
    parser.add_argument("--out", type=Path)
    parser.add_argument("--main", action="store_true", help="write only the initial main segment")
    args = parser.parse_args()
    image, info = load(args.cart)
    if args.out:
        if args.cart.resolve() == args.out.resolve():
            parser.error("use a separate output path")
        args.out.write_bytes(image[4096:4096+2**20] if args.main else image)
    print(json.dumps(info))
