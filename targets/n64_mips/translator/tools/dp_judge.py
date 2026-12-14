"""Batch the same MSVC build and comparisons used by the official target hook."""
import argparse
from corpus import functions, ROMS
from ghidra_lang.install_lang import OUT,config
from mips_compare import suite
from mips_check import build,run,lint
from translator.mipstranslate.emit_judge import emit


def judge(folder, name, count, window):
    candidates, skipped = [], 0
    for image,base,nodes in functions(folder,name,window):
        if len(nodes)<3:
            continue
        if len(candidates)+skipped==count:
            break
        start = min(nodes)
        cases = []
        for seed in (start,start+100000):
            batch,_ = suite(nodes,seed,48,image,base)
            cases.extend(batch)
            if len(batch) < 48:
                break
        if len(cases)<96:
            print(f"{start:08x} insufficient reference vectors")
            skipped += 1
            continue
        candidates.append((start,nodes,cases))
        if len(candidates)==count:
            break
    if len(candidates)+skipped!=count:
        raise ValueError("insufficient sample")
    programs, inputs, addresses = [],[],[]
    for start,nodes,cases in candidates:
        try:
            src = emit(nodes)
            if lint(src):
                raise ValueError("lint")
        except ValueError as ex:
            print(f"{start:08x} lowering failed: {ex}")
            continue
        programs.append(src)
        inputs.append(cases)
        addresses.append(start)
    exe = build(config(), OUT / ("judge-"+name.split()[0]), programs)
    results = run(exe,inputs)
    passed = 0
    for addr,errors in zip(addresses,results,strict=True):
        if any(errors):
            print(f"{addr:08x}",sum(bool(x) for x in errors),"failed:",next(x for x in errors if x))
        else:
            passed += 1
    print(f"{name} {passed}/{count} PASS, {len(programs)*96} vectors, {skipped} insufficient reference sets")
    return passed/count >= .95


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder")
    parser.add_argument("--count", type=int, default=80)
    parser.add_argument("--window", type=int, default=32)
    args = parser.parse_args()
    raise SystemExit(not all([judge(args.folder,name,args.count,args.window) for name in ROMS[:2]]))
