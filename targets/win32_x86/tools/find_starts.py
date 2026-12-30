"""Function starts and ends of a Win32 image without symbols, each start with its evidence and a grade.

Extends the kit's Xbox census (targets/xbox_x86/tools/census_starts.py: the same decode-by-flow, padding and pointer
rules) with what a Win32 image adds: entry, exports, TLS callbacks, RTTI vtables, C++ exception tables and SEH scope
tables (evidence.py), tail jumps across a boundary, and outside lists (--seeds: a table or a run that names starts).

Proven starts have a reference. Speculative gaps and their callees are never translated.
Weak starts need a boundary or callback evidence and a clean walk. Reached labels,
catch blocks, filters, handlers and attached finally bodies belong to their owner.
An end is the end of what the walk from the start reaches (code and its own jump tables), never the next start.
The image is decoded, never run.
"""
import argparse
import bisect
import collections
import json
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parent / "translator")]
from flow import WEAK, Flow, Undecodable, decode  # noqa: E402
from inline_data import object_kind  # noqa: E402
from winx86 import mutable, pe, registration  # noqa: E402
from xlat_dispatch import tail_entries  # noqa: E402
from evidence import sponsors  # noqa: E402
import callbacks as callback_evidence  # noqa: E402
from exception_parts import ExceptionParts  # noqa: E402

