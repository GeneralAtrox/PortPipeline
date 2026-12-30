"""Independent Win32 replay. uv run --with unicorn --with capstone python raw_x86_oracle.py WS --sample 200

Unicorn decodes image bytes independently of I records, the translator and xbref.
T/S script guest calls locally. RDTSC records pre-state without a call frame.
An x86 MSVC prompt enables exact hardware x87 flags and SSE NaN selection.
Nearest existing: slice_compare.py handles the answer-key format and masks.
"""
import argparse
import contextlib
import functools
import os
import json
import pathlib
import random
import struct
import sys
import time

import capstone as cs
import unicorn as uc
from unicorn import x86_const as x

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from check_decoder import hardware  # noqa: E402
import raw_segments
import slice_compare  # noqa: E402
from raw_x86_inputs import sample, vectors  # noqa: E402

STEP_LIMIT = 60000  # xbref.machine.STEP_LIMIT


class Inconclusive(ValueError):
    """No semantic verdict is possible for this vector."""


GPR = [getattr(x, "UC_X86_REG_" + name.upper()) for name in slice_compare.REG]
ESP, IP, FLAGS = GPR[4], x.UC_X86_REG_EIP, x.UC_X86_REG_EFLAGS
CW, SW, TAG = x.UC_X86_REG_FPCW, x.UC_X86_REG_FPSW, x.UC_X86_REG_FPTAG
FP, XMM = x.UC_X86_REG_FP0, x.UC_X86_REG_XMM0
END, MASK = 0x7ffe0000, 0xffffffff
TRANS = {0xf0, 0xf1, 0xf2, 0xf3, 0xf9, 0xfb, 0xfe, 0xff}

ENGINE = cs.Cs(cs.CS_ARCH_X86, cs.CS_MODE_32)
ENGINE.detail = True


def words(values):
    return ["%08x" % v for v in values]


def scripted(value):
    n = value - (1 << 32) if value >> 31 else value
    bits = abs(n).bit_length()
    return (abs(n) << (64 - bits), ((n < 0) << 15) | (16383 + bits - 9)) if n else (0, 0)


@functools.lru_cache(maxsize=4096)
def mm_writes(raw):
    """Physical destinations, including read/modify/write and reverse ModRM forms."""
    ins = next(ENGINE.disasm(raw, 0, 1))
    first = cs.x86_const.X86_REG_MM0
    return tuple(FP + reg - first for reg in ins.regs_access()[1] if first <= reg < first + 8)


