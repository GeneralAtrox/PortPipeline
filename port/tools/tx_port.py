"""Translator C in the port (game.json "translator_c", gen_port.py --tx): the translator's judged C for every function
readable C does not cover, so a port runs past where agents have written readable C.

The C is the translator's port form (sh4translate translate_function sp_input: the body takes r15 and PR as inputs,
and the function the judge calls passes the judge's own entry values), written and judged by the translator's
tools/dp_judge.py --sp-input --out DIR: DIR/translated_sp/<game>/ADDR.c, and DIR/results_translated_sp_<game>*.json
with each file's verdict and sha256. The port compiles a file only when its row says PASS (or could not test, with
game.json translator_c "unproven": tx_unproven.py) and the file on disk still has that sha256: never edited.

Per function (pick): game.json hardware and wrap wrappers, kit SDK modules and the host CRT first (as today); then
mode "mix": a passing readable file (readable/src/ADDR.c with a `readable` row in state/readable.json), else the
translator's C (and for game.json tx_first's functions); mode "only": the translator's C, readable C only where it has
none; else a logging stub.

The glue, generated here:
- inbound (tx_ADDR.c, one per function): the judged file #included with its own function renamed, and the
  registry's name defined over it with the registry prototype's argument kinds: it reserves a frame on the guest
  stack (runtime/tx_rt.c), puts the stack arguments where the original reads them (sp+offset) and calls body();
- outbound (txcall_NN.c): {guest address, glue} rows for tc_call: each glue unpacks the TcArgs registers into the
  callee's registry prototype (storages from core/readable_abi) and calls it by name (a game.json wrapper where one
  wraps it). tc_call takes any other address to the dispatch table's function with the argument words.
"""
import json
import pathlib
import re

from dc_sh4 import recover  # noqa: F401 (gen_port --sh4-idioms)
import sha_stat
import tx_direct
import tx_shard
import tx_unproven
from tx_text import (  # noqa: F401  (COMMENT, GlueError: callers)
    COMMENT, GUEST_CRT, GlueError, convert, definitions, frame_bound, returns_fr0, tail_return
)
MODES = ("mix", "only")
ARGS = 32          # the 8 stack argument words s0..s7 above a callee's sp (tc_rt.h TcArgs.s)
CHUNK = 180
# The C types a glue uses for each core/readable Registry.kind: 32-bit words, floats, the narrow ints as themselves
CTYPE = {"f": "f32", "c": "s8", "C": "u8", "h": "s16", "H": "u16", "i": "u32", "L": "u64", "v": "void"}
REG_PARAM = re.compile(r"(?:in|param)_(f?r\d+)")  # a body parameter named by its argument register: in_r5, param_fr4
RESULTS = re.compile(r"results_translated_sp_(.+?)(?:_all)?(?:_part\d+of\d+)?\.json")  # _all: dp_judge --all
SCRATCH_STATE = "SH-4 scratch registers use runtime state."
GDFS_SERVERS = ("Gd_ServerTick", "gdFsExecServer")  # prefer the library's tick entry when it names both


def judge_rows(tx_dir):
    """{addr: (judge result, C path)}. A newer result replaces an older one (at equal times, _all last)."""
    rows = {}
    for f in sorted(tx_dir.glob("results_translated_sp_*.json"), key=lambda p: (p.stat().st_mtime_ns, "_all" in p.name, p.name)):
        game = RESULTS.fullmatch(f.name).group(1)
        src = tx_dir / "translated_sp" / game
        for r in json.loads(f.read_text(encoding="utf-8")):
            a = r["addr"]
            rows[a] = (r, src / f"{a}.c")
    return rows


def judged(tx_dir, only=None):
    """({addr: path} of the judged files a port may compile, {addr: why not} of the others; only: hash those addrs alone)."""
    ok, why, st = {}, {}, sha_stat.Cache(tx_dir)
    selected = ((a, result) for a, result in judge_rows(tx_dir).items() if only is None or a in only)
    for a, (r, p) in sorted(selected):
        if r.get("verdict") != "PASS":
            why[a] = r.get("verdict") or "no verdict"
        elif (st.sha(p) or "-") != r.get("sha256"):
            why[a] = "changed since judged (no sha256 match)"
        else:
            ok[a] = p
    st.save()
    return ok, why