class Finder(ExceptionParts, Flow):
    def loop_pad(self, t):
        """Whether the undecoded bytes just before t only align a loop: one nop, or no-effect lea and mov."""
        a = t - 1
        while not self.cov[a - self.base] and t - a < 16:
            a -= 1
        a += 1
        if self.buf[a - self.base:t - self.base] == b"\x90":
            return True
        while a < t:
            try:
                i = decode(self.buf, a - self.base, a)
            except Undecodable:
                return False
            same = i.mn == "mov" and i.ops[0] == i.ops[1] or i.mn == "lea" and i.ops[1][1:5] in (
                (i.ops[0][1], None, 1, 0), (None, i.ops[0][1], 1, 0))
            if not same:
                return False
            a += i.size
        return a == t

    def past_padding(self, t):
        o = t - self.base
        return t % 16 == 0 and self.sec(t)[0] < t and not self.cov[o - 1] and not self.loop_pad(t)

    def weak(self):
        self.mark_tables()
        extra = sponsors(self)
        into, jumps = self.reached()
        want = collections.defaultdict(set)
        for v in self.imms:
            if self.sec(v):
                want[v].add("imm")
        slots = {p for a, n in self.tables.items() for p in range(a, a + n, 4)}
        for a, v in self.words.items():
            if a not in slots:
                want[v].add("pointer")
        for v in extra:
            want[v].add("imm" if v in self.imms else "pointer")
        order = sorted(self.ev)
        for t, froms in jumps.items():
            if t in into or t in self.ev:
                continue
            k = bisect.bisect_right(order, t) - 1
            if self.sec(t) and (self.past_padding(t) or any(bisect.bisect_right(order, a) - 1 != k for a in froms)):
                want[t].add("tail")
        took = False
        for a in sorted(want):
            if a in self.callbacks and self.callbacks[a] != "api-store":
                want[a].add(self.callbacks[a])
            if a in self.ev:
                self.ev[a] |= want[a]
                continue
            o = a - self.base
            why = None
            if self.cov[o] == 2 or self.cov[o] == 3:
                why = "points into an instruction or a table"
            elif a in self.parts or a in self.inner:
                why = "a catch block, SEH handler or continuation"
            elif (a not in into and a not in jumps and a not in self.callbacks
                  and self.t.directinput(a)):
                self.literals.add(a)
                why = "DirectInput object array"
            elif (a not in into and a not in jumps and a not in self.callbacks
                  and (actions := self.t.inline_unwind(a, self.imms.get(a, ())))):
                self.literals.add(a)
                self.add(actions, "unwind")
                why = "inline FuncInfo"
            elif (a not in into and a not in jumps and a not in self.callbacks
                  and (destructor := self.t.deleting_destructor(a, self.relocs))):
                self.literals.add(a)
                self.add([destructor], "vtable")
                why = "inline vftable"
            elif a in self.inline_scopes and a not in into and a not in jumps and a not in self.callbacks:
                self.literals.add(a)
                why = "registered scope table"
            elif (want[a] <= {"imm", "pointer"} and not a % 4 and not self.cov[o] and a not in into
                  and a not in jumps and a not in self.callbacks and (kind := object_kind(self, a))):
                self.literals.add(a)
                why = kind
            elif a in self.literals:
                why = "inline copy source"
            elif a not in extra and not self.after_end(a) and a not in self.callbacks and a not in self.replay:
                why = "does not follow the end of code"
            elif a in self.rejected or self._embedded(a):
                why = "points inside straight-line code"
            elif a in into and not set(into[a]) <= self._own(a):
                why = "a label another function reaches"
            elif self.buf[o] in (0xCC, 0x90, 0x00):
                why = "points at padding"
            elif not self.cov[o]:
                why = self.flow(a, False)[0]
            if why:
                self.refused["%s: %s" % ("+".join(sorted(want[a])), why)] += 1
                continue
            self.ev[a] |= want[a]
            calls = {self.ins[x][2] for x in self._own(a) if self.ins[x][1] == "c"}
            self.add((t for t in calls if t not in self.ev or self.ev[t] <= set(WEAK)), "call")
            took = True
        return took

    def _own(self, a):
        """The instructions a's own code reaches without entering another start."""
        seen, work = set(), [a]
        while work:
            x = work.pop()
            while x not in seen and x in self.ins and (x == a or x not in self.ev):
                seen.add(x)
                size, kind, t = self.ins[x]
                if kind == "b":
                    work.append(t)
                elif kind == "J":
                    work.extend(t)
                elif kind == "j":
                    x = t
                    continue
                if kind in "rxJ":
                    break
                x += size
        return seen

    def demote(self):
        """Weak starts another function's code turned out to reach are that function's labels."""
        into, _ = self.reached()
        for a in [a for a, e in self.ev.items() if e <= set(WEAK)]:
            if a in self.parts or a in self.inner or (a in into and not set(into[a]) <= self._own(a)):
                self.refused["%s: a label another function reaches (later)" % "+".join(sorted(self.ev.pop(a)))] += 1

    def gaps(self):
        """Candidates: undecoded code after the end of code that decodes cleanly. Where the neighbouring starts are all
        16-byte aligned, so is a candidate."""
        for lo, hi in self.code:
            order = sorted(a for a in self.ev if lo <= a < hi)
            a = lo
            while a < hi:
                o = a - self.base
                if a in self.literals or self.cov[o] or self.buf[o] in (0xCC, 0x90, 0x00):
                    a += 1
                    continue
                k = bisect.bisect_right(order, a)
                near = order[max(0, k - 3):k + 3]
                if a % 16 and all(x % 16 == 0 for x in near):
                    a += -a % 16
                    continue
                if not self.after_end(a):
                    a += 1
                    continue
                why, calls = self.flow(a, False)
                if why:
                    a += 1
                    continue
                self.cand[a] = "gap"
                work = [(t, "gap-call") for t in calls] + [(a, None)]
                while work:
                    t, w = work.pop()
                    if w and (t in self.ev or t in self.cand or self.cov[t - self.base] == 2):
                        continue
                    if w:
                        self.cand[t] = w
                    work += [(c, "gap-call") for c in (self.flow(t, False)[1] if t not in self.ins else ())]
                    work += [(d[2], "gap-tail") for d in (self.ins[i] for i in self._own(t)) if d[1] == "j" and
                             self.sec(d[2]) and self.past_padding(d[2])]
                a += 1

    def switch_proofs(self):
        """Replay the translator's full predecessor proof where a data switch
        could have been cut short by an earlier speculative pointer root.
        Feed exact slots back into the next discovery pass, before weak roots."""
        from x86core import func, workspace
        from switch_replay import replay
        if not self.dispatches:
            return {}
        ws = workspace.Workspace.__new__(workspace.Workspace)
        ws.buf, ws.base, ws.wide = self.buf, self.base, True
        ws.sections = [dict(s, vsize=s.get("vsize", s["rawsize"])) for s in self.sections]
        ws.functions = dict.fromkeys(self.ev.keys() - self.parts.keys(), {})
        ws.starts = sorted(ws.functions)
        proofs = {}
        for owner in ws.starts:
            if self.dispatches.isdisjoint(self._own(owner)):
                continue
            walk = replay(self, ws, owner, func.walk(ws, owner))
            if walk.blockers.get("jmp [jump table]: bounds not proven"):
                continue
            for a in self.dispatches.intersection(walk.table_sizes, self.ins):
                i = walk.insns[a]
                if i.table is None:
                    continue
                first, end = walk.table_first[a], walk.table_sizes[a]
                spans = [(i.ops[0][4] + 4 * first, (end - first) * 4)]
                if a in walk.byte_tables:
                    lo, hi = walk.byte_tables[a]
                    spans.append((lo, hi - lo))
                if a in self.proven_tables:
                    continue
                # A looping case may reach the dispatch itself, defeating demote().
                sponsored = any("pointer" in self.ev.get(v, ()) for v in i.table)
                if sponsored or set(i.table) != set(self.ins[a][2]) or any(
                        self.tables.get(base, 0) < size for base, size in spans):
                    proofs[a] = tuple(i.table), spans
        return proofs

    def run(self, exports=(), tls=(), seeds=None, relocs=(), imports=None, name_cells=()):
        # Rebuild without rejected roots or speculative gap evidence.
        exports, tls, rejected, callbacks = tuple(exports), tuple(tls), set(), {}
        objects, pointers, replay = set(), set(), set()
        frames, proofs, relocs = set(), {}, frozenset(relocs) or self.relocs
        while True:
            self.eh_imports, self.relocs = imports or {}, relocs
            self.proven_tables, self.replay = proofs, replay
            self.rejected, self.callbacks = rejected, callbacks
            self.literals.update(objects)
            self._discover(exports, tls, seeds, frames, name_cells)
            # An immediate argument may be seen before its consumer. Replay
            # discovery if later proven code identifies its literal data.
            into, jumps = self.reached()
            objects.update(a for a, why in self.ev.items() if why <= {"imm", "pointer"} and not a % 4
                           and a not in self.callbacks and object_kind(self, a)
                           and set(into.get(a, ())).union(jumps.get(a, ())) <= self._own(a))
            bad = (self.conflicts() | objects) - rejected
            new_proofs = self.switch_proofs()
            if new_proofs:
                pointers.update(a for a, why in self.ev.items() if "pointer" in why)
            elif not bad:
                stores = dict.fromkeys(self.callback_stores(), "api-store")
                stores.update(callback_evidence.evidence(self))
                orphan = not proofs.keys() <= self.ins.keys()
                self._candidates()
                new = self.eligible(stores.keys() - callbacks.keys() - self.ev.keys() - rejected)
                recovered = self.registered_gaps() - frames - rejected
                ends = self.replay_ends(pointers) if orphan else set()
                if not new and not recovered and not ends:
                    return self
                replay.update(ends)
                frames.update(recovered)
                callbacks.update((a, stores[a]) for a in new)
            proofs.update(new_proofs)
            rejected.update(bad)
            self.__init__(self.buf, self.base, self.sections, self.entry, self.relocs)

    def _discover(self, exports, tls, seeds, frames=(), name_cells=()):
        words = self.pointer_words()
        collisions = {words.pop(p) for p in name_cells if p in words}
        self.vt = self.t.vtables(words)
        self.stubs, self.parts, self.sites, self.inner = set(), {}, {}, set()
        self.stub_tails = set()
        self.registrations = registration.index(self.buf, self.base, self.code)
        self.boundaries = {table for table, _, _ in self.registrations.values()}
        self.inline_scopes = set()
        self.invalid_scopes, self.shared = {}, collections.defaultdict(set)
        self.add([self.entry] if self.entry else [], "entry")
        self.add(exports, "export")
        self.add(tls, "tls")
        self.add(sorted(frames), "seh-frame")
        self.add(sorted(callback_evidence.masked_dispatchers(self, self.relocs)), "masked-dispatch")
        self.slots = self.t.slots(self.vt)
        self.mark_tables()
        valid = {a for a in self.slots if a not in self.rejected and not self.padding(a) and not self._embedded(a)}
        self.add([a for slots in self.vt.values() for a in slots if a in valid], "vtable")
        slot = {p for refs in self.slots.values() for _, p in refs}
        self.words = {a: v for a, v in words.items() if a not in slot}
        self._settle()
        self.finallys()
        self.seeds(seeds or {})
        self._settle()
        from provenance import recover
        self.add(recover(self, collisions), "aligned-code")
        if tails := set(tail_entries(self)):
            self.add(sorted(tails), "xlat-tail")
            self._settle()
        self.demote()
        self.finallys()
        self.frame_labels()
        self.mark_tables()

    def _candidates(self):
        catches = self._pool()
        self.gaps()
        starts = sorted((set(self.ev) | set(self.cand)) - set(self.parts))
        for v, parts in catches.items():
            for site in list(self.imms.get(v, ())):
                k = bisect.bisect_right(starts, site) - 1
                if k >= 0 and starts[k] in self.cand and site in self._own(starts[k]):
                    self._parts(starts, site, parts)
        self.index()

    def _settle(self):
        while True:
            while self.exceptions():
                pass
            if not self.weak():
                break

    def seeds(self, seeds):
        """Starts from other lists, taken after the image's own evidence: one that a decoded function runs through (it
        falls or branches there, or the address is inside an instruction) is refused, whatever the list says."""
        into, _ = self.reached()
        self.bad_seeds = {}
        for a, w in seeds.items():
            if self.sec(a) is None or self.cov[a - self.base] in (2, 3) or a in self.parts or (a in into and a not in self.ev):
                self.bad_seeds[a] = w
            else:
                self.add([a], "seed:" + w)

    def rows(self):
        """[(address, end, size, grade, evidence, kind, parent)] by address. kind: function; ehstub and unwind (code the
        exception tables point to, outside its function); catch, filter, handler, finally (inside it: parent)."""
        out = []
        for a in sorted(set(self.order) | set(self.parts)):
            e = self.ev.get(a, ())
            _, end = self.body(a)
            part, parent = self.parts.get(a, (None, None))
            kind = part or ("ehstub" if "ehstub" in e else "unwind" if "unwind" in e else "function")
            why = "+".join(sorted(e)) or ("exception table" if part else self.cand[a])
            out.append((a, end, end - a, "proven" if e or part else "candidate", why, kind,
                        "0x%x" % parent if parent else ""))
            for owner in sorted(self.shared.get(a, set()) - {parent}):
                out.append((a, end, end-a, "proven", "shared registration", kind, hex(owner)))
        return sorted(out + mutable.rows(self), key=lambda row: row[0])


