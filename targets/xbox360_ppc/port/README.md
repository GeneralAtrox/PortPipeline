# Xbox 360 port kit

Design and the rules it follows: `../DESIGN_PORT.md`, `../DESIGN_RESOLVE.md` (screen copies), `docs/RUNTIME_TARGET.md` ("New console kits start with no hardware model").
The kit has no hardware model and writes nothing without a caller: every import, library function and host call exists because a
run stopped on it.

## Shared XDK kernels

Use `--xdk-hle on` at build time to specialise matching translated routines. The default is off.
The pass checks the full PPC span and the generated function separately. External relative branch
destinations may move. Internal branches, data references and the call ABI must still match. Unknown
versions keep the translation. Addresses owned by a native manifest, game registration or translation
edit are excluded, including native functions reserved by a disabled manifest.

The opt-in pass covers CRT and math blocks, XAudio1 and xmedia. It keeps guest calls for packet
handling, codec refill, callbacks and locks. The 2099/2417 clip-plane setter is recognised separately
inside a configured host D3D boundary. Remove the old game-specific library case before using it.
The host path records the equation and device dirty bit. It does not replay guest push-buffer packets.

Run `py -3.12 -m pytest targets/xbox360_ppc/port/tools/test_xb_tier1b.py` in an x64 VS shell.
Before enabling a new signature, compare both generated paths with the original translation, including
guest memory, callback arguments and live registers. Check native-rate frame and audio parity separately.

## The loop

```
python tools/gen_xbox.py bringup --ws WORKSPACE --out OUT [--rounds N] [--seconds S]
```

