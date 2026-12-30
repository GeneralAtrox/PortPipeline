"""Saturn nativiser passes for the units port/tools/gen_saturn.py writes. gen_saturn.py runs them itself (--nativise, on by
default); this command makes a second directory from a plain one, for an A/B build of the same translation.

  nativise.py --gen PLAIN --out NEW [--nativise on|off|PASS[,PASS]]

PLAIN is the output of gen_saturn.py --nativise off."""

import argparse
from collections import Counter
from pathlib import Path
import re
import shutil
import sys
import tempfile

TARGET = Path(__file__).resolve().parents[1]
PORT_TOOLS = TARGET.parents[1] / "port" / "tools"
sys.path.insert(0, str(PORT_TOOLS))
import nativiser_wait
from nativise_calls import dead_in, functions, stack_window
from nativise_steps import bank, steps_block

PASSES = ("wait_poll", "stack_window", "dead_in", "steps_block", "inline_mem", "direct_call")
HEADERS = {"stack_window": ("sat_window.h",), "steps_block": ("sat_steps_block.h", "sat_inline_mem.h"),
           "inline_mem": ("sat_inline_mem.h",), "direct_call": ("sat_direct_call.h",)}  # the first: what a unit includes
RECORD = "sat_nativise.txt"  # the passes a directory's units have had; none: plain
# What the passes write, by its whole name: the kit's own calls can start alike (gen_saturn.py's sat_window_back).
WRITTEN = re.compile(r"\bsat_(?:inline_\w+|direct_(?:call_sp|ovl_call)|window(?:_peek)?|steps_room)\(")
WAITED = re.compile(r"\bsat_wait_pass\(")  # wait_poll's, and game.json's wait_loops'
EXPRESSION_WRITE = re.compile(r"\+\+|--|<<=|>>=|(?<![=!<>])=(?!=)")
NON_CODE = r"/\*.*?\*/|//[^\n]*|\"(?:\\.|[^\"\\])*\"|'(?:\\.|[^'\\])*'"
ACCESS = re.compile(
    NON_CODE + r"|\b(?P<op>rd(?:8|16|32)|sx(?:8|16)|wr(?:8|16|32))"
    r"\(\s*(?P<addr>0x[0-9a-f]+u|(?:r\d+|a[0-3])(?:\s*[+-]\s*(?:0x[0-9a-f]+u|\d+u|r\d+|a[0-3]))*)\s*(?P<end>[,)])",
    re.S,
)
TABLE_ROW = re.compile(r"\s*\{0x([0-9a-f]{8})u, [A-Za-z_]\w*, \d+u(?:, [^{}\n]+)?\},")
CALL = re.compile(
    NON_CODE + r"|\b(?P<op>tc_call_sp|sat_ovl_call)\("
    r"(?P<target>0x(?P<plain>[0-9a-f]{8})u|sat_at\(0x[0-9a-f]{8}u, 0x(?P<marked>[0-9a-f]{8})u\)),"
    r"\s*(?P<args>&[ab],\s*(?:r15|0u))\)",
    re.S,
)


def parse_passes(value):
    if value == "off":
        return ()
    if value == "on":
        return PASSES
    passes = value.split(",")
    if len(set(passes)) != len(passes) or any(p not in PASSES for p in passes):
        raise argparse.ArgumentTypeError(f"select off, on, or a comma-separated list of {', '.join(PASSES)}")
    return tuple(passes)


def has_ordered_reads(loop):
    # Extra units may contain hand-written C. The wait helper repeats the
    # condition and records reads in source order for every skipped pass.
    condition = nativiser_wait.COMMENT.sub(" ", loop["cond"])
    if EXPRESSION_WRITE.search(condition):
        return False
    body = nativiser_wait.COMMENT.sub(" ", loop["body"])
    for statement in body.split(";"):
        assignment = nativiser_wait.ASSIGN.fullmatch(statement.strip())
        if assignment:
            expression = assignment[3]
            if EXPRESSION_WRITE.search(expression) or len(nativiser_wait.READ.findall(expression)) > 1:
                return False
    return True


def wait_poll(text, counts):
    def rewrite(original, name):
        updated, sites = nativiser_wait.transform(original, int(name[:8], 16))
        selected = {site["loop"] for site in sites if site["taken"]}
        if selected and any(
            not has_ordered_reads(loop)
            for index, loop in enumerate(nativiser_wait.find_loops(original), 1)
            if index in selected
        ):
            return original
        counts["wait_poll"] += len(selected)
        return updated

    return functions(text, rewrite)


