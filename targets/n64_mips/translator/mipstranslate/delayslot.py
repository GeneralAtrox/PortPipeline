"""Capture branch operands before link and slot effects. Normal slot entries use their own block."""
from .ir import reg, literal


def transfer(i, slot, edge, call, timed=False):
    name, a, b = i.name, reg(i.s), reg(i.t)
    link = i.d if name == "jalr" else 31 if name in ("jal","bltzal","bgezal","bltzall","bgezall") else 0
    direct = i.dest is not None
    conditional = name.startswith("b")
    target = f"0x{i.dest:x}u" if direct else "target"
    lines = []
    if not direct:
        lines.append(f"u32 target = (u32){a};")
    if conditional:
        if name.startswith("bc1"):
            cond = f"(c->fcsr & 0x800000u) {'!=' if i.t&1 else '=='} 0"
        elif name.startswith(("beq","bne")):
            cond = f"{a} {'==' if name.startswith('beq') else '!='} {b}"
        else:
            op = {"bgez":">=", "bltz":"<", "bgtz":">", "blez":"<="}[name[:4]]
            cond = f"(s64){a} {op} 0"
        lines.append(f"int taken = {cond};")
    if link:
        address = ((i.pc + 8 + 0x80000000) & 0xffffffff) - 0x80000000
        lines.append(f"{reg(link)} = {literal(address)};")
    if timed:
        lines.append("tc_tick(c);")
        slot += " tc_tick(c);"
    if slot:
        lines.append(f"if (taken) {{ {slot} }}" if i.likely else slot)
    if link:
        action = call(target)
    elif direct:
        action = edge(i.dest)
    else:
        action = "c->pc = target; return;"
    lines.append(f"if (taken) {{ {action} }}" if conditional else action)
    if conditional or link:
        lines.append(edge(i.pc+8))
    return lines
