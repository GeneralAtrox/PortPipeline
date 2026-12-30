"""Libmatch bindings for XBP_ROLE_LIBC, including XAPI entries reached only through references.

Nearest existing: xbp_bound.py, which used to own the operation table and name decoding.
"""
import hashlib
import pathlib
import re

from xbp_xdk_bodies import CRT

# XBP_LIBC_* in runtime/xbp.h: C runtime and XAPI leaf functions the host answers (numbers must agree with the C enum)
LIBC = {"memmove": 1, "memcpy": 1, "strcpy": 2, "strstr": 3, "_alldiv": 4, "_allrem": 5, "_aulldiv": 6, "_aullrem": 7,
        "_aulldvrm": 8, "_aullshr": 9, "_allshr": 10, "QueryPerformanceCounter": 11, "OutputDebugStringA": 12,
        "_output": 13, "_woutput": 14, "_setjmp3": 15, "_setjmp": 15, "setjmp": 15, "longjmp": 16, "lstrcpynA": 17,
        "XLaunchNewImageA": 18, "XLaunchNewImage": 18, "memset": 19, "memcmp": 20,
        "strlen": 21, "strcmp": 22, "strncmp": 23}
SETJMP, LONGJMP, LSTRCPYNA, LAUNCH = 15, 16, 17, 18
HOST_ALWAYS = (1, 4, 5, 6, 7, 8, 9, 10, LONGJMP, LSTRCPYNA, LAUNCH, 19, 20, 21, 22, 23)  # the host answers these even when the translator took the body


def plain(name):
    """_D3DDevice_Swap@4 -> D3DDevice_Swap; ?Init@CDevice@D3D@@QAE... -> D3D::CDevice::Init"""
    m = re.fullmatch(r"[_@]?([A-Za-z0-9_]+?)(?:@\d+)?", name)
    if m:
        return m.group(1)
    m = re.match(r"\?([A-Za-z0-9_]+)@([A-Za-z0-9_@]+?)@@", name)
    if m:
        return "::".join(reversed(m.group(2).split("@"))) + "::" + m.group(1)
    return name


def _op(name):
    op = LIBC.get(plain(name), LIBC.get(name))
    if op in HOST_ALWAYS and op not in (LONGJMP, LSTRCPYNA, LAUNCH) and "@" in name:
        return None
    # We pop exactly two stack arguments. Never bind a fastcall or another arity.
    if op == LAUNCH and not re.fullmatch(r"_?XLaunchNewImageA?(?:@8)?", name):
        return None
    return op


def libc_ops(tsv, image=None, base=0):
    """Map guest entry points to (operation, name) only when all candidate names agree."""
    tsv, out = pathlib.Path(tsv), {}
    if tsv.exists():
        for line in tsv.read_text(encoding="utf-8").splitlines()[1:]:
            f = line.split("\t")
            if len(f) < 6 or f[2].split(":")[0].upper() not in ("LIBCMT", "XAPILIB"):
                continue
            names = f[1].split("|")
            ops = {_op(n) for n in names}
            if len(ops) == 1 and None not in ops:
                a, op = int(f[0], 16), ops.pop()
                if image is not None and op in HOST_ALWAYS and op not in (LONGJMP, LSTRCPYNA, LAUNCH):
                    size = int(f[4] or 0)
                    start = a - base
                    if not 0 <= start <= len(image) - size:
                        continue
                    if (size, hashlib.sha256(image[start:start+size]).hexdigest()) not in CRT.get(op, ()):
                        continue
                out[a] = (op, plain(names[0]))

    # Some XDK launch bodies have no fingerprint. Libmatch records the
    # public symbol at its call target instead. Exclude data and local symbols.
    ref = tsv.with_name("xdk_referenced.tsv")
    if ref.exists():
        for line in ref.read_text(encoding="utf-8").splitlines()[1:]:
            f = line.split("\t")
            if len(f) == 4 and not f[2] and f[3] == "code" and _op(f[1]) == LAUNCH:
                out.setdefault(int(f[0], 16), (LAUNCH, plain(f[1])))
    return out
