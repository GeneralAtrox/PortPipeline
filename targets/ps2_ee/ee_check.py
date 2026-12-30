"""The judge: MSVC x64 builds the C with the runtime, runs it on the vectors, and every field must match."""
from functools import lru_cache
import json
import os
from pathlib import Path
import re
import shutil
import subprocess

from targets.ps2_ee.ee_compare import difference

ROOT = Path(__file__).resolve().parent
RT = ROOT / "runtime"
BELOW_NORMAL = 0x4000 if hasattr(subprocess, "STARTUPINFO") else 0
QUIET = dict(creationflags=BELOW_NORMAL | 0x08000000) if BELOW_NORMAL else {}


@lru_cache(None)
def environment(vcvars, arguments=""):
    """The compiler's environment, asked for once a process."""
    if not vcvars:
        return dict(os.environ)
    proc = subprocess.run(f'"{vcvars}" {arguments} >nul 2>nul && set', shell=True, text=True, capture_output=True,
                          timeout=300, **QUIET)
    found = dict(line.split("=", 1) for line in proc.stdout.splitlines() if "=" in line)
    if not found:
        raise ValueError(f"{vcvars} gave no environment")
    return found


def build(cfg, folder, sources, runtime=RT, env=None):
    """runner.exe over `sources`, one program per text, in order."""
    folder = Path(folder).resolve()
    folder.mkdir(parents=True, exist_ok=True)
    names = [f"guest{i}" for i in range(len(sources))]
    for name, text in zip(names, sources):
        entry = re.findall(r"void (fn_[a-f0-9]{8})\(", text)
        if len(entry) != 1:
            raise ValueError("expected exactly one entry function")
        (folder/f"{name}.c").write_text(text.replace(f"void {entry[0]}(", f"void {name}("))
    (folder/"entries.c").write_text(
        '#include "tc_rt.h"\n' + "".join(f"void {n}(Cpu *);\n" for n in names)
        + "Entry const programs[] = {" + ",".join(names) + "};\n"
        + f"const unsigned program_count = {len(names)};\n")
    files = [f"{n}.c" for n in names] + ["entries.c"] + [f'"{p}"' for p in sorted(Path(runtime).glob("*.c"))]
    (folder/"compile.rsp").write_text(
        f'/nologo /TC /std:c11 /W4 /WX /fp:strict /O1 /I"{runtime}" /Fe:runner.exe\n' + "\n".join(files))
    env = env or environment(cfg.get("vcvars"), cfg.get("vcvars_args", ""))
    cl = shutil.which("cl", path=next((v for k, v in env.items() if k.upper() == "PATH"), None))
    if not cl:
        raise ValueError("no cl.exe on the compiler's PATH: set vcvars in config.local.json")
    proc = subprocess.run([cl, "@compile.rsp"], cwd=folder, timeout=600, env=env, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True, errors="replace", **QUIET)
    if proc.returncode:
        lines = [n for n in proc.stdout.splitlines() if ": error" in n or ": warning" in n or ": fatal" in n]
        raise ValueError("\n".join(lines or [f"compiler exit {proc.returncode}: {proc.stdout[-400:]}"])[:4000])
    return folder/"runner.exe"


def run(exe, batches, timeout=300):
    """Per batch, one difference or None per row."""
    text = "".join(f"{i:x} {row[0]}\n" for i, batch in enumerate(batches) for row in batch)
    if not text:
        raise ValueError("no vectors")
    # From a file: a pipe would block here, past any timeout, when the C never returns to read the rest.
    given = exe.parent/"vectors.in"
    given.write_text(text, newline="\n")
    with given.open("rb") as stdin:
        proc = subprocess.run([exe], stdin=stdin, cwd=exe.parent, timeout=timeout, capture_output=True, text=True,
                              check=True, **QUIET)
    lines = iter(proc.stdout.splitlines())
    results = [[difference(want, next(lines)) for _, want in batch] for batch in batches]
    if next(lines, None) is not None:
        raise ValueError("more results than vectors")
    return results


def lint(text, name):
    body = text.strip().removeprefix('#include "tc_rt.h"')
    if re.search(r'#|\\\s*\n|\b(?:asm|__asm|extern|static|volatile|union|typedef|main)\b', body):
        return ["unexpected directive or storage class"]
    if not re.match(rf"\s*void {name}\(Cpu \*c\)\s*\{{", body):
        return [f"expected void {name}(Cpu *c)"]
    if re.search(r"\b(?:tc_seed|tc_answer|tc_report|tc_reset|programs|program_count)\b", body):
        return ["runner internals are not guest operations"]
    from core.lint import lint as core_lint
    return core_lint(text, dict(name=name, signature=f"void {name}(Cpu *c)"))


def run_check(cfg, addr, work_file, sets=("dev", "hidden"), build_dir=None, harness_dir=None):
    from core import paths
    from core.check import msvc_env
    harness = Path(harness_dir or paths.HARNESS/addr)
    result = dict(addr=addr, sets=list(sets), verdict="FAIL", stage="lint", lint=[], build=[], first_diffs=[],
                  vectors={}, total=0, failing=0)
    try:
        text = Path(work_file).read_text()
        result["lint"] = lint(text, f"fn_{addr}")
        if result["lint"]:
            return result
        result["stage"] = "build"
        exe = build(cfg, build_dir or paths.BUILD/addr, [text], env=msvc_env(cfg))
        result["stage"] = "run"
        vectors = json.loads((harness/"vectors.txt").read_text())
        answers = json.loads((harness/"expected.txt").read_text())
        for name in sets:
            rows = list(zip(vectors[name], answers[name], strict=True))
            if len(rows) < max(1, cfg["min_valid_vectors"]):
                raise ValueError("insufficient vectors")
            errors = run(exe, [rows])[0]
            failed = [k for k, e in enumerate(errors) if e]
            result["vectors"][name] = dict(total=len(rows), failing=len(failed), passed=len(rows) - len(failed),
                                           failing_ids=failed[:50])
            result["total"] += len(rows)
            result["failing"] += len(failed)
            if name == "dev":
                result["first_diffs"] = [dict(vector=k, inputs="", diffs=[errors[k]]) for k in failed[:3]]
        result["stage"] = "compare"
        if result["total"] and not result["failing"]:
            result["verdict"] = "PASS"
        result["coverage"] = json.loads((harness/"oracle_summary.json").read_text())
    except (OSError, ValueError, StopIteration, subprocess.SubprocessError) as error:
        result["build"] = str(error).splitlines() if result["stage"] == "build" else []
        result["run_error"] = str(error)
    return result
