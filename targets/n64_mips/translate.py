"""One invocation or many core.tx_child requests. No retained addresses or input data."""
import argparse
import json
from pathlib import Path
import sys


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--repo",type=Path,default=Path(__file__).parent/"translator")
    p.add_argument("--addr",type=lambda x:int(x,16),required=True)
    p.add_argument("--binary",type=Path,required=True)
    p.add_argument("--meta",type=Path)
    p.add_argument("--out",type=Path,required=True)
    args = p.parse_args()
    sys.path.insert(0,str(args.repo))
    from mipstranslate.cfg import discover
    from mipstranslate.emit_judge import emit
    from tools.n64rom import main_image
    try:
        meta = json.loads(args.meta.read_text()) if args.meta else {}
        image, base = main_image(args.binary,meta.get("image_base"))
        code = emit(discover(image,base,args.addr),f"fn_{args.addr:08x}")
        args.out.write_text(code,encoding="utf-8")
    except (OSError,ValueError) as error:
        print(error,file=sys.stderr)
        return 3
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
