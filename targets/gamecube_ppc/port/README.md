# GameCube port kit

The GameCube's machine for the port base (`port/base`): the game's translated functions (`targets/gamecube_ppc/translator`)
run over guest memory and Flipper's registers, the GX command stream becomes host draws, and MusyX either runs as the
game's own translated code with its DSP command lists mixed on the host (`musyx: run`) or is cut at its API (`cut`).
The window, device, log, pads, pacing, menu, settings and play stats are the base's.

## The loop

```
py -3.12 tools/jobreg.py run --why "..." -- py -3.12 targets/gamecube_ppc/port/tools/gen_gc.py bringup \
    --ws WORKSPACE --out PORT_DIR/build --game-dir PORT_DIR --iso DISC.iso [--jobs 8] [--seconds 15] [--shot-frames N,..] [--input SCRIPT]
```

`bringup` is `translate` (every catalogue function, judge form, in `compile_all.py`'s bounded workers), `port` (the port
form and `gen/tables.c`), `build` (MSVC, x64, on the base; `gc_run.exe`) and `run` (headless, bounded by `--seconds`).
Each step can run alone with the same options. `translate` regenerates functions when their bodies or the return-kind
analysis changes. `PORT_DIR` is the game's own folder, outside PortPipeline. Its
`game.json` holds what the kit knows of the game by address (`id`, `name`, `libraries.musyx`, `musyx`: `cut` or `run`).

The DVD reader accepts raw ISO and GameCube CISO. The port's translation uses register arguments inferred from the
executable, keeping live arguments for native indirect calls. Oracle jobs still use their harness signatures.
The port build compiles the kit's runtime with `/W4 /WX`.

### Save states

File > Save state and Load state and F5 / F8 use the shared slots on
supported x64 play runs. A request waits for an XFB boundary outside a
card write. Save states are separate from the memory card.

The most recent save keeps its own full machine checkpoint, independent of
the rewind ring. Its continuation and GPU resources stay in this process.
Disk saves contain the controller words and clock observations needed to
reconstruct the suspended game from boot. A cold load takes time proportional
to the recorded session. It verifies MEM1 and ARAM before continuing and
returns to the previous checkpoint on a mismatch. Use the same disc,
add-ons, clock mode and starting card contents. Replay suppresses audio
output and card writes. The input log is bounded at 512 MiB.

For the five-second F5 / F8 test, use the rewind command below with
`--gc-rewind-test 'slot:1950->1800'` and an isolated data directory.
It saves once and loads twice, checking the same images, PCM and RAM as
rewind. In another process, `--fixed-clock 1 --state-load 1:1` reads
the resulting slot. For a real-time pair, use `--state-save 600:1` on
the first run and `--state-load 1:1` on the second without fixed clock.

### In-process rewind

On x64 Windows, gameplay rewind starts off. **Settings > Game > Gameplay
Rewind** offers Off, 15 s, 30 s, 1 min, 2 min and 5 min. The saved setting
is `rewind-seconds=0/15/30/60/120/300`. The old `rewind-60s=on/off`
still selects a minute or Off. Use `--rewind-seconds 60` for one run. Switching it
off frees the gameplay ring and its 40 MiB RAM mirror. Manual save states
and visual scrubbing remain available.

The kit captures every 60 VI retraces. It keeps one-second restart points
for the last 15 seconds and two-second points for older history when space
permits. Scrub shows the available range and selects a retained point at or
before the chosen frame. Backspace requests a point at least five seconds ago.
The combined RAM and GPU limits are 1.25, 1.5, 2, 3 and 4 GiB respectively.
They include the mirror, reverse page deltas, devices, stacks and graphics
storage. Shared GPU textures are charged to every checkpoint that pins them.
Large targets thin interior restarts first while retaining the undo chain.
`DP_REWIND_MB` (64 to 1024) overrides the budget and opts in if there is no
saved preference. The window can shrink if two restarts and the deltas
between them cannot fit. No disk cache is created. Visual history uses a
separate maximum of 601 thumbnails at 10, 5 or 2 samples per second.
If Windows write tracking fails, the same deltas come from page comparisons.
The guest and parked fiber stacks stay in this process. Native EFB, depth,
presentation and display surfaces stay on the GPU. RAM texture decodes
are discarded on restore. Card mounts and writes invalidate the history.

