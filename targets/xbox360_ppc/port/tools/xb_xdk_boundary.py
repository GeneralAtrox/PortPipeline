"""Identify XDK SetClipPlane only inside an existing host library boundary."""
import re
from xb_xdk_match import Catalogue
from xb_xdk_catalogue import ROWS

CLIP = [row for row in ROWS if row[0] == "clip"]
CATALOGUE = Catalogue(CLIP)


def matches(image, base, boundary):
    prefix = bytes.fromhex(CLIP[0][1][:8])
    for lo, hi, _ in boundary:
        start = max(0, lo - base)
        end = min(len(image), hi - base)
        while start < end:
            at = image.find(prefix, start, end)
            if at < 0:
                break
            if not (base + at) & 3 and at + CLIP[0][2] <= end and CATALOGUE.lookup(image, at):
                yield base + at
            start = at + 1


def declaration(kit, base):
    pc = 0
    if "xdk_hle" in kit.nativise and kit.boundary:
        image = (kit.wsdir / "image.bin").read_bytes()
        hits = set(matches(image, base, kit.boundary)) - kit.nc.occupied
        if len(hits) == 1:
            candidate = hits.pop()
            # Older profiles may still provide an xb_lib_entry case outside
            # native.json. A literal reference anywhere in linked C reserves it.
            from xb_registrations import code_files
            ref = re.compile(rf"\b0x{candidate:08x}[uUlL]*\b", re.I)
            if not any(ref.search(text) for _, text in code_files(kit.game, kit.nc.sources)):
                pc = candidate
    return f"const u32 xb_clip_plane_pc = 0x{pc:08x}u;"
