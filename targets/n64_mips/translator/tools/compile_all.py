"""Build all recovered, bounded, returning functions in MSVC shards."""
import argparse
import itertools
from corpus import functions,ROMS
from ghidra_lang.install_lang import OUT,config
from mips_check import build
from translator.mipstranslate.emit_judge import emit


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder")
    parser.add_argument("--window",type=int,default=128)
    parser.add_argument("--count",type=int)
    args = parser.parse_args()
    for name in ROMS:
        found = itertools.islice(functions(args.folder,name,args.window),args.count)
        total = 0
        for group in itertools.batched(found,64):
            build(config(), OUT / ("compile-"+name.split()[0]), [emit(n) for _,_,n in group])
            total += len(group)
        if not total:
            raise ValueError("empty sample")
        print(name,total,"compiled")


if __name__ == "__main__":
    main()
