"""Headless Ghidra: one-time project setup and per-function preparation."""
import os
import re
import shutil
import contextlib
import threading

from . import (catalog_fixups, ghidra_broker, ghidra_bundle, ghidra_env, ghidra_server, ghidra_slotcopy, paths,
               setup_phases, slot_gate, target_hooks, toolcfg)
from .ghidra_prepare import (SEED_OFFSET_ENV, _swap_in, dev_vectors, facts_body, frame_lo, prepare, queue_mark,
                             vector_seed, write_facts)  # noqa: F401 (re-exported)
from .packet_split import MAX_LINES, packet_files, split_packet, strip_status  # noqa: F401 (re-exported)

# Ghidra locks a project while any process has it open, even with -readOnly. So parallel preparation uses
# slots: slot 0 is the master project (the only one that saves: bookmarks for matched/failed functions),
# slots 1.. are copies under ghidra_slots/, opened read-only. Copies are refreshed when the catalog changes.
_SLOT_COND = threading.Condition()
_slots_busy = set()
_draining = [0]  # all_slots() waiting: new reservations hold back so it is not starved


def _env(cfg):
    env = dict(os.environ)
    env["JAVA_HOME"] = toolcfg.need(cfg, "java_home")
    env["PATH"] = os.path.join(env["JAVA_HOME"], "bin") + os.pathsep + env["PATH"]
    return ghidra_server.jvm_env(cfg, env)


def whole_timeout(cfg):
    """Seconds for a whole-program Ghidra run (setup, catalog, seed, graph): "ghidra_setup_timeout_s", else at least an
    hour. "ghidra_timeout_s" bounds one function's prepare, far too short to analyse a large boot file."""
    return int(cfg.get("ghidra_setup_timeout_s") or max(3600, int(cfg["ghidra_timeout_s"])))


def _headless(cfg, args, log_name, on_line=None, stop_flag=None, project=None, timeout=None, clock=None):
    exe = os.path.join(toolcfg.need(cfg, "ghidra_home"), "support", "analyzeHeadless.bat" if os.name == "nt" else "analyzeHeadless")
    args = setup_phases.with_tools(args)
    cmd = setup_phases.command([exe, ghidra_env.safe_project_dir(project or paths.GHIDRA_PROJECT), paths.GHIDRA_NAME] + args)  # ";" lists quoted
    folders = str(args[args.index("-scriptPath") + 1]).split(";") if "-scriptPath" in args else []
    # a machine-wide token, unless held (slot); on a served slot (no token) in the slot's prio, e.g. a staged prepare
    with ghidra_broker.ensure(cfg, ghidra_broker.current_prio(), log_name, stop_flag):
        turn = ghidra_bundle.first_build(cfg, folders)  # a script bundle not built yet: one Ghidra builds it at a time
        env, tmp = ghidra_env.tmp_env(_env(cfg), cfg)  # Linux: a temp folder of its own (core/ghidra_env.tmp_env)
        try:
            rc, out, reason = paths.run_bounded(cmd, timeout or ghidra_server.kill_timeout(cfg), env=env, on_line=on_line, stop_flag=stop_flag, cpu_limit=not timeout)
        finally:
            turn.done()
            ghidra_env.drop_tmp(tmp)
    ghidra_env.heap_check(out, cfg)  # out of Java heap: loud, naming the setting
    if clock:  # core/prepare_timing: the process has exited
        clock.mark("exit")
    paths.STATE.mkdir(parents=True, exist_ok=True)
    (paths.STATE / log_name).write_text(out, encoding="utf-8")
    if reason:
        raise RuntimeError(f"Ghidra {reason} (see {paths.show(paths.STATE / log_name)})")
    if "LockException" in out or "Unable to lock project" in out:
        raise RuntimeError(f"Ghidra project {project or paths.GHIDRA_PROJECT} is locked by another Ghidra process "
                           "(the GUI, or a CLI command such as decomp.py catalog). Close it and retry.")
    if rc != 0 or "SCRIPT ERROR" in out or "Script error" in out or "File error during save" in out:  # unsaved: lost
        tail = "\n".join(out.splitlines()[-25:])
        raise RuntimeError(f"Ghidra failed (rc={rc}): {_cause(out)}\n{tail}")
    return out


def _cause(out):
    """Why a run failed, for the first line of its error: a script's exception (e.g. TcPrepare's table check: "fsca
    table ...: 524288 bytes, not 1048576"), else the first Java exception in the log."""
    lines = out.splitlines()
    for pick in (lambda x: "SCRIPT ERROR" in x or "Script error" in x,
                 lambda x: "Exception" in x and not x.lstrip().startswith("at ")):
        for line in lines:
            if pick(line):
                why = re.split("SCRIPT ERROR|Script error", line, maxsplit=1)[-1]
                why = why.replace("(HeadlessAnalyzer)", "").strip(" :")
                return (why or line.strip())[:400]
    return "no script error or exception in the log (its tail follows)"


