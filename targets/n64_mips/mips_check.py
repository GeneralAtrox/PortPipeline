"""MSVC x64 judge. Only the vector inputs travel to the executable."""
import json
from pathlib import Path
import re
import subprocess
from mips_compare import difference

ROOT = Path(__file__).resolve().parent
RT = ROOT / "runtime"


def build(cfg, folder, sources):
    folder = Path(folder).resolve()
    folder.mkdir(parents=True,exist_ok=True)
    names = []
    for index, text in enumerate(sources):
        name = f"guest{index}"
        entry = re.findall(r"void (work|fn_[a-f0-9]{8})\(",text)
        if len(entry)!=1:
            raise ValueError("expected exactly one entry function")
        names.append(name)
        (folder / f"{name}.c").write_text(text.replace(f"void {entry[0]}(",f"void {name}("))
    (folder / "entries.c").write_text('#include "tc_rt.h"\n' +
        "".join(f"void {name}(Cpu *);\n" for name in names) +
        "Entry const programs[] = {" + ",".join(names) + "};\n" +
        f"const unsigned program_count = {len(names)};\n")
    exe = folder / "runner.exe"
    files = [f"{s}.c" for s in names] + ["entries.c"] + [f'"{p}"' for p in sorted(RT.glob("*.c"))]
    (folder / "compile.rsp").write_text(
        f'/nologo /TC /std:c11 /W4 /WX /fp:strict /O1 /I"{RT}" /Fe:runner.exe\n' + "\n".join(files))
    init = ""
    if cfg.get("vcvars"):
        init = f'call "{cfg["vcvars"]}" {cfg.get("vcvars_args","")} >nul || exit /b 2\n'
    (folder / "compile.bat").write_text("@echo off\n" + init + "cl @compile.rsp\n")
    proc = subprocess.run(["cmd.exe","/d","/c",str(folder/"compile.bat")],cwd=folder,timeout=180,
                          stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,errors="replace")
    if proc.returncode:
        raise ValueError("\n".join(line for line in proc.stdout.splitlines() if not line.endswith(".c"))[:4000])
    return exe


def run(exe, batches):
    rows = [(index,inputs,want) for index,batch in enumerate(batches) for inputs,want in batch]
    if not rows:
        raise ValueError("no vectors")
    proc = subprocess.run([exe],input="".join(f"{i:x} {v}\n" for i,v,_ in rows),cwd=exe.parent,
                          timeout=60,capture_output=True,text=True,check=True)
    results = [[] for _ in batches]
    for (i,_,expected),line in zip(rows,proc.stdout.splitlines(),strict=True):
        results[i].append(difference(expected,line))
    return results


def lint(text,name="work"):
    body = text.strip().removeprefix('#include "tc_rt.h"')
    if re.search(r'#|\\\s*\n|\b(?:asm|__asm|extern|static|volatile|union|typedef|main)\b',body):
        return ["unexpected directive or storage class"]
    if not re.match(rf"\s*void {name}\(Cpu \*c\)\s*\{{",body):
        return [f"expected void {name}(Cpu *c)"]
    if re.search(r"\b(?:tc_seed|tc_report|tc_reset|programs|program_count)\b",body):
        return ["runner internals are not guest operations"]
    from core.lint import lint as core_lint
    return core_lint(text,dict(name=name,signature=f"void {name}(Cpu *c)"))


def run_check(cfg,addr,work_file,sets=("dev","hidden"),build_dir=None,harness_dir=None):
    from core import paths
    harness = Path(harness_dir or paths.HARNESS / addr)
    result = dict(addr=addr,sets=list(sets),verdict="FAIL",stage="lint",lint=[],build=[],
                  first_diffs=[],vectors={},total=0,failing=0)
    try:
        src = Path(work_file).read_text()
        result["lint"] = lint(src,f"fn_{addr}")
        if result["lint"]:
            return result
        result["stage"] = "build"
        exe = build(cfg,build_dir or paths.BUILD / addr,[src])
        result["stage"] = "run"
        vectors = json.loads((harness / "vectors.txt").read_text())
        answers = json.loads((harness / "expected.txt").read_text())
        for name in sets:
            cases = list(zip(vectors[name],answers[name],strict=True))
            if len(cases)<max(1,cfg["min_valid_vectors"]):
                raise ValueError("insufficient vectors")
            errors = run(exe,[cases])[0]
            failed = [msg for msg in errors if msg]
            result["vectors"][name] = dict(total=len(cases),failing=len(failed),passed=len(cases)-len(failed))
            result["total"] += len(cases)
            result["failing"] += len(failed)
            result["vectors"][name]["failing_ids"] = [i for i,m in enumerate(errors) if m][:50]
            if name=="dev":
                result["first_diffs"] = [dict(vector=i,inputs="",diffs=[m])
                                         for i,m in enumerate(errors) if m][:3]
        result["stage"] = "compare"
        if result["total"] and not result["failing"]:
            result["verdict"] = "PASS"
        result["coverage"] = json.loads((harness/"oracle_summary.json").read_text())
    except (OSError,ValueError,subprocess.SubprocessError) as ex:
        result["verdict"] = "FAIL"
        result["build"] = str(ex).splitlines() if result["stage"]=="build" else []
        result["run_error"] = str(ex)
    return result
