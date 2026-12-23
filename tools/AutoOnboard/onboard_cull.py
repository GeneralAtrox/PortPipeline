"""GAPS.md's widescreen culling line: the last cull check's verdict (port/tools/cull_check.py writes
.work/onboard/cull_check.json in the game folder, a stage result like the others), or that none has run.

Nearest existing: onboard_dc_boot.boot_section - the boot run's lines for GAPS.md; it reads the boot's log, not the
cull check's result.
"""
import json
import pathlib


def section(project):
    """(lines, numbers) for GAPS.md section 4 and the gaps verdict's numbers."""
    f = pathlib.Path(project) / ".work" / "onboard" / "cull_check.json"
    if not f.is_file():
        return (["Widescreen culling: not checked (port/tools/cull_check.py --qa GAME --project GAME_FOLDER)"],
                {"wide culls": "not checked"})
    try:
        v = json.loads(f.read_text(encoding="utf-8"))
    except ValueError as e:
        return [f"Widescreen culling: {f} unreadable ({e})"], {"wide culls": "unreadable"}
    nums = v.get("numbers") or {}
    return [v.get("message", f"Widescreen culling: {v.get('status')}")] + [f"- next: {n}" for n in v.get("next", [])], \
        {"wide culls": nums.get("wide culls", v.get("status"))}
