"""A function's instructions, found by following its flow inside its known bounds. Leaving them is a tail call."""
from .decode import decode

CALLS = ("jal", "jalr", "bltzal", "bgezal", "bltzall", "bgezall")
STOPS = ("break", "syscall", "eret")
LARGEST = 1024      # entries


def unconditional(ins):
    return ins.name == "j" or ins.name == "beq" and ins.s == ins.t


def successors(ins):
    """Addresses this instruction can go to, its delay slot aside. A register jump's are not here."""
    if not ins.control:
        return [] if ins.name in STOPS else [ins.pc + 4]
    if ins.name == "jr":
        return []
    if ins.name in CALLS:
        return [ins.pc + 8]
    if unconditional(ins):
        return [ins.dest]
    return [ins.dest, ins.pc + 8]


def immediate_dominators(edges, entry):
    """Cooper-Harvey-Kennedy on reachable vertices. The entry dominates itself."""
    post, seen, preds = [], {entry}, {entry: []}
    stack = [(entry, iter(edges[entry]))]
    while stack:
        node, children = stack[-1]
        for child in children:
            preds.setdefault(child, []).append(node)
            if child not in seen:
                seen.add(child)
                stack.append((child, iter(edges[child])))
                break
        else:
            post.append(node)
            stack.pop()

    order = post[::-1]
    rank = {v: i for i, v in enumerate(order)}
    idom = {entry: entry}
    changed = True
    while changed:
        changed = False
        for v in order[1:]:
            # The DFS parent is already known. Include back edges as their sources become known.
            known = (p for p in preds[v] if p in idom)
            parent = next(known)
            for other in known:
                while parent != other:
                    if rank[parent] > rank[other]:
                        parent = idom[parent]
                    else:
                        other = idom[other]
            if idom.get(v) != parent:
                idom[v] = parent
                changed = True
    return idom


def discover(image, start, end, tails=False):
    """({pc: instruction}, {pc of a jump through a table: its targets}) of the function in [start, end).
    tails: take every `j` as leaving the function (both compilers branch inside one), and go on past a syscall."""
    nodes, tables, todo, edges, indirect = {}, {}, [start], {}, []
    while todo:
        # Finish direct discovery before reasoning about any indirect jump.
        while todo:
            pc = todo.pop()
            if pc in edges or not start <= pc < end:
                continue
            ins = nodes[pc] = decode(image.word(pc), pc)
            dests = successors(ins)
            if ins.name in CALLS and ins.likely:
                dests = [pc + 8, pc + 8]  # only the taken path executes the slot
            if tails and ins.name == "j":
                dests = []
            if tails and ins.name == "syscall":
                dests = [pc + 4]
            if ins.control:
                if pc + 4 >= end:
                    raise ValueError("delay slot outside the function")
                slot = nodes[pc+4] = decode(image.word(pc+4), pc+4)
                if slot.control:
                    raise ValueError("branch in a delay slot")
            if ins.name == "jr" and ins.s != 31:
                indirect.append(pc)
            # Normal slots run once before either outcome. A likely slot runs
            # only on the taken edge. A direct entry at pc+4 is a separate vertex.
            source = pc
            if ins.control and not ins.likely:
                source = (pc, None)
                edges[pc] = [source]
            edges[source] = []
            for i, dest in enumerate(dests):
                if not start <= dest < end:
                    continue
                todo.append(dest)
                if len(dests) == 2 or ins.likely:
                    outcome = (pc, i == 0)
                    edges[source].append(outcome)
                    edges[outcome] = [dest]
                else:
                    edges[source].append(dest)

        if not indirect:
            break
        origins = Origins(nodes, edges, start)
        # Adding a case may bypass a previous guard, even if the case was already reachable.
        for pc in indirect:
            targets = jump_table(image, pc, nodes[pc].s, start, end, origins)
            if pc in tables:
                if targets != tables[pc]:
                    raise ValueError("unsupported instruction jr (inconsistent jump table)")
            elif targets:
                tables[pc] = targets
                edges[pc, None] = targets
                todo += targets
    return dict(sorted(nodes.items())), tables


def written(ins):
    """The general register an instruction sets, 0 for none or for one this search need not know."""
    if ins.name in CALLS:
        return ins.d if ins.name == "jalr" else 31
    op = ins.word >> 26
    if op == 0:
        return ins.d
    if 8 <= op <= 15 or op in (24, 25, 26, 27, 30) or 32 <= op <= 39 or op == 55:
        return ins.t
    if op == 28:
        return ins.d
    return ins.t if op in (16, 17, 18) and ins.s in (0, 1, 2) else 0


