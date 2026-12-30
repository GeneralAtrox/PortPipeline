"""Prove terminal Win32 error calls before decoding inline switch data or SEH handlers."""
import re
import struct

from x86core.decode import decode, Undecodable
from . import cxx

# Candidate sites only. Neither a table reference nor a stack restore proves
# that a call cannot return. Recheck the target by forward descent below.
TABLE = re.compile(rb"\xff\x24[\x85\x8d\x95\x9d\xad\xb5\xbd](....)", re.S)
RESTORE = re.compile(rb"\xe8....\x8b\x65\xe8", re.S)
EPILOGUES = (b"\xc3", b"\xc9\xc3", b"\x5d\xc3", b"\x8b\xe5\x5d\xc3", b"\xe8")


def candidates(buf, base):
    ends = {base + m.start()+5 for m in RESTORE.finditer(buf)}
    for m in TABLE.finditer(buf):
        t, = struct.unpack("<I", m[1])
        for end in range(t-4, t+1):
            if 5 <= end-base <= len(buf) and buf[end-base-5] == 0xe8:
                ends.add(end)
    return ends


def _self_exit(ws, offset):
    # GetCurrentProcess() provides the handle immediately pushed as the
    # first argument of TerminateProcess. No branch may bypass either.
    data = ws.buf[offset:offset+13]
    if len(data) != 13 or data[:2] != b"\xff\x15" or data[6:9] != b"\x50\xff\x15":
        return False
    a, b = struct.unpack("<xxIxxxI", data)
    if not {a, b} <= getattr(ws, "kernel_slots", set()):
        return False
    return (ws.eh_imports.get(a), ws.eh_imports.get(b)) == ("GetCurrentProcess", "TerminateProcess")


def _closed(ws, start, depth):
    # Bounded, acyclic subgraphs only. Treat calls as returning unless a
    # nested terminal summary is available. Reject any unknown exit.
    todo, seen = [start], set()
    fn = getattr(ws, "functions", {}).get(start, {})
    if fn.get("parts"):
        if not fn.get("seh3"):
            return False
        todo.extend(h for _, f, h in fn["seh3"]["scopes"] if f)
    while todo:
        a = todo.pop()
        while a not in seen:
            o = a - ws.base
            if len(seen) >= 96 or not 0 <= o < len(ws.buf):
                return False
            seen.add(a)
            try:
                i = decode(ws.buf, o, a)
            except (IndexError, Undecodable, struct.error):
                return False
            if i.mn in ("int3", "ud2") or (i.mn == "int" and i.ops[0][1] == 0x29):
                break
            if not i.mn or i.stop or i.mn == "ret":
                return False
            if i.mn.startswith(("j", "loop")):
                if i.ops[0][0] != "j" or i.ops[0][1] <= a:
                    return False
                todo.append(i.ops[0][1])
                if i.mn == "jmp":
                    break
            if i.mn == "call":
                if _self_exit(ws, o):
                    break
                if i.ops[0][0] == "j":
                    target = i.ops[0][1]
                    if target == a+i.size:
                        return False
                    if cxx.throws(ws, target) or (depth and ws.buf.startswith(EPILOGUES, o+i.size)
                                                  and _closed(ws, target, depth-1)):
                        break
            a += i.size
    return True


def terminal(ws, target, end):
    if cxx.throws(ws, target):
        return True
    if not hasattr(ws, "_possible_ends"):
        ws._possible_ends = candidates(ws.buf, ws.base)
        ws._closed_calls = {}
    if end not in ws._possible_ends:
        return False
    if target not in ws._closed_calls:
        ws._closed_calls[target] = _closed(ws, target, 2)
    return ws._closed_calls[target]
