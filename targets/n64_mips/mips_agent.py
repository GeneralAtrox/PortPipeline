"""Use the pipeline's read-only agent files and dev-only check launcher."""
from pathlib import Path
import shutil
import stat
from mips_readable import argument


def build_sandbox(cfg,addr,meta,summary,prev_work,previous_text):
    from core import agent,ghidra,paths
    box = paths.SANDBOX / addr
    box.mkdir(parents=True,exist_ok=True)
    for item in box.iterdir():
        if item.is_file():
            item.chmod(stat.S_IWRITE)
            item.unlink()
    for item in ghidra.packet_files(paths.PACKETS / addr):
        shutil.copyfile(item,box/item.name)
    shutil.copyfile(paths.RUNTIME/"tc_rt.h",box/"tc_rt.h")
    abi = cfg.get("calling_convention","o32")
    context = f"{abi} integer inputs start at {argument(0,abi)}. Stack at r29. Link at r31.\n"
    task = (f"Implement {meta['signature']} for VR4300 function {addr} in work.c. Read asm.txt and tc_rt.h. "
            "Preserve the final GPRs, FPRs, FCSR, HI/LO, exit PC, stores and ordered calls. "
            "Use rd and wr for big-endian memory. Run python check.py for dev vectors.\n" + (previous_text or ""))
    (box/"context.md").write_text(context)
    (box/"TASK.md").write_text(task,encoding="utf-8")
    (box/"check.py").write_text(agent.CHECK_LAUNCHER.format(
        tool=paths.TOOL/"decomp.py",project=paths.ROOT,addr=addr,work=box/"work.c"))
    if prev_work and Path(prev_work).is_file():
        shutil.copyfile(prev_work,box/"work.c")
    else:
        (box/"work.c").write_text('#include "tc_rt.h"\n' + meta["signature"] + ' { c->pc = (u32)c->r[31]; }\n')
    for item in box.iterdir():
        if item.is_file() and item.name!="work.c":
            item.chmod(stat.S_IREAD)
    return box,task
