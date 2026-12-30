"""Saturn SDK naming and exact SH-2 entry fingerprints.

Reuse sgl_flirt's masked module patterns, CRC and tails for naming only.
A replacement requires a complete independent, pinned code fingerprint.
Never use a media filename, SDK stamp or FLIRT name to select native code.
"""
from collections import defaultdict
from dataclasses import dataclass
from hashlib import sha256
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "targets/saturn_sh2/tools"))
import sgl_flirt

LIBRARIES = ("sgl20a", "sgl21", "sgl300", "sgl302j", "sbl60", "sbl601")


def library(path):
    for tag in LIBRARIES:
        f = path / (tag + ".sig")
        index = sgl_flirt.index(sgl_flirt.parse(f)["root"])
        # A one-byte root is otherwise checked at every halfword.
        for node in index.pop(None, []):
            if node.length and not node.mask[0]:
                for second in range(256):
                    index[node.pattern[0], second].append(node)
            else:
                index[None].append(node)
        yield tag, index


def names(data, base, indexes):
    """Combine release variants before judging ambiguity, including other names
    outside the requested families. Keep local labels out of public results.
    """
    candidates = defaultdict(lambda: defaultdict(set))
    for tag, index in indexes:
        for pos in range(0, len(data) - 1, 2):
            for module in sgl_flirt.match_at(index, data, pos):
                if pos + module.length > len(data):
                    continue
                for raw, offset, local in module.publics:
                    name = raw.lstrip("_")
                    if local or offset & 1 or offset >= module.length or name == "?":
                        continue
                    candidates[base + pos + offset][name].add(tag)
    for pc, found in sorted(candidates.items()):
        for name, releases in sorted(found.items()):
            family = "SGL" if re.match(r"sl[A-Z]", name) else name[:3].upper()
            if family == "SGL" and not name.startswith("sl"):
                continue
            if family not in ("SGL", "GFS", "STM", "CDC", "PCM") or name.lower().endswith("_version"):
                continue
            yield dict(pc=f"{pc:08x}", name=name, family=family, releases=sorted(releases),
                       alternatives=sorted(found.keys() - {name}))


def work_ram(value):
    addr = value & 0x1fffffff
    return 0x06000000 <= addr < 0x06100000 or 0x00200000 <= addr < 0x00300000


@dataclass(frozen=True)
class Entry:
    name: str
    family: str
    spans: tuple  # half-open instruction ranges, excluding literal islands
    prefix: str
    digest: str

    def fingerprint(self, data, pos, base):
        """Hash every instruction, resolved literal and relative internal target.
        MOV.L external RAM values are bound by first use, including aliasing.
        Preserve PC-relative pool displacements and branch opcodes verbatim.
        """
        end = self.spans[-1][1]
        if pos < 0 or pos + end > len(data) or (base + pos) & 1:
            raise ValueError("unaligned or truncated entry")
        pc = base + pos
        h = sha256()
        slots = []
        for lo, hi in self.spans:
            h.update(data[pos + lo:pos + hi])
            for i in range(pos + lo, pos + hi, 2):
                op = data[i] >> 4
                if op not in (9, 13):
                    continue
                size = 4 if op == 13 else 2
                addr = ((base + i + 4) & -size) + data[i + 1] * size - base
                if addr < 0 or addr + size > len(data):
                    raise ValueError("truncated SH-2 literal")
                value = int.from_bytes(data[addr:addr + size], "big")
                if pc <= value < pc + end:
                    h.update(b"I" + (value - pc).to_bytes(4, "big"))
                elif size == 4 and work_ram(value):
                    if value not in slots:
                        slots.append(value)
                    h.update(b"R" + slots.index(value).to_bytes(4, "big"))
                else:
                    h.update(b"C" + value.to_bytes(4, "big"))
        return h.hexdigest(), [f"{x:08x}" for x in slots]


def scan_entries(data, base, entries):
    by_prefix = defaultdict(list)
    for entry in entries:
        by_prefix[entry.prefix].append(entry)
    for pos in range(0, len(data) - 7, 2):
        if data[pos:pos + 8] == b"\0" * 8:
            continue
        prefix = sha256(data[pos:pos + 8]).digest()[:4].hex()
        for entry in by_prefix.get(prefix, ()):
            try:
                digest, slots = entry.fingerprint(data, pos, base)
            except ValueError:
                continue
            if digest == entry.digest:
                yield dict(name=entry.name, family=entry.family, pc=f"{base + pos:08x}",
                           digest=digest, slots=slots)


# ADX labels describe observed roles, not recovered vendor symbol names.
# The file-start call takes the string argument in R5, then dispatches by ID.
CATALOG = (
    Entry("cinepak_play", "Cinepak", ((0, 42), (56, 136)), "a30ad48a",
          "e004d451c0554e30a93c0f463a5657bfca6c802b6f4b8fee6a0eb9ce409bfb58"),
    Entry("cinepak_reset", "Cinepak", ((0, 30),), "c373f1cf",
          "1700b63b8d2e618e774d4d0ddac60b9bbd6476632ac451520ac12327efa18d00"),
    Entry("adx_file_start", "ADX", ((0, 38),), "96297485",
          "970ffc89de8ff09536bb4e76f6ca31be7b7e2c4f81e4b1fb78edc1f16aba89ce"),
    Entry("adx_stream_stop", "ADX", ((0, 100),), "f41eb554",
          "6ec779d588a7126670b5c6f6f8a569e4c0c2269e2f3d319850d343027ab0d651"),
    Entry("adx_ending_caller", "ADX", ((0, 172),), "f41eb554",
          "233db16808b123395a19710f5aa3fd0544b6887d5dd1e3d48e53b1ea3baeaa89"),
    Entry("slPushMatrix", "SGL", ((0, 52),), "66024944",
          "2f38dda65e591f1ac4512bb39fa4ad3a3de47562df3087f13994f34d87d53568"),
    Entry("slPopMatrix", "SGL", ((0, 20),), "cfb9e5b5",
          "45d188ed47f0911970a81445df2bd8fad3e66047dec6bebfef8a05cc3ae83f46"),
    Entry("slTranslate", "SGL", ((0, 80),), "5357bfd7",
          "99245acec2015d685b1de82aa12f053e7c41702e55f65577d255113d8265fb4e"),
    Entry("slPutPolygon", "SGL", ((0, 174),), "12eb6f7b",
          "ee78b97cd2f5c9ba84a5ddeb0efdf28e706069332f55b618538ed8f3483e1515"),
)
