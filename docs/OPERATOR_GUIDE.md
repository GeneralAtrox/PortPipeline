# QA, captures and SDK build tables

### Multi-level QA sweep

Run the fast anchors through the job registry. The sweep uses the local integration catalogue,
disables live input and places each run's saves, captures and logs under its own evidence directory.

```powershell
py -3.12 tools/jobreg.py check -- py -3.12 tools/qa_sweep.py --game all --tier fast --out .work/qa
py -3.12 tools/jobreg.py run --why "Check the QA anchors" -- py -3.12 tools/qa_sweep.py --game all --tier fast --out .work/qa
```

Use `--tier full` for the complete ladder. `--scene ID` selects one scene regardless of tier.
The console filters are `xbox`, `gamecube`, `dreamcast`, `n64` and `saturn`. Override the catalogue
with `DP_QA_<UPPERCASE_SLUG>_EXE`, `_SOURCE` or `_IMAGE` (Saturn code image).
The process exits 1 on any failure. Check `QA_REPORT.md` or `qa_report.json` for coverage.
Missing game files produce SKIP. Unavailable references, stem routes and instrumentation
produce PARTIAL. Neither status counts as a pass. Scene names describe target checkpoints.
A successful capture alone does not establish that the expected level was reached.

Import a frame and/or audio from the same original-console ticks. Supply an emulator name,
build, settings and recording identity with `--source`. The importer saves digests and
provenance under `.work/qa-baselines/<console>/<game>/<scene>`. The oracle reads WAV or raw
48 kHz stereo signed little-endian PCM16. The image check compares like-sized RGB frames.
The default allowance is 0.5% changed pixels beyond the motion checker's noise threshold.

```powershell
py -3.12 tools/qa_baselines.py --game skies --scene title --source "Dolphin software renderer, title replay" --image reference.png --audio reference.wav
py -3.12 tools/promote_scene.py scene_dumps/20261213-120000.json --game skies --scene deck --fast --world
```

Promotion archives the dump and sibling recording or state in `.work/qa-inputs` and adds a
digest-checked entry to `tests/qa_scenes`. Keep those local files alongside the manifest.
A recording takes precedence over a state. For new games supply `--console` and set the path overrides.
Mark 3D checkpoints with `world` and list audible buses in `stems` for the control and mute runs.
The per-scene defaults for `soft_knee_limit_pct` and `stall_ms` are 5 and 50.

Gate 5A compares three loads. The limits in `leak_limits` default to 32 MiB of working set,
4 handles, 0 extra temp files, 2 live objects and 16 MiB of VRAM. The last two use optional
`live_objects=N` and `vram_bytes=N` diagnostics. Cold process peaks do not establish
whether resources accumulate within one process. The report identifies the sampling method.

Compile a QA kit with `/DDP_QA_BOUNDARY` for scripted in-process state reloads
(`DP_QA_RELOAD=1`) and the clock probe. The runner sets `DP_BOUNDARY_PERTURB=clock` on
the second guest, or on a second run of a scene with no peers. A port that never reads the host
input in the scene reports partial: Saturn reads the clock only in play runs.

QA builds live in `.work/qa-builds/<console>/<game>`, where the sweep picks them up before the
installed executable. Never build one over an installed port.

- N64: `py -3.12 tools/qa/n64_build.py` builds every manifest, `--asan` the AddressSanitizer copies
  Gate 5C uses. The guest library is reused; only the host and runtime are compiled.
- Other kits: run the port's own build recipe with `CL=-DDP_QA_BOUNDARY` in the environment
  (the `-D` spelling survives Git Bash). For Dreamcast, copy `game.json` and the generated folder
  into the sandbox, point the generated file lists at the copy and delete any cached
  `msvc_env_x86*.json` there.

N64 reference sound and frames come from `py -3.12 tools/qa_ares.py`. A scene's `audio_window`
is the number of video interrupts before the captured frame that both sides record.

### Native-port QA suite (tools/qa)

For our own ports: the all-levels sweep and the model-steered explorer, headless on a fixed clock. Setup,
models, hardware and the ten-session proof are in [tools/qa/README.md](../tools/qa/README.md).

### Black-box VLM playtester (tools/blackbox)

A local vision model plays a game window from screenshots alone, for builds with no hook to steer them. It opens
windows and takes focus, so it runs on a test machine only. Setup, the guide format, models, hardware and the
measured results are in [tools/blackbox/README.md](../tools/blackbox/README.md). `tools/qa/vlm_server.py` holds a
model server over ssh for the `tools/qa` explorers; its `erase_slots()` empties the server's slots between trials.

