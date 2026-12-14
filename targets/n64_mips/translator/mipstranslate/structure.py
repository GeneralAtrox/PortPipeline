"""Form straight-line regions with explicit joins, including entries inside slots."""


def blocks(nodes):
    heads = {min(nodes)}
    for i in nodes.values():
        if i.control:
            if i.dest in nodes:
                heads.add(i.dest)
            if i.pc+8 in nodes:
                heads.add(i.pc+8)
    for head in sorted(heads):
        block = []
        pc = head
        while pc in nodes:
            ins = nodes[pc]
            block.append(ins)
            pc += 4
            if ins.control or pc in heads or ins.name in ("break","syscall","eret"):
                break
        yield head, block
