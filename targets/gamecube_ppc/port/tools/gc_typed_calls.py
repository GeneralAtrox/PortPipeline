"""Typed calls between translated functions, for gc_nativise.py's direct_call pass.

A translated function gets a second entry, gt_ADDR, that takes the registers its body reads and returns its result. A call
site whose target is known passes them as host arguments instead of filling a TcArgs. runtime/gc_direct_call.h has the
bookkeeping both sides share with tc_call.
"""
import re

FIELD = re.compile(r"a\.([rf]\[[0-7]\]) = ([^;\n]+);")
ORDER = [f"{k}[{i}]" for k in "rf" for i in range(8)]
# Only lower the emitter's contiguous, complete packs. An argument left in 'a' can survive into a later sparse call, so
# lower() proves that every use overwrites it.
PACK = re.compile(r"^(?P<indent> +)(?P<args>(?:a\.[rf]\[[0-7]\] = [^;\n]+;\n(?P=indent)){16})"
                  r"(?P<lhs>r3 = |f1 = |\(void\)|return )tc_call(?P<float>f?)\((?P<target>[^;\n]+), &a\);$", re.M)
# A local or a literal needs no temporary. Anything else is evaluated once, in the pack's order, before the poll.
SIMPLE = re.compile(r"(?:(?:arg_)?[rf]\d+|tc_spe|0x[0-9a-f]+u|\d+u|-?\d+\.\d+)")
# An argument that makes a call of its own or sets a variable stays in the pack.
IMPURE = re.compile(r"\b(?:tc_callf?|gc_call\w*|gc_direct\w*)\(|&a\b|(?<![=!<>])=(?!=)|\+\+|--")
# r14..r31 and f14..f31 at exit are the judge's to compare. In a run only their reload from the stack is left of them.
RELOAD = re.compile(r"^ +tc_xrf?\((?:[3-9]|[12]\d|3[01])u, rd(?:32|f64)\(\(tc_spe [-+] 0x[0-9a-f]+u\)\)\);\n", re.M)
RESULT = {0: "void", 1: "u32", 2: "f64", 3: "u32", 4: "u32"}


def _field(var):
    return f"{var[4]}[{int(var[5:]) - (3 if var[4] == 'r' else 1)}]"


def _var(field):
    return f"arg_{field[0]}{int(field[2]) + (3 if field[0] == 'r' else 1)}"


def _entry_stores(kind, body):
    """What a caller may read back after a callee that leaves it. A register the callee returns is not among them."""
    stores = [("r3", kind in (0, 2) or "tc_lastr()" in body), ("r4", kind != 3 or "tc_lastr4()" in body),
              ("f1", kind in (0, 1, 3) or "tc_lastf()" in body)]
    return [f"gc_last_{reg} = arg_{reg};" for reg, needed in stores if needed] + ["gc_rf2 = arg_f2;"]


