"""Rebuild the paired Viva Pinata shader inputs for the cached-object build.
Usage: python refresh_shaders.py DECOMP USERDATA/shader_capture STAGING
Nearest existing: port/tools/gen_xbox.py builds the same pair during translation.
"""
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from shader_convert import c_table, coff_obj
from shader_decode import made_key


def refresh(ws, capture, out):
    if not (ws / "shaders/f71ac0dd.bin").is_file():
        raise ValueError("Expected the Viva Pinata workspace with extracted shaders")
    if not (capture / "fb49c0d9.bin").is_file():
        raise ValueError("Missing the captured fb49c0d9 pixel shader")
    for file in capture.glob("*.bin"):
        if made_key(file.read_bytes()) != int(file.stem, 16):
            raise ValueError(f"Shader key mismatch in {file}")
    out.mkdir(parents=True, exist_ok=True)
    report = out / "shaders.json"
    base = json.loads((ws / "image.json").read_text()).get("load_address", 0x82000000)
    text, blob = c_table(ws / "image.bin", base, [ws / "shaders", capture],
                         code=out / "shader_cache", report=report)
    compiled = {r["addr"] for r in json.loads(report.read_text()) if r["bytecode"]}
    missing = {p.stem.lower() for p in capture.glob("*.bin")} | {"f71ac0dd"}
    if missing - compiled:
        raise ValueError(f"Shaders without bytecode: {sorted(missing - compiled)}")
    (out / "shaders.c").write_text(text, encoding="utf-8")
    (out / "shader_dxbc.obj").write_bytes(coff_obj(blob, "xb_shader_dxbc"))


if __name__ == "__main__":
    refresh(*map(Path, sys.argv[1:]))
