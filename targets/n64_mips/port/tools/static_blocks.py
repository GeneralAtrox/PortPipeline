"""Translate observed code and guard each entry against overlay replacement.
Nearest existing: mipstranslate/emit_port.py - assumes guest calls nest on the host stack.
"""
import collections
import struct
import sys
from pathlib import Path
from build_host import compile_in

target = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(target / "translator"))
from mipstranslate import decode, delayslot, emit_judge


def cop1_guard(word, delay=False):
    if word >> 26 not in (17, 49, 53, 57, 61):
        return ""
    fault = "c->pc+=4; exception(c,11,1); return 2;" if delay else "exception(c,11,0); return 1;"
    return "if (!(c->cp[12]&0x20000000)) { " + fault + " } "


def body(i, slot):
    pc = i.pc
    if not i.control:
        stmt = emit_judge.lower(i).replace("return;", "return 1;")
        if i.name == "eret":
            return stmt
        stmt += " if (!c->fault) c->pc+=4;"
        return cop1_guard(i.word) + stmt + " return 1;"
    # The delay word is part of this entry, including when it is also a jump target.
    if slot is None and not i.likely:
        return "return 0;"
    test = f"if (be32(p+4)!=0x{slot:08x}u) return 0;" if slot is not None else "return 0;"
    stmt = emit_judge.lower(decode.decode(slot, pc+4)) if slot is not None else ""
    def edge(dest):
        return f"c->pc=0x{dest:x}u; return 2;"
    if stmt:
        # Delay exceptions report the branch PC and Cause.BD, before transferring.
        stmt = stmt.replace("return;", "") + " if (c->fault) { c->pc+=4; exception(c,c->fault,1); return 2; }"
        stmt = cop1_guard(slot, True) + stmt
    lines = delayslot.transfer(i, stmt, edge, lambda v: f"c->pc={v}; return 2;")
    # The port transfers to the guest callee and dispatches its return
    # separately. The judge's inline call continuation is unreachable here.
    if i.name in ("jal", "jalr") and lines[-1] == edge(pc+8):
        lines.pop()
    if i.likely:
        if slot is None:
            lines = lines[:1]
        lines.insert(1, f"if (!taken) {{ c->pc+=8; return 1; }} {test}")
    else:
        lines.insert(0, test)
    return cop1_guard(i.word) + " ".join(lines).replace("target; return;", "target; return 2;")


def generate(profiles, out):
    folder = out / "native"
    folder.mkdir(exist_ok=True)
    pages = collections.defaultdict(list)
    code = collections.defaultdict(set)
    for profile in profiles:
        for pc, word in struct.iter_unpack("<II", Path(profile).read_bytes()):
            code[pc].add(word)
    for pc in sorted(code):
        # TLB overlays may share a dispatch index with direct-mapped code.
        # The generated switch still selects by full virtual PC.
        pages[(pc >> 9) & 16383].append(pc)
    units = []
    table = ['#include "n64.h"']
    entries = []
    group = []
    for page, insns in sorted(pages.items()):
        name = f"block_{page:x}"
        sig = f"u32 {name}(Cpu *c,const u8 *p)"
        table.append(sig+";")
        entries.append(f"    blocks[{page & 16383}]={name};")
        group.append(sig+" { switch (c->pc) {")
        for pc in insns:
            # A level overlay can replace both the instruction and its delay slot.
            actions = []
            for word in sorted(code[pc]):
                ins = decode.decode(word, pc)
                # An annulled slot can be a branch in a different overlay.
                # Only non-control words can serve as live delay slots.
                slots = sorted(s for s in code.get(pc+4, ())
                               if not decode.decode(s, pc+4).control) if ins.control else []
                if len(slots) > 1:
                    choices = [f"if (be32(p+4)==0x{s:x}u) {{ {body(ins, s)} }}"
                               for s in slots]
                    action = " ".join(choices) + " " + body(ins, None)
                else:
                    action = body(ins, slots[0] if slots else None)
                actions.append(f"if (be32(p)==0x{word:x}u) {{ {action} }}")
            group.append(f"case 0x{pc:x}u: " + " ".join(actions) + " return 0;")
        group.append("default: return 0; } }")
        if len(group) >= 260 or page == max(pages):
            src = folder / f"unit{len(units)}.c"
            src.write_text('#include "n64.h"\n' + "\n".join(group))
            units.append(src)
            group.clear()
    index = folder / "index.c"
    (folder / "decls.inc").write_text("\n".join(table))
    (folder / "entries.inc").write_text("\n".join(entries))
    index.write_text('#include "decls.inc"\nvoid install_blocks_cop1(void) {\n#include "entries.inc"\n}\n')
    units.append(index)
    flags = f'/nologo /std:c11 /O2 /fp:strict /W4 /WX /MP4 /c /I"{target / "runtime"}" /I"{target / "port/runtime"}"'
    (folder / "units.rsp").write_text("\n".join(src.name for src in units))
    (folder / "objects.rsp").write_text("\n".join(src.stem+".obj" for src in units))
    compile_in(folder, ["cl " + flags + " @units.rsp", "lib /nologo /out:guest.lib @objects.rsp"])


if __name__ == "__main__":
    generate(sys.argv[2:], Path(sys.argv[1]).resolve())