def inline_mem(text, counts):
    def replace(match):
        op, address, end = match.group("op", "addr", "end")
        if op is None or (end == ",") != op.startswith("wr"):
            return match[0]
        family = bank(address, int(re.search(r"\d+", op)[0]) // 8)
        if family is None:
            return match[0]
        counts["inline_mem"] += 1
        return f"sat_inline_{family}{match[0]}"

    return ACCESS.sub(replace, text)


def call_bindings(table):
    _, start, contents = table.partition("const SatFn sat_fns[] = {\n")
    rows, end, count = contents.partition("\n};\n")
    count = re.fullmatch(r"const int sat_nfns = (\d+);", count.strip())
    if not start or not end or count is None:
        raise ValueError("unexpected Saturn function table")
    addresses = []
    for row in rows.splitlines():
        match = TABLE_ROW.fullmatch(row)
        if not match:
            raise ValueError(f"unexpected Saturn function table row {row!r}")
        addresses.append(int(match[1], 16))
    if len(addresses) != int(count[1]) or addresses != sorted(addresses):
        raise ValueError("Saturn function table has inconsistent rows")
    occurrences = Counter(addresses)
    return {address: i for i, address in enumerate(addresses) if occurrences[address] == 1}


def direct_call(text, bindings, counts):
    def replace(match):
        op = match["op"]
        if op is None:
            return match[0]
        address = int(match["plain"] or match["marked"], 16) & 0xdfffffff
        index = bindings.get(address)
        if index is None:
            return match[0]
        counts["direct_call"] += 1
        name = "sat_direct_call_sp" if op == "tc_call_sp" else "sat_direct_ovl_call"
        return f"{name}({match['target']}, {match['args']}, &sat_fns[{index}])"

    return CALL.sub(replace, text)


def counted_image_functions(text):
    """The image's own functions (overlay rows carry a tag after the address) that count their instructions."""
    parts = re.split(r"^(?=u32 fn_)", text, flags=re.M)
    return sum("tc_steps(" in part for part in parts if re.match(r"u32 fn_[0-9a-f]{8}\(", part))


def clear(generated):
    """Forgets an earlier run in a directory whose units were just written again."""
    for name in {RECORD, *(header for headers in HEADERS.values() for header in headers)}:
        (generated / name).unlink(missing_ok=True)


def recorded(generated):
    record = generated / RECORD
    return tuple(record.read_text(encoding="utf-8").split()) if record.is_file() else ()


def run(generated, passes, waited=False):
    """Rewrites a plain directory's units in place. waited: game.json's wait_loops has rewritten the wait loops already."""
    counts, resident = Counter(), 0
    if not passes:
        return counts
    units = (generated / "sat_chunks.txt").read_text(encoding="utf-8").split() + ["txextra.c"]
    bindings = {}
    if "direct_call" in passes:
        bindings = call_bindings((generated / "sat_table.c").read_text(encoding="utf-8"))
    rewrites = {
        "wait_poll": wait_poll,
        "stack_window": stack_window,
        "dead_in": dead_in,
        "steps_block": steps_block,
        "inline_mem": inline_mem,
        "direct_call": lambda text, counts: direct_call(text, bindings, counts),
    }
    for name in units:
        if not re.fullmatch(r"tx(?:chunk_\d+|extra)\.c", name):
            raise ValueError(f"unexpected Saturn translation unit {name!r}")
        unit = generated / name
        text = original = unit.read_text(encoding="utf-8")
        if WRITTEN.search(text) or (not waited and WAITED.search(text)):
            raise ValueError(f"{name} already has nativised code. Generate plain input first (gen_saturn.py --nativise off).")
        resident += counted_image_functions(text)
        for step in PASSES:
            if step not in passes:
                continue
            previous = counts[step]
            text = rewrites[step](text, counts)
            if step in HEADERS and counts[step] != previous:
                text = f'#include "{HEADERS[step][0]}"\n' + text
        if text != original:
            unit.write_text(text, encoding="utf-8")
    if resident:
        print(f"note: {resident} of the image's own functions count their instructions (overlay.py --count-steps). The port keeps "
              "time by calls there, so this input's clock differs from an uncounted build's before any pass runs.")
    for step, headers in HEADERS.items():
        for header in headers if counts[step] else ():
            shutil.copyfile(TARGET / "port" / header, generated / header)
    (generated / RECORD).write_text(" ".join(passes) + "\n", encoding="utf-8")
    return counts


def apply(source, output, passes):
    source, output = source.resolve(), output.resolve()
    if output == source or source in output.parents or output.exists():
        raise ValueError("output must be a new directory outside the generated input")
    had = recorded(source)
    if had and had != tuple(passes):
        raise ValueError(f"{source} was generated with --nativise {','.join(had)}, not plain. "
                         "Generate it with gen_saturn.py --nativise off to select passes here.")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as staging:
        generated = Path(staging) / "gen"
        shutil.copytree(source, generated)
        counts = Counter() if had else run(generated, passes)
        generated.rename(output)
    return counts


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--gen", type=Path, required=True, help="output of gen_saturn.py --nativise off")
    parser.add_argument("--out", type=Path, required=True, help="new directory for the selected build input")
    parser.add_argument("--nativise", type=parse_passes, default="off", help="off (default), on, or a comma-separated pass list")
    args = parser.parse_args()
    try:
        counts = apply(args.gen, args.out, args.nativise)
    except (OSError, ValueError) as exc:
        parser.exit(1, f"{exc}\n")
    if recorded(args.gen):
        print("already nativised with these passes: copied")
        return
    print(", ".join(f"{name}: {counts[name]} sites" for name in args.nativise) or "nativise off")


if __name__ == "__main__":
    main()
