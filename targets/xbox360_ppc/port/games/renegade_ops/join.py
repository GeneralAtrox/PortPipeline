"""Join translated Renegade Ops XEX workspaces before compiling the native host.

gen_xbox normally builds one module. Here each DLL has its own catalogue and
translation cache. They share one sorted dispatch table and one set of kernel
variables with the executable. Run this after translating the five workspaces.
"""
import json
import os
import re
from pathlib import Path
import struct
import sys

HERE = Path(__file__).resolve().parent
MODULES = ("FragmentBundle_F", "GuiFragments_F", "EffectFragments_F", "Pf2DFragments_F")


def shader_bundle(work):
    """Use the runtime key and check every variant before sharing a vertex shader.

    The two programs at f51660f2 swap the operands of one add. They have
    identical fetches and the compiler produces identical bytecode.
    """
    from shader_convert import Shader, container_at
    from shader_decode import made_key
    from shader_bytecode import Bytecode

    data = (work / "data/Shaders_F.shader_bundle").read_bytes()
    folder = work / "ws/shaders"
    folder.mkdir(exist_ok=True)
    shaders = {}
    compiler = Bytecode(work / "build/shader_cache")

    def signature(blob, key):
        shader = Shader(container_at(blob, 0, key))
        text = shader.hlsl()
        if shader.kind != "vs":
            raise ValueError(f"pixel shader key collision {key:08x}")
        vertex = compiler._compile(text, "vs_5_0")
        domain = compiler._compile("#define XB_PATCH_DOMAIN 1\n" + text, "ds_5_0")
        if not vertex or not domain:
            raise ValueError(f"failed to compile variants at {key:08x}")
        return vertex, domain, shader.fetch_at, shader.vfetch

    for match in re.finditer(rb"\x10\x2a\x11[\x00\x01\x11\x40\x41]", data):
        pos = match.start()
        info = container_at(data, pos, 0)
        if not info:
            continue
        length = info["size"] + struct.unpack_from(">I", data, pos + 8)[0]
        blob = data[pos:pos + length]
        key = made_key(blob)
        other = shaders.setdefault(key, blob)
        if other != blob and signature(other, key) != signature(blob, key):
            raise ValueError(f"distinct programs share key {key:08x}")
    if len(shaders) != 381:
        raise ValueError(f"expected 381 shader keys, found {len(shaders)}")
    for key, blob in shaders.items():
        (folder / f"{key:08x}.bin").write_bytes(blob)


def join(game):
    work = game / ".work/ro"
    build = work / "build"
    ws = work / "ws"
    os.environ["DECOMP_PROJECT"] = str(build / "project")
    sys.path.insert(0, str(HERE.parents[1] / "tools"))
    import gen_xbox
    import scene_map

    shader_bundle(work)
    starts = set()
    kernel = gen_xbox.Kit(ws, build, HERE)
    kernel.open()
    variables = {(i["library"], i["ordinal"]): i["value"] for i in kernel.ws.imports
                 if i["kind"] == "variable"}
    for name in MODULES:
        directory = work / name
        meta = json.loads((directory / "image.json").read_text())
        image = bytearray((directory / "image.bin").read_bytes())
        base = meta["load_address"]
        if meta["tls"] or len(image) != meta["image_size"]:
            raise ValueError(f"{name}: unexpected module layout")
        for imp in meta["imports"]:
            if imp["kind"] == "variable":
                value = variables[imp["library"], imp["ordinal"]]
                struct.pack_into(">I", image, imp["slot"] - base, value)
            elif imp.get("thunk"):
                kernel.ws.imports.append(imp)
        functions = {int(f.stem[3:], 16) for f in (directory / "build/gen").glob("fn_*.c")}
        if meta["entry_point"] not in functions or starts.intersection(functions):
            raise ValueError(f"{name}: incomplete or overlapping module")
        starts.update(functions)
        (ws / (name + ".dll.bin")).write_bytes(image)
    main = kernel.have()
    if main.intersection(starts):
        raise ValueError("overlapping executable and module addresses")
    kernel.have = lambda: main | starts
    functions = kernel.write_tables()
    (build / "gen/scene_map.c").write_text(scene_map.scene_map_c({"dir": ws}, "", "", header=""))
    print(f"{len(main)} executable + {len(starts)} DLL functions = {len(functions)} entries")


if __name__ == "__main__":
    join(Path(sys.argv[1]).resolve())