With Base rewind support, normal play registers the provider at startup.
Replay, fixed clock, lockstep, online play, ASan and hardware shadow stacks
disable it. The game-thread API in `runtime/gc_rewind.h` accepts a step of
one second through the selected duration. A successful restore returns on the saved stack.
A step without enough history returns zero.

For an automated round trip, add the following to a headless Skies run
with an isolated save directory and recording enabled.

```powershell
--input START@1400+6 --live-input off --gc-rewind-test '1950->1800'
```

This runs a deterministic guest work clock, rewinds twice and exits.
Endpoint PNGs and three recordings are written beside the log. It checks
all 151 RGBA frames per pass, cumulative PCM hashes and both endpoint RAM
hashes. With the Base session cursor it also compares the recordings
byte for byte and exercises the Base five-second command or Scrub seek on the second pass.
For a full minute use `--gc-rewind-test '1950->150'` to compare 1,801 frames
per pass. Proof requests use 30-XFB boundaries for repeatable frame numbers.
For a wall-clock queue check, set `SDL_AUDIO_DRIVER=dummy` and prefix
the interval with `live:`. Only the restored frame and RAM must match
in that mode. Check the final AI report for device gaps, drops and resyncs.

### Display add-ons

Every GameCube port registers three live Display add-ons. Run `--list-addons` to
see them alongside any supplements provided by the game.

| Display menu | CLI example | settings.txt example | Play default |
|---|---|---|---|
| Hor+ widescreen and Aspect ratio | `--aspect 2.39:1` | `aspect=2.39:1` | `addon.gc_widescreen=on`, auto |
| High resolution EFB and Internal resolution | `--internal-res 1920x1080` | `internal-res=1920x1080` | 1x, `addon.gc_hires_efb=off` |
| Enable MSAA and MSAA | `--msaa 2x` | `msaa=2x` | 1x, `addon.gc_msaa=off` |

**Aspect ratio** accepts `auto` (match window), `4:3`, `16:9`, `16:10`, `21:9`,
`32:9` and custom `W:H` ratios within the base's 0.2 to 10 range. The original
`fit` spelling also works. Wider frames show more horizontal perspective
geometry. Orthographic views and their scissors stay on a centred 4:3 canvas.
Uniform full-screen orthographic tints cover the scene when every enabled
texture is a solid colour, including alpha, or the draw uses no textures.
Untextured tints at the perspective near plane also span without depth writes.
Narrower frames retain the 4:3 picture with bars. Fixed aspect choices fit
inside the window. Game-side culling and full-screen effects may require
a game supplement. A supplement can register `gx_span_add` to let selected
orthographic composites cover the whole frame without owning the projection.

**Internal resolution** accepts `auto` (window pixels), `1x`, `2x`, `3x`, `4x`,
or an exact `WxH` display EFB with each dimension from 1 to 16384. Scale
presets multiply 640x528 and add horizontal pixels for Hor+. Exact sizes
use independent horizontal and vertical scales and leave the aspect choice
alone. The game may copy only part of that EFB to the screen. Choose
**Custom...** in either submenu to enter a value. **MSAA** accepts `1x`,
`2x` and `4x`. Bare numbers and the old `--efb-scale` option still work.

Choosing a quality enables it, and 1x disables it. The independent switches
can disable a saved quality without losing the value. Enabling by name
without a saved value selects 2x resolution or 4x MSAA. Explicit command
line choices override settings. `--addons off` always takes priority.
Allocation failures are logged and fall back to a single sample, then
progressively smaller dimensions.

