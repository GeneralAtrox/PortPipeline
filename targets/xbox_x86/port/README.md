# Original Xbox port kit

The original Xbox's machine for the port base (`port/base`). The title's translated functions (`targets/xbox_x86/translator`,
judge form, unchanged) run as native x64 over 64 MB of little-endian guest RAM. The xboxkrnl exports are host code. The XDK's
hardware libraries (D3D8, DSOUND, XInput) are cut at their API by libmatch's names. The window, device, log, pads, pacing,
menu and settings belong to the base.

## The loop

```
py -3.12 tools/jobreg.py run --why "..." -- py -3.12 targets/xbox_x86/port/tools/gen_xbox_x86.py bringup \
    --ws PORT_DIR/ws --out PORT_DIR/build --game-dir PORT_DIR --iso DISC.iso [--jobs N] [--seconds 15] [--no-patches]
```

`bringup` runs four steps; each can also run alone with the same options:

- `translate`: every catalogue function through `xbx86.func.translate`, in a process pool, cached by translator revision.
- `port`: writes `gen/tables.c` and `port.json`.
- `build` uses MSVC x64 with `/fp:strict /W4 /WX`. The kit and most translated units use `/O2`. Large translated units and most shared base sources use `/O1`. Links the base and SDL3 into `xbp_run.exe`.
- `run`: headless, bounded by `--seconds`, logging to `build/run.log`. `--headless` (and `--no-window`) opens no sound device: the DirectSound mix still runs, so its counts and `--audio-pcm` are unchanged.

### Save states

File offers eight slots on x64 play builds. F5 writes the selected slot and F8 loads it. Base keeps them in the data
directory under `states`. Save states are separate from saves on the Xbox hard disk. Use the same game, profile, clock
mode and add-ons. Keep saving in the game as well.

The scheduler parks guest fibers at the end of a frame. The most recent slot can resume immediately when its input
prefix, storage generation and output size still match. This cache is independent of the rewind budget. A disk load
replays from entry with recorded clock, controller and drive observations, suppressing disk writes and audio output.
Xbox-2 slots include directory results, open errors and short reads so that a renamed cache file cannot change the
replay. Xbox-1 slots use a different observation format. Cache files (partitions 3-5) the session made are made again
from the replayed writes, in `hdd\replay`, and take their names once the state verifies; a refused load leaves the
disk as it was. Saves are left alone. A cache file from before the session cannot be remade: without it the load is
refused by name. Rebuilding a long session can take minutes. The kit checks the full guest memory digest before
resuming and returns to the previous game if verification fails. Native stacks, handles and graphics resources stay in
process. A recording is limited to 256 MiB. Active save writes and online play preclude slot changes.

For a headless proof, pass `--data-directory DIR --state-save 3500:1 --state-load 3600:1`. In a new process use
`--state-load 5:1` with the same data directory and drive. Use `--xbox-deterministic 1` on both runs for repeatable
forward comparisons. Check the `xbox state:` lines for the verified frame, screenshot SHA-256 and PCM sample
positions.

### Gameplay rewind

Normal x64 play registers the Xbox ring when Base supplies the rewind hook. Use `--xbox-rewind 0` to disable it.
Replays, fixed-clock play, online matches and ASan builds exclude gameplay rewind. The game thread consumes a request
at the end of Swap. Up to 61 checkpoints spaced one guest second apart retain a minute. Backspace steps back five
seconds per press, discarding the fractional tail. The default 384 MiB gameplay budget counts page versions, buffers,
scratch journals and estimated graphics storage. Set `DP_REWIND_MB` to 64–384 to lower the limit. Under pressure,
older intermediate states give way to five-second restart points. The oldest history expires when those no longer fit.
The first capture seeds page versions, subsequent captures save changed pages. Each slot also owns a snapshot of the
device surfaces in GPU memory. When a visibility test spans a checkpoint the host ends its current query, saves the
sample count and starts another segment. The guest receives the combined count when it ends the test.

Persistent write handles, directory mutations, file replacement, truncation, delete-on-close, output size changes and
incomplete snapshots clear the ring. Scratch writes on partitions 3–5 keep up to 16 MiB of undo data per interval. The
provider restores the current process only. It never applies undo data to saves.

