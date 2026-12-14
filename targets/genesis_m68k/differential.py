"""Single-step compiled Genesis cases against an external Musashi 68000."""
import ctypes as ct
from collections import Counter
from build import build, CartInsn
from equivalence import State
from translate import decode
import random

reference = ct.CDLL("./reference.dll").reference
Image = ct.c_ubyte * 65536


def setup(raw, pc=0x1000):
    image = Image()
    for vec in range(2, 48):
        image[4*vec:4*vec+4] = (0x2000+vec*4).to_bytes(4, "big")
    image[pc:pc+len(raw)] = raw
    state = State()
    state.pc, state.sr, state.sp = pc, 0x2000, 0xff7000
    for j in range(8):
        state.r[j+8] = 0xff8000+j*256
    return state, image


def classify(raw):
    s, image = setup(raw)
    reference(ct.byref(s), image)
    return ("vector"+str((s.pc-0x2000)//4) if 0x2008 <= s.pc < 0x20c0
            else "step"+str(s.pc-0x1000))


def survey(folder):
    from translate import discover
    from pathlib import Path
    import json
    import hashlib
    import re
    import sys
    audit = Counter()

    def check(reason, raw):
        audit[reason, classify(raw)] += 1

    for path in sorted(Path(folder).rglob("*.md")):
        data = path.read_bytes()
        counts, rejected = discover(data, audit=check)
        title = re.split(r" \(", path.stem)[0].casefold()
        print(json.dumps([path.name, title, hashlib.sha256(data).hexdigest(), counts, rejected]))
    print(audit, file=sys.stderr)


def division_cycles(name, flags, measured):
    # Musashi 313ebf1 charges fixed DIV costs and replaces the whole
    # instruction on a zero divisor. Check these too, then use the 68000
    # restoring algorithm for the variable portion (WinUAE newcpu_common).
    if name == "zero":
        assert measured == 38
        return 38 + 4  # (An)+ read
    if name == "overflow":
        assert measured == 140
        return 10
    if name == "divs":
        assert measured == 158
        q = (flags * 201) // 4
        return (126 if flags else 120) + 2 * (15 - (q >> 1).bit_count())
    if name == "divu":
        assert measured == 144
        dividend = flags * 2000
        # The small positive divisor never generates a shift carry.
        return 4 + 136 - 2 * ((dividend // 3) >> 1).bit_count()
    return measured


def compare():
    rng = random.Random(68000)
    ops = {
        "trap": "4e43", "rtr": "4e77", "stop": "4e722700",
        "abcd": "c101", "sbcd": "8101", "sbcd_mem": "8109", "divs": "81c1",
        "postinc": "3018", "predec": "3120", "disp": "3028fffe",
        "indexed": "303010fe", "stack_byte": "1ec0",
        "movep_in": "0708fffd", "movep_out": "05880003",
        "movep_long_in": "03480001", "movep_long_out": "01c8ffff",
        "from_sr": "40d0", "to_ccr": "44d0", "to_sr": "46fc2715",
        "ori_sr": "007c0705", "andi_sr": "027cfff0", "eori_sr": "0a7c001f",
        "divu": "80d0", "overflow": "80c1", "zero": "80d8",
        "illegal": "4afc", "rte": "4e73", "privilege": "46d8",
        "user_rte": "4e73", "user_ori": "007c0700",
        "brief_not": "46726565", "brief_move": "15865f17",
        "ori_ccr": "003cffef", "andi_ccr": "023cffef",
        "btst": "08006100", "btst_high": "08003238",
        "user_andi_ccr": "023c8015", "user_ori_ccr": "003cfe0a",
        "btst_d7": "0807ffff",
        "mulu": "c0c2", "muls": "c1c2", "shift": "e180", "reg_shift": "e3a0",
        "lea_index": "43f01002", "pea": "4850", "jmp": "4ed0", "jsr": "4eb900001020",
        "movem_load": "4cdf0003", "movem_save": "48e7c000", "sne": "56c0",
        "addq": "5280", "cmpa": "b1c1", "neg": "4480", "exg": "c141",
        "dbf": "51c8fffc", "bne": "6604", "rts": "4e75",
    }
    for raw in ("003cff", "023cff", "080061", "0808ff00", "0a3cff00"):
        if decode(bytes.fromhex(raw), 0)[1]:
            raise AssertionError(raw)
    cases = []
    for i, raw in enumerate(ops.values()):
        pc = 0x1000+i*16
        data = bytes(pc)+bytes.fromhex(raw)
        ins = CartInsn(data, pc)
        if ins.op in (0x003c, 0x023c) or ins.op & 0xfff8 == 0x0800:
            item, _ = decode(data, pc)
            if not item or item[1] != ins.length or ins.length != 4:
                raise AssertionError(raw)
        cases.append(ins)
    build(cases, "memory.dll", True)
    dll = ct.CDLL("./memory.dll")
    probe = dll.probe_memory
    raw_clock_differences = Counter()
    errors = Counter()
    for i, (name, raw) in enumerate(ops.items()):
        for flags in range(32):
            s, image = setup(bytes.fromhex(raw), 0x1000+i*16)
            s.sr = flags if name.startswith("user") or name == "privilege" else 0x2000 | flags
            image[0x7000:0x9000] = rng.randbytes(8192)
            for j in range(8):
                s.r[j] = rng.getrandbits(32)
            s.r[1] = 4
            s.r[5], s.r[6] = 2, 3
            if name in ("abcd", "sbcd"):
                s.r[0], s.r[1] = 0x55, 0x45
            if name == "sbcd_mem":
                image[0x7fff], image[0x80ff] = 0x55, 0x45
            if name == "divs":
                s.r[0] = (-flags*201) & 0xffffffff
            if name == "divu":
                s.r[0] = flags*2000
                image[0x8000:0x8002] = bytes.fromhex("0003")
            if name == "overflow":
                s.r[0] = 0xffffffff
            if name == "zero":
                image[0x8000:0x8002] = bytes(2)
            if name in ("rte", "rtr"):
                image[0x8700:0x8706] = bytes.fromhex("001500001234")
            expected = State.from_buffer_copy(s)
            memory = Image.from_buffer_copy(image)
            fallback = State.from_buffer_copy(s)
            bus = Image.from_buffer_copy(image)
            dll.probe_fallback(ct.byref(fallback), bus)
            reference(ct.byref(expected), memory)
            if not probe(ct.byref(s), image):
                raise AssertionError(name)
            if bytes(fallback) != bytes(s) or bytes(bus) != bytes(image):
                raise AssertionError((name, flags, "interpreter mismatch", fallback.cycles, s.cycles))
            # DIVU overflow leaves N/Z undefined.
            mask = 0xffff ^ (12 if name == "overflow" else 0)
            if name == "overflow":
                # M68000PRM DIVU: C always clears. Musashi preserves C on
                # overflow. Check C explicitly against the architectural rule.
                assert not s.sr & 1
                expected.sr &= ~1
            if name in ("abcd", "sbcd", "sbcd_mem"):
                mask &= ~10  # undefined N and V
            if name == "stop":
                assert s.rest == 256  # stopped byte after IPL
            if s.cycles != expected.cycles:
                raw_clock_differences[name] += 1
            clocks = division_cycles(name, flags, expected.cycles)
            if name == "muls":
                # Musashi stops when y becomes zero, before the final
                # transition back to zero in positive nonzero operands.
                src = s.r[2] & 65535
                clocks = 38 + 2 * ((src ^ (src << 1)) & 65535).bit_count()
                assert expected.cycles == clocks - 2 * (0 < src < 32768)
            if (s.cycles != clocks or list(s.r) != list(expected.r) or s.pc != expected.pc or s.sp != expected.sp
                    or (s.sr ^ expected.sr) & mask or bytes(memory) != bytes(image)):
                if not errors[name]:
                    print(name, flags, s.cycles, clocks, hex(s.pc), hex(expected.pc), hex(s.sr), hex(expected.sr),
                          [(hex(a), hex(b)) for a,b in zip(s.r,expected.r) if a!=b],
                          hex(s.sp), hex(expected.sp), bytes(memory)==bytes(image))
                errors[name] += 1
    print("raw Musashi cycle differences", raw_clock_differences)
    print(len(ops)*32, "comparisons", errors)
    if errors:
        raise SystemExit(1)


if __name__ == "__main__":
    import sys
    if len(sys.argv) > 1:
        survey(sys.argv[1])
    else:
        compare()