For screenshots use `--headless --no-dialog --size 1920x1080 --shot-frames N`
with `--aspect 4:3 --addons off` for the control and
`--aspect 16:9 --internal-res 1920x1080 --msaa 4` for Hor+. The log reports
the allocated display EFB and sample count. Ordinary checks, hashes,
lockstep and session playback keep native rendering. The extra display pass
mirrors GPU texture copies. Guest CPU colour and depth peeks, tile encoding
and dirty-tile tracking always use the single-sample 640x528 EFB.

Run `python targets/gamecube_ppc/tests/test_display_efb.py` through the job
registry for a disc-free WARP test. It checks projection and span ownership,
fractional copies, sample changes, colour and depth reads and dirty tiles.

### Reference XFB output

For native-resolution comparisons with Dolphin Software Renderer, use the same disc and inputs,
a 640x480 target and raw XFB frame dumps. Set `GC_XFB_COPY=1` and turn off Dolphin's
`DisableCopyFilter` override to keep the game's vertical filter. For Dolphin profiles that remove
deflicker, use `GC_XFB_COPY=chroma`. Both modes apply the GameCube's BT.601 conversion and share
chroma between horizontal pixel pairs. Ordinary RGB play and both reference modes decode guest memory
mipmaps with the requested minification, LOD bounds and bias. GpuPack records every required
level. Frame captures report the mip count, hash the full chain, and include the eleven raw
BP words E8 through F2 in `gx_fog_bp` for each draw. Recapture older packs before
using them to judge minified textures. The display test checks a red/blue pair against known
bytes, the last tile of a mip chain, sampler settings and cache invalidation.

This is an explicit diagnostic setting independent of add-ons. Leave it unset for existing RGB goldens.
Only native, unscaled XFB rectangles use the conversion. It assumes unity gamma and clamps at the
copy rectangle. It does not emulate VI timing, field interlacing or the contents of XFB RAM.

### In-scene display effects

A live add-on can call `gx_scene_add(owner, select)` once for a group of effects.
The selector sees the first enabled texture key and the original projected primitive.
Return a zeroed `GxScenePass` to leave the draw alone. Its optional `insert` callback
runs after a batch flush with the display colour and depth targets available.
Bind only those targets and scale the viewport with `gx_display_rect`. The kit
rebinds the GX pipeline for the next draw. The optional `edit` callback receives
the display copy of the expanded triangle list before widescreen projection.
It must preserve the vertex count. Both paths leave native EFB reads intact.

At 1x the first selected draw copies the native targets. Subsequent display texture
copies within that frame include the effect. Earlier copies retain their native
views. Test colours after any multipass composites as well as at higher resolutions.
Gate registration on `gc_display_available()` and call `gx_display_remove(owner)`
on disable, including after a partially successful initialization.

### Input add-ons

Use `gc_stick_add(owner, callback)` to transform player one's main stick after host actions are
resolved and before SI encodes the signed axes. Right and down are positive. A single owner may
register at a time. Release it with `gc_hook_remove(owner)` and clear any latched state on reset.

A separate `gc_confirm_add(owner, callback)` can request the A button for one
controller sample by returning nonzero. Gate it on a known game state and cancel
pending input on reset. Recorded SI words already contain the result. Remove the
callback with `gc_hook_remove(owner)`.

To open a game-specific overlay, set `"game_menu": true` in the external
`game.json` and implement the base's `game_menu_extra` in the game registry
or an add-on source. Menu callbacks can run on the window thread. Queue
the request and consume it on the game thread with `gc_panel_add(owner, fn)`.
The callback gets player one's mapped `GC_PAD_*` bits before input assists.
Return nonzero while the panel owns input and until the dismiss button
is released. The game then receives neutral buttons, sticks and triggers.
Rendering still needs its own overlay registration. One panel can own
the pad at a time. `gc_hook_remove(owner)` releases both registrations.
For headless checks, use `--menu-pick "15:Game>Entry"` and scripted pad input.