class Origins:
    """Trace dominating definitions, stopping at joins where a path can change the register."""

    def __init__(self, nodes, edges, start):
        self.nodes, self.start = nodes, start
        self.idom = immediate_dominators(edges, start)
        self.preds = {v: [] for v in edges}
        for v, children in edges.items():
            for child in children:
                self.preds[child].append(v)
        self.cache = {}

    def writer(self, point, reg):
        if isinstance(point, tuple):
            pc, taken = point
            branch = self.nodes[pc]
            if branch.name in CALLS and (1 <= reg <= 15 or reg in (24, 25)):
                return branch  # caller-saved, unknown after the slot
            if taken is not None and not (branch.likely and taken):
                return None
            ins = self.nodes[pc+4]
        else:
            ins = self.nodes[point]
        return ins if reg and written(ins) == reg else None

    def definition(self, reg, point):
        """(definition, location) or an opaque value at entry or a merge (including loop headers)."""
        while point != self.start:
            parent = self.idom[point]
            # A dominating write alone isn't sufficient. Check every path since parent,
            # including back edges, for intervening writes before inheriting its value.
            if len(self.preds[point]) > 1:
                seen, todo = {parent}, self.preds[point].copy()
                while todo:
                    v = todo.pop()
                    if v in seen:
                        continue
                    seen.add(v)
                    if self.writer(v, reg):
                        return None, point
                    todo.extend(self.preds[v])
            ins = self.writer(parent, reg)
            if ins:
                return ins, parent
            point = parent
        return None, self.start

    def value(self, reg, point, depth=0):
        if reg == 0:
            return ("const", 0)
        key = reg, point, depth
        if key not in self.cache:
            ins, at = self.definition(reg, point)
            if ins is None:
                value = ("input", reg, at)
            elif depth >= 16 or ins.name in CALLS:
                value = ("reg", reg, at)
            else:
                value = self.meaning(ins, at, depth + 1)
            self.cache[key] = value
        return self.cache[key]

    def meaning(self, ins, pc, depth):
        name = ins.name
        if name == "lui":
            return ("const", ins.imm << 16 & 0xffffffff)
        if name == "ori":
            before = self.value(ins.s, pc, depth)
            if before[0] == "const":
                return ("const", before[1] | (ins.imm & 0xffff))
        if name in ("addiu", "daddiu"):
            return total(self.value(ins.s, pc, depth), ("const", ins.imm))
        if name in ("addu", "daddu") or name == "or" and not (ins.s and ins.t):
            return total(self.value(ins.s, pc, depth), self.value(ins.t, pc, depth))
        if name in ("sll", "dsll") and ins.h == 2:
            return ("times4", self.value(ins.t, pc, depth))
        if name == "dsll32" and not ins.h:
            return ("upper", self.value(ins.t, pc, depth))
        if name == "dsra32" and not ins.h:         # with that shift: a 64-bit index made a word again
            before = self.value(ins.t, pc, depth)
            return before[1] if before[0] == "upper" else ("reg", ins.d, pc)
        if name == "lw":
            return ("load", total(self.value(ins.s, pc, depth), ("const", ins.imm)), pc)
        return ("reg", written(ins), pc)

    def predicate(self, reg, point, index):
        """All paths must test the same unchanged index against the same limit.

        Compilers sometimes repeat sltiu in several incoming delay slots. Walk
        back to the first predicate write on each path, stopping at the entry.
        """
        tests, seen, todo = set(), set(), [point]
        while todo:
            v = todo.pop()
            if v in seen:
                continue
            if v == self.start:
                return None
            seen.add(v)
            for p in self.preds[v]:
                ins = self.writer(p, reg)
                if not ins:
                    todo.append(p)
                elif ins.name == "sltiu" and 0 < ins.imm <= LARGEST:
                    tests.add((ins.s, ins.imm))
                else:
                    return None
        if len(tests) == 1:
            source, limit = tests.pop()
            if source != reg and not any(self.writer(v, source) for v in seen if v != point):
                if self.value(source, point) == index:
                    return limit
        return None

    def limit(self, pc, index):
        """Find a dominating in-range edge whose predicate still holds the matching sltiu."""
        while pc != self.start:
            pc = self.idom[pc]
            if not isinstance(pc, tuple):
                continue
            at, taken = pc
            branch = self.nodes[at]
            if taken is None or branch.name not in (("bne", "bnel") if taken else ("beq", "beql")):
                continue
            if bool(branch.s) == bool(branch.t):
                continue
            bound = self.predicate(branch.s or branch.t, at, index)
            if bound:
                return bound
        raise ValueError("unsupported instruction jr (jump table without a limit)")


def total(a, b):
    if a == ("const", 0):
        return b
    if b == ("const", 0):
        return a
    if a[0] == b[0] == "const":
        return ("const", a[1] + b[1] & 0xffffffff)
    if b[0] == "const":
        a, b = b, a
    if a[0] == "const" and b[0] == "sum":
        return ("sum", a[1] + b[1] & 0xffffffff, b[2])
    return ("sum", a[1], b) if a[0] == "const" else ("sum", 0, ("both", a, b))


def jump_table(image, pc, reg, start, end, origins):
    """Targets of a guarded jump through table[index], or None for a pointer tail call."""
    where = origins.value(reg, pc)
    if where[0] != "load" or where[1][0] != "sum" or where[1][2][0] != "times4":
        return None
    base, index = where[1][1], where[1][2][1]
    limit = origins.limit(pc, index)
    targets = [image.word(base + 4*k) for k in range(limit)]
    if any(t % 4 or not start <= t < end for t in targets):
        raise ValueError("unsupported instruction jr (jump table leaves the function)")
    return sorted(set(targets))
