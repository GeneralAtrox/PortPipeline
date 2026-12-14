"""Follow direct edges, retaining independently reachable delay instructions."""
from .decode import decode


def word_at(image, base, pc):
    index = pc - base
    if index < 0 or index+4 > len(image) or index % 4:
        raise ValueError(f"unmapped code at {pc:08x}")
    return int.from_bytes(image[index:index+4], "big")


def discover(image, base, start, limit=512):
    nodes, seen, todo = {}, set(), [start]
    while todo:
        pc = todo.pop()
        if pc in seen:
            continue
        if pc < start or pc >= start + 4*limit:
            raise ValueError("external branch or function exceeds window")
        seen.add(pc)
        ins = nodes[pc] = decode(word_at(image, base, pc), pc)
        if ins.control:
            slot = nodes[pc+4] = decode(word_at(image,base,pc+4),pc+4)
            if slot.control:
                raise ValueError("unpredictable nested branch")
            if ins.name == "jr":
                if ins.s != 31:
                    raise ValueError("unresolved indirect jump")
                continue
            if ins.name not in ("jal","jalr","bltzal","bgezal","bltzall","bgezall"):
                todo.append(ins.dest)
            if ins.name == "j" or ins.name == "beq" and ins.s == ins.t:
                continue
        elif ins.name in ("eret","break","syscall"):
            continue
        todo.append(pc + (8 if ins.control else 4))
    return dict(sorted(nodes.items()))


def starts(image, base):
    for off in range(0, len(image)-3, 4):
        word = int.from_bytes(image[off:off+4],"big")
        if word >> 26 == 3:
            addr = (base+off+4) & 0xf0000000 | (word & 0x3ffffff) << 2
            if base <= addr < base + len(image):
                yield addr
