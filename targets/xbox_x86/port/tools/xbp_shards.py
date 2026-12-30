"""Bundle translated sources. XBP_VERIFY_LEAVES=pc,pc,... (hex) judges selected
targets once per proof key. Use off to bypass cached proofs for parity runs.
Indirect entries, runtime guards, and all unproved calls stay external.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess

import xbp_flags

LIMIT = 200 * 1024
RUNTIME = Path(__file__).resolve().parents[1] / "runtime"
CALL = re.compile(
    r"^    /\* ([0-9a-f]{8}) call \*/ \{ (?:wr32\(|xbp_mwr32\(_mem, xbp_main_stack\(esp - 4u, 4u\), )"
    r"esp - 4u, (0x[0-9a-f]+)u\); esp -= 4u; XB_SAVE\(c\); "
    r"XBP_DIRECT_CALL\(c, (\d+)u, (0x[0-9a-f]+)u, xb_fn_([0-9a-f]{8})\); XB_LOAD\(c\); \}$", re.M)


def leaf(text, result, summary, info):
    """Reproduce the port pass chain. Reject wrappers, instrumentation, stale translations
    and every other departure. Emit the exact lift with dead flag stores removed.
    """
    import xbp_mem_ops
    import xbp_opt
    import xbp_x87_block
    import xbp_xmm
    if not summary or result.addr != summary.addr:
        return None
    key = f"{result.addr:08x}"
    raw = xbp_x87_block.optimize(result.c)
    raw = xbp_flags.run({key: raw}, quiet=True).get(key, raw)
    raw = xbp_xmm.cache(xbp_xmm.rewrite(raw))
    raw = xbp_mem_ops.rewrite(raw, info["base"], info["base"] + info["image_size"])
    if text != xbp_flags.declare(xbp_opt._PAD.sub(r"\1(void)\2;", raw)):
        return None
    signature = f"void xb_fn_{key}(XbCpu *c)\n"
    if result.c.count(signature) != 1:
        return None
    code = xbp_flags.leaf_flags(result.c, summary)
    body = xbp_opt._PAD.sub(r"\1(void)\2;", code.split(signature)[1])
    include = '#include "xb_sse.h"\n' if summary.xmm else ""
    return include + f"static __forceinline void xb_leaf_{key}(XbCpu *c)\n" + body


def exclusions(game):
    if not game:
        return set()
    manifest = game / "native_c/manifest.json"
    omit = set()
    if manifest.is_file():
        omit.update(int(k, 16) for k in json.loads(manifest.read_text(encoding="utf-8-sig"))["functions"])
    symbols = game / "lib/xdk_functions.tsv"
    if symbols.is_file():
        omit.update(int(row.split("\t")[0], 16) for row in symbols.read_text(encoding="utf-8").splitlines()[1:] if row)
    return omit


def reserved(kit, bindings):
    omit = exclusions(kit.game)
    for field in ("functions", "hook_sites", "sdk", "overrides", "instrumentation"):
        omit.update(getattr(kit.native_c, field, ()))
    for field in ("roles", "native", "overrides", "instrumentation", "hooks"):
        omit.update(map(int, bindings.get(field, {})))
    return omit


def caller(text, ws, slots, leaves, omit=()):
    """Check both the binding slot and the original E8. Tail JMPs use the same macro."""
    from x86core.decode import decode, Undecodable
    from x86core.leaf import immutable
    used = set()

    def redirect(m):
        site, ret, target = int(m[1], 16), int(m[2], 16), int(m[4], 16)
        key = m[5]
        if key not in leaves or target != int(key, 16) or slots.get(str(target)) != int(m[3]):
            return m[0]
        if site in omit or target in omit or not immutable(ws, site):
            return m[0]
        off = site - ws.base
        if not 0 <= off <= len(ws.buf) - 5 or ws.buf[off] != 0xe8 or ret != site + 5:
            return m[0]
        try:
            ins = decode(ws.buf, off, site)
        except Undecodable:
            return m[0]
        if ins.mn != "call" or ins.ops != (("j", target),):
            return m[0]
        used.add(key)
        return m[0].replace("XBP_DIRECT_CALL", "XBP_LEAF_CALL").replace(f"xb_fn_{key})", f"xb_fn_{key}, xb_leaf_{key})")

    return CALL.sub(redirect, text), used


EXTRA = [f"/I{RUNTIME.parents[1] / 'runtime'}", RUNTIME / "xbp_x87_wide.c"]


def harness(result, body, wrapper):
    """Two standalone and two composed entries. Test the production dispatch macro."""
    key = f"{result.addr:08x}"
    direct = f"XBP_DIRECT_CALL(c, 0u, 0x{key}u, xb_fn_{key})"
    leaf_call = direct.replace("DIRECT", "LEAF")[:-1] + f", xb_leaf_{key})"
    return f"""
