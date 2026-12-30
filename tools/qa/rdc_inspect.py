"""Triage a flagged Stage 2 route with native pass deltas and independent GPU evidence.

Nearest existing: tools/qa/ref_compare.py - ranks pass images but cannot replay a checkpoint or inspect GPU events.
Use --checkpoint route_meta.json --out NEW_DIR. For xemu or FlycastRedux provide
a replay-ready --reference-cmd JSON argv or xemu/flycast.exe and rdc_args in the
route. Set rdc_frame there if emulator presents differ from guest frame numbers.
"""
import argparse
import json
import io
import re
import tempfile
import xml.etree.ElementTree as ET
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

def queue_capture():
    # Executed by qrenderdoc's embedded Python on the private desktop.
    import renderdoc as rd
    ident, frame = map(int, os.environ["PG_RDC_QUEUE"].split(","))
    target = rd.CreateTargetControl("", ident, "Phangrade QA", False)
    if not target: return 2
    try:
        target.QueueCapture(frame, 1)
        while target.Connected():
            if target.ReceiveMessage(None).type == rd.TargetControlMessageType.NewCapture:
                return 0
        return 3
    finally:
        target.Shutdown()

if "PG_RDC_QUEUE" in os.environ:
    sys.exit(queue_capture())

from xml.parsers import expat
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
_PF = os.getenv("ProgramFiles")
CMD = shutil.which("renderdoccmd") or (str(Path(_PF) / "RenderDoc/renderdoccmd.exe") if _PF else "renderdoccmd")
REFERENCES = {"xbox_x86": "xemu", "dreamcast_sh4": "flycast", "gamecube_ppc": "dolphin",
              "xbox360_ppc": "xenia", "saturn_sh2": "saturn", "gba_arm7": "gba"}
D3D = {"xbox_x86", "dreamcast_sh4", "gamecube_ppc", "xbox360_ppc"}
ERRORS = (OSError, ValueError, RuntimeError, subprocess.SubprocessError, expat.ExpatError, KeyError, TypeError)

def parse_xml(path, passes=None):
    """Count events without materialising RenderDoc's large embedded buffers."""
    stats = dict(chunks=0, draws=0, dispatches=0, target_binds=0)

    contexts, builder = {}, None

    def start(tag, attrs):
        nonlocal builder
        tag = tag.split(":")[-1]
        if passes is not None:
            if builder is not None or tag.lower() in ("chunk", "event", "drawcall", "action"):
                builder = builder or ET.TreeBuilder()
                builder.start(tag, attrs)
        if tag != "chunk" or not attrs.get("name"):
            return
        name = attrs["name"].lower()
        stats["chunks"] += 1
        stats["draws"] += int("draw" in name and "drawbuffer" not in name)
        stats["dispatches"] += int("dispatch" in name)
        stats["target_binds"] += int("setrendertargets" in name or "beginrenderpass" in name)
    def end(tag):
        nonlocal builder
        if builder is None:
            return
        tag = tag.split(":")[-1]
        event = builder.end(tag)
        if tag.lower() in ("chunk", "event", "drawcall", "action"):
            record_event(event, passes, contexts)
            builder = None

    parser = expat.ParserCreate()
    parser.StartElementHandler = start
    if passes is not None:
        parser.EndElementHandler = end
        parser.CharacterDataHandler = lambda data: builder.data(data) if builder is not None else None
    if isinstance(path, io.TextIOBase):
        parser.Parse(path.read(), True)
    elif hasattr(path, "read"):
        parser.ParseFile(path)
    else:
        with Path(path).open("rb") as stream:
            parser.ParseFile(stream)
    if not stats["chunks"] and not passes: raise ValueError("no RenderDoc chunks in XML")
    return stats

