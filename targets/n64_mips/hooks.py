"""DP target hooks. Prepare immutable input and expected files under core's harness hash."""
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent
if str(ROOT) not in sys.path:
    sys.path.insert(0,str(ROOT))

from mips_check import run_check
from mips_agent import build_sandbox
from mips_compare import suite
from translator.mipstranslate.cfg import discover
from translator.mipstranslate.structure import blocks
from targets.n64_mips.tools.n64rom import main_image


def oracle_files():
    files = [*ROOT.glob("n64ref/*.py"),*ROOT.glob("translator/mipstranslate/*.py"),
             ROOT/"mips_compare.py",ROOT/"hooks.py",ROOT/"tools/n64rom.py"]
    return {str(p.relative_to(ROOT)):p for p in files}


def stamp_scope(cfg, addr, scope):
    return True


def uninit_stack(packet,meta):
    # Every guest byte in this harness has a defined initial value.
    return []


def prepare(cfg,addr,on_line=None):
    from core import paths,ghidra
    harness,packet = paths.HARNESS/addr, paths.PACKETS/addr
    meta = dict(addr=addr,name=f"fn_{addr}",signature=f"void fn_{addr}(Cpu *c)",ret="void",params=[],callees=[])
    try:
        image,base = main_image(cfg["binary_path"],int(cfg["load_address"],16))
        nodes = discover(image,base,int(addr,16))
    except ValueError as error:
        return dict(meta,unsupported=str(error)),None
    harness.mkdir(parents=True,exist_ok=True)
    packet.mkdir(parents=True,exist_ok=True)
    (packet/"asm.txt").write_text("".join(f"{i.pc:08x}  {i.word:08x}  {i}\n" for i in nodes.values()))
    meta.update(image_base=base,abi=cfg.get("calling_convention","o32"))
    heads = set(dict(blocks(nodes)))
    hits, vectors, expected = set(),{},{}
    summary = dict(blocks_total=len(heads))
    for index,name in enumerate(("dev","hidden")):
        seed = ghidra.vector_seed(addr)+100000*index
        rows,visited = suite(nodes,seed,cfg["vectors_"+name],image,base,meta["abi"]=="n32")
        hits.update(visited)
        vectors[name] = [v for v,_ in rows]
        expected[name] = [e for _,e in rows]
        summary[name+"_valid"] = len(rows)
        summary["blocks_hit_"+("all" if index else "dev")] = len(hits & heads)
    for name,data in (("meta.json",meta),("vectors.txt",vectors),("expected.txt",expected),
                      ("oracle_summary.json",summary)):
        (harness/name).write_text(json.dumps(data))
    return meta,summary