def write_fsca_table():
    """FSCA's sin/cos per angle fraction as the hardware gives them, round to nearest then toward zero (core/fsca.py,
    from tools/fsca_rom.py). The angle -> fraction map stays the patched SLEIGH's (TcPrepare). Rewritten only when
    it is not the current file (paths.fsca_table); every prepare and judge checks it the same way."""
    paths.fsca_table()


fixups = catalog_fixups.fixups  # the catalog fixup scripts before every TcCatalog (core/catalog_fixups.py)


def import_args(cfg):
    """How setup imports the binary: target.json "ghidra_import_args" (a loader with its own options, e.g. the
    GameCube DOL loader), else a raw binary at "load_address" with "ghidra_loader"."""
    if cfg.get("ghidra_import_args"):
        return ["-processor", cfg["ghidra_language"], *cfg["ghidra_import_args"]]
    return ["-processor", cfg["ghidra_language"], "-loader", cfg["ghidra_loader"], "-loader-baseAddr", cfg["load_address"]]


def setup_script_args(cfg):
    """TcSetup's arguments: project.json "image_gaps" (SH-4 combined images), "fixed_regs" pins as NAME:VALUE
    (analyzeHeadless splits script arguments at "=") and "seed_entries", a file of function entries (one hex address
    a line, GameCube REL modules linked into the image) relative to the workspace, as @PATH."""
    pins = [f"{k}:{int(str(v), 16):x}" for k, v in (cfg.get("fixed_regs") or {}).items()]
    seeds = [f"@{(paths.ROOT / cfg['seed_entries']).resolve()}"] if cfg.get("seed_entries") else []
    return [*cfg.get("image_gaps", []), *pins, *seeds]


def _seed_script():
    over = paths.STATE / "catalog_overrides.txt"
    return ["-postScript", "TcSeed.java", *catalog_fixups.seed_args(over)]


def setup(cfg, force=False):
    binary = cfg["binary_path"]
    if paths.sha256_file(binary) != cfg["binary_sha256"]:
        raise RuntimeError(f"{binary} does not match the expected SHA-256")
    gpr = paths.GHIDRA_PROJECT / (paths.GHIDRA_NAME + ".gpr")
    if gpr.exists():
        if not force:
            raise RuntimeError("Ghidra project already exists; use --force to rebuild it")
        gpr.unlink()
        shutil.rmtree(paths.GHIDRA_PROJECT / (paths.GHIDRA_NAME + ".rep"), ignore_errors=True)
    paths.GHIDRA_PROJECT.mkdir(parents=True, exist_ok=True)
    paths.STATE.mkdir(parents=True, exist_ok=True)
    ghidra_server.stop_all()
    if cfg.get("fsca_table"):
        write_fsca_table()
    cloned = ghidra_slotcopy.clone_overlay_base(cfg, paths.GHIDRA_PROJECT, paths.GHIDRA_NAME, paths.ROOT)
    if cloned:
        ov_file, ov_base = cloned
        args = ["-process", cfg["binary_path"].name, "-noanalysis",
                "-scriptPath", f"{paths.sync_scripts()};{setup_phases.TOOLS_SCRIPTS}",
                "-postScript", "TcOverlay.java", str(ov_file), ov_base]
    else:
        args = ["-import", str(binary), *import_args(cfg), "-scriptPath", str(paths.sync_scripts()),
                "-preScript", "TcSetup.java", *setup_script_args(cfg)]
    chain = fixups(cfg)  # writes the current overrides before constructing the direct seed command
    setup_phases.run(_headless, cfg, [  # the decode check and phase seconds of this one launch (core/setup_phases)
        *args, *(_seed_script() if cfg.get("seed_functions") else []),
        *chain, "-postScript", "TcCatalog.java", str(paths.CATALOG), str(paths.CODE_RANGES), str(paths.FUNCTION_BODIES),
    ], "ghidra_setup.log", timeout=whole_timeout(cfg))
    catalog_fixups.require_settled(cfg)


def catalog(cfg):
    """Re-run TcPrune, TcSwitch and TcCatalog over the existing project (after changing the feature rules).
    Only with the server stopped: TcPrune and TcSwitch may change the master project."""
    ghidra_server.stop_all()
    _headless(cfg, [
        "-process", cfg["binary_path"].name, "-noanalysis", "-scriptPath", str(paths.sync_scripts()),
        *fixups(cfg), "-postScript", "TcCatalog.java", str(paths.CATALOG), str(paths.CODE_RANGES), str(paths.FUNCTION_BODIES),
    ], "ghidra_setup.log", timeout=whole_timeout(cfg))
    catalog_fixups.require_settled(cfg)


