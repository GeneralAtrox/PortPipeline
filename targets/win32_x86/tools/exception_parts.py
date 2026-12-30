"""Ownership of Win32 compiler exception blocks during discovery."""
import bisect
import collections


class ExceptionParts:
    def _pool(self):
        """Claim MOV/JMP stubs with a validated FuncInfo before speculative gap decoding."""
        catches = {}
        handlers = {self.stub_target(v) for v in self.stubs}
        for lo, hi in self.code:
            o = lo - self.base
            while True:
                o = self.buf.find(b"\xb8", o, hi - self.base - 9)
                if o < 0:
                    break
                v = self.base + o
                o += 1
                if v in self.stub_tails or self.buf[o + 4] != 0xE9 or self.cov[o - 1] in (2, 3):
                    continue
                if any(c in (1, 3) for c in self.cov[o:o + 4] + self.cov[o + 5:o + 9]) or self.cov[o + 4] in (2, 3):
                    continue
                target = (v + 10 + self.t.u32(v + 6)) & 0xffffffff
                if not self.sec(target) or self.cov[target - self.base] in (2, 3):
                    continue
                info = self.t.u32(v + 1)
                found = self.t.funcinfo(info)
                if not found or not self.t.in_data(info + 19) or (target not in handlers and not any(found)):
                    continue
                self.stubs.add(v)
                self.stub_tails.add(v)
                self.add([v], "ehstub")
                self.add(found[0], "unwind")
                if found[1]:
                    catches[v] = dict.fromkeys(found[1], "catch")
        return catches

    def stub_target(self, v):
        tail = self.stub_tail(v)
        return (tail + 10 + self.t.u32(tail + 6)) & 0xffffffff

    def stub_tail(self, v):
        """Follow the linear /GS cookie checks to MOV EAX,FuncInfo; JMP rel32.
        Only step across whole instructions. Never scan through a branch."""
        s = self.sec(v)
        if not s:
            return None
        o = v - self.base
        gs = self.buf[o:o+4] == b"\x8b\x54\x24\x08"
        for _ in range(24 if gs else 1):
            o = v - self.base
            if v + 10 > s[1]:
                break
            if self.buf[o] == 0xb8 and self.buf[o+5] == 0xe9:
                return v
            d = self._decode(v)
            if not d or d[1] not in ("n", "c", "C"):
                break
            v += d[0]
        return None

    def exceptions(self):
        """Revisit old stubs too, since a second owner can appear in a later wave."""
        took, starts = False, sorted(a for a in self.ev if a not in self.parts)
        for v in list(self.imms):
            registered = [a for a in self.imms[v] if self.registrations.get(a, (None,))[0] == v]
            if registered or not self.sec(v) and self.t.scope_start(v):
                for a in registered or tuple(self.imms[v]):
                    k = bisect.bisect_right(starts, a) - 1
                    if k < 0:
                        continue
                    f = starts[k]
                    if registered:
                        frame = self.registrations[a][2]
                        if self.ev.get(frame) and self.ev[frame] <= {"tail", "imm", "pointer"}:
                            self.ev[frame].add("seh-frame")
                        if frame in self.ins and frame != f and frame not in self.ev:
                            self.add([frame], "seh-frame")
                            if frame in self.ev:
                                return True  # recompute ordered owner boundaries
                    errors = []
                    lo, hi = self.sec(f)
                    if not registered:
                        lo, hi = f, f + 0x10000
                    found = self.t.scopetable(v, lo, hi, boundaries=self.boundaries,
                                              executable=bool(registered), errors=errors)
                    if registered and (errors or not found):
                        self.invalid_scopes[a] = dict(owner=f, site=a, table=v, invalid=errors,
                                                      valid_prefix=bool(found))
                    if not found:
                        continue
                    if registered:
                        self.inline_scopes.add(v)
                        walker = self.registrations[a][1]
                        if walker not in self.ev:
                            self.add([walker], "seh-registration")
                            took |= walker in self.ev
                    took |= self._parts(starts, a, found)
            elif self.sec(v):
                tail = self.stub_tail(v)
                found = tail and self.t.funcinfo(self.t.u32(tail + 1))
                if not found:
                    continue
                if v not in self.stubs:
                    self.stubs.add(v)
                    self.stub_tails.add(tail)
                    self.add([v], "ehstub")
                    self.add(found[0], "unwind")
                    took = True
                for a in tuple(self.imms[v]):
                    took |= self._parts(starts, a, dict.fromkeys(found[1], "catch"))
        return took

    def _parts(self, starts, site, found):
        """found {code: kind} belongs to the function around site. A catch block returns the address its function goes
        on at (`mov eax, address; ret`): that is the function's code too."""
        f = starts[bisect.bisect_right(starts, site) - 1]
        if site in self.registrations:
            for p in found:
                if p in self.parts and self.parts[p] != (found[p], f):
                    self.shared[p].add(f)
                    self.roots[f].add(p)
        new = [p for p in found if p not in self.parts]
        for p in new:
            self.parts[p] = (found[p], f)
            self.sites[p] = site
            self.roots[f].add(p)
            self.add(self.flow(p, True)[1], "call")
        for p in new:
            own = self._own(p) if found[p] == "catch" else ()
            for v, at in list(self.imms.items()) if own else ():
                if at.isdisjoint(own) or not self.sec(v):
                    continue
                # Cold continuation islands can be arbitrarily far from the
                # parent. Only a decoded catch MOV EAX,label / RET sponsors
                # an outlying address, never a generic immediate.
                returned = any(self.buf[a-self.base] == 0xb8 and self.ins.get(a+5, (0, ""))[1] == "r"
                               for a in own.intersection(at))
                if f < v < f + 0x10000 or returned and self.sec(v) == self.sec(f):
                    self.roots[f].add(v)
                    self.inner.add(v)
                    self.add(self.flow(v, True)[1], "call")
        return bool(new)

    def finallys(self):
        """Starts that are __finally bodies: known from calls only, all of them made by one function, and entered from a
        handler block of that function (the block its scope table names reloads registers, then runs into the body)."""
        into, _ = self.reached()
        callers = collections.defaultdict(set)
        for a, (_, kind, t) in self.ins.items():
            if kind == "c":
                callers[t].add(a)
        found = {}
        for p, (kind, f) in self.parts.items():
            for a in self._own(p) if kind == "handler" else ():
                for x in (a + self.ins[a][0], self.ins[a][2]):
                    if type(x) is int and self.ev.get(x) == {"call"} and x not in self.parts and a in into.get(x, ()):
                        found[x] = f
        order = sorted(a for a in self.ev if a not in self.parts and a not in found)
        for x, f in found.items():
            if all(order[bisect.bisect_right(order, a) - 1] == f for a in callers[x]):
                self.parts[x] = ("finally", f)
                self.roots[f].add(x)
                del self.ev[x]
        order = sorted(a for a in self.ev if a not in self.parts)
        for p, site in self.sites.items():  # the function around the site, now that every start is known
            kind, f = self.parts[p]
            now = order[bisect.bisect_right(order, site) - 1]
            if now != f:
                self.roots[f].discard(p)
                self.roots[now].add(p)
                self.parts[p] = (kind, now)

    def registered_gaps(self):
        """A gap CALL or tail alone cannot sponsor a function. Require an
        independently proven EH4 helper, its live walker, cookie and scopes.
        Replay from clean coverage rather than retaining the gap's decode."""
        from winx86 import registration
        out = set()
        if registration.EH4_HELPER not in self.buf:
            return out
        targets = {t for _, kind, t in self.ins.values() if kind in ("c", "j")}
        into, _ = self.reached()
        for site, (table, walker, frame) in self.registrations.items():
            if (frame in self.ev or frame not in targets or frame in into or frame in self.parts
                    or frame in self.inner or frame not in self.ins or not self.after_end(frame)
                    or walker not in self.ev or self.t.u32(table+16) != 0xfffffffe):
                continue
            data = registration.read(self.buf, self.base, frame)
            if not data or not data[3] or data[3] not in self.ev:
                continue
            key = registration.cookie(self.buf, self.base, site, data[3])
            if self.t.span(key, 4) and self.t.scopetable(table, *self.sec(frame), boundaries=self.boundaries):
                out.add(frame)
        return out

    def frame_labels(self):
        """A cold path can jump through several tail-only labels before
        calling its own registered cleanup. Keep that chain in the frame.
        Never absorb a callable or a label with independent address evidence."""
        for owner, roots in list(self.roots.items()):
            if owner not in self.ev or not any(self.parts.get(a, (None,))[0] == "handler" for a in roots):
                continue
            work, seen, pred, local = [owner], set(), collections.defaultdict(set), set()
            while work:
                entry = work.pop()
                if entry in seen:
                    continue
                seen.add(entry)
                for a in self._own(entry):
                    _, kind, target = self.ins[a]
                    if kind == "j" and self.ev.get(target) == {"tail"}:
                        pred[target].add(entry)
                        work.append(target)
                    if kind == "c" and target in roots:
                        local.add(entry)
            while local:
                label = local.pop()
                if label != owner and self.ev.get(label) == {"tail"}:
                    del self.ev[label]
                    local.update(pred[label])
