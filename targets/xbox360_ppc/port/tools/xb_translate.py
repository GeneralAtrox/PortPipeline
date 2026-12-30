"""Workspace analysis, guest function translation and dispatch discovery for gen_xbox.

Nearest existing: xb_pool distributes the translation calls among workers.
"""
import json
import os
import pathlib
import sys

import read_first
import xb_closure
import xb_join
import xb_leaf
import x360_check
from xenontranslate import keeps, returns, workspace
from xenontranslate.translate import Signature, TranslateError, translate_function

KIT = pathlib.Path(__file__).resolve().parents[1]
X360 = KIT.parent


def jumps(game):
    """port/games/<game>/jumps.json: {address: "setjmp" / "longjmp"} for the game's own setjmp and longjmp, which the translator
    turns into a host setjmp at each call site and a call of the runtime's xb_longjmp (docs/x360/EXCEPTIONS_AND_LONGJMP.md)."""
    p = pathlib.Path(game) / "jumps.json"
    t = json.loads(p.read_text(encoding="utf-8")) if p.exists() else {}
    return {int(a, 16): k for k in ("setjmp", "longjmp") for a in t.get(k, [])}


def eh(game, wsdir):
    """port/games/<game>/eh.json and the image's FuncInfo tables (eh_tables.py): the groups, or [] without the file."""
    import eh_tables
    t = eh_tables.load(game)
    if t is None:
        return []
    meta = json.loads((pathlib.Path(wsdir) / "image.json").read_text())
    return eh_tables.scan((pathlib.Path(wsdir) / "image.bin").read_bytes(), meta, t["frame_handler"], t["throw"],
                          seh=eh_tables.seh_handler(meta))   # and the __C_specific_handler functions: their __finally run on a throw


