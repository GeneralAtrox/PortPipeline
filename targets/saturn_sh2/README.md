# Target: saturn_sh2

Sega Saturn programs on the master SH-2 (Hitachi SH7604), big-endian. The Ghidra language is stock
`SuperH:BE:32:SH-2` and needs no install step. It is the Dreamcast target with the FPU removed and the byte order
and memory map changed. The record formats, the judge and the pipeline are shared.

## Saturn audio stems

Run `game.exe --list-audio-stems` for the JSON inventory before boot.
Repeat `--audio-stem ID=GAIN` or `--audio-stem ID=mute` to adjust sources.
The gain range is 0 through 2, with 1 at unity. For example,
`--audio-stem music=0.5 --audio-stem scsp_dsp=mute` halves CD music and
silences effect returns while leaving direct samples alone.

| Basic control | Source | What it changes |
| --- | --- | --- |
| `master` | All | Overall level before the device volume |
| `music` | `cdda` | Red Book CD music |
| `sfx` | `scsp_pcm` | Direct SCSP samples, including any sample-based music and speech |
| `sfx` | `scsp_dsp` | Reverb and other returns from the game's SCSP effects program |
| `voices` | Native movies | The complete premixed FILM soundtrack, including dialogue |

The Saturn driver does not tag samples by content. Effects take their own
sends before the direct sample gain. A game with no effects program has
silent returns. The host uses a private delay line, cleared on state load,
and keeps CD audio separate from the DSP's external inputs.

Play runs save explicit changes in `settings.txt` as `audio.stem.ID=value`.
CLI values override saved values. Listing, `--settings none`, headless and
fixed-clock checks leave the file alone. `--addons off` bypasses all gains
and the added DSP processing.

Use `--wav FILE` (alias `--audio-dump`) for the existing direct SCSP capture.
Use `--wav-mix FILE` for the combined SCSP samples, effects and CD tracks.
Both record 44.1 kHz stereo PCM before device volume. Only the last capture
option applies. Neither opens a device in a headless run. For example, use
`--headless --fixed-clock 1 --wav-mix cd.wav --audio-stem sfx=mute`
with normal boot and stop arguments to capture the CD music alone.

## Saturn display add-ons

Run `game.exe --list-addons` to see the registry before loading a disc.
`--addons off` always wins over individual switches and saved preferences.
Headless, fixed-clock, lockstep and online checks keep the registry off.
Replays follow their recorded add-on marks. A recording without marks leaves
both controls off. Use `--no-window --live-input off --audio off --record off`
for a windowless display test with explicit options.

* `--addon saturn_display=on|off` controls the frame shape. It defaults on
  during unscripted play. `--aspect auto` follows the host output. Choices
  include `4:3`, `16:9`, `16:10`, `21:9`, `32:9` and custom ratios such as
  `2.39:1`. The base accepts ratios from 0.2 to 10.
* `--addon saturn_resolution=on|off` controls scaling. An explicit
  `--internal-res`, `--output-res` or `--scaling` enables it unless disabled.
  Both sizes accept `auto`, `1x` through `4x`, and `WxH` from `64x48` to
  `16384x16384`, subject to device and memory limits. Output sets the
  starting window client size, constrained by the desktop. Its multiples
  use the kit's 320x224 reference. Auto keeps the host window choice.
* Internal multiples use the active Saturn video mode. Auto follows the
  output. A custom size describes the whole canvas, including bars.
  `--vdp1 gpu` draws eligible commands at the internal scale, at least
  the original detail. Software rendering keeps the retail dot grid.
  `--scaling sharp-bilinear` smooths texel transitions. `integer` uses point
  sampling and fits whole scanline multiples where possible. Overlay frames
  keep their alignment and marked menu panels use the base presenter.

The original 4:3 screen stays centred at every shape. Only scenes already
identified by the game's wide hook or widescreen configuration can draw more
world at the sides. The kit retains its limit of 256 extra dots on each
side. Fixed artwork and HUDs stay inside the original screen.

The Display menu offers both checkboxes, presets and custom values. Output
resolution applies at the next start. Live checkbox changes take effect on a
pad read. Example settings in `settings.txt` follow.