def run(cmd, cwd, timeout, env=None, mismatch=False):
    result = subprocess.run(list(map(str, cmd)), cwd=cwd, env=env, capture_output=True, timeout=timeout,
                            text=True, errors="replace", creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    if result.returncode and not (mismatch and result.returncode == 1 and result.stdout.strip()):
        raise RuntimeError(f"{cmd[0]} exited {result.returncode} {(result.stderr or result.stdout)[-600:]}")
    return dict(exit_code=result.returncode, output=result.stdout.strip())

def convert(rdc, xml, cmd, timeout):
    run([cmd or CMD, "convert", "-f", rdc, "-c", "xml", "-o", xml], rdc.parent, timeout)

def validate(rdc, cmd=CMD, timeout=120):
    rdc = Path(rdc).resolve()
    xml = rdc.with_suffix(".xml")
    if not rdc.is_file() or not rdc.stat().st_size or xml.exists():
        raise ValueError(f"missing capture or existing XML for {rdc}")
    convert(rdc, xml, cmd, timeout)
    return dict(rdc=str(rdc), xml=str(xml), **parse_xml(xml))

def capture(argv, frame, out, cmd, timeout):
    import psutil
    from tools.qa.ref_xemu import HiddenProcess
    exe = Path(argv[0]).resolve()
    if not exe.is_file() or frame < 1:
        raise ValueError("expected a reference executable and positive present number")
    began = time.time()
    launch = HiddenProcess(capture_command(exe, out, argv[1:], cmd, wait=False), out)
    controller = None
    try:
        ident = launch.wait(timeout)  # without -w renderdoccmd returns the target control ID
        if not 1024 <= ident <= 65535:
            raise RuntimeError(f"RenderDoc launch failed ({ident})")
        env = dict(os.environ, PG_RDC_QUEUE=f"{ident},{frame}")
        controller = HiddenProcess([str(Path(cmd).with_name("qrenderdoc.exe")), "--python", str(Path(__file__).resolve())], out, env)
        if controller.wait(timeout):
            raise RuntimeError("RenderDoc target did not confirm the reference frame")
    finally:
        for proc in (controller, launch):
            if proc and proc.poll() is None:
                proc.stop(0)
        for child in psutil.process_iter(["ppid", "exe", "create_time"]):
            if child.info["ppid"] == launch.pid and (child.info["create_time"] or 0) >= began and child.info["exe"] and Path(child.info["exe"]) == exe:
                child.terminate()
    files = list(out.glob("reference*.rdc"))
    if len(files) != 1:
        raise RuntimeError(f"expected one reference capture, found {len(files)}")
    return validate(files[0], cmd, timeout)

def native(meta, base, out, actions, timeout, result):
    c, f = meta["console"], int(meta["capture_frame"])
    state, rec = base / (meta.get("pre_state_file") or "slot1.state"), base / (meta.get("ptrec_file") or "session.ptrec")
    pack = out / "gpupack"
    skip = set("--state-load --state-save --record --replay --stop-at --frames --scene-dump-at --scene-dir --scene-state "
               "--audio-pcm --wav --audio-dump --gba-frame-dump --shot-frames --dump-frames --dump-dir --fcap-pack "
               "--data-directory --save-dir --save --log --live-input --rdc-dir --rdc-frames --dump-passes --dump-passes-dir".split())
    use_state = c != "xbox360_ppc" and state.is_file()
    if not use_state: skip.update(("--input", "--pad"))
    args = iter(meta.get("native_args", []))
    cmd = [meta["native_exe"], "--headless", "--live-input", "off", "--record", "off", "--data-directory", out, "--log", out/"run.log"]
    for arg in args:
        if arg in skip:
            next(args, None)
        elif arg not in ("--headless", "--state-keep-vblank"):
            cmd.append(arg)
    if use_state:
        cmd += ["--state-keep-vblank", "--state-load", f"1:{state}"]
    elif rec.is_file():
        cmd += ["--replay", rec]
    else:
        raise ValueError("missing checkpoint state or input recording")
    cmd += ["--frames" if c == "gba_arm7" else "--stop-at", f+1]
    env = dict(os.environ, PORT_DATA_DIR=str(out), SDL_AUDIODRIVER="dummy")
    if c == "xbox360_ppc":
        env.update(XB_GAME_DIR=str((base/meta["source"]).parent), XB_SAVE_DIR=str(out/"saves"))
        env.update(XB_FCAP_DIR=str(out), XB_FCAP_AT=str(f-1))
    if c == "saturn_sh2":
        env.update(SAT_WRITE_GPUPACK=str(pack), SAT_GPUPACK_VB=str(f))
        cmd += ["--save", out/"save.bin", "--vdp1", "soft", "--vdp2", "soft"]
    if c == "gba_arm7": cmd += ["--fcap-pack", f"{pack}:{f}"]
    if "passes" in actions and c != "gba_arm7":
        cmd += ["--dump-passes", f, "--dump-passes-dir", out/"passes"]
    if "rdc" in actions and c in D3D:
        cmd += ["--rdc-frames", f, "--rdc-dir", out/"rdc"]
    result.update(mode="state" if use_state else "replay", command=list(map(str, cmd)))
    start = time.monotonic()
    run(cmd, out, timeout, env)
    result["elapsed_s"] = round(time.monotonic()-start, 3)
    if "passes" in actions and c != "gba_arm7":
        path = out/"passes/passes.json"
        doc = json.loads(path.read_text(encoding="utf-8"))
        if doc["schema"] != "phangrade.gpu_passes.v1" or doc["frame"] != f or doc["console"] != c or not doc["passes"]:
            raise ValueError("empty or mismatched passes.json")
        names = [p["pass_png"] for p in doc["passes"] if p.get("pass_png") and p["rt"]["is_backbuffer"]]
        if not any((path.parent/n).is_file() and (path.parent/n.replace("pass_", "delta_", 1)).is_file() for n in names):
            raise ValueError("no backbuffer pass and delta pair to rank")
        result["passes"] = str(path)

def reference(meta, base, out, cmd, timeout, argv, trace):
    c, frame = meta["console"], int(meta["capture_frame"])
    name = REFERENCES[c]
    opts = meta.get(name) or {}
    if name in ("xemu", "flycast"):
        if not argv and opts.get("exe") and isinstance(opts.get("rdc_args"), list):
            argv = [str(base/opts["exe"]), *opts["rdc_args"]]
        if not isinstance(argv, list) or not argv or not all(isinstance(a, str) for a in argv):
            raise ValueError(f"{name} needs replay-ready --reference-cmd or exe and rdc_args")
        return capture(argv, int(opts.get("rdc_frame", frame)), out, cmd, timeout)
    pack = out/"gpupack"
    if not (pack/("gba_scanlines.bin" if name == "gba" else "manifest.json")).is_file():
        pack = base/(meta.get("gpupack_dir") or "gpupack")
    if name in ("dolphin", "saturn") and (pack/"manifest.json").exists():
        saved = json.loads((pack/"manifest.json").read_text(encoding="utf-8"))["frame"]
        if int(saved) != frame:
            raise ValueError(f"GPU pack frame {saved} differs from {frame}")
    kit = ROOT/"targets"/c
    path = kit/"port/tools"
    if name == "xenia":
        trace = trace or opts.get("xtr") or next(base.glob("*.xtr"), None)
        if not trace:
            raise ValueError("missing Xenia .xtr trace")
        raw = next(out.rglob("frame.jsonl"), pack/"stream.bin")
        args = [path/"xb_xtr_diff.py", base/trace, raw, "--json"]
    elif name == "dolphin":
        dff = trace or opts.get("dff")
        fifo = ["import-dff", base/dff, out/"fifo"] if dff else ["export-dff", pack, out/"reference.dff"]
        args = [path/"gc_gpu_oracle.py", *fifo]
    elif name == "saturn":
        args = [kit/"tools/sat_gpu_oracle.py", "bisect", "--pack", pack, "--out", out/"bisect"]
    else:
        args = [path/"gba_gpu_oracle.py", "--pack", pack, "--exe", out/"gba_replay.exe", "--build", "--out", out/"reference.rgba"]
    report = run([sys.executable, "-B", *args], out, timeout, mismatch=name != "dolphin")
    return dict(command=list(map(str, args)), status="mismatch" if report["exit_code"] else "ok", **report)

def triage(checkpoint, out, actions="passes,rdc", *, cmd=CMD, timeout=120, reference_cmd=None, trace=None):
    path, out = Path(checkpoint).resolve(), Path(out).resolve()
    if path.is_dir(): path /= "route_meta.json"
    meta = json.loads(path.read_text(encoding="utf-8"))
    c, frame = meta["console"], int(meta["capture_frame"])
    if c not in REFERENCES or frame < 1 or actions not in ("passes", "rdc", "passes,rdc"):
        raise ValueError("unsupported console, frame or action")
    out.mkdir(parents=True, exist_ok=True)
    if any(out.iterdir()): raise ValueError("use an empty triage output directory")
    result = dict(console=c, frame=frame, native={}, reference={"backend": REFERENCES[c]}, errors={})
    try:
        native(meta, path.parent, out, actions, timeout, result["native"])
    except ERRORS as exc:
        result["errors"]["native"] = str(exc)
    if "rdc" in actions and c in D3D:
        try:
            result["native"]["capture"] = validate(out/f"rdc/frame_{frame:05d}.rdc", cmd, timeout)
        except ERRORS as exc:
            result["errors"]["rdc"] = str(exc)
    if "rdc" in actions or c not in D3D:
        try:
            result["reference"].update(reference(meta, path.parent, out, cmd, timeout, reference_cmd, trace))
        except ERRORS as exc:
            result["errors"]["reference"] = str(exc)
    (out/"rdc_summary.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    return result

def capture_command(exe, out, args=(), rdc_cmd=None, wait=True):
    # RenderDoc 1.44 has a presence-only validation switch. Omission means --opt-api-validation=0.
    exe = Path(exe).resolve()
    cmd = str(rdc_cmd or CMD)
    prefix = Path(out).resolve() / ('capture' if wait else 'reference')
    return [shutil.which(cmd) or cmd, 'capture', *(['-w'] if wait else []), '-c', str(prefix),
            '-d', str(exe.parent), '--', str(exe), *args]

def rdc_capture(exe=None, out='.', args=(), rdc_cmd=None):
    """Find the newest capture, or wait for a launched game to exit and return a fresh capture."""
    out = Path(out)
    if exe:
        out.mkdir(parents=True, exist_ok=True)
        before = {p: p.stat().st_mtime_ns for p in out.glob('capture*.rdc')}
        subprocess.run(capture_command(exe, out, args, rdc_cmd), check=True)
        files = [p for p in out.glob('capture*.rdc') if before.get(p) != p.stat().st_mtime_ns]
    else:
        files = list(out.glob('*.rdc'))
    files = [p for p in files if p.is_file()]
    if not files:
        raise FileNotFoundError(f'no capture in {out} (trigger RenderDoc with F12 during play)')
    return max(files, key=lambda p: p.stat().st_mtime_ns)

def _value(node):
    """Preserve named fields and repeated array entries from RenderDoc's structured XML."""
    if not len(node):
        return node.get('value') or (node.text or '').strip() or dict(node.attrib)
    names = [child.get('name', child.tag) for child in node]
    values = [_value(child) for child in node]
    if node.tag == 'array' or len(set(names)) != len(names):
        return values
    return dict(zip(names, values))

def _bindings(event, pattern):
    found = [v for k, v in event.attrib.items() if re.search(pattern, k, re.I)]

    def visit(parent):
        for child in parent:
            if re.search(pattern, child.get('name', child.tag), re.I):
                value = _value(child)
                found.extend(value if isinstance(value, list) else [value])
            else:
                visit(child)
    visit(event)
    return found

def _start(passes, name, event, targets):
    record = dict(index=len(passes), name=name, chunk=event.get('chunkIndex'),
                  draw_count=0, render_targets=targets, viewports=[], scissors=[])
    passes.append(record)
    return record

def record_event(event, passes, contexts):
    """Track dynamic state by command buffer in recording order."""
    name = event.get('name') or event.get('type') or event.tag
    api = re.sub(r'[\s_]', '', name.split('(')[0].split('::')[-1].lower())
    api = re.sub(r'^(?:d3d11|d3d12|list|context)\.?', '', api)
    context = next((n.text for n in event if n.get('name', '').lower() in
                    ('commandbuffer', 'pcommandlist', 'commandlist', 'context', 'pcontext')), None)
    state = contexts.setdefault(context, dict(viewports=[], scissors=[], current=None))
    current = state['current']
    if api in ('vkbegincommandbuffer', 'reset', 'clearstate'):
        contexts.pop(context)
    elif re.search('beginrender(pass|ing)|setrendertargets?|bindframebuffer|nextsubpass', api):
        if 'bindframebuffer' in api and any(n.get('string') == 'GL_READ_FRAMEBUFFER' or
                                            n.text in ('GL_READ_FRAMEBUFFER', '36008') for n in event):
            return
        targets = _bindings(event, r'^(?:pp?|m_)?(?:render.?targets?|rtvs?|framebuffer|'
                                   r'renderTargetViews?|renderTargetDescriptors|imageView|attachments?|rt|fbo)$')
        if 'nextsubpass' in api and current:
            targets = current['render_targets']
        state['current'] = _start(passes, name, event, targets)
        for key in ('viewports', 'scissors'):
            inline = _bindings(event, f'^{key}?$')
            if inline:
                state[key] = inline
    elif re.search('endrender(pass|ing)|endcommandbuffer|present$', api):
        state['current'] = None
    elif re.search(r'(?:set|gl|^)(?:viewport|scissor)', api):
        key = 'viewports' if 'viewport' in api else 'scissors'
        state[key] = _bindings(event, r'^(?:p)?(?:viewports?|scissors?|scissorRects?|rects?)$') or [_value(event)]
    elif re.match(r'^(?:vkcmd|gl)?(?:multi)?draw(?!buffers?)|^executeindirect', api):
        if current is None:
            state['current'] = current = _start(passes, 'implicit', event, [])
        current['draw_count'] += 1
        for key in ('viewports', 'scissors'):
            for binding in state[key]:
                if binding not in current[key]:
                    current[key].append(binding)

def rdc_parse(capture, out=None, rdc_cmd=None, timeout=120):
    """Convert an RDC in a temporary directory or stream an XML file directly."""
    if isinstance(capture, bytes):
        capture = io.BytesIO(capture)
    elif isinstance(capture, str) and capture.lstrip().startswith('<'):
        capture = io.BytesIO(capture.encode())
    stream = hasattr(capture, 'read')
    path = None if stream else Path(capture)
    if path and path.is_dir():
        path = rdc_capture(out=path)
    out = Path(out or (path.parent if path else '.'))
    passes = []
    if path and path.suffix.lower() == '.rdc':
        with tempfile.TemporaryDirectory() as tmp:
            xml = Path(tmp) / 'out.xml'
            convert(path.resolve(), xml, rdc_cmd, timeout)
            parse_xml(xml, passes)
    else:
        parse_xml(path or capture, passes)
    doc = dict(capture=str(path) if path else '<stream>', pass_count=len(passes),
               draw_count=sum(p['draw_count'] for p in passes), passes=passes,
               top_passes=sorted(passes, key=lambda p: -p['draw_count'])[:5])
    out.mkdir(parents=True, exist_ok=True)
    (out / 'passes.json').write_text(json.dumps(doc, indent=2), encoding='utf-8')
    return doc

def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    source = ap.add_mutually_exclusive_group(required=True)
    source.add_argument("--checkpoint")
    source.add_argument("--exe", help="capture an external executable, press F12 then exit")
    source.add_argument("--rdc-input", help="RDC, directory, XML file, or - for stdin")
    ap.add_argument("--arg", action="append", default=[], help="repeat for each executable argument")
    ap.add_argument("--out", required=True)
    ap.add_argument("--actions", "--triage-on-flag", choices=("passes", "rdc", "passes,rdc"), default="passes,rdc")
    ap.add_argument("--renderdoccmd", "--rdc-cmd", default=CMD)
    ap.add_argument("--timeout", type=float, default=120)
    ap.add_argument("--reference-cmd", type=json.loads, help="JSON argv for a GPU emulator with replay configuration")
    ap.add_argument("--trace", type=Path, help="Xenia .xtr or Dolphin .dff for the flagged frame")
    a = ap.parse_args(argv)
    try:
        if not a.checkpoint:
            feed = a.rdc_input or rdc_capture(a.exe, a.out, a.arg, a.renderdoccmd)
            doc = rdc_parse(sys.stdin.buffer if feed == "-" else feed, a.out, a.renderdoccmd, a.timeout)
            print(doc["pass_count"], "passes,", doc["draw_count"], "draws")
            return 0
        result = triage(a.checkpoint, a.out, a.actions, cmd=a.renderdoccmd, timeout=a.timeout,
                        reference_cmd=a.reference_cmd, trace=a.trace and a.trace.resolve())
    except ERRORS as exc:
        ap.error(str(exc))
    print(json.dumps(result, indent=2))
    return int(bool(result["errors"]))


if __name__ == "__main__":
    sys.exit(main())
