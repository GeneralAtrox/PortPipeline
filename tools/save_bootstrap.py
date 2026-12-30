"""Capture fresh saves in isolated headless runs and select the runtime mount.

Nearest existing: tools/save_layers.py - packs selected files but does not start a port or identify its saves.
"""
import json
import shutil
import tempfile
from pathlib import Path

import save_containers as c
from save_layers import KINDS, package
from save_sweep_schema import offset, relative_path, require
from save_sweep_telemetry import execute


def command(console, media, *, capture=False):
    cmd = ["{exe}", "--headless", "--fixed-clock", "1", "--record", "off", "--log", "{log_path}",
           "--frames" if capture and console in ("genesis", "gba", "n64", "saturn") else "--stop-at", "{frames}"]
    if media:
        cmd += ["--rom" if console in ("genesis", "gba") else "--disc", "{iso}"]
    if not capture and console == "gamecube":
        cmd += ["--card", "{save_path}"]
    else:
        cmd += ["--save-dir", "{save_dir}"]
    if not capture:
        if console in ("gamecube", "xbox"):
            cmd += ["--shot-frames", "{shot_frames}"]
        elif console == "n64":
            cmd += ["--shot", "{frames},shots/frame_{frames:06d}.png"]
        else:
            cmd += ["--dump-frames", "{shot_frames}", "--dump-dir", "shots"]
        cmd += ["--input", "{input_script}"]
    return cmd


def choose(items, name, what):
    items = list(items)
    if name is None and len(items) == 1:
        return items[0]
    require(name in items, f"select {what} with --member from {items[:12]}")
    return name


def select_save(root, console, requested=None):
    if requested:
        candidate = root / relative_path(requested)
        require(candidate.exists(), f"bootstrap.path {requested} was not written")
        return candidate
    if console == "xbox360":
        choices = [p.parent for p in root.rglob("_xcontent")]
    elif console == "xbox":
        choices = [p for p in (root / "hdd/partition1/UDATA").rglob("*")
                   if p.is_file() and p.suffix.lower() not in {".ini", ".xbx"}]
    else:
        patterns = {"dreamcast": ("vmu_save_*.bin",), "saturn": ("saturn_backup*.bin",),
                    "gamecube": ("*.raw", "*.gci"), "n64": ("*.sra", "*.eep", "*.fla", "*.mpk"),
                    "genesis": ("*.sav", "*.eep"), "gba": ("*.sav",)}
        choices = [p for pat in patterns[console] for p in root.rglob(pat) if p.is_file()]
    require(choices, "no fresh save written; supply --bootstrap-input or --fresh-save")
    require(len(choices) == 1, "multiple saves written; set bootstrap.path relative to the empty save directory")
    return choices[0]


def capture(args, schema, dest):
    exe = args.asan_exe if args.asan else args.exe
    require(exe and exe.is_file(), "cold start needs --exe, --fresh-save PATH or --base-save NAME=PATH")
    require(not args.dry_run, "--dry-run cannot boot a port; supply --fresh-save or --base-save")
    console, settings = schema["console"], schema.get("bootstrap", {})
    route = args.bootstrap_input or settings.get("route", "START@180,A@300,A@420")
    frames, timeout = schema["frames"], schema["timeout_seconds"]
    require(type(frames) is int and frames > 0 and 0 < timeout <= 3600, "invalid bootstrap frames or timeout")
    samples, traces = [], []
    for i in range(2):
        with tempfile.TemporaryDirectory(dir=dest) as work:
            run = Path(work)
            saves = run / "saves"
            saves.mkdir()
            trace = run / "trace.jsonl"
            cmd = [part.format(exe=exe.resolve(), save_dir=saves, log_path=run / "run.log",
                               frames=frames + 60 * i, iso=args.iso)
                   for part in command(console, args.iso, capture=True)]
            cmd += ["--trace-save-io", str(trace)]
            if route:
                cmd += ["--input", route]
            code, timed_out, _ = execute(cmd, run, timeout, args.asan, "serial")
            require(not timed_out and code == 0, f"fresh capture S{i} failed: " +
                    ("timeout" if timed_out else f"exit {code}"))
            source = select_save(saves, console, settings.get("path"))
            require(trace.is_file() and trace.stat().st_size, "empty --trace-save-io output; check port build")
            blob = trace.read_bytes()
            require(any(e.get("op") in ("write", "flush") for e in events([blob], console)),
                    f"S{i}: trace has no save writes")
            traces.append(blob)
            folder = dest / f"s{i}"
            # Preserve companion files and UDATA metadata with the captured save.
            shutil.copytree(saves, folder)
            samples.append(folder / source.relative_to(saves))
    require(samples[0].relative_to(dest / "s0") == samples[1].relative_to(dest / "s1"),
            "cold starts wrote different save paths")
    schema["bootstrap"] = dict(settings, method="headless", route=route)
    return samples, traces