#include "xbp_direct_call.h"
#include <stdlib.h>
{result.c}
#include "xbp_inline_mem.h"
#include "xbp_inline_x87.h"
u8 *xbp_mem;
u16 xbp_direct_span[1u << 20];
{body}
u32 xbp_call_slow_mask, xbp_hook_count, xbp_depth, xbp_ring[64], xbp_ring_at, xbp_ntouched;
static u32 frames[512];
static u8 touched;
static u32 slow;
u32 *xbp_stack = frames;
u8 *xbp_touched = &touched;
u64 xbp_calls, xbp_ticks;
int xbp_call_enter(XbCpu *cpu, u32 index, u32 target)
{{ (void)cpu; (void)index; (void)target; ++slow; return 0; }}
void xbp_call_leave(const XbCpu *cpu, u32 target, int trace)
{{ (void)cpu; (void)target; (void)trace; ++slow; }}
static void candidate(XbCpu *c) {{ xb_leaf_{key}(c); }}
static void before(u64 n) {{
    xbp_calls = xbp_ticks = n;
    xbp_ring_at = 63; frames[0] = xbp_ring[63] = xbp_ntouched = touched = 0;
}}
static void after(u64 n) {{
    if (slow || xbp_calls != n + 1 || xbp_ticks != n || xbp_depth || xbp_ntouched != 1 || !touched ||
        xbp_ring_at != 64 || xbp_ring[63] != 0x{key}u || frames[0] != 0x{key}u) abort();
}}
static void reference(XbCpu *c) {{
    XB_ENTER(c);
    before(0x3fffu);
    {wrapper.replace("INVOKE(c)", direct)}
    after(0x3fffu);
}}
static void composed(XbCpu *c) {{
    XB_ENTER(c);
    before(0x3ffffu);
    {wrapper.replace("INVOKE(c)", leaf_call)}
    after(0x3ffffu);
}}
const XbEntry xb_table[] = {{
    {{1, xb_fn_{key}}}, {{2, candidate}}, {{3, xb_fn_{key}}}, {{4, candidate}},
    {{5, reference}}, {{6, composed}}, {{7, reference}}, {{8, composed}}
}};
const u32 xb_table_n = 8;
"""


def proof_context(ws, kit, bindings, omit, compiler):
    from xbref import machine
    from x86core.leaf import verify
    core = verify.CORE
    files = [Path(__file__), Path(xbp_flags.__file__), Path(verify.__file__), core / "tools/slice_compare.py",
             *Path(machine.__file__).parent.glob("*.py"), *core.joinpath("runtime").glob("xb*.[ch]"),
             RUNTIME / "xbp_x87_wide.c", *RUNTIME.glob("*.h"), *Path(verify.__file__).parent.parent.rglob("*.py")]
    digest = hashlib.sha256(ws.buf)
    for path in sorted(files):
        digest.update(path.name.encode() + b"\0" + path.read_bytes())
    opts = [bindings, sorted(omit), ws.info, sorted(kit.passes), kit.guest, str(compiler),
            Path(compiler).stat().st_mtime_ns, os.environ.get("XBX86_PORT"), os.environ.get("XBX86_SETJMP")]
    digest.update(json.dumps(opts, sort_keys=True).encode())
    return digest


def _toolchain(kit):
    from core import check, paths
    import xbp_compile
    env = check.msvc_env(paths.config())
    clang = xbp_compile.guest_compiler(kit.guest, env, "check" in (kit.native_lib, kit.native_math, kit.native_x87))
    compiler = clang or shutil.which("cl.exe", path=next(v for k, v in env.items() if k.upper() == "PATH"))
    return compiler, env


def verified(kit, bindings, texts):
    """Opt in by address. Reuse only proofs produced by this oracle and these inputs."""
    selection = os.getenv("XBP_VERIFY_LEAVES", "").strip()
    if selection == "off":
        return None, {}
    requested = {int(k, 16) for k in selection.split(",") if k}
    path = kit.variant / "leaf_passes.json"
    try:
        cache = json.loads(path.read_text(encoding="utf-8")) if path.exists() else {}
    except json.JSONDecodeError:
        cache = {}
    if not isinstance(cache, dict):
        cache = {}
    if not requested and not cache:
        return None, {}
    from xbx86 import workspace
    from x86core import func, leaf as analysis
    from x86core.leaf import verify
    import sys
    if str(verify.CORE) not in sys.path:
        sys.path.insert(0, str(verify.CORE))
    from xbref import machine
    if not hasattr(machine.Machine, "from_workspace"):
        print("leaf: requires read-only-aware xbref")
        return None, {}
    compiler, env = _toolchain(kit)
    ws = workspace.Workspace(kit.wsdir)
    omit = reserved(kit, bindings)
    context = proof_context(ws, kit, bindings, omit, compiler)
    leaves, passed = {}, {}
    for s, text in texts.items():
        key, pc = s.stem, int(s.stem, 16)
        if pc not in requested and key not in cache:
            continue
        if pc in omit or str(pc) not in bindings.get("slots", {}) or pc not in ws.functions or ws.functions[pc].get("lib"):
            continue
        result = func.translate(ws, pc)
        summary, reason = analysis.analyze(ws, result, omit)
        body = leaf(text, result, summary, ws.info)
        if not body:
            print(f"leaf {key}: {reason or 'port override'}")
            continue
        stamp = context.copy()
        stamp.update(repr((summary.code, summary.purge, result.c, text, body)).encode())
        token = stamp.hexdigest()
        if cache.get(key) != token:
            if pc not in requested:
                continue
            try:
                verify.check(ws, result, summary, lambda wrapper: harness(result, body, wrapper), RUNTIME, compiler, env, EXTRA)
            except (ValueError, OSError, subprocess.TimeoutExpired) as exc:
                print(f"leaf {key}: {exc}")
                continue
        passed[key] = token
        leaves[key] = f"/* xbref {token} */\n" + body
    if passed != cache:
        path.write_text(json.dumps(passed, sort_keys=True), encoding="utf-8")
    print(f"leaf: {len(leaves)} verified targets")
    return ws, leaves


def bundle(inputs, inline, kit, deps, hot=()):
    path = kit.gen / "direct_bindings.json"
    bindings = json.loads(path.read_text(encoding="utf-8")) if path.exists() else {}
    out = kit.variant / "shards"
    out.mkdir(parents=True, exist_ok=True)
    texts, result = {}, []
    for s in sorted(inputs):
        text = s.read_text(encoding="utf-8")
        if s.stem in hot or s.name not in inline or len(text) > LIMIT or "#pragma warning" in text or "#define " in text:
            result.append(s)
            continue
        texts[s] = text
    ws, leaves = verified(kit, bindings, texts) if bindings.get("slots") else (None, {})
    omit = reserved(kit, bindings) if leaves else set()

    def emit(group, defs):
        if not group:
            return
        # Embed only referenced definitions. Any body or binding change
        # invalidates exactly the affected shards, including their callers.
        unit = out / f"xb_shard_{group[0][0].stem}.c"
        text = '#include "xb_rt.h"\n#include "xbp_bulk.h"\n' + "".join(leaves[k] for k in sorted(defs))
        text += "\n".join(code for _, code in group)
        if not unit.exists() or unit.read_text(encoding="utf-8") != text:
            unit.write_text(text, encoding="utf-8")
        deps[unit] = max(deps.get(s, 0) for s, _ in group)
        inline.add(unit.name)
        result.append(unit)

    group, defs, size = [], set(), 64
    for s, text in texts.items():
        code, used = caller(text, ws, bindings["slots"], leaves, omit) if leaves else (text, set())
        cost = len(code.encode()) + code.count("\n") + 2
        extra = sum(len(leaves[k].encode()) + leaves[k].count("\n") for k in used - defs)
        if len(group) == 80 or size + cost + extra > LIMIT:
            emit(group, defs)
            group, defs, size = [], set(), 64
            extra = sum(len(leaves[k].encode()) + leaves[k].count("\n") for k in used)
        if size + cost + extra > LIMIT:
            result.append(s)
            continue
        group.append((s, code))
        defs.update(used)
        size += cost + extra
    emit(group, defs)
    return sorted(result)