def store_queues(text):
    """A judged file that writes through the SH-4 store queues. Its model (a pref sends the queue to the RAM block)
    is the port's: the store-queue window is RAM area 3 (runtime/port.h), where the Kamui layer reads the stream."""
    return "sq_start(" in text


def pick(mode, readable, passing, tx, platform, sq=frozenset()):
    """(readable files to compile, translator files to compile): readable: every readable/src file the port would
    compile today; passing: those with a `readable` row; tx: the judged translator files; platform: the functions
    the game's own sources, the kit or the host CRT define (never either); sq: the translator files that write
    through the store queues, which mode "only" leaves to a readable file where there is one."""
    tx = {a for a in tx if a not in platform}
    if mode == "only":
        tx -= set(sq) & set(readable)
        return sorted(set(readable) - tx), sorted(tx)
    # readable C that passes; translator C elsewhere; a readable file without either (stale, and no translator C
    # the port can take) as today's build compiles it
    use_rd = sorted((set(passing) & set(readable)) | (set(readable) - tx))
    return use_rd, sorted(tx - set(use_rd))


def ctype(reg, t):
    k = reg.kind(t)
    if k not in CTYPE:
        raise GlueError(f"no glue for the type {t!r}")
    return k, CTYPE[k]


KEPT = "returns the body's r0 where the registry returns nothing"
def meta_storages(meta):
    return [p["storage"] if p["storage"] != "stack" else f"stack+{p['stack_offset']}" for p in meta["params"]]