### Port captures and controls

Compare a port with an emulator using [gfx_oracle.py](../port/tools/gfx_oracle.py) for PNG frames
and [audio_oracle.py](../port/tools/audio_oracle.py) for PCM WAV files.
[Reference emulators](REFERENCE_EMULATORS.md) lists the builds, capture settings and scoring commands.

- [Dreamcast Stage 3](../targets/dreamcast_sh4/README.md#dreamcast-port-controls) exposes display and
  mixer controls through [dc_addons.c](../port/runtime/dc_addons.c). Use `--addons off` for the original frame and mix.
- Use `--list-audio-stems` to find mixer IDs and `--audio-stem ID=mute` to isolate a problem.
  Follow the routing in [Saturn](../port/saturn/sat_stems.c), [Xbox DirectSound](../targets/xbox_x86/port/runtime/xbp_dsound_mix.c)
  and [Xbox 360](../targets/xbox360_ppc/port/runtime/xb_audio_stems.h).
- A game's `port/addons/lua_mods/design_map.json` (Skies of Arcadia has one)
  defines the hooks for its `mod.lua`.
  Leave encounter, reward, damage and spirit percentages at 100 for retail comparisons.

### Build-version tables (which SDK build, compiler and middleware a game or symbol set has)

Each build guide includes an “Our ports” section. Machine-readable copies live in [data/](data/).

| Build guide | CSV | JSON |
|---|---|---|
| [GameCube](GAMECUBE_BUILD_VERSIONS.md) | [CSV](data/GAMECUBE_SYMBOL_SETS.csv) | [JSON](data/GAMECUBE_SYMBOL_SETS.json) |
| [Xbox 360](XBOX360_BUILD_VERSIONS.md) | [CSV](data/XBOX360_SYMBOL_SETS.csv) | [JSON](data/XBOX360_SYMBOL_SETS.json) |
| [Xbox](XBOX_BUILD_VERSIONS.md) | [CSV](data/XBOX_SYMBOL_SETS.csv) | [JSON](data/XBOX_SYMBOL_SETS.json) |
| [Dreamcast](DREAMCAST_BUILD_VERSIONS.md) | [CSV](data/DREAMCAST_SYMBOL_SETS.csv) | [JSON](data/DREAMCAST_SYMBOL_SETS.json) |
| [Saturn](SATURN_BUILD_VERSIONS.md) | [CSV](data/SATURN_DISCS.csv) | [JSON](data/SATURN_DISCS.json) |

Run `targets/gamecube_ppc/tools/symbol_inventory.py` for GameCube. Select `--console xbox|dreamcast|saturn`
before `scan`, `report` or `one` for the other inventories. `tools/symset_consoles.py` replaces the
marked `<!-- sets -->` and `<!-- indexes -->` blocks for those three consoles. GameCube writes
Markdown fragments separately. Xbox 360 uses `pdb_content.py` and `pdb_public.py` in
`targets/xbox360_ppc/tools/`. See [XDK library matching](XDK_LIBRARY_MATCHING.md) for kit evidence.

**Not ours, kept apart:** `docs/external/n64/` is a snapshot (taken 2026-11-19, upstream commit `34a4fdf3e7`) of the public Nintendo 64 table from [N64-Decomp-Kit](https://github.com/TheGh0stShip/N64-Decomp-Kit): 66 retail ROMs with libultra release, compiler family and microcode each. GPL-3.0, with its own `LICENSE` and a `SOURCE.md`; never edit it. Refresh it with `py -3.12 -I tools/symset_consoles.py refresh-n64`: it pulls the clone in `External/N64-Decomp-Kit`, copies the files when the commit changed and prints the games added or removed and the values changed; a failed pull or an empty table leaves the snapshot as it is.

**PS2 and Arcade have no table yet** (not surveyed). What exists: `Integrations\PS2\PDBs` holds 26 files in 8 set folders (Shinobi in five builds, Kunoichi, Nightshade, and two Sakura Taisen titles, one with DWARF; plain PS2 executables and one `.elf`), and the Xbox reference folder holds an NHL Hitz Pro PS2 ELF with an `ELF.MAP`. No reader for them exists yet. A PS2 table would need: the Sony runtime library stamps in the executables, the EE-gcc `GCC: (GNU)` string, ELF symbol-table and DWARF counts (`symset_sega.elf_info` reads 32-bit ELFs of either byte order), middleware strings, and the retail build of each PS2 port read from its own game executable. Arcade (Bonanza Bros, Gain Ground) has no symbol sets at all, so its table would be retail-only: the board, CPU and sound driver, read from the ROM sets the projects already hold.
