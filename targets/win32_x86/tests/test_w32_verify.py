"""Exercise remote evidence checks using synthetic frames, never a game."""
from pathlib import PureWindowsPath
import struct

import pytest

from test_w32_port import TOOLS


def verifier():
    path = TOOLS/"verify_halo.ps1"
    source = path.read_text(encoding="ascii").split("@'\n", 1)[1].split("\n'@", 1)[0]
    ns = {"__name__": "test_verifier"}
    exec(compile(source, str(path), "exec"), ns)
    return ns


def capture(root, name, n):
    pixels = struct.pack("<HBBBB", n, 0, 20, 30, 40)
    header = bytearray(54)
    header[:2] = b"BM"
    struct.pack_into("<I", header, 10, 54)
    struct.pack_into("<iiHHI", header, 18, 2, 1, 1, 24, 0)
    if name:
        (root/f"route_{name}.bmp").write_bytes(header+pixels+bytes(2))
    h = 2166136261
    for b in pixels[:3]+b"\0"+pixels[3:]+b"\0":
        h = ((h ^ b)*16777619) & 0xffffffff
    return f"{h:08x}"


@pytest.mark.parametrize("game", ["halo", "fable", "bw1", "bw2", "q2_gl"])
def test_live_gate(tmp_path, game):
    driver = verifier()
    resources = driver["PROFILES"][game][-2]
    log = [f"read media\\{name} 16" for name in resources]
    if game == "q2_gl":
        log += ["DllMain ref_gl.dll reason=1 gen=1", "import opengl32.dll!wglCreateContext"]
    else:
        if game == "bw1":
            log += [f"read Data/{folder}/sample.sad 9" for folder in ("Music", "SFX", "Dialogue")]
        factory = "ddraw.dll!DirectDrawCreateEx" if game == "bw1" else "d3d9.dll!Direct3DCreate9"
        log += ["import " + factory, "historical GPU pick frame=301",
                "route pixel=1,1 draw=2 guest=00401000 layers=1"]
    if game in ("bw1", "bw2"):
        log.append("DllMain PlugIns/ScriptLibraryR.dll reason=1 gen=1")
    for n in range(1, 303):
        rgb = capture(tmp_path, {1: "first", 302: "last"}.get(n), n)
        log.append(f"frame={n} size=2x1 index=0 xrgb={rgb} nonblank=1 ms={n} audio={n:08x} samples={n}")
    log += ["route first=1", "route begin=2 end=302 elapsed_us=10000000 nonzero=120",
            f"preview cancelled frame=302 xrgb={rgb} audio=0000012e",
            f"rewind committed frame=301 xrgb={capture(tmp_path, None, 301)} audio=0000012d samples=301",
            "pcm=0000012d", "W32 exit=0 frames=301 nonblank=301 ms=301 hook_count=0"]
    text = "\n".join(log)
    proof = driver["verify"](tmp_path, game, resources, text)
    assert proof["distinct_fps"] == 30 and len(proof["shots"]) == 2
    for bad in [text.replace("nonzero=120", "nonzero=0"), text.replace("10000000", "10000001"),
                text.replace("committed frame=301", "committed frame=302"), text.replace("hook_count=0", "hook_count=1")]:
        with pytest.raises(RuntimeError):
            driver["verify"](tmp_path, game, resources, bad)
    capture(tmp_path, "last", 123)
    with pytest.raises(RuntimeError, match="XRGB"):
        driver["verify"](tmp_path, game, resources, text)


def test_bw1_launcher():
    driver = verifier()
    _, modules, _, packs, roots, slots, _, tail, key, *_ = driver["PROFILES"]["bw1"]
    assert (len(modules), roots, slots) == (12, 43607, 2571)
    assert modules[10] == "Plug Ins/ScriptLibraryR.dll" and tail == "-NOINETCONN"
    assert packs.split() == ["ddraw", "audio", "input", "gdi", "net", "d3d_common", "d3d7"]
    args = ["--addons", "off", "--install-key", key]
    play = driver["play_command"]
    assert "--cdrom" not in play(args, None)
    assert play(args, PureWindowsPath("E:/")).endswith(' --cdrom "E:/"\n')
    line = play(args, PureWindowsPath("D:/BW1 & 100%/Disc 1!"))
    assert "DisableDelayedExpansion" in line and '--addons off --install-key "' + key + '"' in line
    assert line.endswith(' --cdrom "D:/BW1 & 100%%/Disc 1!"\n')


def test_live_options():
    driver = verifier()
    options = driver["route_options"]
    assert driver["PROFILES"]["bw2"][7] == "NOFULLSCREEN"
    assert options("bw2", None, None, None) == []
    tail = "NOFULLSCREEN NEWGAME"
    assert options("bw2", tail, None, None) == ["--guest-args", tail]
    disc = PureWindowsPath("E:/")
    assert options("bw1", None, disc, "BNW") == [
        "--guest-args", "-NEWGAME -NOINETCONN", "--cdrom", disc, "--cdrom-label", "BNW"]
    assert driver["play_command"]([], disc, "BNW").endswith(' --cdrom "E:/" --cdrom-label "BNW"\n')
    for args in [("bw1", tail, None, None), ("bw2", "--addons", None, None),
                 ("bw1", None, None, "BNW"), ("bw1", None, disc, 'unsafe"&')]:
        with pytest.raises(RuntimeError):
            options(*args)
