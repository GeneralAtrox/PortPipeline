"""The read-only files and task text an agent gets for a function the translator could not pass."""
from pathlib import Path
import shutil
import stat

CONTEXT = """Integer arguments come in r4 to r11, floats in f12 to f19, further ones on the stack from sp+0; sp is r29, the
return address r31, results r2 and f0. A register is 128 bits: c->r[n] is its low half and c->rh[n] its high half.
Memory is little-endian: use rd and wr, rdq and wrq for 128 bits. Floats are bit patterns: use the ee_ and vu_ calls,
never C's own float arithmetic, because this console has no infinities and rounds toward zero.
"""


def build_sandbox(cfg, addr, meta, summary, prev_work, previous_text):
    from core import agent, ghidra, paths
    box = paths.SANDBOX/addr
    box.mkdir(parents=True, exist_ok=True)
    for item in box.iterdir():
        if item.is_file():
            item.chmod(stat.S_IWRITE)
            item.unlink()
    for item in ghidra.packet_files(paths.PACKETS/addr):
        shutil.copyfile(item, box/item.name)
    for name in ("tc_rt.h", "ee_mmi.inc"):
        shutil.copyfile(paths.RUNTIME/name, box/name)
    task = (f"Implement {meta['signature']} for the PlayStation 2 function {addr} in work.c. Read asm.txt, context.md and "
            "tc_rt.h. Keep every register, flag, store, ordered call and the exit PC as the original leaves them. "
            "Run python check.py for the dev vectors.\n" + (previous_text or ""))
    (box/"context.md").write_text(CONTEXT)
    (box/"TASK.md").write_text(task, encoding="utf-8")
    (box/"check.py").write_text(agent.CHECK_LAUNCHER.format(
        tool=paths.TOOL/"decomp.py", project=paths.ROOT, addr=addr, work=box/"work.c"))
    if prev_work and Path(prev_work).is_file():
        shutil.copyfile(prev_work, box/"work.c")
    else:
        (box/"work.c").write_text('#include "tc_rt.h"\n' + meta["signature"] + " { c->pc = (u32)c->r[31]; }\n")
    for item in box.iterdir():
        if item.is_file() and item.name != "work.c":
            item.chmod(stat.S_IREAD)
    return box, task
