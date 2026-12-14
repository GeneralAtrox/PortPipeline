"""Bounded vector-rooted discovery and native C emission for linear Genesis cartridges."""
from collections import Counter
from pathlib import Path
import hashlib
import json
import re
import sys

from capstone import Cs, CS_ARCH_M68K, CS_MODE_M68K_000, CS_MODE_BIG_ENDIAN

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import m68k_translate as cpu

decoder = Cs(CS_ARCH_M68K, CS_MODE_BIG_ENDIAN | CS_MODE_M68K_000)


class CartInsn(cpu.Insn):
    def ea(self, mode, reg, sz):
        operand = super().ea(mode, reg, sz)
        if mode == 7 and reg in (0, 1):
            if not hasattr(self, "absolute"):
                self.absolute = {}
            n = 2 if reg == 0 else 4
            address = int.from_bytes(self.ram[self.pos-n:self.pos], "big", signed=True)
            self.absolute[operand[1]] = address & 0xffffff
        return operand

    def c(self, s):
        # The interpreter has fetched the source extensions by the time it
        # reads a device. MOVE destination extensions may still be ahead.
        if "m_rd(" in s:
            self.read_pc = self.pos
            super().c(f"m68k.pc = {cpu.u32(self.pos)};")
        super().c(s)

    def index(self, base):
        # 68000 has only brief indexing. Capstone interprets bit 8 as
        # a 68020 full extension even in 000 mode.
        self.index_offsets = (*getattr(self, "index_offsets", ()), self.pos-self.pc)
        return super().index(base)

    def agrees(self, size):
        if self.length == size:
            return True
        # Capstone 5 consumes a spurious extension on predecrement SBCD.
        # Both registers are encoded in the opcode (Musashi steps two bytes).
        if self.op & 0xf1f8 == 0x8108:
            return self.length == 2 and size == 4
        raw = bytearray(self.ram[self.pc:self.pc+10])
        for offset in getattr(self, "index_offsets", ()):
            raw[offset] &= 0xf8
        item = next(decoder.disasm_lite(bytes(raw), self.pc, 1), None)
        return bool(item and item[2] != "dc.w" and item[1] == self.length)

    def privileged(self):
        self.c("if (!(m68k.sr & SR_S)) { exception(8); return 1; }")

    def translate(self):
        op = self.op
        mode, reg, dn = (op >> 3) & 7, op & 7, (op >> 9) & 7
        if op == 0x4e70 or op & 0xfff0 == 0x4e60:
            self.privileged()
            super().translate()
        elif op == 0x4afc:
            # ILLEGAL stacks the opcode address. It has no TAS operand.
            self.c("exception(4);")
            self.falls = False
        elif op & 0xfff0 == 0x4e40:
            self.c(f"m68k.pc = {cpu.u32(self.nxt)}; exception({32+(op & 15)});")
            self.falls = False
        elif op == 0x4e72:
            self.privileged()
            self.c(f"set_sr({cpu.u32(self.ext()[0])}); m68k.stopped = 1;")
        elif op == 0x4e77:
            self.c("u32 ccr = m_rd(m68k.a[7], 2); m68k.a[7] += 2;")
            self.c("m68k.sr = (u16)((m68k.sr & 0xff00u) | (ccr & 31u));")
            self.c("m68k.pc = m_pop32();")
            self.falls = False
        elif op & 0xf1f0 in (0x8100, 0xc100):
            md = 4 if op & 8 else 0
            src = self.get_t(self.ea(md, reg, 0), 0)
            dst = self.ea(md, dn, 0)
            value = self.get_t(dst, 0)
            self.put(dst, 0, f"bcd_op({int(op < 0xc000)}, {src}, {value})")
        elif op == 0x4e73:
            self.privileged()
            self.c("u32 sr = m_rd(m68k.a[7], 2); m68k.a[7] += 2;")
            self.c("m68k.pc = m_pop32(); set_sr(sr);")
            self.falls = False
        elif op in (0x007c, 0x027c, 0x0a7c):
            self.privileged()
            symbol = {0: "|", 1: "&", 5: "^"}[dn]
            self.c(f"set_sr(m68k.sr {symbol} {cpu.u32(self.ext()[0])});")
        elif op & 0xffc0 == 0x40c0:
            self.put(self.ea(mode, reg, 1), 1, "m68k.sr")
        elif op & 0xffc0 in (0x44c0, 0x46c0):
            if op & 0x200:
                self.privileged()
            value = self.get_t(self.ea(mode, reg, 1), 1)
            if op & 0x200:
                self.c(f"set_sr({value});")
            else:
                self.c(f"m68k.sr = (u16)((m68k.sr & 0xff00u) | ({value} & 31u));")
        elif op & 0xf138 == 0x0108:  # MOVEP, alternate bytes in bus order
            n = 4 if op & 64 else 2
            self.c(f"u32 a = m68k.a[{reg}] + {cpu.u32(cpu.sx16(self.ext()[0]))};")
            if op & 128:
                for i in range(n):
                    self.c(f"m_wr(a + {2*i}, 1, (m68k.d[{dn}] >> {8*(n-i-1)}) & 255u);")
            else:
                self.c("u32 v = 0;")
                for i in range(n):
                    self.c(f"v = (v << 8) | m_rd(a + {2*i}, 1);")
                self.c(f"setd({dn}, {n//2}, v);")
        elif op & 0xf0c0 == 0xc0c0:
            src = self.get_t(self.ea(mode, reg, 1), 1)
            self.c(f"m68k.cyc += mul_clocks({op}, {src});")
            cast = "(s32)(s16)" if op & 256 else "(u32)(u16)"
            self.c(f"m68k.d[{dn}] = (u32)({cast}{src} * {cast}m68k.d[{dn}]);")
            self.c(f"set_nz(m68k.d[{dn}], 2);")
        elif op & 0xf1c0 in (0x80c0, 0x81c0):
            divisor = self.get_t(self.ea(mode, reg, 1), 1)
            self.c(f"m68k.pc = {cpu.u32(self.nxt)};")
            self.c(f"if (!{divisor}) {{ exception(5); return 1; }}")
            self.c(f"u32 d = m68k.d[{dn}]; m68k.cyc += div_clocks({op}, d, {divisor});")
            if op & 0x100:
                # Widen first so INT_MIN / -1 never overflows host C.
                self.c(f"s64 n = (s32)d, den = (s16){divisor}, q = n / den;")
                self.c("if (q < -32768 || q > 32767) { m68k.sr = (u16)((m68k.sr & ~FC) | FV | (q == 2147483648LL ? 0 : FN)); return 1; }")
                self.c(f"m68k.d[{dn}] = ((u32)(n % den) << 16) | ((u32)q & 65535u);")
            else:
                self.c(f"u32 q = d / {divisor};")
                self.c("if (q > 65535u) { m68k.sr = (u16)((m68k.sr & ~FC) | FV | FN); return 1; }")
                self.c(f"m68k.d[{dn}] = ((d % {divisor}) << 16) | q;")
            self.c("set_nz((u32)q, 1);")
            self.falls = False
        else:
            super().translate()

    def word(self, a):
        if a < 0 or a + 2 > len(self.ram):
            raise IndexError(a)
        return self.ram[a] << 8 | self.ram[a + 1]


