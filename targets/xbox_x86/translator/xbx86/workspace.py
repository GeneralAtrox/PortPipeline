"""An original Xbox workspace: its import slots are the kernel's thunk table, by ordinal. The rest is the core's."""
from x86core import workspace as _core

from . import kernel_exports


class Workspace(_core.Workspace):
    IMPORT = "kernel import"

    def __init__(self, root):
        super().__init__(root)
        t = self.info["thunk"]
        self.thunk = (t["addr"], t["addr"] + 4 * len(t["ordinals"]))

    def kernel_ordinal(self, va):
        """The ordinal the kernel import slot at va names."""
        return self.info["thunk"]["ordinals"][(va - self.thunk[0]) // 4]

    def is_kernel_slot(self, va):
        return self.thunk[0] <= va < self.thunk[1]

    is_import_slot = is_kernel_slot

    def import_at(self, va):
        return kernel_exports.EXPORTS.get(self.kernel_ordinal(va))

    def import_call(self, e, slot, site):
        return "xb_k_%s(c);" % e[0]