def seed(cfg):
    """TcSeed (function discovery: pointers, gaps after literal pools, the RAM mirror), the census and the catalog on the
    existing project; for a project with "seed_functions" only (as setup), else False and nothing run. No new
    auto-analysis (-noanalysis, as catalog): a whole second analysis of a settled census added functions of its own
    (Dynamite Cop 2, PenPen 868, laptop2 2026-12-05); TcSeed analyses what it adds. With "catalog_settle" TcSeed is the
    census's first script every round (core/catalog_fixups), so the run ends settled. Server stopped: it writes the master."""
    if not cfg.get("seed_functions"):
        return False
    ghidra_server.stop_all()
    chain = fixups(cfg)
    in_census = cfg.get("catalog_settle") and cfg.get("catalog_fixups", True)
    _headless(cfg, [
        "-process", cfg["binary_path"].name, "-noanalysis", "-scriptPath", str(paths.sync_scripts()),
        *([] if in_census else _seed_script()),
        *chain, "-postScript", "TcCatalog.java", str(paths.CATALOG), str(paths.CODE_RANGES), str(paths.FUNCTION_BODIES),
    ], "ghidra_seed.log", timeout=whole_timeout(cfg))
    catalog_fixups.require_settled(cfg)
    return True


def graph(cfg):
    """Export calls / function pointers / globals / strings per function to state/graph.tsv."""
    _headless(cfg, [
        "-process", cfg["binary_path"].name, "-noanalysis", "-scriptPath", str(paths.sync_scripts()),
        "-postScript", "TcGraph.java", str(paths.STATE / "graph.tsv"),
    ], "ghidra_graph.log", timeout=whole_timeout(cfg))


def export(cfg, addrs, out):
    """Disassembly + Ghidra's pseudo-C of any functions (library ones too) into out/<addr>/, for reading.

    Works on a private copy of a read-only slot (the master when there are none), so it never waits on the server.
    A copy of slot 1 is kept while slot 1 is the very same copy (its copied_from.txt, text and mtime: every refresh
    rewrites it): TcExport opens the copy -readOnly, and port/tools/sdk_ref.py exports 5 names a call. A copy of the
    master (prepares on slot 0 write marks into it) is made afresh every time."""
    src = paths.GHIDRA_SLOTS / "slot1"
    src = src if (src / (paths.GHIDRA_NAME + ".gpr")).exists() else paths.GHIDRA_PROJECT
    dst = paths.GHIDRA_SLOTS.parent / "export_copy"
    mark, made = dst / "export_of.txt", None
    if src != paths.GHIDRA_PROJECT and (src / "copied_from.txt").exists():
        made = f"{src}\n{(src / 'copied_from.txt').read_text(encoding='utf-8')}\n" \
               f"{(src / 'copied_from.txt').stat().st_mtime_ns}"
    if not (made and mark.exists() and mark.read_text(encoding="utf-8") == made
            and (dst / (paths.GHIDRA_NAME + ".gpr")).exists()):
        shutil.rmtree(dst, ignore_errors=True)
        shutil.copytree(src, dst, ignore=shutil.ignore_patterns("*.lock", "*.lock~"))
        if made:
            mark.write_text(made, encoding="utf-8")
    for i in range(0, len(addrs), 200):  # keep one command line short
        _headless(cfg, ["-process", cfg["binary_path"].name, "-noanalysis", "-readOnly",
                        "-scriptPath", str(paths.sync_scripts()), "-postScript", "TcExport.java", str(out),
                        *addrs[i:i + 200]], "ghidra_export.log", project=dst)


def _stamp():
    """Changes whenever the master project's functions may have changed (setup/catalog rewrite the catalog)."""
    st = paths.CATALOG.stat()
    return f"{st.st_mtime_ns}:{st.st_size}"


def _copy_is_fresh(i):
    stamp = paths.GHIDRA_SLOTS / f"slot{i}" / "copied_from.txt"
    return stamp.exists() and stamp.read_text(encoding="utf-8") == _stamp()


def _refresh_copy(i, cfg=None):
    """Slot i made an up-to-date copy of the master (core/ghidra_slotcopy). Caller holds slot 0 (master not written)."""
    dst = paths.GHIDRA_SLOTS / f"slot{i}"
    if _copy_is_fresh(i):
        return
    stamp = dst / "copied_from.txt"
    ghidra_server.stop(i)  # its server holds the old copy open
    shutil.rmtree(dst, ignore_errors=True)
    ghidra_slotcopy.copy(paths.GHIDRA_PROJECT, dst, cfg)
    stamp.write_text(_stamp(), encoding="utf-8")