class Oracle:
    def __init__(self, root, probe=None):
        self.probe, self.root = probe, pathlib.Path(root)
        info = json.loads((self.root / "image.json").read_text())
        self.base = base = info["base"]
        self.image = image = (self.root / "image.bin").read_bytes()
        mem = (self.root / "state/xb_mem.bin").read_bytes()
        if len(image) != info["image_size"] or len(mem) != 0x14000:
            raise ValueError("wrong image or memory size")
        scr = 0x2000000
        if base < 0x3800000 and base + len(image) > scr:
            scr = (base + len(image) + 0x1ffffff) & ~0xffffff
        self.fs, self.esp = scr + 0x800, scr + 0xf03000
        self.regions = [(base, image), (scr, mem[:65536]), (scr + 0xf00000, mem[65536:]),
                        (scr + 0x1000000, mem[:65536] * 128)]
        self.u = u = uc.Uc(uc.UC_ARCH_X86, uc.UC_MODE_32)
        self.read, self.write = u.reg_read, u.reg_write
        for start, data in self.regions:
            u.mem_map(start, (len(data) + 4095) & ~4095)
            u.mem_write(start, data)
        raw_segments.initialize(u, END + 4096, self.fs)
        self.write(x.UC_X86_REG_MXCSR, 0x1f80)
        self.write(CW, 0x37f)
        self.write(TAG, 0xffff)
        self.initial = u.context_save()
        self.dirty = set()
        u.hook_add(uc.UC_HOOK_MEM_WRITE, self.store)
        u.hook_add(uc.UC_HOOK_CODE, self.step)

    def store(self, u, access, addr, size, value, data):
        if self.high_word and addr + 2 == self.high_word[0] and size == 4:
            size = 2
        self.writes.update(range(addr, addr + size))
        self.mark(addr, size)

    def mark(self, addr, size):
        self.dirty.update(range(addr & ~4095, addr + size, 4096))

    def reset(self, v, pokes, xmm, fp):
        self.high_word = None
        self.pending_mm = ()
        self.u.context_restore(self.initial)
        for page in self.dirty:
            for start, data in self.regions:
                off = page - start
                if 0 <= off < len(data):
                    self.u.mem_write(page, data[off:off+4096])
                    break
        self.dirty.clear()
        self.calls, self.writes, self.previous, self.steps = [], set(), None, 0
        self.rets, self.fp, self.xmm = v[24:], bool(fp), bool(xmm)
        for reg, value in zip(GPR, v[:4] + [self.esp] + v[4:7]):
            self.write(reg, value)
        self.write(FLAGS, (v[7] & 0x8d5) | 2)
        self.u.mem_write(self.esp, struct.pack("<17I", END, *v[8:24]))
        self.mark(self.esp, 68)
        for addr, data in pokes:
            self.u.mem_write(addr, data)
            self.mark(addr, len(data))
        for i in range(len(xmm) // 4):
            self.write(XMM + i, sum(n << (32*j) for j, n in enumerate(xmm[4*i:4*i+4])))
        if fp:
            count = len(fp) // 2
            self.write(CW, fp[0] & 0x1f3f | 0x40)
            self.write(SW, (-count & 7) << 11)
            for i in range(count):
                self.write(FP + 8 - count + i, (fp[2*i+2], fp[2*i+1]))
            self.write(TAG, (1 << (16 - 2*count)) - 1)

    def fstate(self):
        tag = self.read(TAG)
        empty = sum(((tag >> (2*i) & 3) == 3) << i for i in range(8))
        regs = ["%04x%016x" % self.read(FP + i)[::-1] for i in range(8)]
        return self.read(SW) >> 11 & 7, empty, regs

    def mock(self, target, purge, delta, *, timestamp_next=None):
        regs = [self.read(k) for k in GPR]
        stack = struct.unpack("<9I", self.u.mem_read(regs[4], 36))
        call = words([target, *regs, *stack])
        n = len(self.calls)
        if n >= 1024:
            raise ValueError("call limit")
        if self.fp:
            top, empty, vals = self.fstate()
            order = ((top + i) % 8 for i in range(8))
            call += ["Y"] + ["-" if empty >> i & 1 else vals[i] for i in order]
            for j in range(abs(delta)):
                if delta > 0:
                    top = (top - 1) & 7
                    if not empty >> top & 1:
                        raise ValueError("mock stack overflow")
                    empty &= ~(1 << top)
                    self.write(FP + top, scripted(self.rets[(n+3+j) % 8]))
                else:
                    if empty >> top & 1:
                        raise ValueError("mock stack underflow")
                    empty |= 1 << top
                    top = (top + 1) & 7
            if delta:
                self.write(SW, self.read(SW) & ~0x3800 | top << 11)
                self.write(TAG, sum(3 << (2*i) for i in range(8) if empty >> i & 1))
        self.calls.append(call)
        self.write(GPR[0], self.rets[n % 8])
        if timestamp_next is not None:
            self.write(GPR[2], self.rets[(n+1) % 8])
            self.write(IP, timestamp_next)
            return
        self.write(GPR[2], self.rets[(n+1) % 8] ^ 0x13579bdf)
        self.write(GPR[1], self.rets[(n+2) % 8] ^ 0x2468ace0)
        self.write(FLAGS, self.read(FLAGS) & ~0x8d5)
        self.write(ESP, (regs[4] + 4 + purge) & MASK)
        self.write(IP, stack[0])
        self.previous = None  # Consume the site script. The mock still counts as a predecessor.

    def request(self, buf):
        self.probe.stdin.write(buf)
        self.probe.stdin.flush()
        out = self.probe.stdout.read(120)
        if len(out) != 120:
            raise ValueError("unsupported probe instruction")
        return out

    def sse(self, addr, size, op):
        # Unicorn chooses the wrong NaN payload for some pairs. Ask the
        # same hardware probe for both packed and scalar arithmetic.
        r = next(ENGINE.disasm(bytes(self.u.mem_read(addr, size)), addr, 1))
        _, src = r.operands
        reg = XMM + (r.modrm >> 3 & 7)
        buf = bytearray(120)
        buf[:16] = self.read(reg).to_bytes(16, "little")
        if src.type == cs.CS_OP_REG:
            buf[16:32] = self.read(XMM + (r.modrm & 7)).to_bytes(16, "little")
        else:
            buf[16:16+src.size] = self.u.mem_read(self.address(r, src.mem), src.size)
        buf[118] = op
        width = 4 if r.mnemonic.endswith("ss") else 16
        buf[:width] = self.request(buf)[:width]
        self.write(reg, int.from_bytes(buf[:16], "little"))
        self.write(IP, addr + size)

    def address(self, r, m):
        def reg(k):
            return self.read(getattr(x, "UC_X86_REG_" + r.reg_name(k).upper())) if k else 0
        fs = self.fs if r.reg_name(m.segment) == "fs" else 0
        return (reg(m.base) + reg(m.index)*m.scale + m.disp + fs) & MASK

    def x87(self, addr, size):
        r = next(ENGINE.disasm(bytes(self.u.mem_read(addr, size)), addr, 1))
        op, mod = r.opcode[0], r.modrm
        top = (self.read(SW) >> 11) & 7
        buf = bytearray(120)
        struct.pack_into("<H2xH2xH", buf, 0, self.read(CW), self.read(SW), self.read(TAG))
        for i in range(8):
            struct.pack_into("<QH", buf, 28+10*i, *self.read(FP + ((top+i) & 7)))
        image = r.mnemonic in ("frstor", "fnsave")
        if mod < 192 and not image:
            o = r.operands[0]
            if o.type != cs.CS_OP_MEM or o.size not in (2, 4, 8, 10):
                raise ValueError("unexpected x87 memory operand")
            ptr = self.address(r, o.mem)
            buf[108:108+o.size] = self.u.mem_read(ptr, o.size)
            mod = mod & 56 | 1
        struct.pack_into("<H", buf, 118, op*256+mod)
        out = raw_segments.environment(self, r, buf) if image else self.request(buf)
        cw, sw, tag = struct.unpack_from("<H2xH2xH", out)
        self.write(CW, cw)
        self.write(SW, sw)
        for i in range(8):
            self.write(FP + (((sw >> 11)+i) & 7), struct.unpack_from("<QH", out, 28+10*i))
        self.write(TAG, tag)
        if mod < 192 and not image and r.mnemonic.startswith(("fst", "fist", "fnst", "fbst")):
            self.u.mem_write(ptr, out[108:108+o.size])
            self.store(self.u, None, ptr, o.size, None, None)
        if (op, mod) == (0xdf, 0xe0):
            self.write(GPR[0], self.read(GPR[0]) & 0xffff0000 | sw)
        if op in (0xdb, 0xdf) and 0xe8 <= mod <= 0xf7:
            self.write(FLAGS, self.read(FLAGS) & ~0x8d5 | (out[118] & 0x45))
        self.write(IP, addr + size)

    def retire(self):
        if self.high_word:
            self.u.mem_write(*self.high_word)
            self.high_word = None
        for reg in self.pending_mm:
            self.write(reg, (self.read(reg)[0], 0xffff))
        self.pending_mm = ()

    def step(self, u, addr, size, data):
        self.retire()
        if self.previous in self.sites or (self.steps and addr in self.direct):
            u.emu_stop()
            return
        self.steps += 1
        if not self.base <= addr <= self.base + len(self.image) - size:
            raise ValueError("image escape at %08x" % addr)
        if self.steps > STEP_LIMIT:
            raise Inconclusive("step budget exhausted")
        self.previous = addr
        raw = self.image[addr-self.base:addr-self.base+size].lstrip(b"\x26\x2e\x36\x3e\x64\x65")
        if raw in raw_segments.PUSH:
            p = self.read(ESP) - 2
            self.high_word = p, bytes(u.mem_read(p, 2))
        if raw in (b"\xcd\x2e", b"\x0f\x34", b"\x0f\x05"):
            if addr not in self.sites:
                raise ValueError("unscripted syscall")
            sp = (self.read(ESP) - 4) & MASK
            self.write(ESP, sp)
            u.mem_write(sp, struct.pack("<I", addr + size))
            self.store(u, None, sp, 4, None, None)
            self.mock(self.read(GPR[0]), *self.sites[addr])
            return
        if addr in self.sites and not (raw[0] == 0xff and (raw[1] >> 3 & 7) in (2, 4)):
            raise ValueError("S record is not an indirect transfer")
        if raw == b"\x0f\x31":
            return self.mock(0xf0000031, 0, 0, timestamp_next=addr + size)
        if self.fp and raw.startswith(b"\x0f"):
            self.pending_mm = mm_writes(raw)
        raw = raw.removeprefix(b"\x66") if raw[:2] == b"\x66\xdd" else raw
        if self.fp and 0xd8 <= raw[0] <= 0xdf and not self.probe:
            raise Inconclusive("x87 status requires an x86 MSVC hardware probe")
        if self.probe and (self.fp or self.xmm):
            if self.fp and raw and 0xd8 <= raw[0] <= 0xdf:
                self.x87(addr, size)
            elif self.xmm:
                raw = raw.removeprefix(b"\xf3")
                if raw[:1] == b"\x0f" and raw[1] in (0x58, 0x59, 0x5c, 0x5e):
                    self.sse(addr, size, raw[1])

    def execute(self, entry, direct, sites, *inputs):
        self.direct, self.sites, pc = direct, sites, entry
        self.reset(*inputs)
        while True:
            try:
                self.u.emu_start(pc, END)
            except uc.UcError as exc:
                if exc.errno != uc.UC_ERR_FETCH_UNMAPPED:
                    raise
            self.retire()
            pc = self.read(IP)
            if self.previous in sites:
                self.mock(pc, *sites[self.previous])
            elif pc == END:
                break
            elif pc in direct:
                self.mock(pc, *direct[pc])
            else:
                raise ValueError("image escape at %08x" % pc)
            pc = self.read(IP)
            if pc == END:
                break
        out = dict(ok=True, regs=words(self.read(r) for r in GPR), flags=self.read(FLAGS), calls=self.calls,
                   w={a: self.u.mem_read(a, 1)[0] for a in self.writes}, x=None)
        if self.fp:
            _, empty, vals = self.fstate()
            out["y"] = ["%04x" % self.read(CW), "%04x" % self.read(SW), "%02x" % empty, *vals]
        if self.xmm:
            lanes = [self.read(XMM+i) for i in range(8)]
            out["x"] = words([v >> j & MASK for v in lanes for j in (0, 32, 64, 96)] + [self.read(x.UC_X86_REG_MXCSR)])
        return out

    def check(self, addr, limit=None):
        folder = self.root / "harness" / addr
        expected = slice_compare.parse(folder / "expected.txt")[addr]["v"]
        rows = list(vectors((folder / "vectors.txt").read_text().splitlines()))
        jobs = dict(rows)
        if len(rows) != len(jobs):
            raise ValueError("duplicate vector ID")
        if jobs.keys() != expected.keys() or any(j[0] != int(addr, 16) for j in jobs.values()):
            raise ValueError("vector IDs or entry disagree")
        if any(int(c[0], 16) - 0xf0000000 in TRANS for e in expected.values() for c in e.get("calls", ())):
            return 0, "mocked"
        ids = [i for i, e in expected.items() if e["ok"]]
        if limit and len(ids) > limit:
            ids = random.Random(int(addr, 16)).sample(ids, limit)
        if not ids:
            raise ValueError("no valid expected vectors")
        for n, i in enumerate(ids, 1):
            try:
                got = self.execute(*jobs[i])
                err = slice_compare.diff(expected[i], got)
                if (expected[i]["x"] is None) != (got["x"] is None):
                    err = "XMM state missing"
            except Inconclusive as exc:
                raise Inconclusive("vector %d: %s" % (i, exc)) from exc
            except (uc.UcError, ValueError, StopIteration) as exc:
                err = str(exc) or type(exc).__name__
            if err:
                return n, "vector %d: %s" % (i, err)
        return len(ids), None


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("root", type=pathlib.Path)
    ap.add_argument("addresses", nargs="*")
    ap.add_argument("--sample", type=int)
    ap.add_argument("--vectors", type=int, help="limit valid vectors per function, deterministic")
    ap.add_argument("--hardware-x87", action="store_true", help="use an x86 MSVC prompt for exact status bits")
    args = ap.parse_args()
    use_probe = args.hardware_x87 or os.getenv("VSCMD_ARG_TGT_ARCH") == "x86"
    with hardware() if use_probe else contextlib.nullcontext() as probe:
        return run(args, probe)


def run(args, probe):
    start = time.monotonic()
    oracle = Oracle(args.root, probe)
    addrs = sample(args.root, args.sample) if args.sample else args.addresses
    total = failed = excluded = inconclusive = 0
    for addr in addrs:
        try:
            count, err = oracle.check(addr, args.vectors)
        except Inconclusive as exc:
            inconclusive += 1
            print(addr, "inconclusive", exc)
            continue
        except (OSError, KeyError, ValueError) as exc:
            count, err = 0, str(exc)
        total += count
        if err == "mocked":
            excluded += 1
        elif err is not None:
            failed += 1
            print(addr, err)
    print("raw_x86_oracle: %d functions, %d vectors, %d mocked, %d inconclusive, %d failed, %.2fs" %
          (len(addrs), total, excluded, inconclusive, failed, time.monotonic() - start))
    return int(bool(failed or inconclusive) or not total)


if __name__ == "__main__":
    sys.exit(main())
