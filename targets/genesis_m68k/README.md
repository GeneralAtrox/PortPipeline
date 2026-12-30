# Genesis 68000

This target reuses the instruction emitter in tools/m68k_translate.py. The shared Saturn
CPU supplies ALU helpers and interpreter fallback. The Genesis runner owns scheduling,
interrupts, the cartridge bus, controller and VDP. Only traced ROM sites with
a checked 68000 length enter the compiled switch. Native builds also handle absolute long JMP in
writable RAM, checking the opcode and reading its current destination on each visit.
Other RAM instructions and unobserved ROM sites use the interpreter. This target runs
outside the function judge.

Use a private empty build directory from an x64 MSVC developer prompt. Python 3.12,
Capstone 5.0.9 and Unicorn 2.1.4 were used. Set G to this target directory and CARTS to
the supplied corpus directory. Run heavy work on the compute host through jobreg.
The generated include, binaries, snapshots and traces belong outside source control.
Builds share an include filename, so run sequentially in a directory.

    py -3.12 "%G%\translate.py" "%CARTS%" >survey.jsonl
    py -3.12 "%G%\stats.py" survey.jsonl
    py -3.12 "%G%\equivalence.py"
    py -3.12 "%G%\regions.py" "%CARTS%"
    py -3.12 "%G%\retail.py" "%CARTS%"

For one build use build.py ROM PREFIX USA --frames 3600 (or Europe or Japan).
Run PREFIXplay.exe with that same ROM. Enter is Start, arrows move and Z/X/C are
A/B/C. The interactive preview uses a fixed 4:3 viewport. Headless snapshots contain
64 KiB VRAM, 128 bytes CRAM, 32 VDP registers and 320 by 224 BGRX pixels.

## Timing and native builds

Both build.py and build_host.py accept `--nativise off` (standalone default), `--nativise on` (play default)
or a comma-separated subset of `dead_timing,inline_mem,counted_loops,leaf_cycles,wait_loops`.
Record fresh traces after changing timing. Keep each build in a private output
directory. The build compiles clock_table.c there to get the same opcode costs
as the interpreter, then writes gen_sources.txt, gen_dispatch.c and gen_NN.c.
Every traced instruction has its own entry for interrupts and interior jumps.
Fast paths check mapper limits and the next CPU event before running a block.

The Genesis adapter supplies memory effects and poll deadlines to
port/tools/nativiser_timing.py. It guards direct memory accesses, publishes
pending cycles before a device access and returns to dispatch after a dynamic
device store. Counted loops only hoist clocks for whole taken iterations.
Polls execute once before skipping complete iterations up to the earliest
device transition or CPU event. Audio advances once per line. Z80 and YM2612
accesses remain timing barriers. Individual Z80 bus steals are not modeled.

The 552-cartridge replay improved exact nonflat consensus by 1,082 samples
overall but lost 64 previously exact samples. The checks at
64-start tick 359 and 289-start tick 419 stayed exact. Sonic 3 USA reached
gameplay at 1037 and Competition at 1293, one tick early for Competition.
The 89-route replay matched between the interpreter and both native modes.
These results describe the tested traces. Unobserved code may still fall back.

To run the standalone device checks in another empty MSVC build directory,

    echo static int translated(void) { return 0; } > generated.inc
    cl /nologo /std:c11 /W4 /WX /O2 /D_CRT_SECURE_NO_WARNINGS /DEXPECTED=0 /I. "%G%\timing_test.c" /link /WX
    timing_test.exe

## Cartridge mapping and saves

The runner accepts images up to 8 MiB. Above 4 MiB it assumes Sega bank
registers. The first 512 KiB stays fixed. Odd addresses from 0xA130F3
through 0xA130FF select the other seven 512 KiB windows. Unpopulated
banks read as 0xFF. The 68000, sound CPU and VDP see the same ROM windows.
The interpreter handles instructions that could span a switchable window
or an active save overlay, since the compiled switch identifies code by PC.

Overlapping F820 odd-byte SRAM starts hidden. Write 1 to 0xA130F1 for
read/write access, 3 for read-only access or 0 to restore ROM.
A single odd E840 address selects the 128-byte X24C01 with clock on D1.
An even/odd E840 pair selects a 24Cxx device with clock on D8 and data on
D0. This uses an 8 KiB save file and assumes two address bytes until a
nonzero block select or a repeated START after one address byte identifies
short addressing. An initial write to block zero alone cannot distinguish
the two formats. Page wrap and write-cycle timing remain unmodelled.

## Shared-host play builds

