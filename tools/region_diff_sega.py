"""Normalize Sega CUE and GDI tracks, IP headers, CD audio and ISO 9660 volumes.

Nearest existing: tools/AutoOnboard/onboard_dc_iso.py - converts a single cooked track for the player.
"""
import hashlib
import re
import shlex
import struct
from dataclasses import dataclass

from region_diff_model import BLOCK, Media, mapped, part, save_candidates, string


@dataclass
class Track:
    number: int
    buf: object
    stride: int
    kind: str
    start: int = 0
    index: int = 0
    end: int = 0
    lba: int = 0
    gap: int = 0
    high: bool = False

    def read(self, lba, size):
        pos = self.index + (lba-self.lba)*self.stride
        if pos < self.index or pos + ((size+2047)//2048)*self.stride > self.end:
            raise ValueError(f"ISO extent outside track {self.number} at LBA {lba}")
        if self.stride == 2048:
            return part(self.buf, pos, size)
        skip = 24 if self.buf[pos+15] == 2 else 16
        return b"".join(self.buf[i+skip:i+skip+2048] for i in
                        range(pos, pos+((size+2047)//2048)*2352, 2352))[:size]


def frames(stamp):
    m, s, f = map(int, stamp.split(":"))
    return (m*60+s)*75+f


def tracks(stack, path):
    sources, items = {}, []
    gdi = path.suffix.lower() == ".gdi"

    def source(name):
        p = path.parent / name
        if p not in sources:
            sources[p] = mapped(stack, p)
        return sources[p]

    if path.suffix.lower() not in (".gdi", ".cue"):
        buf = source(path.name)
        stride = 2048 if buf[:4] == b"SEGA" else 2352
        items.append(Track(1, buf, stride, "Data"))
    else:
        lines = [shlex.split(s, posix=True) for s in path.read_text(encoding="utf-8-sig",
                 errors="replace").splitlines() if s.strip() and not s.lstrip().upper().startswith("REM ")]
        if gdi:
            if not lines or int(lines[0][0]) != len(lines)-1:
                raise ValueError("GDI track count mismatch")
            for number, lba, mode, stride, name, offset in lines[1:]:
                items.append(Track(int(number), source(name), int(stride), "Audio" if mode == "0" else "Data",
                                   start=int(offset), index=int(offset), lba=int(lba)))
        else:
            buf = None
            for fields in lines:
                cmd = fields[0].upper()
                if cmd == "FILE":
                    buf = source(fields[1])
                elif cmd == "TRACK":
                    if buf is None:
                        raise ValueError("CUE track without FILE")
                    mode = fields[2].upper()
                    stride = 2352 if mode == "AUDIO" else int(mode.split("/")[-1])
                    items.append(Track(int(fields[1]), buf, stride, "Audio" if mode == "AUDIO" else "Data",
                                       start=-1, index=-1))
                elif cmd == "INDEX" and fields[1] in ("00", "01"):
                    t = items[-1]
                    pos = frames(fields[2])*t.stride
                    if t.start < 0:
                        t.start = pos
                    if fields[1] == "01":
                        t.index = pos
                elif cmd == "PREGAP":
                    items[-1].gap = frames(fields[1])
    if not items or len({t.number for t in items}) != len(items):
        raise ValueError("Missing or duplicate tracks")
    lba = 0
    for i, t in enumerate(items):
        nxt = items[i+1] if i+1 < len(items) else None
        t.end = nxt.start if nxt and t.buf is nxt.buf else len(t.buf)
        if t.stride not in (2048, 2352) or not 0 <= t.start <= t.index < t.end or (t.end-t.start) % t.stride:
            raise ValueError(f"Invalid track {t.number} layout")
        if not gdi:
            t.lba = lba + t.gap + (t.index-t.start)//t.stride
            if t.kind == "Data":
                head = t.buf[t.index:t.index+32]
                if t.stride == 2352 and head.startswith(b"\0"+b"\xff"*10+b"\0"):
                    msf = head[12:15].hex()
                    if msf.isdigit():
                        absolute = frames(":".join((msf[:2], msf[2:4], msf[4:]))) - 150
                        if absolute >= t.lba:
                            t.lba = absolute
                if t.number == 3 and b"SEGA SEGAKATANA" in head:
                    t.lba = max(t.lba, 45000)
            lba = t.lba + (t.end-t.index)//t.stride
    return items


def u32(buf, off):
    return struct.unpack_from("<I", buf, off)[0]


def volume(media, data, t, pvd, prefix):
    root = u32(pvd, 158)
    bias = t.lba if root < t.lba else 0
    seen = set()

    def read(sector, size):
        lba = sector + bias
        for track in reversed(data):
            if track.lba <= lba:
                return track.read(lba, size)
        raise ValueError(f"Unmapped ISO sector {lba}")

    def audio_alias(start, size):
        # Dragon Force maps track 02 INDEX 01 into the ISO as CDDA1. Its US
        # volume ends one sector early. The CUE already covers the full audio.
        if media.console != "Sega Saturn" or len(media.tracks) != 2:
            return False
        audio = media.tracks[1]
        sectors = u32(pvd, 80) - start
        return (audio["kind"] == "Audio" and audio["lba"] == start + bias
                and sectors > 0 and size == sectors * 2048
                and audio["sectors"] - audio["pregap"] - sectors in (0, 1))

    def directory(sector, size, parent):
        if sector in seen or size > 32 << 20:
            raise ValueError("Cyclic or oversized ISO directory")
        seen.add(sector)
        table = read(sector, size)
        pos = 0
        while pos < len(table):
            length = table[pos]
            if not length:
                pos = (pos//2048+1)*2048
                continue
            entry = part(table, pos, length)
            pos += length
            if length < 34 or entry[32] + 33 > length:
                raise ValueError("Invalid ISO directory record")
            raw = entry[33:33+entry[32]]
            if raw in (b"\0", b"\1"):
                continue
            name = parent + string(raw).split(";")[0]
            start, n = u32(entry, 2), u32(entry, 10)
            if entry[25] & 2:
                directory(start, n, name+"/")
            elif name == "CDDA1" and audio_alias(start, n):
                continue
            else:
                media.file(name, n, lambda i, count, s=start: read(s+i//2048, count))

    directory(root, u32(pvd, 166), prefix)


def date(raw):
    s = string(raw[:8])
    return f"{s[:4]}-{s[4:6]}-{s[6:8]}" if len(s) == 8 and s.isdigit() else s


def sega(stack, path):
    items = tracks(stack, path)
    data = [t for t in items if t.kind == "Data"]
    volumes = []
    for t in data:
        if t.end-t.index >= 17*t.stride:
            pvd = t.read(t.lba+16, 2048)
            if pvd[:6] == b"\1CD001":
                volumes.append((t, pvd))
    if not volumes:
        raise ValueError("No ISO 9660 volume")
    primary, pvd = volumes[-1]
    head = primary.read(primary.lba, 2048)
    dc = head.startswith(b"SEGA SEGAKATANA")
    if not dc and not head.startswith(b"SEGA SEGASATURN"):
        raise ValueError("Missing Sega IP header")
    prod = 64 if dc else 32
    flags = string(head[48:56] if dc else head[64:80]).replace(" ", "")
    periph = string(head[56:64] if dc else head[80:96])
    region = {"U": "USA", "E": "Europe", "J": "Japan"}.get(flags, flags or "Unknown")
    fields = {"Internal title": string(head[128:256] if dc else head[96:208]),
              "Product number": string(head[prod:prod+10]), "Version": string(head[prod+10:prod+16]),
              "IP.BIN date": date(head[prod+16:]), "ISO creation date": date(pvd[813:]),
              "Area": flags, "Peripherals": periph}
    if dc:
        fields["Product/version CRC"] = string(head[32:36])
        fields["VGA flag"] = ("Set" if int(periph, 16) & 16 else "Clear") if re.fullmatch(
            r"[A-Fa-f0-9]{7}", periph) else "Unknown"
    media = Media("Dreamcast" if dc else "Sega Saturn", region, path.suffix[1:].upper(), fields, 0, None)
    whole = hashlib.sha256()
    for t in items:
        h = hashlib.sha256()
        for i in range(t.start, t.end, BLOCK):
            chunk = t.buf[i:min(i+BLOCK, t.end)]
            h.update(chunk)
            whole.update(chunk)
        media.size += t.end-t.start
        media.tracks.append(dict(number=t.number, kind=t.kind, lba=t.lba, sector_size=t.stride,
                                 sectors=(t.end-t.start)//t.stride, pregap=(t.index-t.start)//t.stride,
                                 sha256=h.hexdigest()))
    media.sha256 = whole.hexdigest()
    for t, descriptor in volumes:
        volume(media, data, t, descriptor, "" if t is primary else f"Track {t.number:02d}/")
    root = [n for n in media.files if "/" not in n]
    boot = string(head[96:112]) if dc else next(iter(root), "")
    boot = next((n for n in media.files if n.upper() == boot.upper()), boot)
    fields["Boot filename"] = boot
    media.boot(boot)
    media.executable["sdk"] = sorted({string(s) for s in re.findall(
        rb"(?:Shinobi|syStart|gdFs|Kamui2|kmdk|SGL|SBL|GDFS|KATANA|BU|PD)[ \t:.-]*(?:Ver\.?|V)? *\d+(?:\.\d+){1,3}",
        media.main, re.I)})
    media.save = {"Product number": fields["Product number"],
                  "Filename candidates": ", ".join(save_candidates(media.main)) or "Unresolved"}
    return media
