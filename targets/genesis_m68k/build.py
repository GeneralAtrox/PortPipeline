"""Build the native dispatcher for a supplied cartridge and recorded PC set."""
import argparse
from functools import cache
import os
from pathlib import Path
import struct
import subprocess
from translate import CartInsn, decode
from gen_nativise import passes
from gen_native_c import NativeC, arguments, check_trace, select


@cache
def audio_objects(directory, optimization="/O2"):
    chips, ym = os.getenv("CHIPS"), os.getenv("YM")
    if not chips and not ym:
        return []
    if not chips or not ym:
        raise ValueError("Set both CHIPS and YM to enable Genesis audio")
    sources = [Path(__file__).resolve().parent / "audio" / "audio.cpp"]
    sources.extend(Path(ym) / ("ymfm_" + name + ".cpp") for name in ("opn", "adpcm", "ssg"))
    subprocess.run(["cl", "/nologo", "/c", optimization, "/MT", "/EHsc", "/std:c++17",
                    "/external:I"+chips, "/external:I"+ym, "/external:W0",
                    "/W4", "/WX", sources[0]], cwd=directory, check=True)
    subprocess.run(["cl", "/nologo", "/c", optimization, "/MT", "/EHsc", "/std:c++17",
                    "/I"+ym, *sources[1:]], cwd=directory, check=True)
    return ["/DGEN_AUDIO", *(src.stem+".obj" for src in sources)]


def compile_shards(flags):
    manifest = Path("gen_sources.txt")
    if not manifest.exists():
        return []
    names = manifest.read_text().splitlines()
    if not names:
        return []
    args = [*flags, "/I"+str(Path(__file__).resolve().parent), "/MP10", "/c", *names]
    Path("gen_compile.rsp").write_text("\n".join(subprocess.list2cmdline([str(a)]) for a in args))
    subprocess.run(["cl", "@gen_compile.rsp"], check=True)
    objects = [str(Path(name).with_suffix(".obj").resolve()) for name in names]
    rsp = Path("gen_objects.rsp").resolve()
    rsp.write_text("\n".join(subprocess.list2cmdline([obj]) for obj in objects))
    return ["@"+str(rsp)]


def generate(cases, data, nativise="off", leaders=(), native=None):
    native = native or NativeC()
    native.refuse_hooks(leaders)
    source = Path("generated.inc").resolve()
    digest = 2166136261
    for byte in data:
        digest = ((digest ^ byte) * 16777619) & 0xffffffff
    cases = native.keep(cases)
    passes(nativise)
    if cases or native.routines:
        from block_emit import generate_blocks
        generate_blocks(cases, nativise, leaders, native.cases())
        if native.routines:
            Path("native_table.inc").write_text(native.table())
            with Path("gen_sources.txt").open("a") as shards:
                shards.write("".join(name + "\n" for name in native.units()))
            print(f"native_c: {len(native)} routines, {native.digest.hex()}", flush=True)
        source.write_text("#define GEN_NATIVE 1\nint translated(void);\n")
        return source, digest
    Path("gen_sources.txt").write_text("")
    source.write_text("static int translated(void) { return 0; }\n")
    return source, digest


def build(cases, name, dll=False, data=b"", play=None, nativise="off", native=None):
    source, digest = generate(cases, data, nativise, native=native)
    native = native or NativeC()
    shards = compile_shards(["/nologo", "/O2", "/MT", "/W4", "/WX", "/std:c11",
                             *(["/DPLAY"] if play is not None else [])])
    flags = ["/nologo", "/O2", "/W4", "/WX", "/MT", "/D_CRT_SECURE_NO_WARNINGS", *native.flags()]
    libraries = []
    if play is not None:
        subprocess.run(["cl", *flags, "/c", "/EHsc", "/std:c++17",
                        Path(__file__).with_name("session.cpp")], check=True)
        flags += ["/DPLAY", f"/DREGION={play}"]
        libraries += ["session.obj", "user32.lib", "gdi32.lib", "winmm.lib"]
    if dll:
        flags.append("/LD")
    else:
        audio = audio_objects(source.parent)
        if audio:
            flags.append(audio[0])
            libraries.extend(audio[1:])
    subprocess.run(["cl", *flags, "/std:c11", "/I"+str(source.parent),
                    f"/DEXPECTED={digest if data else 0}u", "/Fe:" + name,
                    Path(__file__).resolve().with_name("machine.c"),
                    *shards, *libraries, "/link", "/WX"], check=True)


def lift(data, *paths):
    pcs = {pc for path in paths for pc, in struct.iter_unpack("<I", path.read_bytes())}
    for pc in sorted(pcs):
        item, _ = decode(data, pc)
        if not item:
            continue
        try:
            ins = CartInsn(data, pc)
        except (IndexError, ValueError):
            continue
        if not ins.fb and ins.agrees(item[1]):
            yield ins


def replay(rom, prefix, region, runs, nativise="off", native=("off", None)):
    """Each run supplies a trace prefix, frame count and input environment.
    native: gen_native_c.select's mode and manifests. The recording is always the original."""
    passes(nativise)
    data = rom.read_bytes()
    package = select(*native, data)
    traces = [Path(name + ".pcs") for name, _, _ in runs]
    env = os.environ.copy()
    for key in ("GENESIS_NO_START", "GENESIS_NEUTRAL", "GENESIS_SAVE_DIR"):
        env.pop(key, None)
    audio = audio_objects(Path.cwd())
    reference = {}
    for stage in ("record", "native"):
        cases = [] if stage == "record" else list(lift(data, *traces))
        print(stage, len(cases), flush=True)
        exe = Path(prefix + stage + ".exe").resolve()
        build(cases, str(exe), data=data, nativise=nativise, native=package if stage == "native" else None)
        for name, frames, inputs in runs:
            output = name + (".pcs" if stage == "record" else ".native")
            print(output, flush=True)
            if audio and frames >= 600:
                env["GENESIS_CHECK_PCM"] = "1"
            else:
                env.pop("GENESIS_CHECK_PCM", None)
            result = subprocess.run([exe, rom, output, str(region), str(frames)],
                                    env={**env, **inputs}, stdout=subprocess.PIPE, text=True)
            print(result.stdout, end="", flush=True)
            result.check_returncode()
            if stage == "native":
                recorded = Path(name + ".pcs")
                if not check_trace(recorded.read_bytes(), Path(output).read_bytes(), package):
                    raise RuntimeError(f"PC trace regression in {name}")
                for frame in range(60, frames+1, 60):
                    if Path(f"{recorded}.{frame}").read_bytes() != Path(f"{output}.{frame}").read_bytes():
                        raise RuntimeError(f"video regression in {name} at frame {frame}")
            if audio:
                summary = [line for line in result.stdout.splitlines() if line.startswith("pcm ")]
                if len(summary) != 1 or reference.setdefault(name, summary) != summary:
                    raise RuntimeError(f"PCM regression in {name}: {summary}")
    build(cases, prefix+"play.exe", data=data, play=region, nativise=nativise, native=package)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("rom", type=Path)
    parser.add_argument("prefix")
    parser.add_argument("region", choices=["USA", "Europe", "Japan"])
    parser.add_argument("--frames", type=int, default=720)
    parser.add_argument("--nativise", default="off")
    arguments(parser)
    args = parser.parse_args()
    region = {"USA":128, "Europe":192, "Japan":0}[args.region]
    replay(args.rom, args.prefix, region, [(args.prefix, args.frames, {})], args.nativise,
           (args.native_c, args.native_c_manifest))