MARKS_BATCH = 50  # with slot servers on, queued marks this many deep send the next prepare to the master


def _marks_waiting():
    try:
        with open(paths.MARKS, "rb") as f:
            return sum(1 for _ in f)
    except OSError:
        return 0


def _order(cfg, free, warm):
    """free slots in the order slot() takes them. Without slot servers (config "ghidra_serve"), the master first,
    so queued marks get written. With them, a slot in warm (its server runs: no JVM start, project or program
    open), then the other copies (the first prepare starts its server), the master last; but the master first once
    MARKS_BATCH marks wait, so marks are written in batches instead of never."""
    if not ghidra_server.settings(cfg)["enabled"] or (0 in free and _marks_waiting() >= MARKS_BATCH):
        return free
    return sorted(free, key=lambda i: (i == 0, i not in warm, i))


@contextlib.contextmanager
def slot(cfg, stop_flag=None, prio="tool", first=0):
    """Reserve a Ghidra project slot; yields its index, in _order (the master first without slot servers). With
    config "ghidra_broker" on, also a machine-wide token, in prio's turn (core/ghidra_broker), except on a served slot:
    its server holds a Lease for all its requests (core/ghidra_server.run takes one when the server starts).
    first=1: a read-only copy only (core/ghidra_server serves those; the queued marks wait for a master prepare)."""
    if target_hooks.get("prepare"):  # the target prepares without Ghidra (core/target_hooks): no project to hold
        yield first
        return
    n = max(1, int(cfg.get("ghidra_parallel", 1)))  # a cold slot waits while enough of them wait for a token (slot_gate)
    i = slot_gate.take(cfg, n, first, stop_flag, _SLOT_COND, _slots_busy, _draining, _order)
    try:
        while True:
            # a copy is refreshed under the master (slot 0) before the token, never while holding one: the master's
            # own thread may be waiting in the queue for a token, and the tokens this process holds can fill the cap
            if i and not _copy_is_fresh(i):
                with slot_master(stop_flag):
                    _refresh_copy(i, cfg)
            if ghidra_server.serves(cfg, i, None):  # no token: the server's Lease stands for its JVM
                with ghidra_broker.prio_of(prio):
                    yield i
                return
            with ghidra_broker.token(cfg, prio, stop_flag=stop_flag):
                if i and not _copy_is_fresh(i):  # the master changed while this waited
                    with _SLOT_COND:
                        took = 0 not in _slots_busy
                        if took:
                            _slots_busy.add(0)
                    if not took:
                        continue  # the master is busy: give the token back and wait for it without one
                    try:
                        _refresh_copy(i, cfg)
                    finally:
                        with _SLOT_COND:
                            _slots_busy.discard(0)
                            _SLOT_COND.notify_all()
                yield i
                return
    finally:
        with _SLOT_COND:
            _slots_busy.discard(i)
            slot_gate.release(i)
            _SLOT_COND.notify_all()


@contextlib.contextmanager
def slot_master(stop_flag=None):
    """Exclusive use of the master project (slot 0)."""
    with _SLOT_COND:
        while 0 in _slots_busy:
            if stop_flag is not None and stop_flag.is_set():
                raise RuntimeError("stopped while waiting for the Ghidra master project")
            _SLOT_COND.wait(1.0)
        _slots_busy.add(0)
    try:
        yield
    finally:
        with _SLOT_COND:
            _slots_busy.discard(0)
            _SLOT_COND.notify_all()


@contextlib.contextmanager
def all_slots(cfg):
    """Every slot at once: nothing else is preparing (used to swap oracle scripts and recompile them)."""
    n = max(1, int(cfg.get("ghidra_parallel", 1)))
    with _SLOT_COND:
        _draining[0] += 1
        try:
            while any(i in _slots_busy for i in range(n)):
                _SLOT_COND.wait(1.0)
        finally:
            _draining[0] -= 1
        _slots_busy.update(range(n))
    try:
        ghidra_server.stop_all()  # the scripts are about to change: no server keeps the old ones loaded
        yield
    finally:
        with _SLOT_COND:
            _slots_busy.difference_update(range(n))
            _SLOT_COND.notify_all()


def try_slot(i):
    """Reserve slot i now if it is free (ghidra_server's idle reaper); True when reserved."""
    with _SLOT_COND:
        if i in _slots_busy or _draining[0]:
            return False
        _slots_busy.add(i)
        return True


def release_slot(i):
    with _SLOT_COND:
        _slots_busy.discard(i)
        _SLOT_COND.notify_all()
