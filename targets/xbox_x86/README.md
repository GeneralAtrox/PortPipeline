# Original Xbox (x86-32) target

PortPipeline's original Xbox target. Design, measurements, staged plan and the work order:
`docs/XBOX_X86_TARGET.md`. The first title was ATV3 Lawless (a prototype with its linker map). The port kit that builds and
runs games on Windows is in `port/`: see `port/README.md`. The decoder, lifter, reference interpreter, x87/SSE/MMX runtime and
the judge are shared with the Win32 target and live in `targets/x86_core`: paths below that are not in this folder are there.

## Status

| Part | State |
|---|---|
| XBE reader, linker map reader (`translator/xbx86/xbe.py`, `mapfile.py`) | done; built-in checks refuse a map of another build |
| Catalog inputs and a kit project (`tools/catalog_inputs.py`) | done for titles with a map; without one it refuses |
| Decoder (`decode.py`, `decode_ext.py`, `decode_sse.py`, `opnames.py`) | sizes for the whole one-byte and 0F maps; meaning for integer, string, SSE1 |
| Lifter and function walk (`lift.py`, `lift_ext.py`, `lift_sse.py`, `func.py`) | integer with exact flags, string ops, `div`, `lahf`/`sahf`, `fs:`, indirect calls, proven jump tables, kernel imports by name, SSE1 |
| Runtime interface (`runtime/xb_rt.h`, `xb_sse.h`, `xb_kernel.h`) | one function form, `void xb_fn_ADDR(XbCpu *c)`; kernel imports are named loud stubs (`tools/gen_kernel.py`) |
| Our own reference (`xbref/`) | integer, string and SSE1, with AF and exact floats; chooses the vectors (repair, edges) and is the second answer key |
| Slice judge (`tools/slice_translate.py`, `slice_judge.py`, `slice_ref.py`, `slice_compare.py`, `answer_key.py`) | C against Ghidra and xbref; x87 functions against xbref alone; `job_key.txt` is the job Ghidra gets |
| Kit path (`tools/kit_catalog.py`, `census_starts.py`, `disc_xbe.py`, `hooks.py`, `xb_prepare.py`, `tools/kit_harness.py`, `xb_check.py`, `tools/xb_build.py`) | catalogue files; `decomp.py prepare` and `tools/prepare_list.py` without Ghidra (dev and hidden vectors, the Ghidra key where a machine has one); `decomp.py check` per set with MSVC or clang; `tools/wave.py run --game WS --stop-after translate`; ledger rows; `batch_summary.py` |
| Planted faults (`tools/xb_plants.py`) | the target's plants as mutants for the kit's `tools/mutation_check.py --planted` |
| x87 (`decode_x87.py`, `lift_x87.py`, `runtime/xb_x87*.c`, `xbref/x87.py`, `fpu.py`, `x87_check.py`) | exact 80-bit integer arithmetic at 24, 53 and 64 bits; transcendentals are not translated; `slice_judge.py selfcheck N` checks xbref against a second oracle |
| MMX (`decode_mmx.py`, `lift_mmx.py`, `runtime/xb_mmx.h`, `xbref/ops_mmx.py`) | the plain MMX set and the Pentium III additions, cvtpi2ps/cvtps2pi/cvttps2pi; mm n is the significand of x87 physical register n, so an MMX function's x87 state (tags, TOP, registers) is compared and it is judged against xbref alone, like x87 |

## Commands

```
python targets/xbox_x86/tools/catalog_inputs.py Default.xbe WS --map Default.map
python targets/x86_core/tools/slice_translate.py WS OUT           # C per function, job.txt, mem.bin, the blocker ranking
python targets/x86_core/tools/slice_judge.py run OUT WS           # build (/W4 /WX) and run -> OUT/got.txt
python targets/x86_core/tools/slice_judge.py ref OUT WS           # our own reference -> OUT/ref.txt
python targets/x86_core/tools/slice_judge.py compare OUT          # OUT/expected.txt is the Ghidra answer key
python targets/x86_core/tools/slice_judge.py plant OUT WS lea-scale
python targets/x86_core/tools/slice_judge.py selfcheck 3000       # xbref's x87 against its second oracle
python targets/x86_core/tools/x87_precision.py WS                 # which functions write the x87 control word
python decomp.py --project WS prepare ADDR                         # packet and harness, no Ghidra
python decomp.py --project WS check ADDR --work C_FILE [--json]    # DP_JUDGE_CC=clang for clang
python tools/wave.py run --game WS --stop-after translate --tx-chunk 100 --fn-seconds 60 --fn-seconds-late 300 [--only @LIST]
python tools/batch_summary.py --text WS
python targets/x86_core/tools/xb_plants.py WS plants.json [@LIST]  # then:
python tools/mutation_check.py --project WS --planted plants.json --report
python targets/x86_core/tools/check_decoder.py WS                 # optional developer cross-check
```

The answer key is a Ghidra job. On the kit path a prepare batch runs it by itself on a machine whose config has
`ghidra_home` (project.json `"xb_ghidra_key": "off"` stops it, e.g. on the main laptop). The slice judge's whole-job
key runs on a build machine through the job registry (`answer_key.py` splits the job over several headless Ghidra
processes and joins the parts):