def events(blobs, console):
    for blob in blobs:
        for i, line in enumerate(blob.splitlines(), 1):
            if not line.strip():
                continue
            try:
                row = json.loads(line)
                require(isinstance(row, dict) and row.get("console", console) == console, "wrong trace console")
                require(isinstance(row.get("extra", {}), dict), "invalid trace extra")
                for key in ("offset", "size", "guest_buf"):
                    if key in row:
                        row[key] = offset(row[key])
                yield row
            except (ValueError, TypeError) as exc:
                raise ValueError(f"trace line {i}: {exc}") from exc


def xbox_layout(raw):
    for layout in ("header", "framed", "trailer"):
        try:
            if c.xbox_verify(raw, layout):
                return layout
        except ValueError:
            continue
    return "raw"


def xbox_mount(source, fmt, root):
    parts = source.parts
    indices = [i for i, p in enumerate(parts) if p.upper() == "UDATA"]
    if not indices:
        return "save/" + source.name
    pos = indices[-1]
    prefix = Path("save/hdd/partition1/UDATA")
    path = prefix.joinpath(*parts[pos+1:])
    fmt.setdefault("mount_root", "save")
    parent = source.parent
    seeds = fmt.setdefault("bootstrap_files", {})
    while len(parent.parts) > pos + 1:
        for item in sorted(parent.glob("*.xbx")):
            key = prefix.joinpath(*item.parts[pos+1:]).as_posix()
            if key not in fmt.get("seed_files", {}):
                copy = root / "metadata" / key
                copy.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(item, copy)
                seeds[key] = copy.relative_to(root).as_posix()
        parent = parent.parent
    return path.as_posix()


