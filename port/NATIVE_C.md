# Compiled native C (`native_c/`)

A Dreamcast game's own C, compiled in the place of its SH-4 functions. The function's dispatch row, its `tc_call` glue
and the readable C that names it all go to the native one, and its translated or readable body is not compiled. Nothing
is looked up while the game runs. A native PC cannot also have a hook, wrap, hardware override or text edit.
The generator checks physical aliases too. The runtime rejects computed hook bindings to native PCs.

`--version` reports `hook_count` and `patch_count` for the build. They cover configured guest redirects,
recognized registration sites and edit operations, including dormant add-ons. Switching an add-on off at
runtime does not erase these registrations. Use `build.py` for legacy builds with registrations. It
supplies their counts in the compiler flags so their generated source stays byte-identical.
It also reports `observer_count` (the `port_hook_call` sites among those hooks), `native_c_count`, `native_c_digest`
(the manifest's, 64 zeros without a package) and `sim_hz`, the rates `--sim-hz` may ask for, separated by commas.
The live hook count is logged separately at native startup.
Netplay uses the canonical 32-byte manifest digest and the selected simulation rate.

`port/tools/dc_native_c.py` does it, for `gen_port.py` and `build.py`:

| Option | What it does |
|---|---|
| `--native-c on` / `off` | `off` generates exactly what a game without a package gets. Default: on when there is a manifest |
| `--native-c-manifest FILE` | another manifest; its folder is the package. Default: `<game>/native_c/manifest.json` |
| `--sh4-idioms` | opt into SH-4 call state, wait and stack recovery on both comparison builds. Functions with legacy text edits are skipped |
| `port.exe --sim-hz N` | one of the manifest's `tick_rate` choices. Takes precedence over legacy `--tick-hz` |
| `port.exe --present-hz N` | presentation cap, equivalent to `--fps` |

## The manifest

```json
{
  "sha256": "<the executable the addresses belong to>",
  "functions": {"8c000000": "my_function"},
  "sources": ["clock/*.c"],
  "defines": {"MY_REGION": 1},
  "on_init": "my_init",
  "on_reset": "my_reset",
  "tick_rate": {"hz": 30, "choices": [30, 60, 120]}
}
```

Only `functions` is needed; the top of `dc_native_c.py` says what each key means. The generator stops, with the reason,
on another executable, an address that is no function, a function no source defines, or parameters that are not those
its callers pass. A game sold in several regions keeps one manifest a region over the same sources.

## Writing a function

- Include `dc_native.h`: guest memory (`rd32`, `wr32`), calls by guest address (`dc_native_call`) and the rate.
- Take the registry prototype's parameters and return `u32`, what the original leaves in r0, even when the registry
  says it returns nothing; a function that returns a float returns `f32`.
- Call the game's functions by address, never by host name, so that a replaced callee is reached too.
- State the function keeps for itself has to go back when the player rewinds: include `dc_rewind_region.h` after the other
  headers, or set it again in `on_reset`.
- The original's stack frame is not written. A memory comparison leaves the guest stack out.

## The tick rate

`runtime/dc_rate.h`. `hz` is the game's own rate, at which every wait is the original's. At a higher one Kamui's flip
waits for fewer vertical blanks, so the main loop runs more passes in the same time. The vertical blank, and the sound,
timers and pads with it, stays at 60 a second. The kit changes the pace only: **what moves in a pass must be scaled by
the package**, with `dc_rate_steps()` (passes in an original tick) and `dc_rate_between()`. Until all of it is, a higher
rate plays the game too fast. Replay a recording at its original simulation rate.

For a 30 Hz package declaring 144 Hz, two vertical blanks give 4, 5, 5, 5 and 5 passes in successive
original frames. The fractional remainder advances once per completed frame and rewinds with the game.
Use the current step count within each frame. Compare both builds at native rate with `--addons off`
and require zero differing frames and identical audio hashes before testing higher rates.

## Presentation and host services

Only completed simulation frames are presented. Use `--sim-hz` on games with a verified native rate path.
The game config loader warns and ignores obsolete scene, frame count, part draw and Dreamcast presenter settings.

A host integration can define `void dc_host_register(void)` and call `dc_host_install(&services)` with a
zero-initialized `DcHost` from `runtime/dc_host.h` before device startup. The kit copies the table.
Unset members call the usual kit functions. `dc_host_install(NULL)` restores defaults. Guest PCs belong
in the manifest and cannot be installed through this host interface.