A source-only supplement can live under
`Integrations/GameCube/<game>/port/addons/<slug>/` in the checkout. Put the `const PortAddon`
named after the folder in `addon.c` and pin `game_id` and the workspace binary's `sha256` in
`addon.json`. The build registers it alongside the external game registry for that revision.
A game-local copy takes precedence and uses the game's own registry. Lua maps use the workspace
binary selected by the translator, including linked DOLs. The design extractor hashes the DOL
through its last initialized section, excluding trailing file padding.

### Post-XFB overlays

Use `gc_display_available` as the availability check for optional display effects. It allows explicit headless
screenshots and keeps hash dumps, lockstep and unmarked check runs native. Register an overlay during add-on
initialization with `gx_overlay_register(owner, draw, skip, ctx)`. Release it with `gx_display_remove(owner)`
before freeing the context. The original `gx_overlay_add` remains available for one simple callback.

* The draw callback runs after the XFB blit and SSAA resolve, before PNG capture and presentation. It receives
  the D3D11 device, immediate context, frame RTV, centred screen rectangle in pixels (x, y, width, height)
  and the owner context. Draw under the existing graphics lock and leave the pipeline ready for the next
  callback. Registration order determines layer order. Change registrations only between frames.
* One owner may supply a skip predicate. It sees each draw's first enabled texture key (the cache hash of the
  image and palette, zero for absent textures and EFB copies), clip-space vertices and count. Use the geometry
  and current GX state to qualify the key. Return true only when the replacement is ready. Adjacent draws
  with different skip results are flushed separately. The native EFB still receives every draw.
* At native scale, the first skipped draw snapshots colour and depth into a presentation target. Frames with
  no skipped draw use the native blit directly. Scaled and multisampled runs filter the existing display pass.

The builder compiles add-on `.c` files as C11 and host-only `.cpp` files as C++20, both with `/W4 /WX`.
Keep a C entry point and use C linkage at the boundary. An optional `cpp.json` beside a C++ file can list
`include` directories and `dependencies` files relative to its folder. These include directories apply only
to that folder's C++ units. List external sources and headers so incremental builds notice edits to them.

### Optional Nativiser passes

The `translate` step always writes the plain translator output in `OUT/tx`. The `port` and `bringup` steps
default to `--nativise off`. Use `--nativise inline_mem`, `--nativise direct_call`, or
`--nativise inline_mem,direct_call` to change the generated port form in `OUT/gen`. Passing the switch to
`build` regenerates the port form, and `run` with the switch builds it before launching.

- `inline_mem` inlines aligned cached and uncached MEM1 accesses. The existing helpers handle all other
  addresses, watched stores, and pages tracked by EFB copy write-back.
- `direct_call` binds constant calls to known main-DOL thunks. The call boundary still updates the guest's
  registers, interrupt polling, and call trace. Host roles and runtime-selected targets use normal dispatch.
- Adjacent-draw batching and D3D11 state diffing default to on (`GC_GX_BATCH=1`). `GC_GX_BATCH=0` selects the
  reference submission path. The batched path also waits for a complete FIFO command before parsing its payload.

Use `port/tools/replay_compare.py` with `gc_run.exe` builds to compare every presented frame and the WAV
over the same input recording. The kit's fixed clock advances from guest work, and the regular clock stays
available for performance runs. Add `--play-summary on` when timing a headless replay.

Set `"rels": "all"` in the game's `game.json` and stage a fresh workspace with `gc_port_rels.py` to
translate all its RELs, including PRS-packed modules. Use `--main-workspace` with a known-good DOL catalogue to
retain its function boundaries and supplement it with new entries from REL analysis. The live OS module table
resolves each loaded overlay by module ID and, for
variants sharing an ID, by executable section index and size. After OSUnlink, a pending destructor can
still run while the code remains in MEM1. The runtime checks the module ID, section table and complete
relocated code section against the image observed during linked execution before resolving such calls.