For a repeatable proof, use a disposable log directory with its own `hdd` and a
script that reaches a menu before START_FRAME. The numeric test is headless only.
It permits the Xbox deterministic clock for this check, records ten seconds,
then rewinds five seconds and runs forward twice. The test checks restored frame
hashes and, in deterministic mode, both forward endpoints. The checker also
compares PNGs, session prefixes on builds with Base rewind, and optional audible PCM.

```
xbp_run.exe --headless --size 640x480 --iso DISC.iso --log DIR/run.log --seconds 155 --input SCRIPT --xbox-deterministic 1 --rewind-test START_FRAME --audio-pcm DIR/run.pcm
py -3.12 targets/xbox_x86/tests/check_rewind.py DIR/run.log --pcm DIR/run.pcm
```

For two full-minute restores, append `:60` to START_FRAME and pass `--seconds 60` to the checker. Allow enough watchdog time for all three passes and start after drive initialization.

### Xbox video options

For a 1080p play run use
`xbp_run.exe --iso DISC.iso --size 1920x1080 --aspect 16:9 --internal-res 1920x1080 --msaa 4x`.
The output window and the internal 3D surfaces can have different sizes.
The Display menu saves choices in `settings.txt`. Use the option name without its leading dashes,
for example `internal-res=2560x1440`. Command-line values take precedence.