def read_seeds(paths):
    out = {}
    for p in paths:
        name, _, f = p.partition("=")
        for ln in pathlib.Path(f).read_text(encoding="utf-8").splitlines():
            if ln.strip() and ln[0] != "#":
                out.setdefault(int(ln.split()[0], 16), name)
    return out


def discover(x, img, seeds=None, *, named_gaps=False):
    f = Finder(img, x["base"], x["sections"], x["entry"])
    relocs = (x["base"] + rva for rva in x["relocation_rvas"])
    f.named_gaps, cells = named_gaps, set()
    imports = pe.imports(img, x, name_cells=cells)
    f.kernel_slots = {i["slot"] for i in imports if i["dll"].lower() == "kernel32.dll"}
    return f.run(pe.exports(img, x), (pe.tls(img, x) or {}).get("callbacks", ()), seeds, relocs,
                 {i["slot"]: i["name"] for i in imports}, cells)


def find(path, seeds=None, *, load_base=None):
    x, img = pe.load(pathlib.Path(path).read_bytes(), load_base)
    return x, img, discover(x, img, seeds)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("exe")
    ap.add_argument("out")
    ap.add_argument("--load-base", type=lambda v: int(v, 0))
    ap.add_argument("--seeds", action="append", default=[], metavar="NAME=FILE")
    a = ap.parse_args()
    try:
        x, _, f = find(a.exe, read_seeds(a.seeds), load_base=a.load_base)
    except pe.PeError as e:
        print("find_starts: %s" % e)
        return 1
    rows = f.rows()
    with open(a.out, "w", encoding="ascii", newline="\n") as fh:
        fh.write("address\tend\tsize\tgrade\tevidence\tkind\tparent\n")
        for r in rows:
            fh.write("0x%x\t0x%x\t%d\t%s\t%s\t%s\t%s\n" % r)
    print(json.dumps(dict(starts=len(rows), grades=collections.Counter(r[3] for r in rows),
                          kinds=collections.Counter(r[5] for r in rows), rtti_vtables=len(f.vt), refused_seeds={"0x%x" % a: w for a, w in sorted(f.bad_seeds.items())},
                          invalid_scopes=list(f.invalid_scopes.values()), refused=dict(f.refused.most_common(20)), notes=x["notes"]), indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main())