```ini
addon.saturn_display=on
aspect=16:9
addon.saturn_resolution=on
internal-res=2560x1440
output-res=1920x1080
scaling=sharp-bilinear
```

With the display controls enabled, `--shot` and `--dump-frames` use synchronous
presentation by default and capture the actual frame with overlays. Forcing
`--present-thread on` keeps the original pre-presentation capture. Retail
checks still dump the composed Saturn image. The tests in
`tools/test_sat_display.py` cover parsing, precedence, settings and menu picks.

## Getting code off a disc (read-only on the image)

```
python tools/satdisc.py info    <image>              # IP.BIN: title, product, first-read file and its load address
python tools/satdisc.py list    <image> [out.tsv]    # every file: size, LBA, path
python tools/satdisc.py scan    <image> [out.tsv]    # scores each file as SH-2 code (prologues, rts, 0x06... pointers)
python tools/satdisc.py extract <image> <new_dir> [--code | NAME ...]
```

It reads `.iso` (2048-byte sectors), raw Mode 1 `.bin` (2352) and `.cue`. `--code` extracts the first-read file and
every file the scan scores as code.

## Memory map

| range | what | in the oracle / runner |
|---|---|---|
| 0x06000000-0x060fffff | work RAM high (1 MB): the program, overlays, heap, stack | RAM; the image is loaded here |
| 0x00200000-0x002fffff | work RAM low (1 MB) | RAM, uninitialized (an input) |
| 0x26..., 0x202... | the cache-through view of the two RAM banks | folds to 0x06... / 0x002... |
| 0x05..., 0x25..., 0x00100000-0x001fffff, 0xfffffe00+ | VDP1/VDP2/SCU/SCSP/SMPC, on-chip registers | hardware: listed by the catalog |
| 0x060e0000-0x060e0fff | the scratch area the agents' C may use | |
| 0x060f0000-0x060fffff | the stack; r15 = 0x060fe000 at entry; return sentinel 0x060ff000 | |

The cache-through view folds only for the two RAM banks. A hardware address keeps its own view.

## Workspace convention: one image from 0x06000000

A Saturn game loads its code files (overlays) at fixed RAM addresses at run time. A workspace's binary is a work RAM
high image that starts at 0x06000000 and holds the files that are in memory together:

```
python tools/overlay_image.py image.bin --context <loader>@0x0600A000 FIELD.BIN@0x0602C000
```

It prints the project.json fields:
- `load_address` (always 0x06000000)
- `binary_sha256`
- `image_gaps`: the padding up to the first file. TcSetup makes it uninitialized, as it does the RAM past the image.
- `game_ranges`: the files to decompile. `--context` files are only there for their callees and globals.

Overlays that share a load address each need their own image and their own project. The judge (`core/compare.py`
via `judge_memory` in target.json) and the C runner both assume the image starts at 0x06000000.

## The SH-2 against the Dreamcast target