def prepare(srcs, targets, native):
    """Split each table thunk gx_ADDR into the typed entry gt_ADDR, which has its frame and return handling, and a thunk
    that calls it. Returns {address: (table index, prototype, argument fields, result kind)}."""
    typed = {}
    for addr in targets.keys() - native.keys():
        text = srcs[addr]
        name = f"fn_{addr:08x}"
        head, sep, thunk = text.partition(f"void gx_{addr:08x}(const TcArgs *a, GcRet *o)\n")
        match = re.search(rf"static \w+ {name}\(u32 tc_spe([^)]*)\)", head)
        kind = re.search(r"^    o->kind = (\d);$", thunk, re.M)
        if not sep or not match or not kind or "tc_inr(12u)" in head:  # r12 comes in the pack
            continue
        params = match[1].split(", ")[1:]
        if not all(re.fullmatch(r"u32 arg_r(?:[3-9]|10)|f64 arg_f[1-8]", p) for p in params):
            continue
        kind, body = int(kind[1]), head[match.end():]
        live = set(re.findall(r"\barg_[rf]\d+\b", body))
        for param in params:
            var = param.split()[1]
            if var in live:
                thunk = thunk.replace("a->" + _field(var), var)
            else:
                thunk = thunk.replace(", a->" + _field(var), "")
        if "a->" in thunk:
            continue
        stores = _entry_stores(kind, body)
        own = [p for p in params if p.split()[1] in live]
        used = {p.split()[1] for p in own} | set(re.findall(r"\barg_[rf]\d\b", " ".join(stores)))
        fields = [f for f in ORDER if _var(f) in used]
        args = ", ".join(("u32 " if f[0] == "r" else "f64 ") + _var(f) for f in fields)
        prototype = f"GC_GUEST {RESULT[kind]} gt_{addr:08x}({args})"
        head = head[:match.start(1)] + "".join(", " + p for p in own) + head[match.end(1):]
        lines = [line for line in thunk.strip().split("\n")[1:-1] if line != "    (void)a;"]
        enter = [f"    gc_call_enter({targets[addr]}u, 0x{addr:08x}u);", *("    " + s for s in stores), "    GcRet ret_;"]
        leave = ["    gc_call_pop(&ret_);"] + {"u32": ["    return ret_.r3;"], "f64": ["    return ret_.f1;"]}.get(RESULT[kind], [])
        entry = "\n".join([prototype, "{", *enter, *(line.replace("o->", "ret_.") for line in lines), *leave, "}"])
        call = f"gt_{addr:08x}({', '.join('a->' + f for f in fields)});"
        result = {0: [call], 1: ["o->r3 = " + call], 2: ["o->f1 = " + call], 3: ["o->r3 = " + call, "o->r4 = gc_last_r4;"],
                  4: ["o->r3 = " + call, "o->f1 = gc_last_f1;"]}[kind]
        table = [f"    o->kind = {kind};", "    gc_thunk_enter();", *("    " + s for s in result), "    gc_thunk_leave();"]
        srcs[addr] = (head + entry + "\n\n" + sep + "{\n" + "\n".join(table) + "\n}\n")
        typed[addr] = targets[addr], prototype, fields, kind
    return typed


def lower(text, typed):
    """The typed entry needs its header even in a function that makes no call."""
    text = _sites(RELOAD.sub("", text), typed)
    if "\nGC_GUEST " in text and '#include "gc_direct_call.h"' not in text:
        text = '#include "gc_direct_call.h"\n' + text
    return text


def _sites(text, typed):
    decl = "    TcArgs a = {0};\n"
    if text.count(decl) != 1:
        return text
    body, sep, thunk = text.partition("\nGC_GUEST ")
    if not sep or re.search(r"\ba\b", PACK.sub("", body.replace(decl, ""))):
        return text
    if any(sorted(dict(FIELD.findall(m["args"]))) != sorted(ORDER) for m in PACK.finditer(body)):
        return text
    prototypes = {}

    def site(m):
        values = dict(FIELD.findall(m["args"]))
        addr = int(m["target"][:-1], 16) if re.fullmatch(r"0x[0-9a-f]{8}u", m["target"]) else None
        if addr not in typed or any(IMPURE.search(v) for v in values.values()):
            return m[0]
        index, prototype, fields, kind = typed[addr]
        prototypes[addr] = prototype + ";"
        early = []
        for field, value in values.items():
            if not SIMPLE.fullmatch(value):
                name = _var(field)[4:] + "_"
                early.append(f"    {'u32' if field[0] == 'r' else 'f64'} {name} = {value};")
                values[field] = name
        call = f"gt_{addr:08x}({', '.join(values[f] for f in fields)});"
        lhs, last = m["lhs"], "tc_lastf()" if m["float"] else "tc_lastr()"
        if lhs == "(void)":
            hot, cold = [call], []
        else:
            same = RESULT[kind] == ("f64" if m["float"] else "u32")
            hot = [lhs + call] if same else [call, f"{lhs}{last};"]
            cold = [f"{lhs}{last};"]
        pack = f"gc_pack_call({m['target']}, {', '.join(values[f] for f in ORDER)});"
        lines = [f"if (gc_call_ready({index}u)) {{", *("    " + s for s in hot), "} else {", *("    " + s for s in [pack, *cold]), "}"]
        if early:
            lines = ["{", *early, *("    " + line for line in lines), "}"]
        return "\n".join(m["indent"] + line for line in lines)

    body = PACK.sub(site, body)
    if not prototypes:
        return text
    if "&a)" not in body:
        body = body.replace(decl, "")
    return '#include "gc_direct_call.h"\n' + "\n".join(prototypes.values()) + "\n" + body + sep + thunk