def decode(data, pc):
    raw = data[pc:pc+10]
    item = next(decoder.disasm_lite(raw, pc, 1), None)
    if item and item[2] != "dc.w":
        return (item if item[1] <= len(raw) else None), False
    # On 68000 these byte immediates ignore the high extension byte.
    # Only retry CCR logical operations and register-direct BTST.
    op = int.from_bytes(raw[:2], "big")
    if len(raw) >= 4 and raw[2] and (op in (0x003c, 0x023c) or op & 0xfff8 == 0x0800):
        canonical = raw[:2] + b"\0" + raw[3:4]
        item = next(decoder.disasm_lite(canonical, pc, 1), None)
        if item and item[1] == 4 and item[2] != "dc.w":
            return item, True
    return None, False


def discover(data, limit=1024, audit=None):
    todo = [int.from_bytes(data[i:i+4], "big") for i in range(252, 0, -4)]
    seen = set()
    counts = Counter()
    rejected = Counter()
    while todo and len(seen) < limit:
        pc = todo.pop()
        if pc in seen or pc & 1 or not 512 <= pc < len(data)-1:
            continue
        seen.add(pc)
        item, recovered = decode(data, pc)
        if not item:
            if audit:
                audit("invalid", data[pc:pc+10])
            counts["invalid"] += 1
            continue
        _, size, mnemonic, _ = item
        op = int.from_bytes(data[pc:pc+2], "big")
        try:
            ins = CartInsn(data, pc)
            if audit and (ins.op == 0x4afc or (not ins.fb and ins.length != size)):
                audit("length", data[pc:pc+10])
            status = "fallback" if ins.fb else "emitted" if ins.agrees(size) else "length_difference"
        except (IndexError, ValueError):
            status = "decode_error"
        counts[status] += 1
        if status != "emitted":
            rejected[mnemonic] += 1
        if recovered:  # Original discovery stopped at this reject.
            if audit:
                audit("recovered", data[pc:pc+10])
            continue
        ext = int.from_bytes(data[pc+2:pc+4], "big", signed=True)
        if op >> 12 == 6:
            todo.append(pc+2+(cpu.sx8(op) if op & 255 else ext))
            if op >> 8 == 0x60:
                continue
        if op & 0xf0f8 == 0x50c8:
            todo.append(pc+2+ext)
        if op in (0x4eb9, 0x4ef9):
            todo.append(int.from_bytes(data[pc+2:pc+6], "big") & 0xffffff)
        if op in (0x4eba, 0x4efa):
            todo.append(pc+2+ext)
        # Keep the baseline Capstone frontier for paired corpus comparisons.
        if op & 0xffc0 != 0x4ec0 and op not in (0x4e73, 0x4e75, 0x4e77, 0x4e72):
            todo.append(pc+size)
    return dict(counts), dict(rejected)


def survey(folder):
    for path in sorted(folder.rglob("*.md")):
        data = path.read_bytes()
        title = re.split(r" \(", path.stem)[0].casefold()
        counts, rejected = discover(data)
        print(json.dumps([path.name, title, hashlib.sha256(data).hexdigest(), counts, rejected]), flush=True)


if __name__ == "__main__":
    survey(Path(sys.argv[1]))
