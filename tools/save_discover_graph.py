"""Build an address-indexed save call graph from kit artifacts, without loading a guest image.

Nearest existing: tools/save_sweep.py - consumes a grammar, does not read translated code.
"""
import csv
import json
import re
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

CONSOLES = {
    "dreamcast": "dreamcast_sh4", "saturn": "saturn_sh2", "gamecube": "gamecube_ppc",
    "xbox": "xbox_x86", "xbox360": "xbox360_ppc", "n64": "n64_mips",
    "genesis": "genesis_m68k", "gba": "gba_arm7",
}
ALIASES = {"segasaturn": "saturn", "megadrive": "genesis", "dc": "dreamcast", "gc": "gamecube",
           "x360": "xbox360", "nintendo64": "n64", "gameboyadvance": "gba"}
API = re.compile(
    r"\b_?(bu(?:Save|Load|Read|Write|Open|Create|GetFile|IsExist|MakeBackup|AnalyzeBackup|Init|Stat)\w*"
    r"|(?:vmu|vmfs)_\w+|BUP_\w+|CARD(?:Open|Create|Write|Read|GetStatus|Mount)\w*"
    r"|X(?:CalculateSignature|CreateSaveGame|Find\w*SaveGame|amContent|cHMAC|cSHA)\w*"
    r"|(?:Nt)?(?:Create|Read|Write)File\w*|os(?:Pfs|Eeprom|EPiStartDma|Flash)\w*"
    r"|(?:SRAM|EEPROM|Flash)_?\w*(?:Write|Read|Save|Load)\w*)\b", re.I)
BUP = "Select Format Stat Write Read Delete Dir Verify GetDate SetDate".split()
ORDINALS = {"xbox360": {600: "XamContentCreate", 601: "XamContentCreateEx", 604: "XamContentCreateEnumerator",
                        610: "XamContentGetCreator", 615: "XamContentFlush"},
            "xbox": {190: "NtCreateFile", 219: "NtReadFile", 236: "NtWriteFile",
                     335: "XcSHAInit", 336: "XcSHAUpdate", 337: "XcSHAFinal", 340: "XcHMAC"}}
ADDR = re.compile(r"(?:0x|(?:xb_)?fn_|sub_|tx_)?([0-9a-f]{4,8})u?$", re.I)
FUNC = re.compile(r"(?m)^[ \t]*(?:static\s+)?(?:inline\s+)?\w+\s+\**(\w+)\s*\([^;{}]*\)\s*\{")
CALLS = re.compile(rb"\b(?:tc_callf?\(\s*0x|(?:xb_)?fn_|sub_|tx_)([a-fA-F0-9]{8})")
QUOTES = re.compile(r'"([^"\r\n]{1,160})"')


def node(value):
    if isinstance(value, dict):
        value = value.get("addr", value.get("address", value.get("name")))
    if isinstance(value, int):
        return f"{value:08x}"
    match = ADDR.fullmatch(str(value))
    return match[1].lower().zfill(8) if match else str(value)


def console_name(value):
    key = re.sub("[^a-z0-9]", "", str(value).lower().split("_")[0])
    return ALIASES.get(key, key if key in CONSOLES else None)


def detect(game):
    for p in (game / "port/game.json", game / "game.json", game / "decomp/state/game_setup.json"):
        if p.is_file():
            data = json.loads(p.read_bytes())
            if isinstance(data.get("disc"), dict) and (name := console_name(data["disc"].get("target"))):
                return name
            for key in ("target", "console", "platform"):
                if isinstance(data.get(key), str) and (name := console_name(data[key])):
                    return name
    for part in reversed(game.parts):
        if name := console_name(part):
            return name
    raise ValueError("cannot determine console from integration folder or game.json")


def members(raw):
    rows = raw.get("functions", raw) if isinstance(raw, dict) else raw
    if isinstance(rows, dict):
        return [(node(k), v if isinstance(v, dict) else {"name": v}) for k, v in rows.items()]
    return [(node(row), row) for row in rows]


