"""Build the Xbox kit's optional, release-specific modules beside the game's own registry."""
import runpy


def bundle(root, digest, out, obj, game=None):
    unit = obj / "xbp_bundled.c"
    lines = ['#define XBP_MUTABLE_BORROW 1', '#include "xbp_display.h"', '#include "port_addon.h"']
    calls, modified = [], 0
    for recipe in sorted(root.glob("*/build.py")):
        module = runpy.run_path(str(recipe))
        if not digest or digest != module["XBE"]:
            continue
        name = recipe.parent.name
        if not name.isidentifier():
            raise ValueError(f"invalid module name {name}")
        pack = module["generate_for_game"](out, game) if "generate_for_game" in module else module["generate"](out)
        source = recipe.with_name("addon.c")
        lines += [f'#define MODULE_XBE "{digest}"', f'#define MODULE_PACK "{pack}"',
                  f'#include "{source.as_posix()}"', '#undef MODULE_XBE', '#undef MODULE_PACK']
        # A saved state records registry bit positions. New modules can append
        # after shipped entries even when their directory sorts earlier.
        for entry in (name, *module.get("EXTRA_ADDONS", ())):
            if not entry.isidentifier():
                raise ValueError(f"invalid add-on name {entry}")
            calls.append((module.get("ORDER", 0), f"    port_addon_register(&{entry});"))
        headers = (p.stat().st_mtime for p in recipe.parent.rglob("*.h"))
        modified = max(modified, recipe.stat().st_mtime, source.stat().st_mtime, *headers)
    ordered = [call for _, call in sorted(calls, key=lambda item: item[0])]
    text = "\n".join(lines + ["void xbp_bundled_register(void)", "{", *ordered, "}", ""])
    if not unit.exists() or unit.read_text(encoding="utf-8") != text:
        unit.write_text(text, encoding="utf-8")
    return unit, modified
