"""AutoOnboard paths for the console tools, machine settings, launcher catalogue and fonts.

A stage that imports a kit tool inside a function used to rely on an earlier stage having called onboard_stages.import_tools. Run
alone (`--only boot`) nothing had, and the Dreamcast boot stopped minutes in with "No module named 'gdrom'" (2026-12-07). Now
autoonboard.py calls install() before any stage, so every stage has the same folders whether it runs in the sequence or alone, and
onboard_selfcheck.py resolves imports against exactly this list. The per-stage import_tools calls stay and do nothing new.

Nearest existing: onboard_stages.import_tools - it adds three folders when a stage chooses to call it; this is the one list, applied
at the start of every run (and read by the self-check), and it adds port/tools and the target's translator folders (xbx86, sh4translate) too.
"""
import json
import os
import pathlib
import shutil
import sys


def dirs(tool, target):
    """The existing tool folders for this target (a translator target name such as dreamcast_sh4), in search order."""
    tool = pathlib.Path(tool)
    want = [tool, tool / "tools", tool / "targets" / target / "tools", tool / "targets" / target / "translator", tool / "targets" / target / "translator" / "tools",
            tool / "port" / "tools"]
    return [p for p in want if p.is_dir()]


def install(tool, target):
    """Appends the folders not on sys.path yet (appended, so nothing already found is shadowed). Returns the ones it added."""
    have = {str(pathlib.Path(p).resolve()) for p in sys.path if p}
    added = []
    for p in dirs(tool, target):
        if str(p.resolve()) not in have:
            sys.path.append(str(p))
            added.append(str(p))
    return added


# ------------------------------------------------------------------------------------- the machine's paths (config)
def config_local(tool):
    """PortPipeline's config.local.json (this machine's paths), {} when absent or unreadable."""
    try:
        got = json.loads((pathlib.Path(tool) / "config.local.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}
    return got if isinstance(got, dict) else {}


def set_config_local(tool, updates):
    """Adds keys to config.local.json (made when absent); keys already there keep their values."""
    cfg = config_local(tool)
    new = {k: v for k, v in updates.items() if k not in cfg or not cfg[k]}
    if not new and (pathlib.Path(tool) / "config.local.json").is_file():
        return  # nothing to add: never rewritten, so another game's job on this kit reading it is not disturbed
    cfg.update(new)
    f = pathlib.Path(tool) / "config.local.json"
    tmp = f.with_name(f"config.local.json.{os.getpid()}.tmp")  # several games at once on one kit: a reader sees the old file or the new
    tmp.write_text(json.dumps(cfg, indent=1) + "\n", encoding="utf-8", newline="\n")
    os.replace(tmp, f)


CONFIG_PATTERNS = ("config.local.json", "*/config.local.json", "*/dp/config.local.json", "*/*/dp/config.local.json",
                   "*/*/config.local.json")


def sibling_configs(tool, levels=3):
    """Other PortPipeline checkouts' config.local.json on this machine, newest first: up to `levels` folders above this
    checkout (never a drive's root), each searched by CONFIG_PATTERNS. A build machine's <work-dir>/<Game>/dp clones and a worktree's
    main checkout are found this way (onboard_remote's UPDATE takes ghidra_home from the same places)."""
    own = (pathlib.Path(tool) / "config.local.json").resolve()
    found = {}
    for up in list(pathlib.Path(tool).resolve().parents)[:levels]:
        if up.parent == up:
            continue
        for pat in CONFIG_PATTERNS:
            for f in up.glob(pat):
                try:
                    if f.resolve() != own and f.is_file():
                        found[f.resolve()] = f.stat().st_mtime
                except OSError:
                    continue
    return sorted(found, key=found.get, reverse=True)


def route_catalogue(project):
    """A route_left.Record owns .work/rr/<run> and every project below it, even on a retry without the app environment."""
    for run in pathlib.Path(project).resolve().parents:
        if run.parent.name.lower() == "rr" and run.parent.parent.name.lower() == ".work":
            return run / "Base" / "data" / "catalogue.json"
    return None


def phangrade_catalogue(ctx):
    """Registration in a route must stay in its run, even if the copy was lost. Normal runs prefer the configured Base."""
    from onboard_stages import StageError

    private = route_catalogue(ctx.project)
    if private is not None:
        # The run was resolved above. A link below it must never redirect a catalogue write outside the run.
        if not private.is_file() or private.resolve() != private or private.stat().st_nlink != 1:
            raise StageError(f"missing or unsafe private route catalogue: {private}")
        return private

    cands = []
    try:
        named = json.loads((ctx.tool / "machines.local.json").read_text(encoding="utf-8")).get("phangrade_base")
    except (OSError, ValueError):
        named = None
    if named:
        cands.append(pathlib.Path(named) / "data" / "catalogue.json")
    for start in (ctx.project, ctx.tool):
        cands += [up / "Base" / "data" / "catalogue.json" for up in pathlib.Path(start).resolve().parents]
    for c in cands:
        if c.is_file() and not any(p.lower() == "dist" for p in c.parts):
            return c
    raise StageError(f"no Phangrade launcher catalogue (Base/data/catalogue.json) above {ctx.project} or {ctx.tool}",
                     ["Phangrade's Base checkout on this machine"],
                     "run the register stage on the user's laptop (autoonboard.py --host runs it there), or set "
                     "\"phangrade_base\" in machines.local.json")


GAME_FONTS = ("*.ttf", "*.otf", "OFL*.txt")  # a game's fonts and their licences: port/game/fonts, flat in game_src


def place_fonts(game_src, exe_dir):
    """The fonts a game's own code loads (game_src's GAME_FONTS) into <exe_dir>/fonts, which the game reads beside its exe
    (Dragon Force's clearer text, port/game/df_text.c); an old folder goes. Returns the names."""
    names = sorted({f.name for g in GAME_FONTS for f in pathlib.Path(game_src).glob(g)})
    shutil.rmtree(pathlib.Path(exe_dir) / "fonts", ignore_errors=True)
    if names:
        (pathlib.Path(exe_dir) / "fonts").mkdir(parents=True)
        for n in names:
            shutil.copyfile(pathlib.Path(game_src) / n, pathlib.Path(exe_dir) / "fonts" / n)
    return names
