"""A Win32 workspace: its import slots are the import tables' (image.json "imports", written by tools/catalog_inputs.py),
its threads run at the same time, and a function whose exception blocks its own code never reaches is not translated:
the walk would leave them out without a word."""
from x86core import workspace as _core
from . import seh, cxx, mutable, terminal, cseg

PARTS = {"catch": "C++ catch block", "filter": "SEH filter or handler", "handler": "SEH filter or handler",
         "finally": "SEH finally block"}


class Workspace(_core.Workspace):
    threads = True
    inline_helpers = True
    wide = True

    def __init__(self, root):
        super().__init__(root)
        self.eh_tables = cxx.Reader(self.buf, self.base, self.sections)
        self.eh_imports = {i["slot"]: i["name"] for i in self.info["imports"]}
        self.kernel_slots = {i["slot"] for i in self.info["imports"] if i["dll"].lower() == "kernel32.dll"}
        self.boundaries = {f["seh3"]["table"] for f in self.functions.values() if f.get("seh3")}
        self.imports = {i["slot"]: (i["dll"] + "." + (i["name"] or "#%d" % i["ordinal"]), "code", None)
                        for i in self.info["imports"]}

        self.sealed_leaf = any(cseg.eligible(s) for s in self.sections)
        self.sealed_ends = cseg.verify(self) if self.sealed_leaf else {}

    def is_import_slot(self, va):
        return va in self.imports

    def import_at(self, va):
        return self.imports.get(va)

    def import_call(self, e, slot, site):
        """The import's name is a comment: the kit's lint takes no string literal (R6). A port has them in import_names.c."""
        return "xb_import(c, 0x%xu /* %s */, 0x%xu);" % (slot, e[0].replace("*/", "* /"), site)

    def terminal_call(self, target, end):
        return getattr(self, "eh_imports", None) and terminal.terminal(self, target, end)

    def exception_owner(self, addr):
        fn = self.functions.get(addr, {})
        if fn.get("cxx"):
            record = cxx.layout(self.eh_tables, fn, self.eh_imports)
            if (record and record == fn["cxx"] and record["stub"] in self.functions
                    and all(p["addr"] not in self.functions for p in fn["exception_parts"])):
                return cxx.Owner(addr, record, self)
        if "seh3" in fn:
            record = seh.layout(self.buf, self.base, fn, getattr(self, "boundaries", ()))
            if record and record == fn["seh3"] and record["walker"] in self.functions and (
                    not record["helper"] or record["helper"] in self.functions) and all(
                    part["addr"] not in self.functions for part in fn["exception_parts"]):
                return seh.Owner(addr, record)
        return None

    def blockers(self, addr, w):
        out = {"invalid SEH registration": 1} if self.functions[addr].get("invalid_seh") else {}
        section = self.section(addr) if hasattr(self, "sections") else None
        if section and section.get("code") is False:
            if addr in getattr(self, "sealed_ends", {}):
                if cseg.extent(self, addr, w) != self.sealed_ends[addr]:
                    out["invalid sealed leaf"] = 1
                return out
            proof = mutable.prove(self.buf, self.base, section, addr)
            if (not proof or self.functions[addr].get("source") != "call+displacement-setter"
                    or w.calls or w.tails or not w.insns or max(a+i.size for a, i in w.insns.items()) != proof[0]):
                out["unproved non-code entry"] = 1
        if self.functions[addr].get("invalid_cxx"):
            out["C++ missing catch map"] = 1
        for kind in (() if getattr(w, "seh", None) else self.functions[addr].get("parts", ())):
            k = PARTS[kind]
            out[k] = out.get(k, 0) + 1
        n = sum(1 for t in w.calls if t not in self.functions)
        for t in w.calls & self.functions.keys():
            target = self.section(t)
            if target and target.get("code") is False and t not in getattr(self, "sealed_ends", {}) and (
                    self.functions[t].get("source") != "call+displacement-setter"
                    or not mutable.prove(self.buf, self.base, target, t)):
                out["call to unproved non-code entry"] = 1
        if n:
            out["call to an address that is no listed function"] = n
        return out