- **No FPU.** TcEmu (TcOracle's emulator) reads the missing FPU registers as 0 and drops writes to them, so the
  record formats are unchanged. `float_args` is empty. `tc_rt.h` has no float helpers. `fsca_table` stays true only
  because the shared runner and TcPrepare read the table file; the SH-2 never uses it.
- **Big-endian.** Guest memory accessors (`rd16/rd32/wr16/wr32`, `TcBase.getBE/putBE`, `TcInputs.genPut`) use the
  SH-2's byte order. Instruction words are read big-endian. The judge reads vector words with `>I`.
- **SR** is the SH-2's (M, Q, I3-0, S, T: mask 0x3f3). There is no MD/RB/BL/FD.
- **No store queues, no P4.** `TcCatalog.isSq` is false, and `tcrt_p4_logged` returns 0.
- **The SH-4 mirror rule is off** (`judge_memory.word_mirror` false): the judge treats a word as 0x0c... Ã¢â€°Â  0x8c...
  This judges more strictly than the Dreamcast does.
- **Agent prompt.** `agent_cpu` ("SH-2") replaces "SH-4" in TASK.md. `agent_reminders.md` replaces the SH-4
  reminders and covers MACH/MACL, addc/subc chains, div0/div1 steps, big-endian memory and the absence of an FPU.

## Ghidra's SH-2 language (stock 12.1.2, `superh.sinc`)

- `mac.l` and `mac.w` are marked `FIXME: review this instruction`. `mac.l` is a stub, and `mac.w` does not follow
  the manual's multiply-accumulate. Both are refused through `TcCatalog.SYS`, so a function
  that uses them falls into the **excluded tier** and is never served.
- `bsr` sets PR here. The Dreamcast language's `bsr` bug is not present.
- `mov.l Rm,@-Rn` with Rm = Rn (`mov.l r15,@-r15`) stores the decremented value here; the SH-2 stores the value from
  before the decrement (the kit's interpreter does too). The judged C follows the oracle; the port's build
  (`overlay.py --call-sites`, translate.py `hw_push`) follows the CPU. Until TcEmu models it, a judge of a function
  with this push compares against the oracle's value (Dragon Force FIELD0 06019248, 2026-11-24).
- Like the Dreamcast, `ldc`/`stc`/`trapa`/`sleep`/`rte` are system instructions and are excluded.

## Static catalogues and save states

For a fixed function list such as Robo Pit's, run the translator's
`tools/overlay.py` with `--bodies FILE --static-call-sites` for both the main
and extra catalogues. This marks return addresses while retaining the existing
function boundaries and tail dispatch. Discovered code and overlays still use
`--call-sites` for shared-frame branch analysis.

Regenerate both directories before running `gen_saturn.py`. A file in
`--extra` overrides the same address in `--tx`. A legacy hand translation
without return addresses can therefore prevent a whole call chain from
saving. In generated code, check for `sat_at` on returning calls and
`tc_call_sp(target, &a, r15)` in the compact helper. Test with a slot save
and load during gameplay. A scrub screenshot alone only verifies the
picture history. Check the two vblank numbers logged by `rewind: restored`
to measure how far guest execution actually moved.

## Counting instructions in the port's build (`overlay.py --count-steps`)

The kit's interpreter counts every SH-2 instruction it runs (`sat_steps`) and spins (`tc_spin`: interrupts, the other
CPU, the vertical blank) each time the count reaches a multiple of `SAT_STEP_Q`. It counts an instruction *after* it
runs and checks the count then; a branch's delay slot is counted after the branch, without a check. Code the port ran
interpreted before (Dragon Force's overlays) keeps that time when translated: AutoOnboard passes `--count-steps` for
overlays only, and the C carries `tc_steps(K, S);` points (port/saturn/sat.h).

- A point stands before every instruction that reaches the bus (loads, stores, `tas.b`, `mac`, the `@(r0,gbr)` forms,
  `lds.l`/`ldc.l`/`sts.l`/`stc.l`; not the pc-relative constants, which come from the code), before every label and
  every fall-through, and before every transfer. K is the instructions run since the last point; the access itself
  is not charged before it.
- `bt`/`bf` (no slot): the branch's own count goes in the point before it. A delayed branch with a register slot: one
  point after the slot, `tc_steps(p + 2, p + 2)`, S naming the slot's place. A slot that reaches the bus:
  `tc_steps(p + 1, 0)` before it and `tc_steps(1, 1)` after it.
- `tc_steps` adds K when the quantum's end is not reached; otherwise `sat_steps_slow` walks quantum by quantum, spins
  at each end except one that falls on the slot, and reads the count again after each spin (the other CPU counts
  too). So every bus access sees the count the interpreter would give it, and a spin falls between the same two
  accesses; the register-only instructions between them cannot tell the difference. The translator refuses
  `sleep` and `rte`. Port builds handle `trapa` as described below.
- Simplify never moves an expression that reads memory across a point (simplify.py `across_point`). The judged C has
  no points.
- Count overlays only. The image's own functions keep time by their calls and polls; translated with `--count-steps`
  they add a spin at each quantum on top, which is another clock. Dragon Force 2's image built that way differed from
  its standard build in 20,439 of 30,650 frames, with the nativiser on or off. nativise.py prints a note when it sees it.
- `--time-model calls` (sat_main.c) brings back the old model: `tc_steps` does nothing. `sat_steps_advance(n)` counts
  n steps from kit code, for a wait loop the kit skips.

## Port control flow

With `--call-sites`, the port translator emits a native `trapa #imm` for the
BIOS default software vectors. It tests the live vector and leaves SR and
PC + 2 on the guest stack below the unchanged SP. For a custom handler it
hands the interrupted registers and PC to the regular interpreter, which
handles the exception, RTE and continuation. A trap in a delay slot remains
illegal. The judge's instruction set is unchanged.

`sh2translate/portflow.py` follows masked pointer records across blocks,
including post-increment loads, stack saves and delay slots. It also follows
MOVA choices written to a PC-relative jump slot. A local dispatch switches
on the actual target captured before the delay slot. An unexpected target
resumes with the current frame. Unresolved shared-frame jumps still reject
the function. A referenced literal pool beginning with an illegal word
immediately after a call ends the body there.

To retain fixed-clock timing when adding formerly interpreted functions,
pass `--promote FILE` with `--call-sites --count-steps`. Supply the entire
entry set as usual, with the previously interpreted PCs in FILE, one hex
address per line. Use a fresh output directory. Pass its `c` directory to
`gen_saturn.py --tx` and `promoted` to `--overlay TAG=DIR@FILE@ADDR` with the
same image and base. Both groups are static C. The promoted group reads live
PC literals directly from RAM and retains the kit's timing for calls between
formerly interpreted functions.

## Structured layout (`sh2translate/cfgstruct.py`)

A function whose gotos the pattern rewrites (structure.py) do not all fit is laid out from its control flow graph:
`cfggraph.py` (blocks, graph, dominators), `cfgtree.py` (the statement tree), `cfglower.py` (jumps to break, continue,
copies, do-while(0), flag hops; render), `cfgsearch.py` (the cheapest layout), with `cfgstruct.structure_cfg` the entry.
The search tries at most `SEARCH_TRIES` layouts and stops once `lower()` has read `SEARCH_WORK` statements over them
(deterministic). Dragon Force II's 06036af8, a 383-block switch, read 63 million and took 120 s a search; every other
function of Robo Pit, Saturn Bomberman, Dragon Force (main image and 17 overlays) and Dragon Force II reads at most 3.3
million, and their C is byte-identical with the budget (2026-12-10). `tools/test_cfgsearch.py` checks it.

## Not supported

- **Low work RAM in the readable stage.** The readable stage runs (runtime_rd, readable_task.md,
  docs/READABLE_SATURN_GAMECUBE.md), but a function whose raw C or vectors touch the low bank (0x00200000) is
  refused with BE3: Windows keeps that range, so the readable build cannot map it at its own address.
- **Slave SH-2, SCU DSP, 68000 sound code.** Only the master SH-2's code is decompiled. Calls into the others are
  hardware accesses.

## Opt-in port nativisation

Generate the regular Saturn port units with port/tools/gen_saturn.py, using a
game.json without a legacy native setting. The target's nativiser takes those
units and writes a separate build input directory.

    py -3.12 targets/saturn_sh2/tools/nativise.py --gen build/gen --out build/gen-opt --nativise wait_poll,inline_mem,direct_call
    py -3.12 port/tools/build_saturn.py --gen build/gen-opt --exe build/game-opt.exe

The default and --nativise off copy the regular units byte for byte. Use
--nativise on to select every pass, or select one pass for an isolated replay.
Allocate a new output directory for each variant. Judge inputs and source
translations stay in their original directories.

- wait_poll reuses the kit's wait-loop analysis and sat_wait_pass. It skips
  only complete passes before the next instruction quantum or busy read poll.
- steps_block writes a straight run of counted code twice: once with its steps charged together and its accesses inline,
  for a run no quantum ends in, and once as translated. It needs tc_steps points, so a port with no counted overlay has
  0 sites.
- inline_mem selects literal work-RAM accesses and simple SH-2 stack accesses.
  Every fast access checks alignment and bank bounds. Reads preserve the read
  count and address history, and busy-read poll boundaries go through the
  ordinary accessor. Memory-mapped devices and cache-through reads use the
  ordinary bus path.
- direct_call binds literal stack-aware calls to a unique generated function
  table row. The kit still runs the ordinary call frame, hooks, guest timing,
  save points, and overlay guards. Duplicate addresses and interpreter
  override ranges use ordinary lookup. The runtime oracle also compares the
  bound rows it uses with ordinary lookup.

Before using a variant in a game build, compare it and each selected pass with
the off build at identical flags, fixed clock, replay input, and initial save.
Require complete frame coverage, byte-identical WAV and RAM snapshots, and an
in-step replay. Build at /W4 /WX and run the Saturn tests and the fast merge
check.

## Translating overlapping work RAM images

For programs that swap code at the same address, start with the resident
translation and a fresh gen_saturn.py output directory. Collect one list
of guest PCs per image, in hexadecimal, one per line. List function entries,
indirect targets and any computed jumps into the middle of a routine. Supply
one --overlay triplet per image before running nativise.py.

    python targets/saturn_sh2/translator/tools/overlay_blocks.py --gen raw --overlay first.bin 06060000 first.txt --overlay second.bin 06060000 second.txt
    python targets/saturn_sh2/tools/nativise.py --gen raw --out off --nativise off

The listed entries need not be complete. A function whose address only a literal pool
holds (a callback, a task, a call through a register) is followed too, in its own image
or in one that is in memory beside it; --no-pointers leaves those out.

The translator appends plain C units to sat_chunks.txt and emits a lookup
header. The runtime selects a block by PC and live opcode and checks each
following opcode before execution. PC-relative loads read current RAM.
DIV1 uses the function translator's division step with live Q, M and T.
Repeated single-bit shifts get an entry for each suffix, including
the continuation for a zero count. This covers computed shift helpers
whose branch target depends on the value in a register.
At a quantum boundary, both guarded blocks and the decoder use the
slave's bounded MINIT budget even before the first nested call. A slave
can acknowledge the signal, read a shared command and only then call
its handler. An unconditional switch during that sequence lets the
master overwrite the command. Explicit timer waits and exhausted budgets
still give the master its turn. The master keeps its normal spin timing.

After a scheduling turn inside a block the port checks the next word
again. A changed word returns to dispatch with the preceding step already
counted. Recompile the dispatcher and all block units together after a
change to sat_blocks.h. Regenerate older block units with overlay_blocks.py
before rebuilding this runtime.
An image can also supply blocks for a resident routine reached from an
overlay when its caller needs the full SH-2 context.
A changed word, an unsupported instruction or a missing entry can return
to the decoder. The guest performs the original disc transfers. Each image
must fit in one work RAM bank. Builds without a block header use the
ordinary interpreter path.

Use the same initial save, clock and inputs for both builds. Compare all
captured frames, RAM dumps, timing rows and audio. The interpreter summary
counts decoder entries and decoded instructions. The number of generated
instructions alone does not measure how often they execute.

## Testing external saves

Create a new internal backup image for a test run. The converter accepts
single-file Vmem BUP exports, 32 KiB internal RAM and its 64 KiB odd-byte
bus representation. It follows continuation blocks, including block lists
that span multiple blocks. It refuses duplicate names and existing output
paths. The source files stay unchanged.

    python targets/saturn_sh2/tools/sat_backup.py slot1.BUP slot2.BUP --out trial.bin
    python targets/saturn_sh2/tools/sat_backup.py internal.dat --out another.bin

Give the port an explicit `--save` path to a disposable copy, a separate
`--data-directory`, and `--headless --live-input off --record off`. The game
can rewrite its backup during boot. A successful BIOS Read proves data
transfer only. Verify the selected slot and resulting game state on screen.
Use the matching disc revision when the game checks its save version.

The [Saturn System Library User's Guide, BUP_Dir](https://antime.kapsi.fi/sega/files/ST-162-R1-092994.pdf#page=52)
specifies a negative match count when the directory table is too small.
A zero-slot probe therefore returns -1 for an existing unique name, even
with a null output address. Zero means the search found nothing.
