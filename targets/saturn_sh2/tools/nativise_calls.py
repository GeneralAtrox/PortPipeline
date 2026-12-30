"""The Saturn nativiser's passes on a function's call sequence: the stack window its calls pass on, and the caller's r0..r3
a function loads on entry.
Nearest existing: nativise.py - it runs these; its own passes rewrite one access, one call or one loop at a time.
"""
import re

FUNCTION = re.compile(r"^(?:u32 fn_|static u32 body_)([0-9a-f]{8}(?:_\w+)?)\(", re.M)
COMMENT = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)

# One call's arguments as the translator writes them, in either of its layouts: the 8 stack words, r0..r3, the call.
WORD = r"a\.s\[{0}\]\s*=\s*(?P<read{0}>rd32|sat_peek32)\(r15{1}\);"
WORDS = r"\s*".join(WORD.format(i, rf"\s*\+\s*{4 * i}u" if i else "") for i in range(8))
LOW = r"\s*(?:a\.rlo\[[0-3]\]\s*=\s*\w+;\s*){4}"
TARGET = r"(?:0x[0-9a-f]+u|r\d+|a[0-3])"
WINDOW = re.compile(rf"(?P<words>{WORDS})(?P<low>{LOW})(?P<call>r0\s*=\s*(?:tc_call_sp|sat_ovl_call)\("
                    rf"(?:sat_at\(0x[0-9a-f]+u,\s*{TARGET}\)|{TARGET}),\s*&a,\s*r15\))")
# every use of the block that leaves all of its 8 words freshly written
FULL = re.compile(r"\s*".join(rf"a\.s\[{i}\]\s*=\s*[^;{{}}]*;" for i in range(8)) + r"\s*(?:a\.rlo\[[0-3]\]\s*=\s*[^;{}]*;\s*)*[^;{}]*&a\b")
ARGS_USE = re.compile(r"&a\b")
WORD_USE = re.compile(r"\ba\.s\b")
OTHER_USE = re.compile(r"(?<![&\w.])a\b(?!\.(?:r|s|rlo)\[)")
DECLARED = re.compile(r"\bTcArgs a\b")

DECLARATION = re.compile(r"\bu32 r0\s*=[^;]*;")
CALLER_VALUE = re.compile(r"\b(r[0-3]) = sat_in_r\(([0-3])\)")
BRANCH = re.compile(r"[{}:#?\"']|&&|\|\||\b(?:if|else|for|while|do|goto|return|switch|case|SAT_RESUME_SH2)\b")


def functions(text, rewrite):
    """text with rewrite(function text, ADDR[_TAG]) applied to each function; a recursive one's body and its wrapper are
    one."""
    starts = []
    for match in FUNCTION.finditer(text):
        if not starts or match[1] != starts[-1][1]:
            starts.append((match.start(), match[1]))
    if not starts:
        return text
    output = [text[:starts[0][0]]]
    for index, (start, name) in enumerate(starts):
        end = starts[index + 1][0] if index + 1 < len(starts) else len(text)
        output.append(rewrite(text[start:end], name))
    return "".join(output)


def stack_window(text, counts):
    """The 8 stack words a call reads into TcArgs and the callee's frame writes back to the same place stay in memory
    (sat_window.h). Only in a function whose every use of the block follows 8 fresh words, so none can read a word an
    earlier call left out."""
    def replace(match):
        reads = {match[f"read{i}"] for i in range(8)}
        if len(reads) != 1:
            return match[0]
        counts["stack_window"] += 1
        helper = "sat_window" if reads == {"rd32"} else "sat_window_peek"
        return f"{helper}(&a, r15);{match['low']}{match['call']}"

    def rewrite(original, _):
        code = COMMENT.sub(" ", original)
        full = len(FULL.findall(code))
        if full != len(ARGS_USE.findall(code)) or 8 * full != len(WORD_USE.findall(code)):
            return original
        if len(OTHER_USE.findall(code)) != len(DECLARED.findall(code)):
            return original
        return WINDOW.sub(replace, original)

    return functions(text, rewrite)


def dead_in(text, counts):
    """`r1 = sat_in_r(1)` where the function writes r1 before it reads it, in the straight run of statements it starts
    with."""
    def written_first(code, register):
        name = re.compile(rf"\b{register}\b")
        for statement in code.split(";")[:-1]:  # what follows the last ; is cut short by a branch
            if re.fullmatch(rf"\s*\(void\){register}\s*", statement) or not name.search(statement):
                continue
            write = re.fullmatch(rf"\s*{register}\s*=(?!=)(.*)", statement, re.S)
            return write is not None and not name.search(write[1])
        return False

    def rewrite(original, _):
        declaration = DECLARATION.search(original)
        if not declaration:
            return original
        code = COMMENT.sub(" ", original[declaration.end():])
        branch = BRANCH.search(code)
        code = code[:branch.start()] if branch else code

        def replace(match):
            if match[1][1] != match[2] or not written_first(code, match[1]):
                return match[0]
            counts["dead_in"] += 1
            return f"{match[1]} = 0"

        start, end = declaration.span()
        return original[:start] + CALLER_VALUE.sub(replace, original[start:end]) + original[end:]

    return functions(text, rewrite)