For a disc that starts with a loader, set `"boot_dol": "/path/to/game.dol"` in `game.json` to start a
standalone disc executable directly. Stage it with the commands below, using the loader's original project
and a fresh workspace and build folder. RELs are optional. Staging checks the original DOL and disc ID,
then derives ranges and registers from the selected file. Boot checks that file's SHA-256 against the
workspace before loading it. This supplies the usual IPL state, without executing the loader or passing
any loader-specific arguments. Omit `boot_dol` for the disc header's normal boot executable.

For a game that loads REL modules, list their disc paths in `game.json`'s `rels` array (a member of a Yaz0 or RARC archive as
`/ARCHIVE.arc:folder/x.rel`, or `"all"` for every REL on the disc) and stage a workspace with the
selected modules linked into its DOL.

```powershell
py -3.12 targets/gamecube_ppc/port/tools/gc_port_rels.py --project WORKSPACE/project.json --game PORT_DIR/game.json --iso DISC.ciso --out REL_WORKSPACE
py -3.12 tools/jobreg.py run --why "Catalogue the port's REL functions" -- py -3.12 decomp.py --project REL_WORKSPACE setup
```

Use `REL_WORKSPACE` as `--ws` for bringup. At runtime the translated OS still links the modules from disc. The port
uses the OS section table to resolve translated addresses and dispatch calls into the live modules.
For games using the AX DSP, `"dsp": "ax"` enables the AX task handshake. JAudio's own microcode is `"dsp": "zelda"`.

## The port form (`tools/gc_port_form.py`)

