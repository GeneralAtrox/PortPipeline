"""Translated functions compiled 80 to a unit (CMakeLists.txt PORT_TX_SHARD) instead of one file each.

A shard (gen/tx_shard/txchunk_NNN.c) #includes its functions' own wrappers (tx/tx_ADDR.c), so the text compiled is the text
an unsharded build compiles. Each judged file defines `static ... body(...)` and its own small static helpers (u2f, sx8);
around its wrapper the shard gives those the function's address (`#define body body_ADDR`), so two never meet. mark() finds
those names while tx_port makes the wrapper and leaves them in its last line. A file with anything else at its top level (the
store queues' struct, a macro, data), one named as a function the compiler knows, and a copy a build pass rewrote other
than by moving addresses keep a unit of their own.

The Nth 80 addresses of the game's whole translated set are shard N, whichever of them it can take: one function going
native or getting an edit rebuilds its own shard only. port_files.cmake still lists every wrapper; tx_shards.cmake says
what a shard holds, and CMakeLists.txt drops a shard one of whose wrappers is not in the list as written (a hook site's
copy, a nativised function): those compile one by one.

Nearest existing: gen_saturn_tx.write_chunk - Saturn's chunks hold the translated text itself, renamed in Python; here the
wrappers must stay files of their own (hook sites, natc, the per-function flags name them).
"""
import re

from tx_text import COMMENT

SIZE = 80
MARK = re.compile(r"^/\* shard:([ \w]*) \*/\n\Z", re.M)
INCLUDE = re.compile(r'#include "([^"]+\.c)"')
DEFINES = re.compile(r"^\w+ (\w+)\([^()]*\)\n\{", re.M)  # the wrapper's own function, its last definition
TOKEN = re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|^[ \t]*#.*$|[{};]', re.M)
HEAD = re.compile(r"(static\s+)?(?:(?:__)?inline\s+|__forceinline\s+)?(?:u32|s32|f32|int|void)\s+(\w+)\s*\([^()]*\)")
# Functions cl knows by name: defining one needs `#pragma function` under /O2 (C2169), or meets math.h's own.
INTRINSIC = {"abs", "labs", "memchr", "memcmp", "memcpy", "memmove", "memset", "strcat", "strcmp", "strcpy", "strlen"}
SCRATCH = "SH-4 scratch registers use runtime state."  # tx_port.SCRATCH_STATE, on a wrapper's first line
MATHS = {"acosf", "asinf", "atan2f", "atanf", "ceilf", "cosf", "expf", "fabsf", "floorf", "fmodf", "ldexpf", "log10f", "logf",
         "powf", "sinf", "sqrtf", "tanf"}


def statics(text):
    """The static names of a judged file, or None when a shard can't hold it (something other than functions of plain
    prototypes at its top level, or more than one external one)."""
    code, depth, at, names, external = COMMENT.sub(" ", text), 0, 0, set(), set()
    for m in TOKEN.finditer(code):
        t = m.group(0)
        if t == "{":
            if depth == 0:
                head = code[at:m.start()]
            depth += 1
        elif t == "}":
            depth -= 1
            at = m.end()
        elif depth == 0 and t == ";":
            head, at = code[at:m.start()], m.end()
        elif depth == 0:
            if t.split() != ["#include", '"tc_rt.h"'] or code[at:m.start()].strip():
                return None
            at = m.end()
            continue
        else:
            if t.lstrip().startswith("#"):
                return None
            continue
        if (t == "{" and depth == 1) or (t == ";" and depth == 0):
            h = HEAD.fullmatch(head.strip())
            if not h:
                return None
            (names if h.group(1) else external).add(h.group(2))
    return None if depth or code[at:].strip() or len(external) != 1 or names & external else sorted(names)


def pragma(sym):
    """The wrapper's line that lets the game define a function cl has built in."""
    return [f"#pragma function({sym})"] if sym in INTRINSIC else []


def mark(sym, text):
    """The wrapper's last line for a function (its C name sym) a shard can hold: [] for one it can't."""
    names = None if sym in INTRINSIC or sym in MATHS else statics(text)
    return [] if names is None else [f"/* shard: {' '.join(names)} */"]


def rewritten(tx_texts, out):
    """After the build passes that write C into a copy (not move_tables, which moves addresses only): what a wrapper read
    in its judged file need not hold for the copy. It keeps a unit of its own, and a body on the runtime's scratch
    registers says again that they are live at its calls (tx_direct.fpu_whole): the pass may have given it one."""
    for a, t in tx_texts.items():
        m = INCLUDE.search(t)
        if m and m.group(1).startswith(out.as_posix() + "/") and "/tx_move/" not in m.group(1):
            t = MARK.sub("", t)
            tx_texts[a] = t.replace("port_tx_whole = 0;", "port_tx_whole = 1;") if SCRATCH in t.split("\n", 1)[0] else t


def shards(tx_texts, taken, alone=()):
    """[(N, [(addr, its static names)])] over the translated functions {addr: wrapper}: those of taken a shard holds."""
    got, every = [], sorted(tx_texts)
    for i in range(0, len(every), SIZE):
        part = [(a, m.group(1).split()) for a in every[i:i + SIZE] if a in taken and a not in alone
                and (m := MARK.search(tx_texts[a]))]
        if len(part) > 1:
            got.append((i // SIZE, part))
    return got


def unit(part):
    """A shard's text."""
    lines = ["/* Generated by port/tools/tx_shard.py: translated functions in one unit; their static names take their address. */",
             '#include "tx_rt.h"']
    for a, names in part:
        lines += [f"#define {n} {n}_{a}" for n in names] + [f'#include "../tx/tx_{a}.c"'] + [f"#undef {n}" for n in names]
    return "\n".join(lines) + "\n"


def write(out, tx_texts, taken, alone, write_if_changed):
    """gen/tx_shard/txchunk_NNN.c and gen/tx_shards.cmake for this build's translated functions (taken); alone: those
    with a flag of their own. Returns the report's line."""
    folder, got = out / "tx_shard", shards(tx_texts, set(taken), set(alone))
    folder.mkdir(exist_ok=True)
    cm = ["# Generated by port/tools/tx_shard.py: the units of PORT_TX_SHARD and the wrappers each holds (CMakeLists.txt).",
          f'set(PORT_TX_CHUNKS {" ".join(f"{n:03d}" for n, _ in got) or chr(34) * 2})']
    for n, part in got:
        write_if_changed(folder / f"txchunk_{n:03d}.c", unit(part))
        cm += [f"set(PORT_TX_CHUNK_{n:03d}", *[f'  "{(out / "tx" / f"tx_{a}.c").as_posix()}"' for a, _ in part], ")"]
    write_if_changed(out / "tx_shards.cmake", "\n".join(cm) + "\n")
    names = [f"{a} {DEFINES.findall(tx_texts[a])[-1]}\n" for _, part in got for a, _ in part]  # perf_map.py names them by it
    write_if_changed(out / "tx_shards.txt", "".join(names))
    keep = {f"txchunk_{n:03d}.c" for n, _ in got}
    for old in folder.glob("txchunk_*.c"):
        if old.name not in keep:
            old.unlink()
    held = sum(len(p) for _, p in got)
    return f"translated units: {held} functions in {len(got)} shards of up to {SIZE}, {len(taken) - held} in units of their own"