| Option | Values | Effect |
| --- | --- | --- |
| `--internal-res` | `auto`, `1x`, `2x`, `3x`, `4x`, `WxH` | Match the initial output frame (the display's in a play run), multiply the Xbox surface dimensions, or request exact dimensions within device limits. A play run with nothing saved starts at `auto`; a check run, or `--settings none`, at `1x`. `--addons off` always draws the Xbox size. |
| `--msaa` | `1x` (default), `2x`, `4x` | Samples per pixel. Readback and surface copies use guest dimensions and pitches. |
| `--aspect` | `auto`, `4:3`, `16:9`, `16:10`, `21:9`, `32:9`, `W:H` | Fit the window or select a shape. Xbox aspect changes take effect immediately. |
| `--xbox-native-wide` | `off` (default), `on` | For titles that implement anamorphic widescreen, advertise widescreen in the virtual EEPROM at 16:9 or wider and widen from a 16:9 baseline. |
| `--xbox-pixel-center` | `half` (default), `integer` | Select the raster sample convention independently of add-ons. Integer centres shift the D3D11 viewport half a guest pixel right and down, before scaling. |

For original-resolution comparisons try `--addons off --xbox-pixel-center integer`.
In xemu OpenGL 1x comparisons this corrected the NHL Hitz 2003 team and legal
screens and the MechAssault studio logos. Phantom Crash still had local errors.
Keep the default for Deathrow, whose Southend legal screen was worse with the shift.
These captures cover static screens only.

Restart after changing the internal resolution, sample count or EEPROM option.
The `xbox_render` and `xbox_widescreen` add-ons can be disabled independently with
`--addon xbox_render=off` or `--addon xbox_widescreen=off`. The corresponding settings keys
are `addon.xbox_render` and `addon.xbox_widescreen`. Hor+ preserves vertical framing on wide
displays and centres flat UI. The renderer uses the projection matrix or variation in clip W
to identify perspective draws. A custom shader with constant W can look like UI, and the
renderer cannot restore objects the game has already culled.

A title whose native C lays out its own wide picture calls `xbp_d3d_title_view(1)` around those
draws and `xbp_d3d_title_view(0)` after them. The guest viewport then covers the whole frame and
Hor+ changes nothing, so the title supplies a projection and 2D positions of the frame's shape.
`xbp_d3d_view_ratio()` gives that shape as a multiple of 4:3 (1 when `xbox_widescreen` is off).
Draw captures do not record the mode: replay them at the shape they were captured at.

### Deathrow Single Match

On the European v2 disc, Customise → Game includes **Automatic sprint** in
Author's Selection. At 80% left stick travel the movement checks request
sprint. Attack Shift, disc control and menu buttons keep their usual bindings.
Use `--addon deathrow_sprint=off` to turn it off independently during setup.
The switch can also be changed during play. `--addons off` disables both
Deathrow modules, including explicit overrides.

When updating an existing patched European v2 workspace, regenerate the
library boundary before building. Run `translate`, then `port`, each with
`--no-patches --ws WS --out OUT --game-dir PORT_DIR --xdk-signatures CSV`
and that release's XDK signatures.
This refreshes both the dispatch table and its direct call bindings.
Keep the WMADEC and WMADECXM sections in the translation. They decode
the soundtrack from the game's cache in guest code. A music run should
finish without rejected stream packets. For an audio comparison use a
fresh data directory on both runs so each includes the same cache setup.

The European v2 build includes **Eight local players** under Game. Opt in with
`--addon deathrow_8p=on --pads 8` and restart. Press a button on each participating
pad before confirming team assignment. Choose **Single Match → Sports View** and
leave the main controller on camera preset 3 for a shared court. Assign player one
to a team and leave the other controllers in the middle for a single shared view.

The four controller entries on the retail screen are unchanged. Their team picks
take precedence. Connected seats left unassigned, including 5–8, take the remaining
roster positions in order, home then away. An unplugged additional seat stays neutral
until it reconnects. Empty positions keep the game's AI. Extra players use the lead
controller's button layout. Only the lead Sports View adjusts to the group when
more than four people join. Other camera presets, the existing split views and
the retail HUD stay with the game. There are no extra split-screen panels or LAN seats.

Use `--addon deathrow_8p=off` or `--addons off` to return to the original input path.
For scripted verification set `DP_DEATHROW_TRACE=1` and use `--no-window --live-input off`.
The log reports one-based seat and roster numbers, guest pad addresses, stick axes,
world positions and masks in hex. Human and routed masks use seat bits. AI uses roster
bits. The trace also records camera and HUD calls in active play.
When the guest marks an extra player down, the seat stays reserved and the
original controller handles recovery. The shared view follows standing players.
Quitting a match clears the add-on's bindings and input history. Start another
Single Match to claim the connected seats again.

Online matches take their controllers from the shared four-seat Mode A
room. The local roster extension never claims extra host devices in a room.
For a two-process match run `targets/xbox_x86/tests/check_deathrow_room.py
--exe EXE --iso DISC --out NEW_DIR` through jobreg. It assigns opposing teams,
introduces jitter, flips a client MMIO bit at tick 2100 and checks the
checkpoint repair and final barrier. Review both peers' shots in NEW_DIR.

### NHL Hitz 2003 desktop add-ons

See the [NHL Hitz controls and mod guide](addons/hitz_desktop/README.md)
for keyboard entry, menu pointer, local pads, disc overlays, Hockey School
and Exhibition shortcuts. Each is selectable in Author's Selection.

The matching European build generates `hitz_controller_icons.rgba` beside the executable
using NumPy for prompts and Pillow and resvg-py for the integration artwork. Keep the two files together. The hook checks the disc
executable, pack digest, texture hash, format and dimensions. Missing or damaged packs leave
the original pictures in place. The Input menu's **Modern controller icons** switch works
during play. Use `--addon hitz_controller_icons=off` or `addon.hitz_controller_icons=off`
to disable it. With the module enabled, `--pad-style auto` follows the active gamepad.
Use `xbox` or `playstation` to force a style, or `dreamcast` (the base's style zero) or
`--pad-art off` to keep the original art. The independent Local multiplayer switch connects up to four pads.

`--addons off` forces all modules off. Headless, lockstep and fixed-clock checks also
force them off. For a silent play run with enhancements use `--no-window` and a real clock.
Explicitly enable the desired add-ons for scripted play.
To inspect display options at repeatable frames, combine `--no-window`,
`--xbox-deterministic 1`, `--xbox-display-audit` and `--aspect 16:9`.
Only explicit switches take effect. This mode rejects `--headless`, lockstep
checks and session playback. The global `--addons off` still takes precedence.

### Online play

The x64 kit registers four seats with the shared Mode A room UI. Start
with matching executable, game and active add-ons. Host a room and stay
in the lobby while other players join. Use the join code, a direct address
or nearby LAN/Radmin discovery. Internet play uses the shared STUN and
port mapping support. Return to the game once everyone is connected.
Joining or hosting restarts the title with an isolated match profile.
Leaving restarts local play. Save a local game before opening a room.

The adapter runs delayed lockstep. The scheduler parks every guest fiber
at Swap. Admission and repair use a checked, compressed image of RAM,
virtual memory and MMIO. Machine components are identified by digest and
reused only at the same boundary with identical processors, scheduler,
timers, devices and render targets. A different continuation, pending
unsupported GPU state or oversized image prevents repair. There is no
late join into a running game, speculative rollback or transfer of native
stacks, graphics handles or disk save tapes. Use single-sample rendering
for repair tests.

For two local processes use separate empty data and log directories.
Pass `--headless --live-input off --xbox-deterministic 1 --settings none`,
`--xbox-net-frames N` and the same disc to both. Give the host
`--xbox-net-host 27840` and the client `--xbox-net-join 127.0.0.1:27840`.
`--xbox-net-jitter 2` applies 2 ms of lag and randomized jitter.
On the client, `--xbox-net-plant 13920` flips a bit in guest MMIO before
that check. Pick a multiple of 60 below N and allow time for recovery.
Both logs must end with the same hash and a successful final barrier.
The planted run also requires a completed repair.

### Native execution and optional passes

The default build keeps the judge's C in `OUT/tx/c` and writes the executable to `OUT/xbp_run.exe`.
Units up to 256 KiB inline fixed-width guest memory and common x87 instructions. The memory path
checks that the entire access fits in identity-mapped RAM, including unaligned accesses across a
page boundary. Virtual aliases, mirrors, MMIO, flash and null addresses use the original helpers.
The page table is derived from the physical mappings at boot and after each restore.

The x87 stack keeps its extended register images. Normal binary64 sums recover the rounding
direction from the exact residual. Products use a wide integer multiply to retain the low bits.
Division and square root compare an exact product of the rounded result and divisor (or the
square of the result) against the input to recover the precision and rounding flags.
Sequences of binary32 loads, arithmetic and stores can keep intermediates in native doubles
when precision, exception state, stack depth, address ranges and operand bounds permit it.
The port also recognizes packed SSE1 operations and runs of register-only arithmetic with
checked memory inputs. NaN results retain the scalar operand-priority rules. These variants
live under `OUT/x87` with fallbacks to the original guest semantics.
An invariant RAM polling loop can advance to the next interrupt check without changing guest time
or skipping the scheduler.

On the CPU path, independent NV2A programs compile to cached component operations over tiles of up to 32 vertices.
The cache checks the instruction bytes on reuse, including after restore. Constants, stream
declarations and inputs are live per draw. Ordinary draws write directly to the D3D11 vertex
ring. Capture, tracing and widescreen projection keep the CPU copy. Tiny draws, programs
that write constants and unsupported instructions use the scalar interpreter.

The GPU vertex path sends eligible programs and fixed-function declarations to D3D11.
`XBOX_GPU_VERTEX_DEFAULT` in `runtime/xbp_rate.h` is 1. Play runs start with Display > GPU vertex path
and write watch on until the player chooses otherwise. Checks, scripted, headless and fixed-clock runs
default to both off. Use `--xbox-gpu-vertex on|off` to override the path and `--xbox-write-watch on|off`
to override write watch separately. Hor+ widens perspective draws on the GPU and keeps flat UI on the CPU.
FVF draws with untransformed positions (DrawVertices, the indexed and UP forms, Begin/End) become a
fixed-function declaration drawn by the same shader under xform's FVF rules (`runtime/xbp_d3d_draw_gv.h`,
flag 512): lit only when D3DRS_LIGHTING is on, white without a diffuse colour, a missing specular is 0,
and a stage's coordinate index past 3 gives (0, 0, 0, 1). Pretransformed (XYZRHW) FVF and push-buffer
vertices, spot lights, point attenuation, unsupported programs, diagnostic captures, out-of-range
uploads and unavailable shaders use the existing CPU transforms.
The game log counts each route, including the number of frames using CPU vertices while a
shader was pending. A live visibility query can include both routes. Fixed-clock runs return
zero for visibility counts and cannot establish that live results repeat.

Both paths share `gv_cache` under the data directory. Workers prepare the built-in shaders at
startup. The first complex pixel draw waits if the pixel shader is still compiling. Generated
vertex shaders load or compile on demand on a separate worker. `XBP_GV_CHECK=1` (`1@N`: from frame N) compares their
outputs with CPU vertices through stream-out and uses separate cache keys. Known fault (2026-12-21): its
debug compile of the fixed-function shader does not finish, so every later shader stays pending and nothing is compared. The store keeps
at most 512 entries and 32 MiB, pruning oldest writes first. Source, entry point, shader model,
diagnostic mode and compiler identity are in the key. Bump `SHADER_ABI` in `xbp_d3d_shader_cache.h`
when changing the converter contract outside HLSL.

Run `translate` and
`port` once, then select passes for `build` and `run` with `--nativise inline_mem`, `--nativise direct_call`,
or `--nativise inline_mem,direct_call` (`all` and `on` are aliases for both). Pass builds and logs live in
`OUT/nativise-<passes>/`, with pass names sorted. The source in `OUT/tx/c/` is shared across builds.

- `inline_mem` remains available for existing build scripts and selects its own output directory.
  The default build now includes the same RAM optimization.
- `direct_call` binds literal calls and tail jumps to translated entries with no runtime role in the generated table.
  The default build uses these bindings whenever the generated manifest is present.
  Call accounting, tracing, guest register saves and the guest return address still run. Computed targets, imports,
  HLE roles, refused functions and setjmp call sites use the original dispatch.

`game.json` can list functions under `"native_math"` for the shared maths library to answer whole, such as
D3DXMatrixMultiply. It is off unless a game lists them. See [the shared maths library](../../../docs/MATHS_LIBRARY.md).

Use `--play-summary on --play-frames FILE` for headless frame telemetry. `make_ms` measures the host work
from the previous frame's housekeeping to the current frame being ready for presentation, with scheduler sleeps
excluded. Set `PG_DRAW_SPLIT=1` for the additional CPU spans and asynchronous Direct3D 11 timestamps.
The GPU measures an overlapping interval and can drop samples that have yet to return.
`PG_DRAW_SPLIT_FRAMES=FILE` writes each frame's GPU time under the same `vblank` as `--play-frames`, and drops none.

Use `--xbox-deterministic 1` with identical input and separate copies of any initial HDD state for byte comparisons.
This opts into virtual guest time for the scheduler, cycle counter and DirectSound mixer. `--audio-pcm FILE` writes
the pre-output mix, including silence, as interleaved stereo signed 16-bit little-endian PCM at 48 kHz.

### Optional game add-ons

The default registry is empty. Under the directory passed to `--game-dir`, define
`const PortAddons port_game_addons` in `addons/registry.c` and put each module in
`addons/<name>/addon.c`. The builder compiles the C sources recursively with unique
object names, C11 and `/W4 /WX`. Keep addresses, asset maps and feature policy there.

- `--list-addons` prints the table without booting. `--addon NAME=on|off` selects a
  module. `--addons off` suppresses even explicit enables and recorded menu picks.
  Headless, fixed-clock, deterministic and lockstep runs force this setting.
  `--no-window` is a silent play run. The base handles settings and replay marks.
- Register after XBE validation in the module's init callback. Use a unique nonzero owner
  with the APIs in `runtime/xbp_hook.h`. Roll back partial registration on failure.
  Call `xbp_hook_remove(owner)` on shutdown before releasing borrowed data.
- `xbp_hook_add` accepts one owner per translated entry. Pre, around and post receive the
  guest CPU. The original thunk bypasses the current hook and keeps nested hooks active.
  Calls through the table and `direct_call` share accounting and dispatch. Keep callback
  context alive across suspended fibers. Use restart-only modules for gameplay hooks.
- `xbp_tex_hook_add` returns a borrowed view through its callback, or NULL to use the
  retail cache. The callback receives the full texture hash, dimensions, format and
  current art style on each bind. The GPU replay oracle always uses retail textures.
- `xbp_pads_add` opts into four XInput ports. For additional players use `--pads 8` and
  the base's seat API after sampling. `xbp_disc_hook_add` supplies immutable bytes for
  an existing disc file and its extent aliases. The module owns loading and validation.
  Both registrations are for startup only. Neither changes the disc or save routing.

`PORT_DIR` is the game's own folder, outside PortPipeline, and git-ignored except `game.json`. It holds:

- `xbe/default.xbe` (from `tools/disc_xbe.py`);
- `ws/` (`catalog_inputs.py default.xbe PORT_DIR/ws --port-only`);
- `lib/xdk_functions.tsv` (`libmatch.py`);
- `game.json` (`id`, `name`).
- optional `native_c/manifest.json`: the game's own C in the place of the functions it lists (`tools/xbp_native_c.py`).

A game.json `"tick_rate"` doubles a title's tick rate (30 to 60, or 60 to 120) with one shared mechanism and the title's
facts only (`tools/xbp_rate_cfg.py` has the schema: the title's own frame-lock bytes, the whole-ms carry, the words a
weapon-style "elapsed > interval" test reads on the original rate's grid). It adds Game > Tick rate (saved, applied at
the next pad read, recorded) and F7; a play run starts at its default, checks and scripted runs at the original rate.
`--sim-hz` takes the title's original rate or a shared rate above it (30, 60, 120 or 144 for a 30 Hz title; 60, 120 or 144 for
a 60 Hz one) and refuses others with exit 1. Above the original rate it starts there and F7 flips between the two, so
`--sim-hz 144` gives 144 and the original. At the original rate it pins the run and F7 is off.
No setting: nothing runs. Display > GPU vertex path (C switches it live) and the readout (V, `--xbox-readout on`) are
`runtime/xbp_readout.h`.

