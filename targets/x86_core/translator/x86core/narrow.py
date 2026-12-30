"""Unsigned byte/word comparisons which bound a zero-extended 32-bit index."""
from .jtable import _effect


def narrow(op, chain):
    """Contiguous predecessors, nearest first. Return count and proof length."""
    if len(chain) < 3 or len(op) != 6 or op[1] is not None or op[2] is None or op[3] != 4:
        return None
    index = ("r", op[2], 32)
    branch, middle, earlier = chain[:3]
    # REPNE decrements full ECX at least once for nonzero initial
    # counts. A miss and a match on the final word both select slot 0.
    if (index == ("r", 1, 32) and branch.mn == "scas" and not branch.addr16 and branch.ops == (16, 0xf2)
            and middle.mn == "mov" and middle.ops[0] == ("r", 7, 32) and middle.ops[1][0] == "i"
            and earlier.mn == "mov" and earlier.ops[0] == index and earlier.ops[1][0] == "i"):
        return max(1, earlier.ops[1][1]), 3
    if branch.mn not in ("ja", "jae") or branch.ops[0][1] == branch.addr + branch.size:
        return None
    if middle.mn == "movzx" and middle.ops[0] == index and middle.ops[1][0] == "r":
        # CMP AL, N / MOVZX EAX, AL / JA
        cmp, source, size = earlier, middle.ops[1], 3
    elif (len(chain) >= 4 and middle.mn == "mov" and middle.ops[1] == index
          and middle.ops[0][0] == "r" and middle.ops[0] != index and chain[3].mn == "movzx"
          and chain[3].ops[0] == index):
        # MOVZX ECX, byte / CMP CL, N / MOV EDX, ECX / JA
        src = chain[3].ops[1]
        bits = src[2] if src[0] == "r" else src[5]
        if bits == 8 and index[1] >= 4:
            return None
        cmp, source, size = earlier, ("r", index[1], bits), 4
    else:
        return None
    if cmp.mn == "cmp" and cmp.ops[0] == source and cmp.ops[1][0] == "i":
        return cmp.ops[1][1] + int(branch.mn == "ja"), size


def cached(op, chain):
    """A loop tests the stack byte on each iteration but dispatches on a
    cached copy. Prove the initial load and copies. Back edges can alias the
    stack byte, so require a live register guard on *every* dispatch."""
    if len(chain) < 4 or op[1] is not None or op[2] is None or op[3] != 4:
        return None
    branch, cmp = chain[:2]
    if (branch.mn != "ja" or branch.ops[0][1] == branch.addr+branch.size or cmp.mn != "cmp"
            or cmp.ops[1][0] != "i" or not 0 < cmp.ops[1][1] < 256):
        return None
    slot = cmp.ops[0]
    if len(slot) != 6 or slot[:4] != ("m", 4, None, 1) or slot[5] != 8:
        return None
    track = ("r", op[2], 32)
    for i in chain[2:]:
        if i.mn == "movzx" and i.ops == (track, slot):
            return cmp.ops[1][1] + 1, 2, None
        if i.mn not in ("mov", "xor", "lea", "nop") or _effect(i, 4) != "keep":
            return None
        if i.mn == "mov" and i.ops[0] == track and i.ops[1][0] == "r":
            track = i.ops[1]
        elif _effect(i, track[1]) != "keep":
            return None
        elif i.ops and i.ops[0][0] == "m":
            dst = i.ops[0]
            if (len(dst) != 6 or dst[:4] != slot[:4]
                    or (slot[4]-dst[4]) & 0xffffffff < dst[5]//8):
                return None
