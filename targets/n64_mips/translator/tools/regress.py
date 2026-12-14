"""Check hand-specified outcomes, differential compiled C, five compiled mutants and Ghidra p-code."""
from corpus import ROOT
from vectors import BASE,RET,probes
from translator.mipstranslate.cfg import discover
from translator.mipstranslate.emit_judge import emit
from ghidra_lang.install_lang import OUT,config,run as ghidra
from mips_check import build,run
from mips_compare import reference,expectation
from n64ref.cpu import CPU
from n64ref.tlb import Fault


def examine(cpu,key):
    if key[0] in "rf" and key[1:].isdigit():
        return getattr(cpu,key[0])[int(key[1:])]
    if key=="byte":
        return cpu.writes[max(cpu.writes)]
    return getattr(cpu,key)


def mutant(label,src):
    if label=="sign":
        return src.replace("sx(","word(")
    if label=="delay":
        lines = src.splitlines()
        i = next(i for i,x in enumerate(lines) if "int taken" in x)
        lines[i:i+2] = reversed(lines[i:i+2])
        return "\n".join(lines)+"\n"
    if label=="annul":
        return src.replace("if (taken) { c->r[2]","{ c->r[2]")
    if label=="odd":
        return src.replace("fp_set(c,5,","fp_set(c,4,")
    if label=="saturate":
        return src.replace("0,13);","0,13); fp_set(c,0,32,0x80000000u);")
    return None


def system_checks():
    c = CPU()
    c.cp[12] = 0
    c.step(0x44020000)
    assert c.cp[13]==0x1000002c and c.pc==0x80000180
    c = CPU()
    c.cp[12] |= 0x8001
    c.cp[11] = 1
    c.step(0)
    c.step(0)
    c.step(0)
    assert c.pc==0x80000180 and c.cp[13]==0x8000 and c.cp[14]==0xffffffff80000408
    c = CPU()
    c.step(0x10000001)
    c.step(0x0000000c)
    assert c.pc==0x80000180 and c.cp[13]==0x80000020 and c.cp[14]==0xffffffff80000400
    c.step(0x42000018)
    assert c.pc==BASE and not c.cp[12]&2
    c.cp[10],c.cp[2],c.cp[3] = 0x400001,0x47,0x83
    c.step(0x42000002)
    assert c.tlb.translate(0x400abc,1)==0x1abc
    assert c.tlb.translate(0x401abc,1)==0x2abc
    try:
        c.tlb.translate(0x401abc,1,True)
    except Fault as ex:
        assert ex.code==1
    else:
        raise AssertionError("dirty bit ignored")
    c.step(0x42000008)
    assert c.cp[0]==0
    c.step(0x8c020000)
    assert c.pc==0x80000000 and c.cp[13]&124==8


def main():
    if not __debug__:
        raise RuntimeError("assertions must be enabled")
    system_checks()
    batches, labels, mutants = {},[],{}
    cross, expected = [],[]
    count = 0
    for label,words,v,checks in probes():
        data = b"".join(w.to_bytes(4,"big") for w in words+RET)
        nodes = discover(data,BASE,BASE)
        cpu = reference(nodes,v)
        for key,value in checks.items():
            actual = examine(cpu,key)
            assert actual==value,(label,words,key,actual,value)
        count += 1
        src = emit(nodes)
        row = (v.wire(BASE,max(nodes)+4),expectation(cpu))
        if src not in batches:
            labels.append(label)
        batches.setdefault(src,[]).append(row)
        bad = mutant(label,src)
        if bad:
            assert bad!=src
            mutants[label] = (bad,row)
        if label in ("sign","odd","saturate","delay","annul","taken","loop","round","arithmetic","flush"):
            cross.append(f"{BASE:x} {data.hex()} ra={v.r[31]:x} a0={v.r[4]:x} a1={v.r[5]:x} "
                         f"f4_5={v.f[4]:x} f2_3={v.f[2]:x} fcsr={v.fcsr:x}")
            expected.append((label,f"{cpu.r[2]:x} {cpu.r[3]:x} {cpu.f[0]:x} {cpu.pc:x}"))
    cross.append("80000400 ac85000003e0000800000000 a0=ffffffff80002000 a1=11223344 ra=ffffffff80fffff0")
    expected.append(("store","0 0 0 80fffff0 2000=11 2001=22 2002=33 2003=44"))
    print("reference",count,"passed",flush=True)
    assert len(mutants)==5
    programs = [*batches,*(src for src,_ in mutants.values())]
    exe = build(config(),OUT/"regress",programs)
    results = run(exe,[*batches.values(),*([row] for _,row in mutants.values())])
    for label,errors in zip(labels,results[:len(batches)],strict=True):
        assert not any(errors),(label,errors)
    for label,errors in zip(mutants,results[len(batches):],strict=True):
        assert errors[0] and not errors[0].startswith("fault"),(label,"survived")
        print(label,"rejected",errors[0])
    print("MSVC",count,"passed, 5/5 mutants killed")
    path = OUT/"regress"
    (path/"input").write_text("\n".join(cross))
    ghidra("oracle",path/"input",path/"actual")
    actual = (path/"actual").read_text().splitlines()
    for (label,want),got in zip(expected,actual,strict=True):
        assert got==want,(label,want,got)
    print("Ghidra cross-check",len(actual),"passed")


if __name__=="__main__":
    main()
