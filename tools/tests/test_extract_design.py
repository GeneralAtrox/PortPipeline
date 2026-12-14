"""Verify the extractor and run real scripts against the production VM and addon lifecycle.

Nearest existing: tools/tests/test_causal_probe.py - tests measurement workflows without executing a mod.
"""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
MODS = ROOT / "port/addons/lua_mods"
sys.path[:0] = [str(ROOT / "tools"), str(MODS), str(ROOT / "port/tools")]
import extract_design as design
import lua_build


def fixture():
    field = dict(type="s16", min=-10, max=99, offset=0, comment="fixture")
    return dict(format="flat", endian="big", base=16,
                tables={"unit": dict(address=16, count=2, stride=4, fields={"power": field})},
                events={"entry": dict(address=20, phase="post", fields={
                    "id": dict(type="u8", min=0, max=4, arg=0),
                    "value": dict(type="u16", min=0, max=50, arg=1, offset=2, write=True),
                })})


DATA = bytes.fromhex("fffe abcd 0007 abcd")


class Extract(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.binary = Path(folder.name) / "game.bin"
        self.binary.write_bytes(DATA)

    def test_stride_and_endian(self):
        spec = fixture()
        lua, header = design.generate(spec, self.binary)
        self.assertIn("Design.unit.power = {-2, 7}  -- s16 clamped -10..99  fixture", lua)
        self.assertIn('Hooks.on("entry"', lua)
        self.assertIn("MOD_MEMORY", header)
        spec["endian"] = "little"
        self.binary.write_bytes(bytes.fromhex("feff abcd 0700 abcd"))
        self.assertEqual(design.generate(spec, self.binary)[0], lua)

    def test_dol_and_disc(self):
        spec = fixture()
        spec.update(format="dol")
        spec["events"]["entry"]["address"] = 64
        image = bytearray(268)
        for i, value in [(0, 256), (7, 260), (18, 64), (25, 16), (36, 4), (43, 8)]:
            struct.pack_into(">I", image, i * 4, value)
        image[260:] = DATA
        self.binary.write_bytes(image)
        lua, _ = design.generate(spec, self.binary)
        disc = bytearray(2048)
        struct.pack_into(">I", disc, 28, 0xc2339f3d)
        struct.pack_into(">I", disc, 0x420, len(disc))
        self.binary.write_bytes(disc + image)
        self.assertEqual(lua, design.generate(spec, self.binary)[0])
        spec["tables"]["unit"]["address"] = 64
        with self.assertRaises(ValueError):
            design.generate(spec, self.binary)

    def test_invalid_maps(self):
        for change in ({"stride": 1}, {"address": 36}, {"count": 1025}, {"count": -1}):
            spec = fixture()
            spec["tables"]["unit"].update(change)
            with self.assertRaises(ValueError):
                design.generate(spec, self.binary)
        for change in ({"max": 40000}, {"type": "ptr"}, {"comment": "source\nerror()"}, {"min": 1}):
            spec = fixture()
            spec["tables"]["unit"]["fields"]["power"].update(change)
            with self.assertRaises(ValueError):
                design.generate(spec, self.binary)
        for change in ({"arg": 9}, {"write": True}, {"result": True}, {"offset": -4}):
            spec = fixture()
            spec["events"]["entry"]["fields"]["id"].update(change)
            with self.assertRaises(ValueError):
                design.generate(spec, self.binary)
        with self.assertRaises(ValueError):
            design.generate(dict(fixture(), sha256="wrong"), self.binary)
        with self.assertRaises(ValueError):
            json.loads('{"duplicate":1,"duplicate":2}', object_pairs_hook=design.unique)


HARNESS = r"""
#include <assert.h>
#include <stdarg.h>
#include <string.h>
#include "lua_mods.h"
#include "fixture.h"
static u8 ram[64], original[64];
static int attached;
static const ModEvent *event;
static char mark[64];
int session_replaying(void) { return 0; }
int session_marked(const char *key) { return !strcmp(key, mark); }
void session_mark(const char *key) { strcpy_s(mark, sizeof mark, key); }
void port_log(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
}
int port_addons_option(const char *arg, const char *v) {
    assert(!strcmp(arg, "--addon") && !strcmp(v, "lua_mods=on"));
    return 2;
}
u8 *mod_ram(u32 addr, u32 size) {
    return addr < sizeof ram && size <= sizeof ram - addr ? ram + addr : NULL;
}
int mod_attach(const ModEvent *hook) { event = hook; return ++attached == 1; }
void mod_detach(void) { attached = 0; }
int main(int argc, char **argv) {
    assert(argc == 3);
    const char *mode = argv[2];
    memset(ram, 0xab, sizeof ram);
    memcpy(ram + 16, "\xff\xfe\xab\xcd\x00\x07\xab\xcd", 8);
    ram[34] = 0;
    ram[35] = 10;
    memcpy(original, ram, sizeof ram);
    assert(lua_mods.default_on == 0 && (lua_mods.flags & PORT_ADDON_SAVE_ISOLATED));
    assert(mod_option(argv[1]) == 2 && !attached && !mod_profile());
    if (!strcmp(mode, "reject")) {
        assert(!lua_mods.init() && !attached && !mod_profile());
    } else {
        assert(lua_mods.init() && mod_profile());
        assert(strstr(mark, mod_profile()));
        assert(ram[16] == 0xff && ram[17] == 246 && ram[20] == 0 && ram[21] == 99);
        if (!strcmp(mode, "reload")) {
            FILE *f = NULL;
            assert(!fopen_s(&f, argv[1], "wb") && f);
            fputs("error('bad')", f); fclose(f);
            assert(!mod_reload() && ram[21] == 99);
            assert(!fopen_s(&f, argv[1], "wb") && f);
            fputs("Design.unit.power[1] = 23", f); fclose(f);
            assert(mod_reload() && ram[17] == 23 && ram[21] == 7);
        } else {
            u32 args[8] = {1, 32};
            if (!strcmp(mode, "badptr")) args[1] = 0xffffffffu;
            assert(attached == 1);
            u32 result = 9;
            mod_invoke(event, args, &result);
            if (!strcmp(mode, "argument")) {
                assert(attached && args[0] == 6 && result == 9);
            } else if (!strcmp(mode, "returned")) {
                assert(attached && args[0] == 1 && result == 12);
            } else if (!strcmp(mode, "ok")) {
                assert(attached && ram[34] == 0 && ram[35] == 50);
                ram[35] = 10;
            } else {
                assert(!attached && mod_profile() && !memcmp(ram, original, sizeof ram));
            }
        }
        lua_mods.shutdown();
    }
    assert(!mod_profile() && !attached && !memcmp(ram, original, sizeof ram));
    return 0;
}
"""


@unittest.skipUnless(os.name == "nt", "native Windows port")
class Sandbox(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        from build_native import cl_step, vcvars64
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        out = Path(temp.name)
        cls.exe = out / "fixture.exe"
        binary = out / "binary"
        binary.write_bytes(DATA)
        spec = fixture()
        # Distinct guest functions can expose the three supported phases on the same typed field.
        value = dict(type="u16", min=0, max=50, write=True)
        spec["events"].update(
            before=dict(address=16, phase="pre", fields={"value": dict(value, arg=1, offset=2)}),
            argument=dict(address=17, phase="around", fields={"value": dict(value, arg=0)}),
            returned=dict(address=18, phase="post", fields={"value": dict(value, result=True)}))
        (out / "fixture.h").write_text(design.generate(spec, binary)[1])
        (out / "fixture.c").write_text(HARNESS)
        inc, files = lua_build.sources(out)
        base = ROOT / "port/base"
        flags = ["/nologo", "/std:c11", "/MP4", "/WX", "/W3", "/D_CRT_SECURE_NO_WARNINGS",
                 "/DWIN32_LEAN_AND_MEAN", f"/I{inc}", f"/I{MODS}", f"/I{base}", f"/Fo{out}/", f"/Fe{cls.exe}"]
        sources = [*files, MODS / "addon.c", MODS / "mod_vm.c", base / "path_utf8.c", out / "fixture.c"]
        ok, log = cl_step(vcvars64(), "sandbox", flags + list(map(str, sources)), out, 120, ("bcrypt.lib",))
        if not ok:
            raise RuntimeError("\n".join(log))

    def script(self, source, mode):
        path = self.exe.with_suffix(".lua")
        start = "" if mode == "reject" else "Design.unit.power = {-100, 500}\n"
        path.write_bytes((start + source).encode())
        run = subprocess.run([self.exe, path, mode], capture_output=True, timeout=5, text=True)
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        return run.stdout

    def test_clamp_rng_snapshot(self):
        x = 0x61726831
        x ^= (x << 13) & 0xffffffff
        x ^= x >> 17
        x ^= (x << 5) & 0xffffffff
        self.script(f"""
            assert(Mod.random() * 4294967296 == {x})
            assert(not io and not os and not package and not debug and not ffi and not require)
            assert(not _G and not loadfile and not dofile and not load and not pcall and not xpcall)
            assert(not math.random and not math.randomseed and not string.dump and not getmetatable)
            assert(table.concat({{"a", "b"}}) == "ab" and string.upper("ab") == "AB")
            Hooks.on("entry", function(c) assert(c.id == 1) c.value = math.floor(c.value * 100) end)
        """, "ok")

    def test_reject(self):
        for script in ("io.open('x')", "os.time()", "package.loadlib()", "debug.sethook()",
                       "Hooks.on('unknown', function() end)", "Design.unit.power = false",
                       "\x1bLua", "local t={} for i=1,25 do t[i]=(t[i-1] or 'x')..(t[i-1] or 'x') end"):
            with self.subTest(script=script):
                self.script(script, "reject")

    def test_runaway(self):
        self.assertIn("quota exceeded", self.script("while true do end", "reject"))
        log = self.script("Hooks.on('entry', function(c) c.value = 2 while true do end end)", "disable")
        self.assertIn("quota exceeded", log)

    def test_pre_around_post(self):
        self.script("Hooks.on('before', function(c) c.value = c.value * 5 end)", "ok")
        self.script("Hooks.on('argument', function(c) c.value = c.value + 5 end)", "argument")
        self.script("Hooks.on('returned', function(c) c.value = c.value + 3 end)", "returned")

    def test_bad_event_is_atomic(self):
        for body in ("c.value = 3 c.id = 4", "c.value = 0/0", "c.value = {}"):
            self.script(f"Hooks.on('entry', function(c) {body} end)", "disable")
        self.script("Hooks.on('entry', function(c) c.value = 3 end)", "badptr")

    def test_reload_and_rollback(self):
        self.script("", "reload")


if __name__ == "__main__":
    unittest.main()