def inbound_c(reg, readable_abi, addr, proto, meta, src, text, prefix=""):
    """tx_ADDR.c: the judged file and the registry's function over its body. prefix: an overlay workspace's
    (tools/gen_overlays.py): both defined names take it (PREFIX__name, PREFIX__txj_ADDR), so units over the same
    addresses never share a symbol; the file is compiled without the workspace's prefix.h."""
    from core.readable import is_variadic, parse_proto
    if is_variadic(proto):
        raise GlueError("a variadic prototype")
    ret, name, params = parse_proto(proto)
    sym, txj = (f"{prefix}__{name}", f"{prefix}__txj_{addr}") if prefix else (GUEST_CRT.get(name, name), f"txj_{addr}")
    st = readable_abi.own_storages(reg, addr, proto, meta)
    (bret, bparams), (oret, oname, _) = definitions(text)
    mst = meta_storages(meta)
    # after DP's parameters, in_REG ones (a register the body only passes on) and param_REG ones (judged where the
    # meta listed that register, core/readable_abi.name_storage): the argument in REG all the same
    extra = [(bt, REG_PARAM.fullmatch(n).group(1), n) for bt, n in bparams[len(mst):] if REG_PARAM.fullmatch(n)]
    bparams = bparams[:len(bparams) - len(extra)]
    if len(mst) != len(bparams):
        raise GlueError(f"meta has {len(mst)} parameters, the judged body {len(bparams)}")
    rk, rt = ctype(reg, ret)
    typed = [(ctype(reg, t)[1], f"a{i}") for i, (t, _) in enumerate(params)]
    have = {s: (c, n) for (c, n), s in zip(typed, st) if s != "none"}
    args, stores, top = [], [], ARGS
    for (bt, _), s in zip(bparams, mst):  # one the registry's prototype leaves out ("(void)"): as tc_call loaded it
        stack = s.startswith("stack+") and s not in have  # the caller's word, which port_tx_enter put at sp
        state = ("f32", f"sh4_fr({s[2:]})") if s.startswith("fr") else (
            "u32", f"sh4_r({s[1:]})" if s.startswith("r") else "0")
        c, n = have.get(s, ("u32", f"port_tx_rd32_slow(sp + {s[6:]}u)") if stack else state)
        args.append(convert(n, c, bt))
        top = max(top, int(s[6:]) + 4) if s.startswith("stack+") else top
        stores += [f"    port_tx_wr32(sp + {s[6:]}u, {convert(n, c, 'u32')});"] if s in have and s[:6] == "stack+" else []
    # an unlisted float register: as the FPU state holds it; r0..r3: as the caller's translator C had them at its
    # tc_call (port_tx_take_rlo; 0 from readable C); r4..r7: sh4_r, which tc_call loads with the caller's (a
    # caller's param_1 in r5, the object it hands on in r4; 0 there made the callee write through null)
    lo = [s for _, s, _ in extra if s in ("r0", "r1", "r2", "r3")]
    for bt, s, _ in extra:
        c, n = have.get(s, (bt, f"sh4_fr({s[2:]})" if s.startswith("fr") else f"lo[{s[1:]}]" if s in lo else
                            f"sh4_r({s[1:]})" if s in ("r4", "r5", "r6", "r7") else "0"))
        args.append(convert(n, c, bt))
    for s, (c, n) in sorted(have.items()):  # a stack argument the raw signature leaves out: still where it is read
        if s.startswith("stack+") and s not in mst:
            top = max(top, int(s[6:]) + 4)
            stores.append(f"    port_tx_wr32(sp + {int(s[6:])}u, {convert(n, c, 'u32')});")
    m = re.search(r"\bbody\(\s*0x[0-9a-f]+u\s*,\s*(0x[0-9a-f]+u)", COMMENT.sub(" ", text))
    if not m:
        raise GlueError("the judged function's call of body() names no return address")
    call = f"body(sp, {m.group(1)}" + "".join(f", {x}" for x in args + ["so"] * ("*so_out)" in text)) + ")"
    frame = frame_bound(text)
    # a function the registry says returns nothing still hands back the body's r0 (a caller through a pointer may
    # read it): defined returning u32, which cdecl keeps compatible with the void declaration elsewhere (no game.h)
    keep = rk == "v" and bret == "u32"
    rt = "u32" if keep else rt
    scratch = SCRATCH_STATE in text
    before, after = tx_direct.wrap(addr, text) if not prefix else ([], [])
    lines = [f"/* Generated by port/tools/tx_port.py: {name} ({addr}) from the translator's judged C"
             f"{'; ' + KEPT if keep else ''}.{' ' + SCRATCH_STATE if scratch else ''} */",
             '#include "tx_rt.h"', *tx_shard.pragma(sym), *before, f"#define {oname} {txj}", f'#include "{src.as_posix()}"', f"#undef {oname}", *after,
             "#pragma warning(disable : 4702)",  # a body that never returns (a main loop): C4702 at /W4 after it
             "", f"{rt} {sym}({', '.join(f'{c} {n}' for c, n in typed) or 'void'});",
             f"{rt} {sym}({', '.join(f'{c} {n}' for c, n in typed) or 'void'})", "{"]
    gdfs_server = name in GDFS_SERVERS and not typed
    if gdfs_server:
        lines.append("    port_gdfs_server_scope(1);")
    lines.append(f"    u32 sp = port_tx_enter({frame}u, {top}u);")
    # whether the body keeps the whole FPU as state at its calls (port_tx_fpu_whole, inline)
    lines += ["    int fpu = port_tx_whole;", f"    port_tx_whole = {tx_direct.fpu_whole(text, scratch)};"] + ["    u32 so[20] = {0};"] * ("*so_out)" in text)
    lines += ["    u32 lo[4];", "    port_tx_take_rlo(lo);"] if lo else []
    # a registry argument the original does not read; or a float one the body reads from the FPU state (fr4 =
    # sh4_fr(4)), written there first: the port's callers pass it in C only (arg_passthrough)
    taken = set(mst) | {s for _, s, _ in extra}
    for (_, n), s in zip(typed, list(st) + ["none"] * len(typed)):
        fr = s not in taken and re.fullmatch(r"fr\d+", s) and re.search(rf"\b{s}\s*=\s*sh4_fr\({s[2:]}\);", text)
        lines += [f"    sh4_set_fr({s[2:]}, {n});" if fr else f"    (void){n};"]
    lines += stores
    if keep:
        lines += [f"    u32 r = {call};"]
    elif rk == "v":
        lines += [f"    {call};" if oret == "void" else f"    (void){call};"]
    elif oret == "void" and bret == "u32" and (rk != "f" or returns_fr0(text)):  # the body's r0, or fr0's bits in it
        lines += [f"    {rt} r = {convert(call, 'u32', rt)};"]
    elif oret == "void":
        if not tail_return(text, rk == "f"):
            raise GlueError(f"the registry returns {ret}, the judged function nothing")
        last = "port_tx_last_fr0()" if rk == "f" else "port_tx_last_r0()"
        lines += [f"    {rt} r;", f"    {call};", f"    r = {convert(last, 'f32' if rk == 'f' else 'u32', rt)};"]
    else:
        lines += [f"    {rt} r = {convert(call, oret, rt)};"]
    lines += ["    port_tx_whole = fpu;", f"    port_tx_leave(sp, {top}u);"]
    if gdfs_server:
        lines.append("    port_gdfs_server_scope(-1);")
    lines += ([] if rk == "v" and not keep else ["    return r;"]) + ["}"] + ([] if prefix else tx_shard.mark(sym, text))
    return "\n".join(lines) + "\n"


