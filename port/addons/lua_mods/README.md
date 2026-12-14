# Lua design mods

This opt-in add-on uses a reviewed map for one executable revision. Build the game with
the usual GameCube port builder. It looks for `port/addons/lua_mods/design_map.json` under the
game, then for a matching integration in this repository. Games without a map link no Lua code.
A mapped build writes the local reference to `mods/reference/design_vanilla.lua` beside the exe
and installs the example as `mods/mod.lua` only if that file is missing.

- Use `--addon lua_mods=on` to run that script, or `--mod PATH` for a script file or a directory
  containing `mod.lua`. The last per-add-on choice wins. `--addons off` overrides both.
- Start with a copy of individual assignments from the reference. The standalone command
  `py -3.12 tools/extract_design.py MAP BINARY [-o OUTPUT]` takes a flat image, main DOL or
  uncompressed GameCube ISO. Generated references and C descriptors belong in build output.
- Assign integer fields on `Design` at startup. Use `Hooks.on(name, callback)` once per event.
  A callback gets a fresh table of named integers. Only declared writable fields are applied.
  Non-integers, changes to read-only fields, script errors or exhausted budgets disable the
  script, unhook its events and restore the startup table bytes. Past gameplay stays in effect.
- In interactive play, F9 or Copy agent prompt reloads the file after the capture at a tick boundary. A failed reload keeps
  the prior script. Reloading a new-game table affects future initialization, not existing
  player records. The base's F9 copy action still runs.
- The first eight hex digits of the script SHA-256 select `profiles/<digest>/MemoryCardA.raw`
  under the usual save folder. Persistent profiles are seeded once from the selected card,
  retail save or formatted blank. In-memory checks stay in memory. The profile is pinned
  until shutdown, including after reload or hook failure. Restart to select a new profile.
- Replays must supply the script matching the recorded `*mod:lua_mods:<digest>` mark.
  A mismatched or hot-reloaded recording refuses Lua activation. Old recordings are retail.

## Map and runtime

Map tables have a base address and named fields with byte offsets. An optional count and
stride produce 1-based arrays. Integer types are signed or unsigned 8, 16 or 32 bit
(`s16`, `u32`, etc.) with explicit inclusive min and max. DOL data must be initialized,
non-overlapping and in range. A build checks the pilot DOL SHA-256. The runtime checks
the mapped bytes again before applying any edit.

Events specify a function address, phase and named fields. An arg selects a zero-based
integer argument. Adding an offset selects a bounded RAM field relative to that argument.
A result selects a post-call integer return. Use write=true for editable fields. A pre hook
can update RAM before the call. An around hook also allows argument edits on a copy and
always calls the original once. A post hook can update RAM or the result. The map belongs
to the trusted port build. Scripts cannot specify addresses or create hooks outside the map.

GameCube maps can supply `bindings` keyed by argument slot on pre and post events.
These are private to the callback. A `base` supplies a fixed RAM address and a `pointer`
loads a big-endian address from it. Both require bounded field offsets. An `index`
compares the original pointer argument against a fixed array of pointers and exposes
only the matching zero-based index. A post event's `previous` binding samples an
unsigned halfword at the specified offset through a pointer before the original call.
Both derived values are read-only. Missing pointers and unmatched indices skip that
callback. The original call receives untouched registers and runs once.

Scripts are text only, at most 256 KiB. Each state has a 4 MiB allocator limit and a
100,000-instruction budget per entry. The environment exposes assert, error, ipairs, select,
tonumber, type and subsets of math, string and table. It omits loaders, protected calls,
metatable access, pattern matching and the standard RNG. `Mod.random()` returns a fraction
in [0, 1) from a private xorshift32 sequence reset to the same seed at each load.

The unmodified Lua 5.4.8 source archive comes from https://www.lua.org/ftp/lua-5.4.8.tar.gz.
Its license is in `third_party/LICENSE`. `lua_build.py` verifies the archive SHA-256 and builds
only the core and selected library units. The port runs offline without an installed Lua DLL.
Run `py -3.12 -m unittest tools.tests.test_extract_design -v` to exercise the extractor
and the real VM against synthetic memory.