class Translation:
    def __init__(self, ws, out, game="mega_man_10", nativise=()):
        # game: a folder name in port/games, or a path to a project's port/ folder (--game-dir), which holds the same files
        g = pathlib.Path(game)
        self.game = g.resolve() if g.is_absolute() or len(g.parts) > 1 else KIT / "games" / game
        if not self.game.is_dir():
            raise SystemExit(f"no game folder {self.game}")
        self.wsdir = pathlib.Path(ws)
        self.out = pathlib.Path(out)
        self.nativise = nativise
        self.gen = self.out / "gen"
        self.obj = self.out / "obj"
        for d in (self.gen, self.obj): d.mkdir(parents=True, exist_ok=True)
        self.state_path = self.out / "state.json"
        self.state = json.loads(self.state_path.read_text()) if self.state_path.exists() else {"rounds": [], "failed": {}}
        self.ws = None
        self.kinds = None
        boundary = self.game / "boundary.json"
        self.boundary = [(int(a, 16), int(b, 16), why) for a, b, why in json.loads(boundary.read_text())] if boundary.exists() else []
        # Functions inside the library range that touch no device, ring or GPU address (texture layout arithmetic): kept.json lists
        # them, and they are cut out of the replaced ranges so they translate like game code.
        self.kept_ranges = []
        kept = self.game / "kept.json"
        for kl, kh, _why in ([(int(a, 16), int(b, 16), w) for a, b, w in json.loads(kept.read_text())] if kept.exists() else []):
            self.kept_ranges.append((kl, kh))
            cut = []
            for lo, hi, why in self.boundary:
                if kh <= lo or hi <= kl:
                    cut.append((lo, hi, why))
                    continue
                if lo < kl:
                    cut.append((lo, kl, why))
                if kh < hi:
                    cut.append((kh, hi, why))
            self.boundary = cut

    # ---------------------------------------------------------------------------------------------- translation
    def open(self):
        if self.ws is not None:
            return
        self.ws = workspace.Workspace(self.wsdir, target=X360 / "target.json", port=True)
        # catalogue functions cut inside a loop are joined (xb_join) before any analysis, so keeps, return kinds and the C all see one body
        self.joined = xb_join.join(self.ws.bodies, (self.wsdir / "image.bin").read_bytes(),
                                   json.loads((self.wsdir / "image.json").read_text()).get("load_address", 0x82000000))
        for f, lohi in self.joined.items():
            self.ws.bodies[f] = [lohi]
        (cache := self.out / "cache").mkdir(exist_ok=True)
        self.keeps = keeps.analyse(self.ws, cache, self.body_of)
        # functions off the catalogue (mid and leaf entries) join the return kinds: a wrapper that tail-calls one takes its answer
        imports = {i["thunk"] for i in self.ws.imports if i.get("thunk")}
        self.kinds = returns.analyse(self.ws, cache, meta=False, keeps=self.keeps, log=print,
                                     body_of=lambda a: None if a in imports or self.replaced(a) else self.body_of(a))
        self.ws.facts.port = True        # after the return kinds: the summaries are keyed by the judge's facts
        self.ws.facts.read_first_map = read_first.load(self.gen, cache)   # fn_parts.hand_over: what a call hands on
        self.ws.facts.jumps = jumps(self.game)   # an attribute, not a field: the return-kind cache key (repr of the facts) stays
        self.eh = eh(self.game, self.wsdir)      # C++ throw / catch (eh.json): call-site IPs, landing slots, xb_eh_fn in tables.c
        if self.eh:
            import eh_tables
            self.ws.facts.eh = eh_tables.facts(self.eh)

    def have(self):
        return {int(p.stem[3:], 16) for p in self.gen.glob("fn_*.c")}

    def replaced(self, addr):
        return next((why for lo, hi, why in self.boundary if lo <= addr < hi), None)

    def translate(self, addr):
        """Write gen/fn_ADDR.c. Returns None when written, else the reason (a library range or a translator refusal)."""
        self.open()
        why = self.replaced(addr)
        if why:
            return f"replaced, not translated: {why}"
        body = self.ws.bodies.get(addr)
        if body is None:
            body = self.inside(addr)
            if body is None:
                body = self.leaf(addr)
                if body is None:
                    return "not a function of catalog_inputs.json, and not inside one"
                self.state.setdefault("leaf_entries", {})[f"{addr:08x}"] = f"{body[0][1]:08x}"
            else:
                self.state.setdefault("mid_entries", {})[f"{addr:08x}"] = f"{body[0][1]:08x}"
        # The generic signature, never the harness meta: a meta lists the registers the judge compares at each call, from Ghidra's
        # prototypes, and drops arguments to a stub or an import it has no prototype for (the CRT's cookie code calls a stub
        # whose r3 the meta leaves out). A real run needs every argument register the code set.
        sig = Signature.generic_for(addr)
        sig.keeps = self.keeps
        try:
            src, ft = translate_function(self.ws.dol, addr, sig, self.ws.facts, body, returns=self.kinds)
        except TranslateError as e:
            return f"translator: {e}"
        except Exception as e:   # the translator's own bug on one function: for --all a record, not the end of the pass
            return f"translator crashed: {type(e).__name__}: {e}"
        s = ft.sig
        meta = {"name": s.name, "signature": s.text, "ret": s.ret,
                "params": [{"name": n, "kind": k, "storage": stg, "stack_offset": off} for n, k, stg, off in s.params]}
        thunk = x360_check.gen_thunk(meta, stack_base="tc_sp").replace("void tc_thunk(", f"void xg_{addr:08x}(")
        thunk = thunk.replace("#include \"tc_rt.h\"\n", "", 1)
        text, dst = src + "\n" + thunk, self.gen / f"fn_{addr:08x}.c"
        if getattr(ft, "read_first", None):   # the translator's check (fn_parts.uncarried): a scan of gen/ counts them by these lines
            text = f"/* read before set: {' '.join(ft.read_first)} */\n" + text
        if getattr(ft, "uncarried", None):
            text = f"/* uncarried: {' '.join(ft.uncarried)} (read before set, not handed over by the caller: taken as 0) */\n" + text
        if dst.exists() and dst.read_text(encoding="utf-8") == text:
            return None                              # the same bytes: not compiled again
        tmp = self.gen / f"fn_{addr:08x}.c.tmp"      # a killed pass leaves no half-written function
        tmp.write_text(text, encoding="utf-8")
        os.replace(tmp, dst)
        return None

    def refresh(self):
        """gen/ keeps every fn_*.c once written, but a function's C depends on its callees' keeps and return kinds. out/analysis.json
        holds the answers gen/ was written with; when they change (keeps.py, returns.py, the catalogue), every function in gen/ whose
        answer changed or that calls one is translated again, and only files whose bytes differ are rewritten. A function off the
        catalogue (a mid or leaf entry) has no callee list here, so it is not checked."""
        self.open()
        p = self.out / "analysis.json"
        now = {"keeps": {f"{a:08x}": sorted(r) for a, r in self.keeps.items()}, "kinds": {f"{a:08x}": k for a, k in self.kinds.items()},
               "joined": {f"{a:08x}": f"{e:08x}" for a, (_, e) in self.joined.items()}}
        old = json.loads(p.read_text(encoding="utf-8")) if p.exists() else None
        if old == now:
            return
        if old is not None:
            changed = {int(a, 16) for part in now for a in set(old.get(part, {})) | set(now[part]) if old.get(part, {}).get(a) != now[part].get(a)}
            redo = sorted(a for a in self.have() if a in changed or not changed.isdisjoint(self.callees(a)))
            refused = {f"{a:08x}": why for a in redo if (why := self.translate(a))}
            print(f"analysis changed for {len(changed)} functions: {len(redo)} in gen/ translated again, {len(refused)} refused (old C kept): "
                  f"{dict(list(refused.items())[:5])}", flush=True)
        p.write_text(json.dumps(now), encoding="utf-8")

    def body_of(self, addr):
        return self.inside(addr) or self.leaf(addr)

    def inside(self, addr):
        """A call target inside a catalog function (pdata sized two functions as one, or an entry the catalog lacks): the body
        from there to that function's end; the run found it, so it is a function."""
        if not hasattr(self, "_starts"):
            self._starts = sorted(self.ws.bodies)
        import bisect
        i = bisect.bisect_right(self._starts, addr) - 1
        if i < 0:
            return None
        lo, hi = self.ws.bodies[self._starts[i]][-1]
        return [(addr, hi)] if lo <= addr < hi else None

    def leaf(self, addr):
        """A call target the catalog has no entry for: xb_leaf.body."""
        if not hasattr(self, "_image"):
            self._image = (self.wsdir / "image.bin").read_bytes()
            self._base = json.loads((self.wsdir / "image.json").read_text()).get("load_address", 0x82000000)
        return xb_leaf.body(self._image, self._base, addr)

    def findable(self, addr):
        """A body translate() can take: a catalog function, inside one, or a leaf xb_leaf finds (a "0000" address is none)."""
        return addr in self.ws.bodies or self.inside(addr) is not None or self.leaf(addr) is not None

    def callees(self, addr):
        f = self.ws.catalog.get(addr)
        return [int(c, 16) for c in (f or {}).get("callees", [])]

    def want(self, seeds, depth):
        """Translate the seeds and what they call directly, to depth; returns (written, {addr: reason})."""
        self.open()
        written, failed = [], {}
        have = self.have()
        level = list(seeds)
        for d in range(depth + 1):
            nxt = []
            for a in level:
                if a in have or a in failed:
                    continue
                why = self.translate(a)
                if why is None:
                    written.append(a)
                    have.add(a)
                    nxt += self.callees(a)
                elif d == 0 or "replaced" not in why:
                    failed[a] = why
            level = nxt
        return written, failed

    # ---------------------------------------------------------------------------------------------- tables
    def dispatch_inputs(self, partial=False):
        self.open()
        have = self.have()
        self.include_kept(have)
        imports = [i for i in self.ws.imports if i.get("thunk")]
        # Incremental translation and bringup deliberately grow an incomplete
        # table. A build or standalone table export must be closed before shaders.
        if not partial:
            xb_closure.validate(self.gen, have, {i["thunk"] for i in imports}, self.replaced, self.wsdir,
                                self.out / "cache/direct_calls.json", getattr(self.ws, "catalog", None))
        return have, imports

    def include_kept(self, have):
        # An incremental build can reopen library ranges without changing the
        # return analysis. Populate those dispatch slots before publishing the table.
        if self.kept_ranges:
            from bisect import bisect_left
            starts = sorted(self.ws.bodies)
            for lo, hi in self.kept_ranges:
                selected = starts[bisect_left(starts, lo):bisect_left(starts, hi)]
                # A one-instruction selection can also name an off-catalog
                # leaf or mid-entry. translate() verifies the body as for want().
                if not selected and hi == lo + 4:
                    selected = [lo]
                for addr in selected:
                    if addr in have or self.replaced(addr):
                        continue
                    why = self.translate(addr)
                    if why:
                        raise RuntimeError(f"kept function {addr:08x}: {why}")
                    have.add(addr)