From an x64 MSVC prompt in a private build directory, set CHIPS and YM as
described in [audio/README.md](audio/README.md). SDL is the x64-windows
prefix holding include/SDL3, lib/SDL3.lib and bin/SDL3.dll. Put the recorded
PC sets in Europe.pcs, USA.pcs and Japan.pcs. Additional traces are named
REGION-*.pcs. Re-record traces after timing or input changes. The unassigned second
controller responds as a neutral three-button pad. ROMs use the same regional names with the .md extension.

    py -3.12 "%G%\build_host.py" --sdl "%SDL%" --roms "%CARTS%" --title "Sonic the Hedgehog 3" Europe USA Japan

Use the resulting REGIONplay.exe files and SDL3.dll together. Unlike the
standalone diagnostic preview above, these link port/base and enter through
host_main. Pass --rom PATH --data-directory USERDATA. The positional cartridge
path is also accepted. GENESIS_SAVE_DIR takes precedence over --save-dir
and the host's USERDATA/saves default. Without any of those, positional play
retains the original working-directory save location. The shared host owns
settings.txt, logs, window and menus, keyboard and controller assignments,
stereo output and 4:3 presentation. Live normal-speed playback follows the regional
crystal, about 49.70146 Hz for Europe and 59.92274 Hz for USA and Japan. The
shared host still uses integer 50/60 Hz metadata and its original fixed-clock
and replay paths. The regional launcher validates the cartridge
and selects the executable. These builds do not install disc images.

### Shared-host add-ons

The builder bundles add-ons only for matching cartridge SHA-256 digests.
An add-on's build.py lists the supported hashes and instruction PCs. These
PCs start translated blocks, so the interpreter and native dispatcher reach
the same guest-thread callbacks. No callback table is allocated when disabled.