def adapt(args, schema, sources, root, names):
    """Use one consistent member across samples. Convert imports only in private copies."""
    console, fmt = schema["console"], schema["save_format"]
    spec = schema.setdefault("container", {})
    primary = sources[0]
    kind = {"dreamcast": "dc_vmu", "saturn": "sbup", "gamecube": "gci", "xbox": "xbox_udata",
            "xbox360": "xcontent" if primary.is_dir() else "con",
            "n64": "mpk" if primary.suffix.lower() == ".mpk" else "raw",
            "gba": "raw", "genesis": "raw"}[console]
    require(isinstance(spec, dict) and spec.setdefault("kind", kind) in KINDS, "invalid container kind")
    kind = KINDS[spec["kind"]]
    path = "save/" + primary.name
    member = args.member
    require(not member or kind in ("vmu", "vms", "sbup", "mpk", "gci", "con", "xcontent"),
            "--member requires a container with selectable entries")
    if kind in {"vmu", "vms"}:
        if member:
            spec["vms_filename"] = member
        original = primary.read_bytes()
        if primary.suffix.lower() == ".dci":
            spec.setdefault("vms_filename", c.VMUFile.from_dci(original).name.decode("latin1"))
        elif len(original) == 131072 and original[-512:-496] == b"\x55" * 16:
            files = [f.name.decode("latin1") for f in c.unpack_vmu(original)]
            spec["vms_filename"] = choose(files, spec.get("vms_filename"), "VMU filename")
        elif "vms_filename" not in spec:
            side = primary.with_suffix(".vmi")
            if side.is_file():
                spec["vms_filename"] = c.VMUFile.from_vms(original, vmi=side.read_bytes()).name.decode("latin1")
            elif len(names) == 1 and "%" not in names[0]:
                spec["vms_filename"] = names[0]
            else:
                spec["vms_filename"] = primary.stem
        if kind == "vmu":
            socket = spec.setdefault("socket", primary.stem[-2:] if primary.stem.startswith("vmu_save_") else "A1")
            require(socket in {a + b for a in "ABCD" for b in "12"}, "invalid VMU socket")
            path = "save/vmu_save_" + socket + ".bin"
    elif kind == "sbup":
        if member:
            spec["filename"] = member
        cart = spec.setdefault("cart", "cart" in primary.stem.lower())
        path = "save/saturn_backup" + ("_cart" if cart else "") + ".bin"
    elif kind == "mpk":
        notes = c.unpack_mpk(primary.read_bytes(), offset(spec.get("channel", 0)))
        slot = member if member is not None else spec.get("slot")
        spec["slot"] = choose(notes, None if slot is None else offset(slot), "note slot")
    elif kind == "gci":
        path = "save/mutated.gci"
        for i, source in enumerate(sources):
            if source.suffix.lower() not in (".raw", ".gcp"):
                if member:
                    require(c.inspect(source, "gci")["name"] == member, "GCI filename mismatch")
                continue
            files = list(c.card_gcis(source.read_bytes()))
            key = choose([name for name, _ in files], member or spec.get("filename"), "GCI filename")
            require(sum(name == key for name, _ in files) == 1, "ambiguous GameCube filename")
            spec["filename"] = key
            sources[i] = root / f"s{i}.gci"
            sources[i].write_bytes(dict(files)[key])
            if i == 0:
                for j, (name, data) in enumerate(files):
                    if name != key:
                        extra = root / f"companion_{j}.gci"
                        extra.write_bytes(data)
                        fmt.setdefault("bootstrap_cards", []).append(extra.name)
    elif kind == "udata":
        path = xbox_mount(primary, fmt, root)
        raw = primary.read_bytes()
        layout = args.xbox_layout or spec.get("layout") or xbox_layout(raw)
        if args.xbox_layout:
            require(args.xbox_layout == spec.get("layout", layout), "--xbox-layout disagrees with schema")
        # Imported header and framed records have unambiguous structural markers.
        # A plain trailer has no marker and needs explicit selection for non-port inputs.
        imported = schema["bootstrap"]["method"] == "donor"
        if imported and layout == "raw" and not args.xbox_layout and "layout" not in spec:
            for candidate in ("header", "framed"):
                try:
                    c.xbox_span(raw, candidate)
                    layout = candidate
                    break
                except ValueError:
                    continue
        spec["layout"] = layout
        if args.xbox_layout or (imported and c.xbox_verify(raw, layout) is False):
            spec["source_filename"] = primary.name
            for i, source in enumerate(sources):
                sources[i] = root / f"virtual_{i}.bin"
                sources[i].write_bytes(c.xbox_resign(source.read_bytes(), spec["layout"]))
    elif kind in ("xcontent", "con"):
        if kind == "con":
            with package(primary) as pkg:
                files = [e["path"] for e in pkg.files if not e["dir"]]
            path = "save/" + primary.name
        else:
            files = c.unpack_xcontent(primary)[1]
            path = "save"
        spec["member"] = choose(files, member or spec.get("member"), "package member")
    if console == "n64":
        path = "save/n64" + primary.suffix.lower()
    fmt.setdefault("relative_path", path)
    require(not args.xbox_layout or kind == "udata", "--xbox-layout requires Xbox UDATA")