```
py -3.12 tools/jobreg.py run --why "xbox_x86 slice answer key" -- py -3.12 targets/xbox_x86/tools/answer_key.py
    --ghidra GHIDRA_DIR --image WS/image.bin --job OUT/job_key.txt --mem OUT/mem.bin --out OUT/expected.txt --work DIR --procs 6
```

Game files are the user's: the XBE is read and decoded, never run, and no workspace is committed.

## Player audio

Run `xbp_run --list-audio-stems` for the JSON schema. Use repeated options such as
`--audio-stem music=0.5 --audio-stem dsound_fx=mute`. Play runs remember these as
`audio.stem.<id>=<gain or mute>` in settings.txt. Gains range from 0 to 2 and multiply
before the stereo limiter. Unity bypasses adjustment. Explicit `--addons off` bypasses
all stems and leaves saved levels alone. Headless runs ignore settings and allow explicit
gains for silent `--audio-pcm` captures (signed little-endian stereo, 48 kHz, 16 bits).

DirectSound has no song or dialogue labels. The basic Music, Voices and Sound effects
buses are estimates. Looped buffers count as streaming audio from the first partial
write. A full-buffer prefill can therefore play as a clip until the first refill.
Stereo streams, including movie mixes, go to Music. Mono streams and mono one-shots
at 24 kHz or below lasting at least one second go to Voices. Positional sounds always
go to Sound effects, along with the remaining clips. Master affects everything.

The advanced controls follow playback directly. `dsound_stream` covers streaming buffers.
Other clips use `dsound_3d` for positional audio or `dsound_2d` otherwise.
`dsound_fx` additionally controls non-looping sound effects. A mute leaves cursor
movement and playback completion intact. The separate packet completion stub still
produces no audio.

## Phantom Crash (Europe v4) Author's Selection

`--list-addons` shows the switches. Use `--addon pc_custom_chips=on` to
enable one or `--addons off` to suppress all of them. The switches below
use the translated Xbox game. They never start the legacy desktop executable.

Create the optional local packs with Python 3.12 from this directory.
`GAME` is the Phantom Crash integration containing the legacy data and
`DATA` is the play data folder (normally `data` beside the executable).

```
py -3.12 port/addons/pc_slai_content/build.py GAME DATA/mods/slai
```

The converter uses the integration's added CHIPs and, when installed, the
user's converted SLES-52940 tables in `artifacts/slai/assets/tables`.
The runtime accepts only the pinned converter outputs. No game art or table
payload belongs in Git.

- `pc_custom_chips` rotates the three cats and seven specialists through
  slot nine in Wild Machines. The other eight slots remain available.
  IDs 0–9 are absent from the retail shop and robot tables. One personality
  per family and existing Xbox portraits fit the fixed UI. Tortoise and
  Meerkat omit the numeral in the eight-glyph inventory name.
- `pc_slai_content` uses one representative of each of the 48 offered CHIP
  families in IDs 11–58. This replaces those records for all users of the
  table, including opponents. The 100-day stock schedule rotates through
  seven cities by day, showing nine offers or eight with custom CHIPs.
  The Xbox help code at 26de3 indexes 96 preallocated objects directly.
  The port cannot safely append arbitrary PS2 IDs to that array.
- Optional training textures still work independently. Put both
  `choco_tex.bin` and `choco_night_tex.bin` in `DATA/mods/slai`. The Xbox
  file lengths and first 384 bytes must match retail. A partial pair or an
  invalid installed pack stops loading. The original arena slots, models,
  collision and spawns stay in use.
- `pc_supply_boxes` uses the three rolls made by the carrier at 66b91 for
  250,000, 500,000 and 1,000,000 NY drops. They use the top Xbox money
  crate and award the difference after the ordinary pickup. Money bans
  and the game's result calculations still apply.
- `pc_full_refunds` pays the full current list price on resale and credits
  lost tuning value toward zero. The Xbox inventory lacks the legacy
  engine's purchase ledger, so it cannot distinguish discounted purchases.
- `pc_skip_talk` holds the guest's talk skip through dialogue pages.
  `pc_money` refills NY at the town status display.

These six options are off by default. Changing the combination or content
selects a separate HDD in `DATA/profiles/<digest>` before boot capture.
The texture-only combination retains its original v1 profile. No retail
saves are imported. Check runs disable add-ons. Use `--no-window --live-input off`
for silent play.

Normal play also offers `pc_mouse_aim` (Alt releases capture),
`pc_shop_stats` (the module help ticker on selection change), `pc_no_blur`,
`pc_no_tint` and `pc_no_distortion`. These follow native add-on defaults
and can be switched off individually. Shinjuku distortion belongs to the
depth-blur pass.

The desktop campaign, PS2 geometry and physics, online simulation, local
co-op and extra render passes have no equivalent data loader here. Raising
the rumble limit alone would overwrite guest data. The retail code caps
the roster at six at 4537b and initializes six 0x84-byte slots at 45670.
