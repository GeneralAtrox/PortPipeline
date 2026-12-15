"""Locate source definitions and generate the tracked codebase guide in docs/CODEBASE_MAP.md.

Nearest existing: tools/merge_check.py --write-index - describes operator scripts only, without symbol locations.
"""
import argparse
import ast
from collections import defaultdict
import hashlib
from pathlib import Path
import re
import subprocess
import sys
import textwrap

ROOT = Path(__file__).resolve().parents[1]
DOC = "docs/CODEBASE_MAP.md"
SOURCES = (".py", ".c", ".h", ".cpp", ".hpp", ".cc", ".cxx", ".hh", ".inc", ".java",
           ".js", ".hlsl", ".lua", ".ps1", ".sh", ".bat")
# Prefer orchestration and shared interfaces over leaf modules in the short guide.
START = """
decomp refine xproject agent agent_cli check ghidra lint orch paths server translate_stage
audio_out game_options host_main host_menu input port_addon present save_state session
build gen_port gen_saturn nativise nativiser perf regress replay_compare pvr_draw pvr_tex
main dispatch console_dc aica guest_mem gdfs kamui2_scene maple_pad sy_sys
gba_translate sat_main sat_audio sat_input sat_mem sat_vdp1 sat_vdp2
autoonboard onboard_stages onboard_selfcheck test_gen_codebase_map gm_jobs gm_onboard gm_queue
doctor game_setup gen_codebase_map jobreg landing_gate merge_check port_map route_check
blackbox_vlm
hooks translate TcCatalog TcOracle TcPrepare runner rd_runner
gc_main gc_gx_efb gc_gx_submit gc_mem gba_main gen_host differential
xb_main xb_display xb_mem xbp_main xbp_display xbp_dsound_mix
""".split()


def sources(query=None):
    """Use the working copies of tracked paths. Git can shortlist literal hits in parallel."""
    cmd = ["ls-files", "-z"] if query is None else ["grep", "-ilzF", "-e", query]
    result = subprocess.run(["git", *cmd, "--", "core", "port", "tools", "targets", ":(top,glob)*.py"],
                            cwd=ROOT, stdout=subprocess.PIPE)
    if result.returncode and not (query is not None and result.returncode == 1):
        raise SystemExit("Cannot read tracked sources with Git")
    for path in sorted(set(result.stdout.decode("utf-8").split("\0"))):
        if path.lower().endswith(SOURCES) and "/third_party/" not in path and (ROOT / path).is_file():
            yield path


def read(path):
    return (ROOT / path).read_text(encoding="utf-8-sig", errors="replace")


def summary(path, source):
    text = source.lstrip()
    if text.startswith(("#!", '"use strict"', "'use strict'")):
        text = text.partition("\n")[2].lstrip()
    role = ""
    if path.endswith(".py"):
        try:
            role = ast.get_docstring(ast.parse(source)) or ""
        except SyntaxError:
            pass
    if not role:
        if text.startswith("/*"):
            role = text[2:].partition("*/")[0]
        else:
            header = re.match(r"(?:[ \t]*(?://|#(?!include|if|define|pragma)|--)[^\n]*(?:\n|$))+", text)
            role = header[0] if header else ""
        role = re.sub(r"(?m)^[ \t]*(?:\*|//|#|--)\s?", "", role)
    role = " ".join(role.split()).replace("`", "")
    role = re.sub(r"^(?:[\w./-]+\.(?:py|cpp|c|h|java)|Game Monitor)\s*[:\-]\s*", "", role)
    role = re.split(r"(?<=[.!?])\s|Nearest existing:", role)[0].strip()
    if not role or role.lower().startswith(("copyright", "spdx-", "license")):
        kind = "interface" if path.endswith((".h", ".hpp")) else "module"
        role = f"{Path(path).stem.replace('_', ' ')} {kind}"
    if len(role) > 65:
        role = re.split(r"(?<=.{18})\s*(?:\(|: |, | - )", role, maxsplit=1)[0]
        if role.count("(") > role.count(")"):
            role = role.rpartition("(")[0].rstrip() or role
    return textwrap.shorten(role, width=65, placeholder="…")


# Strip comments and literals without moving line numbers. Match definitions, never calls or prototypes.
NOISE = re.compile(r'''//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\\n])*'|^[ \t]*\#(?:\\\n|[^\n])*''', re.M | re.S)
TYPE = re.compile(r"^[ \t]*(?:(?:typedef|public|private|abstract|final|static)\s+)*"
                  r"(?:struct|class|enum|union|interface)\s+(\w+)[^;{}()]*\{", re.M)
ALIAS = re.compile(r"^[ \t]*typedef\s+(?:struct|union|enum)\s*\{[^{}]*\}\s*(\w+)\s*;", re.M)
FUNC = re.compile(r"^[ \t]*(?!(?:return|else|if|while|switch|for|case|throw|new|cbuffer)\b)"
                  r"(?:[\w:<>]+(?:[ \t*&]+|\n[ \t*]*))+([\w:]+)\s*"
                  r"\((?:[^;{}()]|\([^;{}()]*\))*\)\s*(?:(?:const|noexcept|override)\s*)*\{", re.M)
