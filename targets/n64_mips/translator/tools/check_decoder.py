"""Compare mnemonics and operands at unique sampled instruction addresses."""
import argparse
import itertools
import re
import tempfile
from corpus import ROMS, functions
from ghidra_lang.install_lang import OUT, run


def canonical(text):
    parts = re.findall(r"-?0x[\da-f]+|[a-z][\w.]*|-?\d+", text.lower())
    name, *args = parts
    args = [int(s,0) if re.fullmatch(r"-?0x[\da-f]+|-?\d+",s) else s for s in args]
    if name in ("sub.s","sub.d") and args[0] == name[-1]:
        args = args[1:]  # SLEIGH prints the format twice
    if name == "clear" or name in ("addu","daddu","or") and args[1:]==["zero","zero"]:
        return "clear", args[:1]
    if name == "li":
        return name, args
    if name in ("addiu","ori") and args[1] == "zero":
        return "li", [args[0],args[2]]
    if name in ("or","addu","daddu") and args[2] == "zero":
        return "move", args[:2]
    if name == "beq" and args[:2] == ["zero","zero"]:
        return "b", args[2:]
    if name in ("beq","bne") and args[1]=="zero":
        return name+"z", [args[0],args[2]]
    if name == "jalr" and args[0]=="ra":
        return name, args[1:]
    return name, args


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("folder")
    p.add_argument("--functions", type=int, default=128)
    args = p.parse_args()
    rows = []
    for name in ROMS:
        seen = {}
        for _,_,nodes in itertools.islice(functions(args.folder,name),args.functions):
            seen.update(nodes)
        if not seen:
            raise ValueError("empty sample")
        rows.extend((name,i) for i in seen.values())
    OUT.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=OUT) as tmp:
        from pathlib import Path
        inp, out = Path(tmp)/"words", Path(tmp)/"asm"
        inp.write_text("".join(f"{i.pc:08x} {i.word:08x}\n" for _,i in rows))
        run("decode", inp, out)
        ghidra = out.read_text().splitlines()
    errors = {name:0 for name in ROMS}
    kinds = set()
    for (name,i),text in zip(rows,ghidra,strict=True):
        if canonical(str(i)) != canonical(text):
            if (i.name,text.split()[0]) not in kinds:
                print(f"{i.pc:08x} {i.word:08x} {i} != {text}")
                kinds.add((i.name,text.split()[0]))
            errors[name] += 1
    for name, count in errors.items():
        print(name, sum(n==name for n,_ in rows), "instructions,", count, "mismatches")
    return int(any(errors.values()))


if __name__ == "__main__":
    raise SystemExit(main())