def bus_anchors(console, body, sram):
    if console == "saturn":
        if re.search(r"0x0?6000358u?\b", body, re.I):
            yield "BUP_Init"
        for m in re.finditer(r"(?:(r\d+)\s*=\s*)?rd32\(0x0?6000354u?\)", body, re.I):
            tail = body[m.end():m.end() + 200]
            reg = re.escape(m[1]) if m[1] else ""
            off = re.search(rf"{reg}\s*\+\s*(0x[\da-f]+|\d+)", tail, re.I)
            index = int(off[1], 0) if off else 0
            yield "BUP_" + (BUP[index // 4 - 1] if index in range(4, 41, 4) else "Table")
    if console in ("genesis", "gba", "n64"):
        for x in re.findall(r"\b0x([0-9a-fA-F]{6,8})", body):
            addr = int(x, 16)
            if console == "genesis" and (addr == 0xa130f1 or sram[0] <= addr <= sram[1]):
                yield "SRAM_bus"
            if console == "gba" and 13 <= addr >> 24 <= 15:
                yield "EEPROM_bus" if addr >> 24 == 13 else "SRAM_Flash_bus"
            if console == "n64" and addr & 0x1fff0000 == 0x08000000:
                yield "PI_SRAM_bus"


class Graph:
    def __init__(self, game):
        self.game = Path(game)
        self.console = detect(self.game)
        self.calls = defaultdict(set)
        self.anchors = defaultdict(set)
        self.strings = defaultdict(set)
        self.globals = defaultdict(set)
        self.sources = {}
        self.names = {}
        self.sram = (0x200000, 0x20ffff)
        self.counts = defaultdict(int)

    def metadata(self, key, row):
        name = row.get("name", "")
        if name:
            self.names[key] = name
        self.anchors[key].update(API.findall(name))
        for field in ("kernel_calls", "imports"):
            if isinstance(row.get(field), list):
                for ref in row[field]:
                    ordinal = ref.get("ordinal") if isinstance(ref, dict) else ref
                    if str(ordinal).lstrip("#").isdigit():
                        api = ORDINALS.get(self.console, {}).get(int(str(ordinal).lstrip("#")))
                        if api:
                            self.anchors[api].add(api)
                            self.calls[key].add(api)
        for relation in ("callees", "callers"):
            values = row.get(relation)
            if isinstance(values, list):
                for other in values:
                    a, b = (key, node(other)) if relation == "callees" else (node(other), key)
                    self.calls[a].add(b)
        for field, mapping in (("strings", self.strings), ("globals", self.globals)):
            values = row.get(field)
            if isinstance(values, list):
                mapping[key].update((node(v) if field == "globals" else str(v)) for v in values)

    def tables(self, path):
        text = path.read_text(errors="replace")
        table = re.search(r"xb_imp_table\[\]\s*=\s*\{(.*?)\};", text, re.S)
        if table:
            for addr, lib, num in re.findall(r"\{(0x\w+),\s*(\d+),\s*(\d+)\}", table[1]):
                if lib == "0" and (api := ORDINALS.get(self.console, {}).get(int(num))):
                    self.anchors[node(addr)].add(api)

    def read_text(self, key):
        source = self.sources.get(key, "")
        return source.read_text(errors="replace") if isinstance(source, Path) else source

    def parse_c(self, path, raw):
        # Short per-function files and large concatenated txchunk units use different layouts.
        generated = (b"tc_call", b"XBP_DIRECT_CALL", b'#include "gc_port.h"',
                     b'#include "xbp.h"', b'#include "tc_rt.h"')
        if ADDR.fullmatch(path.stem) and any(marker in raw for marker in generated):
            key = node(path.stem)
            self.sources[key] = path
            self.calls[key].update(a.decode().lower() for a in CALLS.findall(raw))
            self.calls[key].discard(key)
            if b'"' in raw:
                for value in re.findall(rb'(?<!include )"([^"\r\n]{1,160})"', raw):
                    self.strings[key].add(value.decode(errors="replace"))
            if (self.console not in ("genesis", "n64", "gba", "saturn")
                    and not re.search(rb"\b(?:bu[A-Z]|CARD[A-Z]|XamContent|osPfs|osEeprom|ReadFile|WriteFile)", raw)):
                return
        text = raw.decode(errors="replace")
        matches = list(FUNC.finditer(text))
        for i, match in enumerate(matches):
            name = match[1]
            if name in {"if", "switch", "while", "for"} or name.startswith("px_"):
                continue
            key = node(path.stem if name == "body" else name)
            end = matches[i + 1].start() if i + 1 < len(matches) else len(text)
            body = text[match.end():end]
            if key in self.sources and name != "body" and "return body(" in body:
                continue
            self.sources[key] = path if len(matches) == 1 else body
            self.names.setdefault(key, name)
            self.strings[key].update(QUOTES.findall(body))
            self.anchors[key].update(bus_anchors(self.console, body, self.sram))
            self.anchors[key].update(API.findall(name))
            self.calls[key].update(a.decode().lower() for a in CALLS.findall(body.encode()))
            for callee in re.findall(r"\b(\w+)\s*\(", body):
                if api := API.fullmatch(callee):
                    self.anchors[api[1]].add(api[1])
                    self.calls[key].add(api[1])
                elif callee not in ("if", "while", "switch", "for", "return"):
                    self.calls[key].add(node(callee))
            self.calls[key].update(re.findall(r"sat_at\(0x\w+,\s*0x([0-9a-f]{8})u", body))
            self.calls[key].discard(key)

    def load(self):
        game = self.game
        roots = [game / "decomp", game]
        if self.console == "saturn":
            roots += sorted((game / "research").glob("ws-*"))
        for root in roots:
            for rel in ("state/catalog.json", "catalog.json", "state/library_functions.json", "library_functions.json"):
                p = root / rel
                if p.is_file():
                    for key, row in members(json.loads(p.read_bytes())):
                        self.metadata(key, row)
                    self.counts[p.name] += 1
        for root in roots + [game / "port/recomp"]:
            for p in [root / "lib/xdk_functions.tsv", root / "xdk_functions.tsv"]:
                if p.is_file():
                    for row in csv.DictReader(p.read_text(errors="replace").splitlines(), delimiter="\t"):
                        self.metadata(node(row), row)
                    self.counts[p.name] += 1
        if self.console == "genesis":
            for p in sorted(game.glob("*.md")) + sorted(game.glob("*.bin")) + sorted(game.glob("*.gen")):
                with p.open("rb") as f:
                    f.seek(0x1b0)
                    header = f.read(12)
                if len(header) == 12 and header[:2] == b"RA":
                    self.sram = tuple(int.from_bytes(header[i:i+4], "big") for i in (4, 8))
                    break
        dirs = [game, game / "gen", game / "port/gen", game / "decomp/gen", game / "port/build/gen"]
        for base in (game / "port", game / "port/recomp"):
            dirs += [base / "build_online/gen", base / "build_online/c"]
        dirs += [game / "Legacy/port/build/gen"]
        dirs += sorted((game / "decomp/translated_port/translated_sp").glob("*"),
                       key=lambda p: (p.name.lower() != game.name.replace(" ", "").lower(), p.name))
        build = game / "port/build"
        for pattern in ("*/translated", "*/gen", "*_gen/tx"):
            dirs += sorted(build.glob(pattern))
        sources = []
        for folder in dict.fromkeys(dirs):
            if not folder.is_dir():
                continue
            if (folder / "tables.c").is_file():
                self.tables(folder / "tables.c")
            files = sorted(p for p in folder.glob("*.c") if p.name != "tables.c" and
                           (ADDR.fullmatch(p.stem) or p.name.startswith("txchunk") or folder in dirs[:4]))
            if files:
                sources.extend(files)
            if len(files) > 500 or any(p.name.startswith("txchunk") for p in files):
                break
        with ThreadPoolExecutor(max_workers=4) as pool:
            for start in range(0, len(sources), 256):
                batch = sources[start:start + 256]
                for p, data in zip(batch, pool.map(Path.read_bytes, batch)):
                    self.parse_c(p, data)
            self.counts["translated_c"] = len(sources)
            for root in roots:
                folder = root / "harness"
                if not folder.is_dir():
                    continue
                # A complete generated directory already contains call edges. Read
                # metadata for missing functions and for SH-4 globals/indirect calls.
                metas = [p / "meta.json" for p in sorted(folder.iterdir()) if ADDR.fullmatch(p.name)
                         and (self.console == "dreamcast" or node(p.name) not in self.sources)
                         and (p / "meta.json").is_file()]
                self.counts["metadata"] += len(metas)
                for p, data in zip(metas, pool.map(Path.read_bytes, metas)):
                    self.metadata(node(p.parent.name), json.loads(data))
        self.anchors = {k: v for k, v in self.anchors.items() if v}
        for key, strings in self.strings.items():
            # Some ports lack SDK names but retain card driver diagnostics or
            # mounted-save paths. Keep the string evidence distinct from SDK matches.
            if self.console == "gamecube" and any(re.fullmatch(r"\.%0?\d*d", t) for t in strings):
                self.anchors.setdefault(key, set()).add("CARD_slot_template")
            for s in strings:
                if self.console == "gamecube" and re.search(r"(?i)memdrv\.c|CARD(Read|Write|Open|Create)", s):
                    self.anchors.setdefault(key, set()).add("CARD_driver_string")
                if self.console in ("xbox", "xbox360") and re.search(r"(?i)^(?:save\w*|U):[\\/]|%s_(UserProfile|SaveGame)", s):
                    self.anchors.setdefault(key, set()).add("content_path")
        valid = self.sources.keys() | self.anchors.keys() | self.names.keys() | self.calls.keys()
        valid.update(k for values in self.calls.values() for k in values if ADDR.fullmatch(k))
        for callers in self.calls.values():
            callers.intersection_update(valid)
        # Missing symbols and formatted slot names also appear in helpers that
        # share a literal magic/version string with the card wrapper.
        if self.console == "gamecube":
            literals = {s for k in self.anchors for s in self.strings[k] if len(s) >= 6}
            for key, strings in self.strings.items():
                if strings & literals:
                    self.anchors.setdefault(key, set()).add("CARD_shared_literal")
        return self
