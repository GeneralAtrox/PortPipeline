"""Direct calls to closed translated leaves. Keep the original thunk ABI on cold edges."""
import re

# emit.py can reuse a field across calls. Keep every field omitted at ANY
# call live in its original storage (or a scalar for all-direct callers).
# A field written on every edge is private to the immediately following call.
FIELDS = [(f"{name}[{i}]", ty) for name, count, ty in (
    ("r", 8, "u64"), ("f", 13, "f64"), ("s", 8, "u64"), ("sp", 1, "u32"), ("r12", 1, "u32"))
          for i in range(count)]
FIELD = re.compile(r"a\.(\w+\[\d+\])\s*=\s*([^;{}]+);\s*")
PACK = re.compile(r"(?<![\w.])((?:a\.\w+\[\d+\]\s*=[^;{}]+;\s*){1,31})"
                  r"((?:r3|f1)\s*=\s*|\(void\)\s*)(?:xb_tc_call(f?)_slot(_nv)?\((\d+)u|tc_callf?\([^;{}]+),\s*&a\);")
DECL = re.compile(r"\bTcArgs a\s*=\s*\{0\};")
DANGER = re.compile(r"setjmp|longjmp|\bxb_eh_|\btc_nv\b|\ba\.(?:ip|nv)\b")
REF = re.compile(r"\b([rf]\[\d+\])")
# Only immutable local expressions may be delayed until the fast branch.
LOCAL = re.compile(r"(?:(?:\((?:[us](?:32|64)|f(?:32|64))\))*"
                   r"(?:(?:arg_)?[rf]\d+|sp0|tcr12|(?:0x[\da-f]+|\d+)(?:ull|u|\.\d+)?))")


def signature(pc, text):
    """Read both argument selection and return channel from the actual generated xg_ thunk."""
    if DANGER.search(text) or re.search(r"\b(?:tc_call\w*|tc_last\w*|xb_(?!vmx_(?:mode|check)\b)\w+|TcArgs)\b", text):
        return None
    name = f"fn_{pc:08x}"
    fn = re.search(rf"\b((u64|void|f64) {name}\(([^()]*)\))\s*\{{", text)
    if not fn or text.count(name + "(") != 3 or f"void xg_{pc:08x}(" not in text:
        return None
    decl, kind, params = fn.groups()
    lhs = {"u64": "*out_r3=(u64)", "f64": "*out_f1=(f64)", "void": ""}[kind]
    tail = re.sub(r"\s+", "", text[text.rfind("(void)out_f1;"):])
    call = re.fullmatch(r"\(void\)out_f1;" + re.escape(lhs + name) + r"\(([^()]*)\);\}", tail)
    if not call:
        return None
    args = call[1].split(",") if call[1] else []
    types = [p.strip().split()[0] for p in params.split(",")] if params.strip() not in ("", "void") else []
    if any(a not in dict(FIELDS) or not REF.fullmatch(a) for a in args) or types != [dict(FIELDS)[a] for a in args]:
        return None
    return decl, kind, name, args


def slow():
    # Keep the aggregate and its address entirely out of a leaf-only caller.
    params = ", ".join(f"{ty} x{i}" for i, (_, ty) in enumerate(FIELDS))
    init = "\n".join(f"    a.{key} = x{i};" for i, (key, _) in enumerate(FIELDS))
    return f"""static __declspec(noinline) u64 xb_leaf_slow(unsigned slot, int nv, {params})
{{
    TcArgs a = {{0}};
{init}
    return nv ? xb_tc_call_slot_nv(slot, &a) : xb_tc_call_slot(slot, &a);
}}
"""


def apply(text, leaves):
    if not leaves or "xb_tc_call" not in text or DANGER.search(text) or not DECL.search(text):
        return text
    matches = list(PACK.finditer(text))
    if not matches or re.search(r"&a\b|\ba\.", PACK.sub("", text)):
        return text
    packs = []
    types = dict(FIELDS)
    reused = set()
    for m in matches:
        if "a." in m[0][len(m[1]):]:
            return text
        pairs = FIELD.findall(m[1])
        fields = dict(pairs)
        if len(fields) != len(pairs) or fields.keys() - types.keys():
            return text
        if any(re.search(r"\ba\.|&a\b", v) for v in fields.values()):
            return text
        reused.update(types.keys() - fields.keys())
        packs.append(fields)
    # A delayed stack read cannot recreate the snapshot before a previous call.
    if any(k.startswith("s[") for k in reused):
        return text
    edits, decls = [], set()
    for m, fields in zip(matches, packs):
        _, dest, floating, nv, slot = m.groups()
        if slot is None or int(slot) not in leaves:
            continue
        values = {k: "a." + k if k in reused else fields[k] for k in types}
        decl, kind, name, args = leaves[int(slot)]
        if any(not LOCAL.fullmatch(v) for k, v in fields.items() if not k.startswith("s[")):
            continue
        # Guest stack arguments are read from tc_sp by the translated function.
        # Only the dispatcher needs a duplicate snapshot of the eight words.
        if any(not re.fullmatch(r"rd64\([^;]+\)|0ull", v) for k, v in values.items() if k.startswith("s[")):
            continue
        decls.add(decl + ";")
        thunk = "xg_" + name[3:]
        decls.add(f"void {thunk}(const u64 *, const f64 *, u64 *, f64 *);")
        call = f"{name}({', '.join(values[a] for a in args)})"
        fast = {"void": call, "u64": "xb_last_r = " + call,
                "f64": f"xb_last_f = xb_leaf_float({call}, xb_last_f)"}[kind]
        result = "" if "void" in dest else dest + ("xb_last_f;" if floating else "xb_last_r;")
        actuals = ", ".join(values[k] for k, _ in FIELDS)
        cold = f"xb_leaf_slow({slot}u, {int(bool(nv))}, {actuals});"
        if floating:
            cold = f"(void){cold} {dest}tc_lastf();"
        else:
            cold = dest + cold
        keep = " ".join(f"a.{k} = {v};" for k, v in fields.items() if k in reused)
        edits.append((m.start(), m.end(), f"""{{
    {keep}
    if (xb_leaf_ready({slot}u, {thunk})) {{
        u32 xb_saved_sp = tc_sp;
        tc_sp = {values['sp[0]']};
        tc_r12 = {values['r12[0]']};
        xb_last_r = {values['r[0]']};
        xb_last_f = {values['f[0]']};
        {fast};
        tc_sp = xb_saved_sp;
        {result}
    }} else {{ {cold} }}
}}"""))
    if not edits:
        return text
    for start, end, replacement in reversed(edits):
        text = text[:start] + replacement + text[end:]
    if len(edits) == len(matches):
        locals_ = []
        for i, (key, ty) in enumerate(FIELDS):
            if key in reused:
                locals_.append(f"{ty} xb_arg{i} = 0;")
                text = text.replace("a." + key, f"xb_arg{i}")
        text = DECL.sub(" ".join(locals_), text)
    return '#include "xb_leaf.h"\n' + "\n".join(sorted(decls)) + "\n" + slow() + text
