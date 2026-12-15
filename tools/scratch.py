"""scratch.py: where this machine puts scratch, QA output, builds, caches, temp files and cold media.

config.local.json may give "storage": {"scratch_root": ..., "qa_out": ..., "qa_builds": ..., "installed_staging": ...,
"sccache_dir": ..., "temp_dir": ..., "media_archive": ...}; a relative path is taken from the kit folder. A key left
out falls back to a folder under the kit's git-ignored .work, so a fresh clone works with no settings.

usage: py -3.12 tools/scratch.py            print every storage folder
       py -3.12 tools/scratch.py run <slug> [--ttl-days N]   make a stamped run folder and print it

Nearest existing: core/toolcfg.py - loads the machine's config keys; it resolves no storage paths and makes no
stamped run folders, and changing core/ would change the judge's stamp.
"""
import argparse
import json
import os
import re
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from core import toolcfg  # noqa: E402

DEFAULTS = {"scratch_root": ".work/runs", "qa_out": ".work/qa", "qa_builds": ".work/qa-builds",
            "installed_staging": ".work/installed", "sccache_dir": ".work/sccache", "temp_dir": ".work/tmp",
            "media_archive": ".work/media-archive"}
STAMP = ".run.json"
TTL_DAYS = 7


def path(key, cfg=None):
    """The folder for one storage key (not made here)."""
    cfg = toolcfg.load(ROOT) if cfg is None else cfg
    value = (cfg.get("storage") or {}).get(key) or DEFAULTS[key]
    folder = Path(value).expanduser()
    return folder if folder.is_absolute() else ROOT / folder


def run_dir(slug, ttl_days=TTL_DAYS, cfg=None):
    """<scratch_root>/<YYYYMMDD>-<slug>, made if need be, with .run.json saying who made it and when."""
    slug = re.sub(r"[^A-Za-z0-9._-]+", "-", slug).strip("-.")
    if not slug:
        raise ValueError("a run needs a slug with letters or digits")
    folder = path("scratch_root", cfg) / f"{time.strftime('%Y%m%d')}-{slug}"
    folder.mkdir(parents=True, exist_ok=True)
    stamp = folder / STAMP
    if not stamp.is_file():
        stamp.write_text(json.dumps(dict(slug=slug, created=time.time(), pid=os.getpid(), ttl_days=ttl_days)),
                         encoding="utf-8")
    return folder


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("action", nargs="?", choices=["run"])
    ap.add_argument("slug", nargs="?")
    ap.add_argument("--ttl-days", type=int, default=TTL_DAYS)
    args = ap.parse_args(argv)
    if args.action == "run":
        if not args.slug:
            ap.error("run needs a slug")
        print(run_dir(args.slug, args.ttl_days))
    else:
        for key in DEFAULTS:
            print(f"{key:18} {path(key)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
