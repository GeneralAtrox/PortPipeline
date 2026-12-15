"""A title's port/sp_calls.txt (beside game.json; one address a line, # comments): functions whose calls through the translator's tx_call helper must pass their r15, as every other
call does (gen_saturn.pass_call_sp). Netplay and save states can only stop inside a frame whose stack pointer is known:
a title's front end that reaches its screens through this helper would otherwise never offer a safe moment, and a room
opened from its menu would never get its first tick. Listed per game, so every other function is generated as before,
and passed only while the title's own rooms are on (sat_menu_rooms): off, the run is as without the list.
"""
import functools
import pathlib
import re

CALL = re.compile(r"=\s*tx_call\(")      # spaced or the translator's compact form
TWIN = re.compile(r"=\s*tx_call_sp\(")
RETURN = re.compile(r"\breturn\s+tc_call\(target,\s*&b\);")


@functools.lru_cache(maxsize=None)
def listed(game_json):
    """The addresses sp_calls.txt names beside a title's game.json; none without the file."""
    f = pathlib.Path(game_json).with_name("sp_calls.txt")
    words = [line.split("#")[0].strip() for line in f.read_text(encoding="utf-8").splitlines()] if f.is_file() else []
    return frozenset(int(w, 16) for w in words if w)


def mark(text, addr, game_json):
    """A listed function's helper calls, renamed to the helper that passes r15."""
    return CALL.sub("= tx_call_sp(", text) if game_json and addr in listed(str(game_json)) else text


def helpers(defs, texts):
    """The one-copy helper definitions that head a unit: tx_call, its r15 twin where a text calls it, either or both."""
    defs = defs[:1]
    if not any(TWIN.search(t) for t in texts):
        return defs
    twin = RETURN.sub("return tc_call_sp(target, &b, sat_menu_rooms_sp(r15));", defs[0]).replace("tx_call(", "tx_call_sp(", 1)
    plain = defs if any(CALL.search(t) for t in texts) else []
    return plain + [twin]