The translator's judge form starts every function on the same stack pointer and folds it into literal addresses. The
port form rewrites those literals relative to the function's entry stack pointer, which its thunk `gx_ADDR` takes from
the kit's running `gc_sp` and lowers by the function's own frame (its `stwu r1,-N(r1)`). The stack starts where the
boot code puts it (`__init_registers`' `lis r1` / `ori r1`). When the translator gets a port form of its own (as the
Xbox 360 one's `Facts.port`), this rewrite goes.

The judge form reads the time base as a constant, so the SDK's time-base functions are host roles instead: the 64-bit
read, the 32-bit read and the short spin, found by their instruction shape (`time_role`). MWCC's 64-bit runtime helpers (`__div2u` .. `__shr2i`) are host roles too (`helper_role`):
their result's low word is r4, and the translator's return kinds stop at 32 bits, so a translated helper loses it.

## Parts

| File | What |
|---|---|
| `runtime/gc_port.h` | what the generated C includes: `tc_rt.h`, `gc_sp`, the thunk and table shapes |
| `runtime/gc.h` | the kit's own interface |
| `runtime/gc_mem.c` | MEM1 (and its uncached and physical views), the locked cache, ARAM; `rd*`/`wr*`; the EFB window (0xc8000000: peeks read back, pokes dropped); a CPU read by a physical MEM1 address reads it (as Dolphin without the MMU; counted); any other fault stops the run |
| `runtime/gc_mem_pages.c` | which 4 KB pages of MEM1 changed since a reader last looked: every writer marks its page, so unchanged textures are not hashed again (`GC_PAGE_CHECK=1` hashes them anyway and stops on a difference) |
| `runtime/gc_call.c` | `tc_call`: one table slot per text word, thunk or role, the last call's r3/r4/f1 (as the callee found them unless it or its calls replace them), call stack and trace |
| `runtime/gc_irq.c` | MSR[EE] (OSDisable/Enable/RestoreInterrupts as roles), PI causes taken at calls and in spins into the OS's own handlers (found from the exception stubs at 0x80003000), the decrementer (PPCMtdec/PPCMfdec), `gc_spin`; a device's completion raised a little later, dropped if the device is acknowledged or masked first |
| `runtime/gc_thread.c` | the OS's threads as host fibers: OSSaveContext (wrapped role) binds a context to its fiber, OSLoadContext (role) returns from an interrupt, resumes another fiber or starts a new thread |
| `tools/gc_callbacks.py` | jump-table cases outside every body (given to the function that switches) and functions named only by pointer (callbacks) found in the code gaps; `gen_gc.py` adds both to an overlay workspace in OUT/ws, and translates again a function whose body changed |
| `runtime/gc_hw.c` | Flipper's registers: a plain store first, PI/CP answers, dispatch to the devices, interrupt causes counted |
| `runtime/gc_vi.c` | VI: the beam position and display interrupts from the time base (NTSC), the frame buffer address |
| `runtime/gc_dvd.c` | the disc image, DI commands (read, inquiry, ...) completed at once, the IPL's and apploader's boot |
| `runtime/gc_si.c` | SI: port 1 a standard controller from the base's pad (`host_pads_read` once a frame: keyboard, gamepads, `--input`), polled at each retrace as SIPOLL asks (RDST, RDSTINT); ports 2 to 4 empty |
| `runtime/gc_exi.c` | EXI registers, Slot A flash commands and IPL SRAM with the card's flash ID |
| `runtime/gc_card.c` | Slot A backing. `--card IMAGE` mounts a 59-block `.raw` or `.gcp` image or imports a comma-separated list of `.gci` files. Use `--save-dir DIR` to persist guest writes to `DIR/MemoryCardA.raw`. |
| `runtime/gc_dsp.c` | DSP mailboxes speaking the SDK's task protocol (boot greeting, DSP_INIT, MusyX frames then DSP_RESUME), ARAM DMA (the address registers' 10 high bits and 32-byte units), the audio DMA's registers, AI's sample counter |
| `runtime/gc_dsp_zelda.c`, `gc_dsp_zelda_mix.c` | JAudio's default GC DSP mailbox protocol, AFC and PCM in ARAM, PCM streams in MEM1, pitch and stereo volume ramps. JAudio interleaves the planar output for AI DMA. The front stereo mix omits reverb returns and rear speakers. |
| `runtime/gc_musyx_dsp.c` | MusyX's microcode at the level of its command lists: voices (DSP ADPCM, PCM16, PCM8 from ARAM, loops and streams, 4-point resampling, envelope, nine sends, sub-frame updates), studios, aux buses, the final mix into the AI buffer |
| `runtime/gc_ai.c` | the audio DMA played on the time base: each block group into the base's sound output (none headless), `GC_WAV`, AID; a block waits for the last AID to be taken and, with MusyX, for the frame it mixes |
| `runtime/gc_os.c` | the boot block in low memory, the time base (40.5 MHz from the host's counter), the host roles (time base, 64-bit helpers) |
| `runtime/gc_gx_fifo.c` | the write-gather pipe: decode linked GX writes, record unlinked writes into guest display lists, track PI and CP FIFO pointers; `gc_gx_dlcache.c` keeps where an unchanged list's commands start |
| `runtime/gc_gx_state.c` | CP, XF and BP state; vertex sizes; indexed XF loads; draw-done, tokens; the TEV colour and konstant registers |
| `runtime/gc_gx_vtx.c` | a draw's vertices from the descriptor and attribute tables: direct and 8/16-bit indexed, every component and colour format |
| `runtime/gc_gx_xf.c`, `gc_gx_xf_gpu.c`, `gc_gx_xf_table.c`, `gc_gx_xf_cull.c` | `--gx-xf gpu` (default) transforms the native EFB and display mirror in the vertex shader. Each draw's matrices, lights and registers are rows of a table, so draws that differ only in those share one D3D draw. Draws outside both pictures are dropped, and the display draws wait in the display pass, as with CPU XF. A host without `MapNoOverwriteOnDynamicBufferSRV` uses CPU XF. Use `--gx-xf cpu` for comparison. Capture, vertex observers, sprite edits, line expansion and unsupported XF modes use CPU vertices. |
| `runtime/gc_gx_tex.c` | texture formats into RGBA8 (I4, I8, IA4, IA8, RGB565, RGB5A3, RGBA8, C4, C8, C14X2, CMPR); TLUT loads into TMEM |
| `runtime/gc_gx_texcache.c` | the textures each map names, kept by address, format, size and palette bytes, checked against memory once a frame if their pages were written; samplers; EFB copies kept as textures |
| `runtime/gc_gx_texstore.c` | the table of decoded textures (8192, the least recently drawn given up first) and the pooled surfaces they and the EFB copies are drawn from |
| `runtime/gc_gx_tev.c` | TEV as one generic pixel shader over the stages' BP words: inputs, compare modes, swap tables, konstants, alpha test |
| `runtime/gc_gx_d3d.c` | draws on the base's Direct3D 11 device into a 640x528 EFB: viewport, scissor, face culling, depth and blend modes; `gc_gx_shader.c` the TEV entries, `gc_gx_submit.c` batches, `gc_gx_pass.c` the display EFB's passes |
| `runtime/gc_gx_efb.c` | EFB copies: to the XFB the frame (scaled into the base's frame target, shown, the frame's work ends), to a texture a GPU copy; clears |
| `runtime/gc_gx_shot.c` | `--shot-frames N,N,...`: frames as `shots/frame_NNNN.png` beside the log, with how much is not black; `console_capture_bmp` |
| `runtime/gc_gx_trace.c` | `GC_GX_TRACE=N`: frame N's draws logged with their state and its EFB copies in place (debugging) |
| `runtime/gc_snd.c` | `musyx: cut`: MusyX's entries (from outside its range) as host roles that answer 0 and log |
| `runtime/gc_main.c`, `console_gc.c` | `port_main`: boot, entry, watchdog, the run's report; the base's console interface |
| `tools/gc_native_c.py` | `PORT_DIR/native_c/manifest.json` (its keys are listed at the top of the tool): the game's own C compiled in the place of the functions it lists, as their rows of the call table and the targets of direct calls. Their translated C is not generated and no hook is used, so an add-on can still hook them. On when the manifest is there, `--native-c off` builds all of it translated |

## The run's log

`run --shot-frames 100,250` saves those frames (copies to the XFB, from 1) as `OUT/shots/frame_NNNN.png` and logs each
one's share of pixels that are not black; `run --input START@1400+6,A@2150+6` presses buttons at those frames (the base's
script, `[Pn.]NAME@FRAME[+FRAMES]`). `GC_WAV=PATH` writes the audio played as a WAV file (the log's `ai:` line gives its
level either way). Debugging runs: `GC_GX_TRACE=N` (frame N's draws and state; `GC_GX_TRACE_FROM=K` logs draws from K in
full again), `GC_GX_TEXDUMP=1`
(decoded textures as PNGs in `shots`), `GC_XF_WATCH=ADDR` (XF writes to one word with the call stack), `GC_GX_FRAMES=1`
(every frame's draw count), `GC_CALL_WATCH=ADDR[,ADDR..]` (each call's arguments and result; `GC_CALL_WATCH_N`,
`GC_CALL_WATCH_DUMP=N` or `*N`, `GC_CALL_WATCH_FROM=FRAME`), `GC_WATCH_FROM=FRAME` (the memory watch from that frame).
Delete what they write.