def outbound_glue(reg, readable_abi, addr, proto, meta, callee, seen=None, kept=False, scratch=False, linkage="static ", glue="g"):
    """The glue for tc_call(addr): unpacks the TcArgs block into proto's arguments and calls callee (its name, or
    the game.json wrapper's). seen: a caller's meta entry for addr, where it has no meta of its own (an SDK helper
    that takes r1, r2): its registers place the prototype as they do for readable C. kept: callee is translator C
    that hands back r0 though the registry returns nothing (inbound_c)."""
    from core.readable import is_variadic, parse_proto
    ret, name, params = parse_proto(proto)
    if meta:
        st = readable_abi.own_storages(reg, addr, proto, meta)
    elif seen:
        st = readable_abi.callee_place(reg, seen, proto)
    else:
        st = readable_abi.override(reg, addr, proto) or readable_abi.storages(reg, proto)
    args, last = [], -4
    for (t, _), s in zip(params, st):
        k = reg.kind(t)
        if k not in CTYPE or k in "Lv":
            raise GlueError(f"no glue for the type {t!r}")
        word = ("0" if s == "none" else f"port_tx_fr_arg({s[2:]})" if s in ("fr0", "fr1", "fr2", "fr3")
                else f"a->fr[{int(s[2:]) - 4}]" if s.startswith("fr")
                else f"a->r[{int(s[1:]) - 4}]" if s.startswith("r") and int(s[1:]) >= 4
                else f"a->rlo[{int(s[1:])}]" if s.startswith("r") else f"a->s[{int(s[6:]) // 4}]")
        if s.startswith("stack+"):
            last = max(last, int(s[6:]))
            if int(s[6:]) >= ARGS:  # past the 8 words a call carries: on the caller's guest stack (tx_rt.c)
                word = f"port_tx_stack_word(a, {s[6:]}u)"
        if s.startswith("fr"):
            word = word if k == "f" else f"port_tx_f2u({word})"
        elif k == "f":
            word = f"port_tx_u2f({word})"
        args.append(word if k == "f" else f"({t})(uintptr_t){word}" if k == "i" else f"({t}){word}")
    if is_variadic(proto):  # the words after the last named one, as cdecl words (a double is two of them)
        args += [f"a->s[{k}]" for k in range(last // 4 + 1, ARGS // 4)]
    call = f"{callee}({', '.join(args)})"
    rk = reg.kind(ret)
    if kept and rk == "v":  # the r0 its body returns
        call = f"((u32 (*)({', '.join(t for t, _ in params) or 'void'})){callee})({', '.join(args)})"
        rk = "kept"
    # a callee that returns nothing leaves r0 as it was (the original may call through r0 again after it); a float
    # comes back as r0's bits too (the judged C reads `fr0 = u2f(r0)`) and in the FPU state's fr0
    body = {"v": f"{call};\n    o->r0 = a->rlo[0];",
            "f": f"o->fr0 = {call};\n    o->r0 = port_tx_f2u(o->fr0);\n    port_tx_set_fr0(o->fr0);",
            "L": f"o->r0 = (u32){call};", "kept": f"o->r0 = {call};"}.get(rk, f"o->r0 = (u32)(uintptr_t){call};")
    if scratch:
        body = f"(void){call};"
        if name == "Shc_DivLs":
            # The signed division helper preserves r2 and r3 even though its prototype only names r0 and r1.
            body += "\n    sh4_set_r(2, a->rlo[2]);\n    sh4_set_r(3, a->rlo[3]);"
        body += "\n    port_tx_scratch_result(o);"
    return [f"{linkage}void {glue}_{addr}(const PortTcArgs *a, PortTcRet *o)", "{", "    (void)a;", "    (void)o;",
            f"    {body}", "}"]


def outbound_chunks(reg, readable_abi, protos, names, metas, wrap, wrapper_proto, tx_texts=None, native=()):
    """(txcall_NN.c texts, [addr: why no glue]): every declared function's tc_call glue, in address order. native: the
    game's compiled native functions (dc_native_c.py), which hand back r0 whatever the registry returns."""
    rows, why, out = [], {}, []
    seen = {}
    for m in metas.values():
        for c in m.get("callees", []):
            seen.setdefault(c["addr"], c)
    kept = {a for a, t in (tx_texts or {}).items() if KEPT in t.split("\n", 1)[0]}
    scratch = {a for a, t in (tx_texts or {}).items() if SCRATCH_STATE in t.split("\n", 1)[0]}
    for a in sorted(protos):
        callee = wrap.get(a) or names[a]
        try:
            rows.append((a, outbound_glue(reg, readable_abi, a, protos[a], metas.get(a), callee, seen.get(a),
                                                     a in native or (a in kept and a not in wrap), a in scratch and a not in wrap,
                                                     "", "port_tx_g")))  # by name: tx_direct.py
        except Exception as e:  # noqa: BLE001  (a RegistryError or GlueError: tc_call's word call takes it)
            why[a] = str(e)[:160]
    for i in range(0, len(rows), CHUNK):
        part = rows[i:i + CHUNK]
        text = ["/* Generated by port/tools/tx_port.py: tc_call's glue, guest address -> registry function. */",
                '#include "game.h"', '#include "tx_rt.h"', ""]
        text += [wrapper_proto(protos[a], names[a], wrap[a]) for a, _ in part if a in wrap]
        for _, g in part:
            text += g
        text += ["", f"const PortTcRow port_tx_calls_{i // CHUNK:02d}[] = {{"]
        text += [f"    {{0x{a}u, port_tx_g_{a}}}," for a, _ in part]
        text += ["};", f"const int port_tx_calls_{i // CHUNK:02d}_n = {len(part)};"]
        out.append("\n".join(text) + "\n")
    idx = ["/* Generated by port/tools/tx_port.py: tc_call's glue chunks, in address order. */", '#include "tx_rt.h"',
           ""]
    idx += [f"extern const PortTcRow port_tx_calls_{i:02d}[];\nextern const int port_tx_calls_{i:02d}_n;"
            for i in range(len(out))]
    idx += ["", "const PortTcChunk port_tx_chunks[] = {"]
    idx += [f"    {{port_tx_calls_{i:02d}, &port_tx_calls_{i:02d}_n}}," for i in range(len(out))]
    idx += ["    {0, 0}", "};", f"const int port_tx_nchunks = {len(out)};", *tx_direct.unglued(tx_texts or {}, {a for a, _ in rows})]
    return out, "\n".join(idx) + "\n", why


def settings(cfg, cli_dir=None, cli_mode=None):
    """(folder, mode) of translator C for this build, or None (today's build): gen_port.py --tx/--tx-mode, else
    game.json "translator_c"."""
    tc = cfg.get("translator_c") or {}
    folder = cli_dir or tc.get("dir")
    if not folder:
        return None
    mode = cli_mode or tc.get("mode") or "mix"
    if mode not in MODES:
        raise SystemExit(f"translator C mode {mode!r}: one of {', '.join(MODES)}")
    return pathlib.Path(folder).resolve(), mode


def inbound(reg, readable_abi, paths, ok, platform, prefix=""):
    """({addr: tx_ADDR.c text}, {addr: why no glue}) for the judged files outside the platform functions (prefix:
    inbound_c's, an overlay workspace's)."""
    texts, why = {}, {}
    for a, src in sorted(ok.items()):
        if a in platform:
            continue
        meta = paths.read_json(paths.HARNESS / a / "meta.json")
        try:
            if not meta:
                raise GlueError("no harness meta.json")
            texts[a] = tx_unproven.mark(a, inbound_c(reg, readable_abi, a, reg.proto(a, meta), meta, src,
                                                     src.read_text(encoding="utf-8"), prefix), prefix)
        except Exception as e:  # noqa: BLE001  (GlueError, RegistryError: the function stays readable or a stub)
            why[a] = str(e)[:160]
    return texts, why


def write(out, texts, write_if_changed):
    """tx/tx_ADDR.c for each text (unchanged files keep their times); an earlier run's other files go."""
    d = out / "tx"
    d.mkdir(exist_ok=True)
    for a, t in texts.items():
        write_if_changed(d / f"tx_{a}.c", t)
    for old in d.glob("tx_*.c"):
        if old.stem[3:] not in texts:
            old.unlink()
    return [d / f"tx_{a}.c" for a in sorted(texts)]
