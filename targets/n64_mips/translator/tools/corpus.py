"""Sampling by in-image direct call destinations. No symbol tables."""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT),str(ROOT.parents[1])]
from translator.mipstranslate.cfg import starts, discover
from tools.n64rom import load

ROMS = ["Super Mario 64 (USA).z64", "Mario Kart 64 (U) [!].z64", "Harvest Moon 64 (U) [!].z64"]


def functions(folder, name, limit=128):
    cart, info = load(Path(folder) / name)
    image, base = cart[4096:4096+2**20], info["entry"]
    for pc in sorted(set(starts(image,base))):
        try:
            nodes = discover(image,base,pc,limit)
        except ValueError:
            continue
        if any(i.name == "jr" for i in nodes.values()):
            yield image,base,nodes