`OUT/run.log` ends with `STOP` (`missing_function`, `fault`, `timeout`, ...), the call stack and the last calls, the
functions touched (`run.log.touched` lists them), the most-read hardware registers (a poll the run sits in shows
there), the interrupt causes raised (and any line the storm guard masked, with DSPCSR and SICSR), the DVD reads, the
GX pipe's commands and draws, and sound: `dsp:` (mails, MusyX frames, ARAM DMAs), `musyx dsp:` (voices, voice and out
peaks) and `ai:` (blocks played, the share not silent, peak, RMS), or with `cut` the MusyX entries called.

## Not here yet

- **A 64-bit return kind in the translator.** Any function returning r3:r4 other than the helpers above (the SDK's own
  are time-base roles) still loses r4; the translator's `frames.generic_ret` needs a `u64` kind.
- **Exact GX.** The logos, the 3D intro, the title, the menus, the story scenes and battles draw right; logic ops are
  blending (exact for 0 and 255 operands, as Skies' story composite uses them). Lines and line strips expand
  to two triangles per segment using BP 0x22 and the viewport. Remaining gaps include line texture offsets,
  points, indirect textures, TMEM-preloaded textures, the bounding box, z-textures, depth copies (kept as colour; other copy
  formats are a view applied when the copy is sampled), copies written back to guest memory, and TEV's integer
  arithmetic (floats here). The blend rule is Dolphin's (`BlendingState::Generate`): destination alpha in an EFB without
  alpha reads as 1, subtract only with blending on.
- **Exact MusyX.** Resampling is Catmull-Rom, not the microcode's polyphase filter; ITD, HRTF and the FIR are not done.
- **Saves.** Slot A is available. Slot B remains empty.
- **The launcher path.** `console_check_image` refuses until the kit installs from a disc.

## Port-form rewrites (gc_port_form.py)

- OS roles by exact instruction shape (`os_role`): interrupt switches, decrementer, OSSaveContext, OSLoadContext.
- Negated stack literals: an indexed stack address the judge form folded to `i - 0x7e80XXXXu` is rebased like the plain ones
  (Skies' script evaluator 801f6120 kept its operand stack there).
- A generic function typed u32 whose return the translator could not settle (r3 and f1 both written) reports f1 at exit
  (`tc_xrf(1u, f1)`, translator `frames.exit_f1`); its thunk hands both back (kind 4).
- An empty loop that waits on memory (`do {} while (rd..)` or `while (rd..) {}`) gets `gc_spin()`: interrupts are taken there.
- A thunk's frame comes from the translated back-chain store (`wr32(tc_spe - N, tc_spe)`), not only the DOL scan, which missed some.

## GX frame capture and replay

Pass `--fcap-pack DIR:FRAME` to `gc_run.exe` for a normalized capture of the
one-based XFB frame. Set `GC_WRITE_GPUPACK=DIR` to record its FIFO input and the
MEM1 pages GX reads. Set `GC_GPUPACK_FRAME` to select an XFB frame (default 1).
The pack includes the preceding EFB, depth, TMEM, and cached EFB textures when
they exist. Its `stream.bin` starts with raw, big-endian GX register writes.
Each blob's optional `fifo_offset` is the byte position at which to apply it
(default 0). Multiple updates to an address are applied in manifest order.

Run these commands from the repository root with the configured x64 MSVC tools.

```powershell
py -3.12 targets/gamecube_ppc/port/tools/gc_gpu_oracle.py build --exe build/gc_gpu_replay.exe
py -3.12 targets/gamecube_ppc/port/tools/gc_gpu_oracle.py import-dff capture.dff build/gc-pack --frame 0
build/gc_gpu_replay.exe --pack build/gc-pack --out build/gc-candidate --warp
```

The DFF importer accepts GameCube recordings in versions 2 through 6. Its
frame index is zero-based. Earlier frames warm up the GX state before capture.
A DFF starts with registers and texture memory, so EFB contents from before
the start of the recording cannot be recovered. The runner's `--max-draw N`
stops after draw attempt N, including attempts in display lists, and captures
the resulting EFB. The shared `port/tools/gpu_oracle.py replay` compares the
output with a reference capture and can use those prefixes to bisect a mismatch.
Use the GameCube oracle's `synthetic SCENE --pack DIR --ref DIR` subcommand to
generate a FIFO and its independent reference capture.