def holes(k):
    """Starts of code the catalogue misses: the stretch between one function's end and the next one's start, from its first word that is not padding (0 or
    a nop) and after each blr, bctr or tail branch in it. Called through registers or computed addresses (Too Human's 82984788 calls 82986630, 82986660 and
    82984988, which no data word names), each one met at run time stopped a thread one per run. Those the kit can take as leaves and gen/ lacks"""
    import bisect
    import struct
    k.open()
    img = (k.wsdir / "image.bin").read_bytes()
    base = int(json.loads((k.wsdir / "image.json").read_text())["load_address"])
    have, failed, starts = k.have(), set(k.state["failed"]), sorted(k.ws.bodies)
    out = []
    for e in sorted({b[-1][1] for b in k.ws.bodies.values()}):
        j = bisect.bisect_left(starts, e)
        nxt = starts[j] if j < len(starts) else min(e + 0x1000, base + len(img))
        if nxt - e < 8 or k.inside(e) is not None:
            continue
        a, fresh = e, True
        while a < nxt and a + 4 - base <= len(img):
            w = struct.unpack(">I", img[a - base:a - base + 4])[0]
            if fresh and w not in (0, 0x60000000):
                out.append(a)
                fresh = False
                lb = k.leaf(a)   # a leaf runs on past a blr its earlier branches jump over: no new start inside it (82dea9ac in 82dea980's)
                if lb and lb[0][1] > a + 4:
                    a, fresh = min(lb[0][1], nxt), True
                    continue
            if w in (0x4e800020, 0x4e800420) or (w & 0xfc000003) == 0x48000000:
                fresh = True
            a += 4
    return [x for x in out if x not in have and f"{x:08x}" not in failed and k.replaced(x) is None and k.leaf(x) is not None]


def code_pointers(k):
    """Function addresses the code builds with lis + addi/ori (no data word names them): ppcscan.code_built_starts, the rule the judge
    catalogue's scan uses too (source "codeptr"), over the kit's xb_join-joined bodies and with the catch continuations of k.eh left
    out. Too Human's 82644cf0 (a vcall{64} thunk handed as a pointer-to-member to the delegate 82581e68) sat inside 82644ce8, which
    ppcscan had sized to the next entry, so holes() never saw it and the run stopped on missing_function at vblank 6380 (2026-11-14).
    Those not in gen/, failed or replaced (a library range)."""
    if str(X360 / "tools") not in sys.path:
        sys.path.append(str(X360 / "tools"))
    import eh_tables
    import ppcscan
    k.open()
    im = ppcscan.Image((k.wsdir / "image.bin").read_bytes(), json.loads((k.wsdir / "image.json").read_text()))
    found = ppcscan.code_built_starts(im, {s: b[-1][1] for s, b in k.ws.bodies.items()}, eh_tables.continuation_set(k.eh or []))
    have, failed = k.have(), set(k.state["failed"])
    return [t for t in found if t not in have and f"{t:08x}" not in failed and k.replaced(t) is None]
