"""Exercise the real core hooks and child protocol in an isolated synthetic project."""
import json
import os
import shutil
from corpus import ROOT

project = ROOT/"translator/out/driver"
project.mkdir(parents=True,exist_ok=True)
os.environ["DECOMP_PROJECT"] = str(project)
(project/"project.json").write_text(json.dumps({
    "target":"n64_mips","ghidra_name":"N64","binary":"main.bin","ghidra_dir":str(project),
    "game_ranges":[["80000400","80000418"]],"name":"N64 synthetic"}))
(project/"main.bin").write_bytes(bytes.fromhex("2482000103e0000800000000 0085102103e0000800000000"))
(project/"oracle").mkdir(exist_ok=True)
shutil.copyfile(ROOT/"template/TcInputs.java",project/"oracle/TcInputs.java")

from core import judge_selfcheck,agent,check,ghidra,paths,translate_stage,tx_child
from core.javalint import lint_inputs
from ghidra_lang.install_lang import run as run_ghidra


def main():
    if not __debug__:
        raise RuntimeError("assertions must be enabled")
    cfg = paths.config()
    assert not lint_inputs(paths.INPUTS.read_text())
    assert "return_int v0" in ghidra.facts_body(cfg)
    work = project/"work.c"
    for addr in ("80000400","8000040c"):
        meta,summary = ghidra.prepare(cfg,addr)
        assert summary["hidden_valid"]==summary["dev_valid"]==48
        info = translate_stage.translate(cfg,addr,work)
        assert info["ok"],info
        box,task = agent.build_sandbox(cfg,addr,meta,summary,work,"")
        assert "VR4300" in task and (box/"work.c").read_bytes()==work.read_bytes()
        result = check.run_check(cfg,addr,work)
        assert result["verdict"]=="PASS" and result["total"]==96,result
    assert any(child.served>=2 for children in tx_child._IDLE.values() for child in children)
    assert judge_selfcheck.before_run(lambda a:check.run_check(cfg,a,work),[addr],check)
    work.write_text(work.read_text().replace("c->r[4] + c->r[5]","c->r[4] - c->r[5]"))
    result = check.run_check(cfg,addr,work,sets=("dev",))
    assert result["verdict"]=="FAIL" and result["failing"]>0,result
    catalog = project/"catalog"
    run_ghidra("project",project/"main.bin",catalog,"80000400")
    row, = json.loads((catalog/"catalog.json").read_text())["functions"]
    assert row["live_in"]==["a0"] and row["insns"]==3
    rows = (catalog/"pcode.tsv").read_text().splitlines()
    assert len(rows)==96
    for i,line in enumerate(rows):
        group,inputs,output = line.split("\t")
        assert group==("dev" if i<48 else "hidden")
        args = dict(field.split("=") for field in inputs.split()[2:])
        assert int(output.split()[0],16)==int(args["a0"],16)+1
    print("Ghidra setup, catalog and 96 p-code cases passed")
    print("2 kept translations, 192 vectors, sandbox, incorrect dev translation rejected")


if __name__=="__main__":
    main()