One round: run `xbox_run` (the game's translated functions over one 4 GB reserve of big-endian guest memory) -> it stops ->
`gen_xbox.py` reads `LOG.stop` -> translates the missing function and its direct callees -> rebuilds -> runs again.

| Stop | Meaning | Next step |
|---|---|---|
| `missing_function ADDR` | a call target that is not translated yet | the loop translates it (it is counted: judged or not yet judged) |
| `import LIB<<16 \| ORD` | an import with no host answer | write the case in `runtime/xb_imports.c`, with the arguments the log showed and the callers as its comment |
| `library_entry ADDR r3=.. r8=..` | a call into the cut Direct3D library (`boundary.json`) that `runtime/xb_d3d.c` has no case for | read the call site and the library body, write the case with its evidence; the entry is the D3D9 call whose arguments the caller passes |
| `fault ADDR` | a guest access outside the committed regions (`0x7FC8xxxx` is the GPU window, never mapped) | find why: a missing import answer, or a library that must be cut |
| `host_stack_overflow` | the translated code recursed past the host stack | the log's call stack names the loop; the cause has been a wrong import answer |
| `out_of_memory`, `timeout` | reserve used up, or `--seconds` passed | exit codes 3 and 4 |

The log (`OUT/run.log`) ends with `first calls`, `last calls`, `call stack` and `touched N of M translated functions`;
`run.log.touched` lists every translated function the run called, for the judged-or-not count against
`WORKSPACE/state/translator_verdicts.json`.

## Parts

- `runtime/xb_mem.c` guest memory, stack, PCR, time base, host objects keyed by guest address; `xb_call.c` `tc_call` and the
  stop trace; `xb_imports.c` the host answers; `xb_main.c` the entry and the watchdog. `console_x360.c` the console's side of the port
  base (`port/base/console.h`). The window, device, log, pads, pacing, menu, settings and play stats are the base's, not copied.
- `games/<game>/` what the kit knows of one game by address: `boundary.json`, `kept.json`, and `xb_game.h` (its name, its library's state rows, whether the
  network code applies, and its library entries mapped onto the case labels of `xb_d3d_*.h`). `gen_xbox.py --game` picks it, Mega Man 10 by default.
  An optional `xb_regions.h` beside `xb_game.h` lists the `default.xex` files of several pressings one build takes (`runtime/xb_xex_check.h`).
  Setup, `--verify-assets` and boot all ask that one check.
- `runtime/x360_setup.c` the launcher path (`x360_source.c`, `x360_stfs.c`, `x360_xex.c`, `x360_lzx.c` beside it): `--setup-only` takes the
  player's disc image, extracted game folder (or its `default.xex`) or Live Arcade package, decrypts and expands `default.xex` with the retail
  key built into the executable (exit 4: missing or unreadable, 5: another game or version) and writes `assets/image.bin` and `assets/data`;
  `--assets` then plays from them, with no Python on the player's machine. A build script of a game's own must compile those five files and
  call `tools/xex.py` `write_key_header` for a folder on its include path; `gen_xbox.py` does both.
- `tools/gen_xbox.py` the demand loop; `tools/survey.py` the survey (`../DESIGN_PORT.md` section 1).
- `tools/boundary.py` finds the statically linked Direct3D library in an image (writes `boundary.json`: ranges that are never
  translated); `runtime/xb_d3d.c` is the host side of its entry points, one case per stop. `tools/library_share.py` compares a
  library span between two images (Mega Man 10 against Too Human: another XDK build, so the entry table is per game).
- `tools/export_names.py` writes `data/export_names.json` (ordinal to name, from the Xenia tables; `data/NOTICE-xenia.txt`).
- Port mode (`translator`'s `Facts.port`, `TC_PORT` in `tc_rt.h`): the translated code uses a real stack pointer, `mftb` reads
  the host clock, and `rd`/`wr` are inline accessors. The judge's form is unchanged when the flag is off. The kit takes each
  function's return register from the function's own body (`returns.analyse(..., meta=False)`): a harness meta that says `void`
  only means the judge compared no result (822c2cc8 is void there and returns 1 to a caller that reads it).

## Not here

`tools/merge_check.py` (x360hw) refuses a merge when the kit's source names the Xenos register file, a PM4 parser, the eDRAM, a shader
microcode interpreter, a Xenon hardware-thread scheduler, the XMA hardware or kernel object emulation. If the game forces one,
stop and report the evidence; do not add it as bring-up.

The XMA decoder isn't here either. This repository is under the MIT licence, and the decoder is derived from LGPL code, so it stays a separate
work: `xma_decoder.dll` beside the exe, loaded by `runtime/xb_xma_dll.c`, which knows only its four functions. Give `gen_xbox.py build` its path
with `--xma-dll`. Without it the game runs, the log says so once, and XMA sounds are silent. A package that includes the DLL must also include
its licence, notices and source.

## On the port base

The kit is x64, because of the 4 GB reserve, and is the base's one x64 user; `gen_xbox.py` builds `port/base/` into `xbox_run` with vcpkg's
x64 SDL3 beside the output. Each Swap presents into the base's frame target and ends at `xb_tick_end`. Not there yet: a launcher
path (`console_check_image` refuses, `base/install.c` looks for a disc image), and support for launching directly from a retail disc.

## Settings of a test run

### Audio mixer

Use `xbox_run.exe --headless --list-audio-stems` for the JSON mixer schema.
Set one or more levels with `--audio-stem music=0.6 --audio-stem xaudio_surround=mute`.
Gains run from 0 to 2. Play runs save explicit changes as
`audio.stem.music=0.6` in `settings.txt`. The command line overrides the file.
Headless and fixed-clock runs ignore saved settings. `--addons off` bypasses
all gains and leaves the file alone.

Master controls both the speaker downmix and cue output. For XACT cues,
Music, Sound effects and Voices follow the category names, with unmatched
cues going to Sound effects. Games using their own mixer submit six speaker
feeds without cue names. For these games Music adjusts stereo XMA sources,
Sound effects adjusts mono XMA sources and Voices adjusts the centre feed.
These are approximations. Stereo effects, off-centre dialogue and other
sounds in the centre feed can follow a different slider than expected.

Advanced controls select compressed sources (`xaudio_xma`), uncompressed
XACT cues (`xaudio_pcm`) and the front, centre or rear speaker feeds
(`xaudio_front`, `xaudio_center`, `xaudio_surround`). A control only affects
games that supply that source or feed. The game owns its internal effects
and submixes. `XB_WAV` captures the result before device volume.

### Display add-ons

Run `xbox_run.exe --headless --list-addons` to see the registered names. With
`--addons off`, the legacy 16:9 scene and automatic target sizing take precedence
over all display overrides. Headless and fixed-clock checks also disable defaults.
An explicit display option in a check requests that feature for testing.
Use `--addon x360_aspect=off` or `--addon x360_resolution=off` to disable just one.

| Switch | Values | Effect |
|---|---|---|
| `--internal-res` | auto, 1x, 2x, 3x, 4x, WxH | Render targets independent of the window. 1x is 1280x720. Both dimensions must be 1–8192. |
| `--aspect` | auto, 16:9, 16:10, 21:9, 32:9, 4:3, W:H | Fit the window or choose a frame shape. Preserve vertical field of view in perspective draws and centre the HUD at its original proportions. |
| `--size` | WxH | Output window or headless canvas. Use 3360x1440 for a 21:9 frame at 1440 lines. |

In Display, choose Internal resolution or Scene aspect and restart. The equivalent
settings.txt lines are `internal-res=2560x1440` and `aspect=21:9`. The registry
also saves `addon.x360_resolution=on` and `addon.x360_aspect=on`. Resource sizes are
fixed at first device creation. Very large sizes depend on GPU memory.

Projection is a host-side heuristic based on viewport, depth, perspective constants
and resolved textures. It cannot undo guest CPU culling. An unusual sky, overlay
or full-screen effect may need a title-specific rule. Guest addresses, tile layouts,
texture headers and the one-pixel CPU readback stay in guest units.

### Catalog and link checks

When the analysis project has additional starts, set `XB_CATALOG_PROJECT` to its
project directory for `gen_xbox.py translate --all`. The image SHA-256 must match.
Only normal function addresses are added. The port workspace still supplies the
function bodies and calling conventions. Existing sources and replacement ranges
are skipped. Check `state.json` for refusals and rebuild with `--nativise off`.

Run `python tools/xb_catalog.py --project PROJECT --image IMAGE --tables OUT/gen/tables.c --map OUT/xbox_run.map --report OUT/catalog-link.json`
from this kit directory. A missing start or table/map disagreement exits nonzero.
Use the files from one build. The report records SHA-256 digests and counts absent
starts in half-open replacement ranges separately. A linked entry still needs a
behavioral check, especially when its generated source reports uncarried inputs.

The port keeps explicit FPSCR reads and writes in guest thread state. Regenerate
older translations that report uncarried FPSCR with `translate --again fpscr`.
A clean translation also picks up setters whose previous dead stores disappeared
from generated C. Floating arithmetic still uses the existing rounding and
exception model. Run `python ../translator/tools/test_fpscr.py` for transfer checks.

### Private saves and add-ons

Unpack the outer archive first. Run `python ../tools/stfs.py PACKAGE stage TITLE_ID_HEX PRIVATE_DIR`
for each package, preserving its console file name. Staging accepts saves and
marketplace content for that title, checks the header digest and file blocks,
and refuses to overwrite an existing package. Multi-level writable hash tables
are unsupported. Staging does not verify signatures or grant licenses.

Give each headless replay a writable copy of that directory in `XB_SAVE_DIR`.
`XB_SAMPLE=30` logs enumerated content types, mount names and actual file reads.
The current license mask is a fixed local value. Offline achievement requests
are logged locally without changing a profile or contacting a service.

### Optional build passes

`gen_xbox.py build` applies every pass (`--nativise on`). `--nativise off` is the reference. Generate the
usual `gen/fn_*.c` sources first. The build compiles any selected rewrites from
`out/nativised/`, leaving those generated sources available for comparison.
Use `--nativise direct_call,stack_local` to enable the two C passes, or select one
pass by name. `run` and `bringup` keep the setting the folder was built with (a new
folder: off, as each bring-up round would compile most of the game again).
The first `build` of an existing `off` folder compiles every game function again.

| Pass | Effect |
|---|---|
| `direct_call` | Resolves literal calls to translated functions to a slot in the generated dispatch table. The runtime still uses the slot's current thunk and records the normal call state. |
| `stack_local` | Uses a local host pointer for constant offsets from the incoming stack pointer when they share its address mapping. All loads and stores still access guest memory. |
| `vertex_upload` | Reuses a transient vertex ring slice when the upload bytes match and filters unchanged vertex texture and sampler bindings. |
| `vector_inline` | Calls the exact inlined forms of the vector helpers in `runtime/xb_nativise_vmx.h`. |
| `vector_carry` | Leaves out a vector register's reload where the function still holds the value it just stored; every store stays. |

`--nativise on` selects all five.

### Full Auto Gauntlet gate

Run from the kit root with the existing Full Auto build, decrypted image and extracted disc files.
The gate uses the kit's dpimg reader. Set `DPIMG_DLL` to an existing x64 dpimg.dll when the worktree has no local dpimg build.

```powershell
$buildHash = (Get-FileHash -LiteralPath "<build>/xbox_run.exe").Hash
py -3.12 tools/jobreg.py run --why "Verify Full Auto Gauntlet gameplay" --changed $buildHash -- py -3.12 targets/xbox360_ppc/port/tools/full_auto_gate.py --exe "<build>/xbox_run.exe" --image "<image>/image.bin" --data "<extracted disc>" --out "<evidence folder>" --report-project "<Full Auto integration folder>"
```

The gate runs idle and driving replays at 1280Ã—720 from separate empty save folders. It checks the title and front-end labels,
the first profile save, the Gauntlet HUD, the speed digits at vblank 6080, and the chase camera and picture after steering input.
Its exit code is zero only on PASS. Each run directory keeps the logs, screenshots, draw captures and structured verdict.
The evidence folder gets the latest `verdict.json`, and `--report-project` publishes the same result to `.work/onboard/boot.json`
for Game Monitor. The scripted route and screenshot fingerprints are for the English retail Full Auto M4 build.

### Runtime diagnostics

| Variable | What it does |
|---|---|
| `XB_GAME_DIR` | the extracted package, `game:` (`tools/stfs.py` extracts it; the XEX key stays out of the repo). A run with `--assets` sets it to setup's `data` folder beside `image.bin` |
| `XB_SAVE_DIR` | where saved content goes, default `save` beside the executable. A new folder tests the path a first run takes |
| `XB_NETPLAY=1` | enable the [XNet and XSession bridge](NETPLAY.md) before title startup. Offline launches keep the existing local profile |
| `XB_INPUT` | `gen_xbox.py` passes it as the base's `--input` script (`port/base/input.c`), by frame. Without it the pad is idle; a test run reads no real input |
| `XB_DUMP`, `XB_DUMP_EVERY`, `XB_DUMP_STAGES` | write the shown frame, and the textures each draw uses (at the frames `XB_DUMP_STAGES` lists, commas between), as BMP files |
| `XB_PROF` | every N microseconds each guest thread's instruction pointer, written to `<log>.prof` at the end for reading against `xbox_run.map` (`runtime/xb_prof.c`): where real-clock time goes |
| `XB_GPU_PAL`, `XB_DRAW_REUSE`, `XB_CALL_TABLE`, `XB_WW_PROTECT`, `XB_WW_HOT`, `XB_VC_RECYCLE`, `XB_HASH_WIDE`, `XB_HOST_OBJ_TLS` | exact speed switches, each on by default; `=0` turns one off (`docs/RUNTIME_TARGET.md`) |
| `XB_RING_BATCH=0` | map the constant ring once for each block of a draw, in place of once for all of them (`runtime/xb_gpu_ring.h`) |
| `XB_DRAW_CACHE` | an indexed draw whose arguments, layout and bytes are unchanged goes straight to its kept rows; `=0` gathers and hashes every draw. `XB_DRAW_CACHE_CHECK=1` makes every hit's key again and logs any that differ (`runtime/xb_d3d_draw_cache.h`) |
| `XB_WW_FRAME` | guest pages found written are collected once, after the frame's Swap; `=0` collects each at its first ask. `XB_HASH_KEPT_CHECK=1` hashes every kept answer again (`runtime/xb_mem_ww.h`) |
| `XB_RING_LARGE` | a 64 MB constant ring and a 32 MB vertex ring; `=0` 4 MB and 16 MB (`runtime/xb_gpu_ring.h`) |
| `XB_KEY_SHARE`, `XB_BEGIN_BYPASS`, `XB_QUAD_INDEX` | one conversion shared by a mesh's shadow, depth and colour passes; BeginVertices draws not kept; quads and fans drawn by index. `=0` turns one off (`runtime/xb_d3d_vconv_cache.h`, `runtime/xb_d3d_unique.h`) |
| `XB_CALL_FAST`, `XB_LIB_LUT` | the shorter guest call path and the library entries' lookup table; `=0` turns one off (`runtime/xb_call_fast.h`, `runtime/xb_d3d_entry.h`) |
| `XB_CHECK_UNITS=1` | for `gen_xbox.py build`, not a run: a check build, in an `--out` folder of its own. Generated files with a wait that makes no call (`tools/xb_check_units.py`) hand the serial turn on. Run it with `XB_SERIAL=1` and `--fixed-clock 1` |
| `XB_STALL_SECONDS=N` | a fixed-clock run stops, and names the thread and guest function, after N seconds (60) with no guest call. `0`: off |
| `XB_GEN_HOT=0` | for `gen_xbox.py build`, not a run: a game's `hot.txt` functions at `/O1` like the rest |
| `XB_CONTAINER_KEPT`, `XB_RESOLVE_KEEP`, `XB_CB_PARTS` | a shader's identity kept while its bytes are unwritten; a resolve notes the states it leaves; a replayed command copies only the argument blocks in use. `=0` turns one off; `XB_CONTAINER_KEPT=check` and `XB_CB_PARTS=check` compare each time, `XB_SET_FILTER_CHECK=1` checks the resolve (`runtime/xb_d3d_container.h`, `runtime/xb_gpu_resolve.h`, `runtime/xb_d3d_cb_record.h`) |
| `XB_SINGLE_PACER` | a game that waits for the vertical blank itself (`XB_VBLANK_CALLBACK`) is not held a second time in Swap; `=0` both waits (`runtime/xb_pace_single.h`) |
| `XB_TH_PRESENT` | Too Human: its frame limiter sees a frame that finished while it waited for the blank; `=0` the original order (`games/too_human/xb_native_present.c`) |
| `XB_GPU_SKIN` | a game with `XB_VPAL`: skinned meshes stay converted and their vertex shaders read the bones on the host GPU; `=0` converts them as before. `XB_GPU_SKIN_CHECK=1` compares what the shaders read with the old conversion, `XB_VPAL_WGEN=check` the kept palettes with guest memory (`runtime/xb_vpal.h`, `tools/shader_vpal.py`) |
| `XB_SPAN_MEMO` | a mesh drawn again in its first frame reads the vertices and indices its first draw sent; `=0` sends them every draw, `=check` hashes the bytes at every hit and logs any that differ (`runtime/xb_gpu_span.h`) |
| `XB_TEX_DIRTY` | a fetch slot unchanged since this frame's last draw keeps the texture it found; `=0` works every sampled slot out at every draw, `=check` does both and logs any that differ (`runtime/xb_d3d_texmemo.h`) |
| `XB_LWSYNC_FENCE=1`, `XB_GEN_GS=1`, `XB_GEN_OPT=O2` | for `gen_xbox.py build`, not a run: `lwsync` a locked instruction again, stack cookies in translated code again, and (an experiment) translated files up to 64 KB at `/O2`. A change of any compiles every file again (`tools/xb_build_flags.py`) |
| `XB_VMX_SCALAR=1`, `XB_VMX_CHECK=1` | the vector helpers by their scalar bodies, or both ways with the calls that differ counted per helper in the log (`../runtime/xv_simd.h`) |
| `XB_THREAD_POOL=0` | make each guest thread's host thread when the game asks, with none parked beforehand (`runtime/xb_imports_thread.h`) |
| `XB_LOG_FROM` | the frame the per-call log starts at |
| `XB_WATCH` | hex guest addresses of bytes, logged when they change |
| `XB_TRACE` | every call, for a hang or a crash in a function |
| `XB_MOVELOG=1` | Too Human only: trace player 1's movement while either delivered left-stick axis has magnitude at least 4096 |

Too Human's `movelog:` lines go to the run log. Match them by vertical blank (`vN`) and XInput packet.
`pad` records the signed axes delivered by xam#401. `project` records the consumer address, processed
and raw stick X/Y, movement yaw, and the returned world vector. `camera` records the cached view yaw
and the movement tween yaw after `UpdatePlayerCameraInfo`. `atan2` records the controller turn's Y/X
arguments and result in radians when that branch runs. `turn` records both camera yaws at turn entry
along with the pawn yaw, desired yaw and
world position at turn return. A valid displacement is measured from the previous sample for the same
pawn on that thread (`from_v`). The first sample after a release or a pawn change has `delta_valid=0`.
Rotator yaw fields use 65536 units per revolution. With the variable unset, startup leaves the normal
translated call table in place.

`port/games/<game>/boundary.json` is the library that is cut, `kept.json` beside it the pure arithmetic inside it that is translated anyway.
`OUT/reached.tsv` is the list of functions the run has reached with their verdicts. The runtime's `.h` files beside `xb_d3d.c`,
`xb_gpu.c` and `xb_imports.c` are parts of those files, included once, for the 400-line cap.