For titles with a same-XBE Ghidra XDK signatures report, `port` and `bringup` accept `--xdk-signatures signatures.csv`. A game.json `"xdk_signatures"` path (relative to the game folder) is used when the flag is left out.
`port` refuses a table with no Direct3D_CreateDevice or Swap/Present entry: an LTCG title built without its report leaves its
D3D entries unnamed, the host answers them with 0 and the first resource release reads the null page (NHL Hitz, 2026-12-20).
The kit checks the reported D3D function entries and stack cleanup and maps LTCG register arguments to the host D3D ABI.

The workspace the translator reads is an overlay, `build/ws`, made by `xbp_overlay.py`. It is the image with one kind of
patch. An `int3` that follows a call to a kernel export that never returns becomes `ret`. The exports are PsTerminateSystemThread,
HalReturnToFirmware, KeBugCheck and KeBugCheckEx. Nothing executes the patched byte; the patch only lets the
translator close the function. `--no-patches` turns the patch off, so the image is the disc's, byte for byte, and `patch_count`
is 0. The overlay also completes the catalogue with the function starts it finds in the image. That only reads the image, so it
runs with `--no-patches` too; `port_patches.json` lists what was found.

## Parts

| File | What |
|---|---|
| `runtime/xbp.h` | the kit's interface: RAM layout, the function table's shape, roles, kernel objects |
| `runtime/xbp_mem.c` | the 64 MB of RAM (title, kernel 0x80000000 and physical views), device registers (0xFD000000..) counted per page, flash as zeros; `rd*`/`wr*`; the null page stops the run |
| `runtime/xbp_call.c` | `xb_call`/`xb_calli`: a binary search of `gen/tables.c`, then a translated body, a role, a kernel export reached through its thunk slot, or a loud stop; the call stack, last calls and functions touched |
| `runtime/xbp_thread.c` | guest threads as host fibers, switched at kernel waits, delays and yields; the PCR's current thread, stack base and TLS per switch; deadlock found and reported |
| `runtime/xbp_xbe.c` | the XBE: header checks against the tables (base, timestamp, entry), preload sections, kernel thunk data exports, XeLoadSection |
| `runtime/xbp_disc.c`, `runtime/xbp_disc_root.c` | XDVDFS reader over the ISO (redump or xiso partition offsets), or an extracted game: the folder given (`--root`, as Phangrade does) holds `default.xbe` itself or in `artifacts\<region>\files` |
| `runtime/xbp_kernel.c` | `xb_kernel_call` (every stub in `runtime/xb_kernel_stubs.c` lands here; an export with no host body stops with its name), PCR/KTHREAD, TLS, Rtl strings, time, critical sections, settings (NTSC), data exports |
| `runtime/xbp_kernel_mem.c` | the page allocator behind NtAllocateVirtualMemory, MmAllocateContiguousMemory(Ex), ExAllocatePool and the rest |
| `runtime/xbp_kernel_sync.c` | handles and dispatcher objects (events, mutants, timers, threads), waits with timeouts, PsCreateSystemThreadEx, NtClose |
| `runtime/xbp_kernel_io.c` | file exports over the disc (`D:`, `\Device\CdRom0`), symbolic links, the DVD drive's device controls (MODE SENSE page 0x3E answers an authenticated disc) |
| `runtime/xbp_kernel_hdd.c` | the hard disk over `<--save-dir>\hdd` (else `build/hdd` beside the log; an old `hdd` beside the log moves once): `partitionN\` paths are real files and folders, `partitionN` alone is its raw device (`partitionN.raw`, zeros past its end), 16 KB clusters, the retail partition table |
| `runtime/xbp_hle.c` | Direct3D_CreateDevice and DirectSoundCreate hand out objects, Swap/Present ends a frame, XInput reports one pad by default. `XBP_RUN=d3d,dsound,xinput` runs a family translated instead |
| `runtime/xbp_d3d_overlay.c` | the overlay (EnableOverlay, UpdateOverlay, GetOverlayUpdateStatus): a movie's YUY2 surface drawn into the back buffer in its destination rectangle; an update with no Swap since the last one ends the frame as a Swap does, so a movie shown only through the overlay is presented, shot and skippable; no colour key or source rectangle yet. LTCG titles' UpdateOverlay is found by `tools/xbp_bound_ltcg.py` |
| `runtime/xbp_libc.c` | host answers for LIBCMT and XAPI leaf functions the translator refuses: memmove/memcpy, strcpy, strstr, the 64-bit divide and shift helpers, QueryPerformanceCounter, OutputDebugStringA |
| `runtime/xbp_libc_fmt.c` | `_output` and `_woutput` (every printf and wprintf) through the guest FILE and the title's own `_flsbuf`/`_flswbuf` |
| `runtime/xbp_main.c` | options, boot (disc, XBE, kernel, TLS), the stop and its report, the per-frame hook |
| `runtime/console_xbox.c` | the base's console identity and actions (A B X Y Black White Start Back triggers d-pad sticks) |
| `tools/gen_xbox_x86.py`, `xbp_tx.py` | the loop's steps; the translation pool |
| `tools/xbp_native_c.py` | `PORT_DIR/native_c/manifest.json` (its keys are listed at the top of the tool): the game's own C, `void name(XbCpu *c)`, compiled as rows of the call table and the targets of direct calls. The translated C of those functions is not compiled and nothing is hooked; the tick_rate rows on them are their own work (`xbp_rate.h`), and hidden menu items are compiled in. On when the manifest is there; `--native-c off` builds all of it translated |
| `tools/xbp_bound.py` | the library boundary: D3D8, DSOUND and XInput roles; `jmp [slot]` import stubs as kernel calls; the libc roles |
| `tools/xbp_overlay.py` | the workspace overlay (the `int3` after a never-returning export) |

## The run log

`build/run.log` holds the following, in order:

- the XBE (sections, imports, TLS);
- each first kernel export and library call, and each thread made and ended;
- the hard disk's and the disc's device controls;
- the stop: its kind, the call stack, the last 32 calls, the registers and the PCR's TLS;
- the counts: functions touched, kernel calls per export, library calls, memory, threads, files, hard disk, device-register pages.

`run.log.touched` lists every function that ran.

## Not here yet

- Instructions the translator refuses. These stop the run when reached; the translator owns them:
  - `jmp [table]` without proven bounds: 88;
  - out-of-body jumps: 50;
  - transcendental x87: 27;
  - `int3`: 10;
  - MMX: 10;
  - `in`: 7;
  - `bsf`: 4;
  - `rcr`: 5;
  - `shld`: 3.

  The libc roles cover the C runtime's share.
- Disc directory listing (NtQueryDirectoryFile on `D:`).
- Hard-disk rename.
- Memory units.
- Real interrupts and DPCs. Timers are initialised but never fire.
