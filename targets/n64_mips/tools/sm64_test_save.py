"""Generate a US File A fixture. Nearest existing: n64rom.py identifies save sizes only."""
import sys
from pathlib import Path
def record(data, magic=b"DA"):
    return data + magic + (sum(data + magic) & 65535).to_bytes(2, "big")

stars = bytes([127] * 15 + [1, 1, 1, 3, 1, 1, 1, 1, 1, 0])
file_a = record(bytes.fromhex("00000000 00000000 1f00ffcf") + stars + bytes(15))
menu = record(bytes.fromhex("3fffffff 2aaaaaaa 15555555") + bytes(16), b"HI")
Path(sys.argv[1]).write_bytes(file_a * 2 + record(bytes(52)) * 6 + menu * 2)