The three supported Sonic 3 revisions enable widescreen in live play.
Display > 16:9 widescreen changes it immediately and remembers the choice.
The window or selected aspect determines the width up to 560 dots at 21:9.
The guest retains its camera and boss boundaries. When a boss locks the
horizontal camera limits, the sides close to a centered 320 x 224 playfield.
Closing and reopening each take 24 fields after a four-field debounce.
Angel Island's hollow tree stays wide and the Fire Breath arena stays
covered through the fire map swap. Menus, special stages and
competition retain the retail frame. In Angel Island Act 1, shallow water
within the last 16 lines uses the last dry scroll value in widescreen.
After a rescued animal crosses a retail edge and its slot clears, the
renderer carries its cached poses through the side margin. Floor sampling,
motion and animation read the cartridge and level layout without running
guest code. The sprite clip excludes every pixel in the retail viewport.
While an animal is followed, a state also holds a `margin` block
(`s3_animal_state.h`, through `gen_hook.h`'s `GenWideKeep`), so a load, rewind
or F6 shows it again. A state without the block, or with a bad one, loads
with the margin animals cleared.

File > Restart keeps cartridge progress, including visited special rings.
File > Restart without saving (fresh game) starts with blank volatile RAM.
File > Restart with cartridge saves returns to persistent slots. Headless
checks select the volatile cartridge with --temporary-save 1.

Use --list-addons for the available choices, --addons off for retail, or
--addon sonic3_widescreen=on to opt in during a scripted or headless check.
Recordings use their own add-on marks. The normal standalone runner never
links add-ons. Use --interpreter to build a shared host without cartridge blocks.

Run verify_sonic3_wide.py CAPTURES SELECTED_TXT against the 36 checkpoint
captures and the edge routes named in the verifier. It checks native BGRX
scanout before display scaling, compares against independent retail captures
and a simultaneous 320-dot draw, and writes PNG sheets and checks.json under
CAPTURES/png. A clamped foreground and a centered parallax background can
have different offsets. The report keeps their crop differences visible.

Run the installed Sonic 3 gate with
`py verify_installed.py RUNTIME --live-dumps SCENE_DUMPS --live-out NEW_DIR`.
It needs the five original PAL recordings from 2026-12-12, their metadata and
screenshots. The verifier hashes the tapes, generates isolated cartridge
saves and compares retail with 384, 424 and 560 dots. It checks field widths,
wipes, RAM, VRAM, screen edges and common pixels outside the repositioned HUD
and shallow water. The locked view must match retail including the HUD.
The gate captures every entry and exit step and writes a Fire Breath strip
to `fire-breath.png` in the output folder. Eleven planted errors test the
assertions. The enemy reference comes from Genesis Plus GX at the matching
pad phase. The Fire Breath reference matches BlastEm and Genesis Plus GX
at the same hover pose
(field 11037 after adjusting controller inputs at the vine and approach).
The sprite check quantizes RGB to three bits and normalizes one cycling shade.

To reproduce the Angel Island rescue, use a copy of the 194432 input
stream and the same isolated save. Keep pad reads through 2653, then
replace the remaining changes with A at 2692, Left+A at 2730 and neutral
at 2747. The slot clears at field 2815. Sample 2802 through 2880 to see
the full exit at all three widths. For a retail animation reference hold
Left+A until 2800 instead. This keeps the animal on screen through the
bounce so the same world pixels can be compared after camera alignment.

### Native C in the place of routines

`--native-c on|off` and `--native-c-manifest PATH` (repeatable, one per cartridge revision, picked by its
sha256) work in build.py and build_host.py. Without either, `port/native_c/manifest.json` in the build
directory is used if it is there. gen_native_c.py documents the clock and extent defines each routine
needs, gen_native.h what its C may use. The routine's instructions leave the dispatch table and its entry
calls the C, which is charged the manifest's clocks. If an interrupt or the field's end could fall inside,
the interpreter runs the original this once, so it lands on the same clock. The end of a run logs how often.
A hook inside a native routine is refused, at the build and at run time.

A routine whose manifest gives NONLEAF may call the game's own code with `gen_call`. The called code runs on the normal
schedule, native or not, until it returns. Everything the routine needs afterwards stays in the guest's registers and
RAM, so a state saved inside the call is an ordinary one that any build can load, and loading one drops the native
callers. Such a routine works in runs, `gen_run(from, to, clocks)`: where an interrupt or the field's end could fall
inside a run, the interpreter does that run alone. Clocks are bounded per run, and over the whole routine apart from
what it calls. LOOPS leaves the whole unbounded. ENTRY_n and SPAN_n give further entries and extents.
`gen_observe(pc)` in the C, and OBSERVE_n in the manifest for an instruction outside it, tell the package's
`gen_observer`, so a package can do an add-on's work with no hook. `/DGEN_NATIVE_CHECK` has the interpreter do every
piece again from the same state and stops with exit 14 at the first difference. A broken clock bound is exit 13.

`native_c/sonic3/` is the Sonic 3 package: the 11 routines the widescreen add-on hooks, and its wide view. There is one
manifest per cartridge revision. The images differ only in the region byte at 0x1F0. Build it with

    py build_host.py --addons off --native-c on --native-c-manifest native_c/sonic3/manifest_usa.json
        --native-c-manifest native_c/sonic3/manifest_europe.json --native-c-manifest native_c/sonic3/manifest_japan.json ...

on one line. The picture's shape then turns the wide view on, and at 4:3 the package draws nothing of its own.

With native C or `--addons off`, and no add-on bundled, the instruction hook test is compiled out and
`--version` also prints `hook_count: 0`. Native C cannot change the game's tick rate.

Test from an x64 MSVC prompt, with no cartridge needed: `py -3.12 tests/test_native_c.py`

## Genesis CPU follow-up on Laptop2, 2026-12-12

### Static discovery

Job 20261212-010132-daebc291-31df ran the survey and 1,248 Musashi comparisons
with zero unexplained differences. The survey keeps the original Capstone discovery edges, including fallthrough lengths,
so changing an emitter cannot replace a difficult PC with a different candidate.
All 552 SHA-256 hashes and per-image candidate totals match the baseline.
The 489 groups and 504,031 candidate PCs include possible data. Of those, 503,955
emit C (99.985%), zero require emitter fallback and 76 remain decoder rejects.
This covers the bounded survey only. The survey does not compile all that C.
Dino Dini's Soccer (Europe) has zero candidates. Each of its 63 vector
entries after the initial stack pointer carries its index in the high byte.
The full reset value 0x01000200 and every other raw vector exceed the 1 MiB
image. On a 24-bit bus the roots reduce to 0x200 (reset), 0x6aa (61 entries)
and 0x4c04 (one). The baseline range check precedes any masking, so no
instruction reaches the decoder. This is a header-only finding. Changing the
root policy would change the paired survey.

Musashi 68000 single steps on the original candidate bytes classified the rejects.
63 vector to illegal instruction, 3 to line A and 10 to line F. Five advance four
bytes despite Capstone rejection (two ANDI to CCR, one ORI to CCR and two immediate
BTST with nonzero upper immediate bytes). The survey and dispatcher
retry only these CCR opcodes and register-direct immediate BTST when the high
byte is nonzero. Capstone must decode a four-byte instruction after clearing
that byte. Emission uses the original word. Discovery still stops there.
These classifications describe decode behavior, without establishing reachability.

37 of the original 39 disagreements are two-byte ILLEGAL instructions (vector 4),
previously decoded as TAS with an extension. The other two are four-byte indexed
NOT.W and MOVE.B. Capstone consumes 68020 extensions. Rechecking with the reserved
index bits cleared gives the Musashi length. Emission uses the original bytes.
Lifting the remaining BCD fallbacks exposed four more Capstone disagreements.
Predecrement SBCD has both registers in its two-byte opcode. Musashi advances two
bytes where Capstone reports four.

### Independent compiled checks

Use an external Musashi checkout at 313ebf1bd9f4d0d93341eb5ce21fd8a119e9dbdd
in a Musashi subdirectory of the private build directory. From that directory
with G set to the absolute target path and MSVC x64 active, run

    cd Musashi
    cl /nologo m68kmake.c && m68kmake
    cl /nologo /I. /LD "%G%\musashi_probe.c" m68kcpu.c m68kops.c softfloat\softfloat.c /Fe:..\reference.dll
    cd ..
    py -3.12 "%G%\differential.py"
    py -3.12 "%G%\differential.py" "%CARTS%" >survey.jsonl
    py -3.12 "%G%\stats.py" survey.jsonl

Unicorn repeated 3,072 register cases with zero differences. The Musashi adapter
uses a 64 KiB mirrored test image and compares D/A, PC, alternate SP, defined SR
bits and memory including exception frames. It exercises 57 encodings across all
32 CCR inputs. STOP also checks the compiled stopped latch. Undefined BCD N/V and
division overflow N/Z are excluded. In 16 overflow cases Musashi kept incoming C.
The test separately requires C clear per [Motorola M68000PRM, DIVU](https://www.nxp.com/docs/en/reference-manual/M68000PRM.pdf#page=200).
Both execution paths must agree on all clocks. The test also reports raw
Musashi clock differences. For DIV and positive MULS the pinned core's
costs are checked separately, then input-dependent timings are checked
against independent formulas. These instruction probes exclude peripherals.

### Dynamic replay

The replay builder records each input separately with the interpreter, then
compiles the sorted union of the recorded ROM PCs once per cartridge. The
same US native executable runs the main input, neutral and no-Start. Each
run compares its own interpreter snapshots every 60 frames and fails on a
size or content mismatch.

Job 20261212-010132-daebc291-31df rebuilt all three cartridges. All 250
snapshots matched. Every counted instruction ran natively with zero RAM
steps and zero ROM misses. The US union adds 12 sites to the main trace.

| Input | Frames | Compiled sites | Native instructions | Matching snapshots |
| --- | ---: | ---: | ---: | ---: |
| USA | 3,600 | 8,831 | 52,349,050 | 60 |
| USA neutral | 3,600 | 8,831 | 52,407,608 | 60 |
| USA no-Start | 600 | 8,831 | 8,787,840 | 10 |
| Europe | 3,600 | 8,824 | 60,283,104 | 60 |
| Japan/Korea | 3,600 | 8,819 | 52,349,050 | 60 |

These results cover the recorded inputs and compare against the shared
interpreter. They do not establish hardware fidelity or untraced coverage.

## Baseline Laptop2 evidence, 2026-12-12

- Job 20261212-004207-d7b66c13-de92 scanned 552 unique hashes, 489 filename groups
  after stripping parenthetical suffixes. Discovery follows vectors and direct edges,
  capped at 1,024 candidate PCs per image. Data may be mistaken for code. Of 504,031
  candidates, 497,913 emitted C (98.79%), 5,998 required fallback, 81 were invalid and
  39 disagreed on instruction length. Only Dino Dini's Soccer emitted nothing.
  The largest rejected groups were MOVE.W (3,967), ORI.W (562), RTE (492) and
  DIVU.W (301). This measures static emission only, without compiling the corpus.
- Unicorn M68000 versus compiled C, 96 encodings across 12 register operations,
  32 initial states each, zero mismatches in 3,072 comparisons of D/A registers,
  PC and CCR. The oracle reads flags via MOVE SR after capturing the register state.
  No independent validation of memory, exceptions, cycle counts or video.
- Every pair of USA, Japan/Korea and Europe retail files differs only at byte 0x1f0.
  All other bytes including asset payloads match. Runtime region selection still matters.
  USA Beta, Sega Channel, Sonic Classic Collection and Japan Limited Edition Proto 2
  are distinct hashes, excluded from retail builds. The prototype is 4 MiB versus 2 MiB.
- The 3,600-frame runs compared VRAM, CRAM, VDP registers and pixels every 60 frames.
  All 180 snapshots matched the shared interpreter. These are regression comparisons,
  not original hardware evidence. The PAL run uses one more Start press to leave file
  selection. NTSC executed 52,101,747 of 52,349,050 instructions natively per region
  (8,788 compiled sites each). PAL executed 60,035,895 of 60,283,104 (8,793 sites).
  US frame 360 shows file selection versus the title without Start. At frame 2,400
  holding Right yielded 14 rings versus zero with neutral input. All regions reached
  Angel Island. The earlier PAL run in long.log stayed in file selection and is
  superseded by pal.log.

## Scanline, save and sound follow-up on Laptop2, 2026-12-12

Set CHIPS and YM as described in [audio/README.md](audio/README.md) before
running build.py or retail.py for sound. Both unset selects the silent runner.
Keep the upstream notices specified there. Play queues six 800-pair waveOut
buffers at 48 kHz. Lack of a device leaves the sound board running silently.
Headless builds measure PCM without writing samples or opening a device.
Audio replays compare sample counts, energy, changes, hash and chip writes
between interpreter and compiled dispatch. Runs of 600 frames or longer
also require varying, nonzero sound.

Serial saves use the .eep suffix so an old one-byte .sav cannot be
overwritten or mistaken for EEPROM contents. See the cartridge mapping
section above for supported wiring.

Play stores odd-byte cartridge RAM in genesis-<ROM hash>-<region>.sav in
the working directory or an existing GENESIS_SAVE_DIR. Dirty frames replace
the file via a temporary file. A wrong-sized save fails to load. Direct
headless runs persist only with GENESIS_SAVE_DIR. The replay builder clears
that inherited setting so verification cannot update play saves.

- Jobs 20261212-011203-dfa046fa-1e64 and 20261212-011538-dd9af924-dcac
  compared 250 snapshots across USA, Japan/Korea, Europe, idle and no-Start.
  All matched between dispatchers and across silent and audio builds.
  Right input changed 30 USA snapshots compared with idle. The 3,600-frame
  runs yielded 2,883,713 stereo pairs per NTSC region (hash ccd641e3)
  and 3,476,759 PAL (227950f8). All five PCM summaries matched.
- The window replaces plane A inside either active window boundary. The
  renderer samples scroll, palette and layer state per visible line.
  Compared with the prior follow7 snapshots, duplicate nonuniform 8x8
  blocks below row 95 fell from 265 to 18 at NTSC frame 420 and 271 to 28
  at PAL frame 480. The repeated menu bands disappeared. This metric
  describes the change and cannot establish hardware accuracy.
- Jobs 20261212-011331-9149659d-8ab3 and 20261212-011410-40cad8d7-6f77
  exercised separate 512-byte saves and reloads. Job 20261212-011700-d7415360-fa3c
  checked eight synthetic keyboard presses and releases, cartridge bus
  reload and hidden play with sound. Windows accepted waveOut buffers.
  USA took 6.000 seconds and Europe 7.219 seconds for 360 frames.
  Job 20261212-011619-022f2aae-edea ran the audio-enabled interpreter
  under MSVC AddressSanitizer for 720 frames per region with no errors.
- Scanline interrupts, VDP reads, DMA timing and sound remain approximate.
  No listening test, physical keyboard test or original hardware comparison.
  The preview remains 4:3 with a three-button pad.

## Cartridge replay checks, 2026-12-12

Job 20261212-095130-7f0e2830-3660 ran idle and scripted input for 600
ticks each on 552 distinct cartridge hashes. Job 20261212-095411-44fa2b56-c0b2
compared normalized video every 60 ticks against the archived Genesis Plus
GX and BlastEm captures, excluding missing or incompatible frames.

| Measure | Before | After |
| --- | ---: | ---: |
| Cartridges completing both routes | 543 | 552 |
| Completed routes | 1,086 | 1,104 |
| Routes classified as static output | 0 | 0 |
| Exact Genesis Plus GX samples | 6,205 / 10,815 | 6,285 / 10,935 |
| Exact BlastEm samples | 6,246 / 10,759 | 6,324 / 10,879 |
| Exact samples where both references agree on a nonflat picture | 4,873 / 7,430 | 4,934 / 7,519 |

All 1,086 previously completed routes retained identical logs and sampled
video. Fresh runs of both emulators on the six newly completing games
confirmed 61 exact matches in 89 new nonflat consensus samples. Three
Pro Action Replay images use a private RAM page inferred from the initial
stack pointer. They count toward completion only. Accessory functionality
and gameplay remain unverified.

Job 20261212-095300-3117153b-e5d5 compared 87 PAL and two NTSC Sonic 3
workloads with the previous build. Across 55,545 frames all 906,931,001
instructions ran natively. Frame records, traces, saves and PCM matched.
