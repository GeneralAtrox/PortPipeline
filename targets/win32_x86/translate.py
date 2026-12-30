"""The kit's translator contract (docs/TRANSLATOR_STAGE.md) for winx86, the Win32 (x86-32 PE) translator: one function of
the workspace (image.bin, image.json, catalog_inputs.json from tools/catalog_inputs.py) to C on the shared x86 core.

Nearest existing: targets/xbox_x86/translate.py - the same file for the other package.

usage: python translate.py --repo DIR --workspace DIR --addr HEX --out FILE [--meta FILE] [--target-json FILE]
Exit 0: --out holds the C. Exit 3: no translation ("not translated: <mnemonic or feature>" on stderr). Anything
else: the translator crashed.
"""
import argparse
import pathlib
import sys

NO_TRANSLATION = 3


def main():
    ap = argparse.ArgumentParser()
    for k in ("--repo", "--workspace", "--addr", "--out"):
        ap.add_argument(k, required=True)
    for k in ("--meta", "--target-json"):
        ap.add_argument(k)
    a = ap.parse_args()
    sys.path.insert(0, a.repo)
    from winx86 import func, workspace
    ws = workspace.Workspace(a.workspace)
    addr = int(a.addr, 16)
    if addr not in ws.functions:
        print(f"winx86: {a.addr} is not a function of catalog_inputs.json", file=sys.stderr)
        return NO_TRANSLATION
    res = func.translate(ws, addr)
    if res.c is None:
        print(f"winx86: {res.why}", file=sys.stderr)
        return NO_TRANSLATION
    pathlib.Path(a.out).write_text(res.c, encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