SCRIPT = re.compile(r"^[ \t]*(?:(?:export|async|local)\s+)*function\s+([\w.:-]+)", re.M | re.I)
PYTHON = re.compile(r"^[ \t]*(?:async\s+)?(?:def|class)\s+(\w+)", re.M)
QUOTED = re.compile(r"(\"\"\"|''').*?\1", re.S)


def blank(match):
    return " " + "\n" * match[0].count("\n")


def symbols(path, source, private=False):
    """Yield (name, line). Include local helpers and class methods in live searches."""
    if path.endswith(".py"):
        # Avoid building hundreds of syntax trees for common substring searches.
        code = QUOTED.sub(blank, source)
        for match in PYTHON.finditer(code):
            if private or not (match[0][0].isspace() or match[1].startswith("_")):
                yield match[1], code.count("\n", 0, match.start(1)) + 1
        return
    script = path.endswith((".js", ".lua", ".ps1", ".sh", ".bat"))
    code = NOISE.sub(blank, source)
    patterns = (SCRIPT,) if script else (FUNC, TYPE, ALIAS)
    for pattern in patterns:
        for match in pattern.finditer(code):
            if not private and pattern == FUNC and re.match(r"\s*(?:static|private)\b", match[0]):
                continue
            yield match[1], code.count("\n", 0, match.start(1)) + 1


def find(query):
    needle = query.casefold()
    matches = []
    for path in sources(query):
        for name, line in symbols(path, read(path), private=True):
            if needle in name.casefold():
                matches.append((needle != name.casefold(), path, line, name))
    for _, path, line, name in sorted(matches):
        print(f"{path}:{line} {name}")
    if not matches:
        print(f"No definition found for {query!r}", file=sys.stderr)
        return 1
    return 0


def describe(path, source, short=False):
    names = list(dict.fromkeys(name for name, _ in symbols(path, source)))
    if short:
        stem = Path(path).stem

        def rank(name):
            if name in ("main", stem, "run", "serve", "translate", "prepare", "build", "run_check", "run_attempt"):
                return 0
            if name.endswith(("_init", "_copy", "_register", "_open", "_main", "_attach", "_steer")):
                return 1
            if name.startswith(stem + "_") or name[:1].isupper():
                return 2
            return 3

        names = sorted(names, key=rank)[:2]
    entries = f" `{', '.join(names)}`" if names else ""
    return f"- `{path}` ({len(source.splitlines())}) {summary(path, source)}{entries}"


def highlights(paths):
    """Show the main routes, with at least one way in for each new source directory."""
    preferred = [p for p in paths if Path(p).stem in START and not p.endswith((".h", ".hpp"))]
    if preferred:
        return preferred
    return sorted(paths, key=lambda p: (p.endswith((".h", ".hpp")), len(p), p))[:1]


def generate():
    groups = defaultdict(list)
    for path in sources():
        groups[path.rpartition("/")[0]].append(path)
    lines = [
        "# Codebase map", "",
        "Start with the entry files below. Parentheses give file length in lines. Section counts include unlisted files.",
        "Use these commands to search the tracked first-party sources, including files omitted here.", "",
        "```text",
        "py -3.12 tools/gen_codebase_map.py --find audio_out_steer",
        "py -3.12 tools/gen_codebase_map.py --list port/base",
        "```", "",
        "`--find` matches definition names by substring, exact first. `--list` accepts any path fragment.",
        "Stage new sources, run `py -3.12 tools/gen_codebase_map.py` and include this generated file in the commit.",
        "Both merge gates check each section’s source fingerprint. See [TOOLS.md](TOOLS.md) for operator commands.",
    ]
    sections = defaultdict(list)
    for directory, paths in sorted(groups.items()):
        parts = directory.split("/")
        key = "/".join(parts[:2]) if parts[0] in ("targets", "port", "tools") else parts[0]
        sections[key].append(paths)
    for section, directories in sections.items():
        digest = hashlib.sha256()
        rows = []
        total = 0
        for paths in directories:
            total += len(paths)
            selected = highlights(paths)
            for path in paths:
                source = read(path)
                digest.update(f"{path}\0{source}\0".encode())
                if path in selected:
                    rows.append(describe(path, source, short=True))
        count = f"{total} file" + ("s" if total != 1 else "")
        lines.extend(["", f"## {section or 'Pipeline commands'} ({count})", "",
                      f"<!-- {digest.hexdigest()[:16]} -->", *rows])
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="refuse a missing or stale guide")
    mode.add_argument("--find", metavar="NAME", help="locate definitions by literal substring")
    mode.add_argument("--list", metavar="PATH", nargs="?", const="", help="show all files matching a path fragment")
    args = parser.parse_args()
    if args.find is not None:
        if not args.find.strip():
            parser.error("--find requires a nonempty name")
        return find(args.find)
    if args.list is not None:
        for path in sources():
            if args.list.casefold() in path.casefold():
                print(describe(path, read(path)))
        return 0
    doc = ROOT / DOC
    data = generate().encode("utf-8")
    if args.check:
        if not doc.is_file() or doc.read_bytes() != data:
            print(f"{DOC} missing or stale. Run py -3.12 tools/gen_codebase_map.py", file=sys.stderr)
            return 1
    else:
        doc.parent.mkdir(exist_ok=True)
        doc.write_bytes(data)
        print(f"Generated {DOC}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
