# Win32 x86 · PE32 to a native Windows runner

The **Win32 Exposure Ladder** covers eight games. Seven have staged unsigned
playtests with [verified captures](#verified-captures). Warlords III reached its launcher.
The two official ports are Black & White 1 and Black & White 2. On Land 1 they
averaged **36.9 fps** on a test laptop and **75.2 fps** on an RTX 2080 laptop, respectively.

[Build a trial](#build-and-verify-quake-ii-test) · [Pack matrix](#runtime-pack-matrix) ·
[Translation census](#static-translation-and-differential-checks) · [Live evidence](#live-status)

## Design invariants

- The original PE files are read-only inputs. The x64 host runs compiled C with a
  32-bit guest address space. No runtime hooks, wrapper add-ons, binary edits or
  RAM patches. The [builder](port/tools/w32_build.py) rejects nonzero `hook_count`.
  The [runner](port/runtime/core/w32_main.c) accepts only `--addons off`.
- The shared [port/base](../../port/base/) owns the window, D3D11 presentation,
  WASAPI output, SDL3 input and universal F6 frame scrubber. The target provides
  [history and restore](port/runtime/core/w32_history.c) and
  [frame hashes and picking](port/runtime/core/w32_video.c).
- Headless runs default to a fixed clock. Replay checks guest time, input,
  video and PCM. Capture with `--wall-clock --record FILE` and repeat with
  `--replay FILE`. Original-game parity requires independent evidence.
- Fatal diagnostics append to `data/logs/w32_crash.log` or `--crash-log PATH`.
- Before high-Hz playtests, any future native C replacement must show zero
  differing frames and identical audio hashes when toggled at native rate.

## How a trial becomes a port

```text
PE32 EXE + DLLs -> gen_win32_x86.py -> discovery + x86_core translation
    -> src/*.c (<=400 lines each) + workspace/image.bin + port.json
    -> w32_build.py -> generated C + core/ + selected packs + port/base
    -> w32_run.exe -> D3D11 / WASAPI / SDL3 / F6 + separate save overlay
```

1. [Discover](port/tools/w32_discover.py) proven entries from PE metadata,
   control flow, callbacks and exception records. The [finder](tools/find_starts.py)
   keeps owned handlers and case labels with their function. Packed inputs are refused.
2. [Map companion DLLs](port/tools/w32_bundle.py) into disjoint guest ranges.
   Apply validated HIGHLOW relocations, resolve guest exports by name or ordinal
   and record system imports. Game and middleware DLL code follows the same
   translation path as the EXE. Resource-only images have no callable entry.
3. [Generate](port/tools/gen_win32_x86.py) C through the [shared x86 core](../x86_core/),
   also used by Xbox. The [writer](port/tools/w32_tables.py) splits large bodies
   at instruction boundaries and emits dispatch and import tables. Single-image
   builds store the mapped image directly. Multi-image builds use a W32B directory
   and payloads in the same `workspace/image.bin` location.
4. Inspect `port.json` for roots, refusals by address, source hashes, imports,
   packs and `hook_count == 0`. The builder checks generated sources and bundle
   digests before compiling. `config/w32_active.inc` selects registrations.
   `link.rsp` records the actual objects.
5. The [core](port/runtime/core/) supplies the guest ABI, loader, kernel, window,
   registry, file, clock, thread and fiber services. It exposes read-only media
   and a writable overlay. The staged layout puts `image.bin`, `SDL3.dll`,
   `media/` and optional `guest-args.txt` beside the runner. From the first
   launch, saves, INI changes and the portable registry share `data/saves/`.
   Use `--save` or `--save-dir` to select a different overlay. For a new save folder,
   `--install-key KEY` seeds installer values and `--game-size WIDTHxHEIGHT[x16|x32]`
   sets the initial display mode.

### Optional optical drive

By default the guest sees only the fixed drive `C:`. Pass `--cdrom "E:\Disc files"`
to mount an existing local directory as read-only `D:\`. Use `--cdrom-label GAME_DISC`
to override the directory name. The drive reports CDFS, 700 MiB and zero free
space. Keep the directory unchanged during play and replay. The runtime rejects
reparse points, paths above the disc root and overlapping save directories.
The shared verifier accepts `-CdRom` and records the same local path in the staged
launcher. The directory must remain available on the playtest host.

### Wave 2 execution

The [fast form](port/tools/w32_fast.py) groups page checks, fuses comparisons
with branches and omits flag writes that guest code cannot read. A failed check
resumes the precise form at the same instruction. Exception owners, nonlocal
continuations and checked displacement setters retain their dispatch guards.
The [x87 path](../x86_core/runtime/xb_x87_chop.c) uses hardware binary64 with
rounding corrections for 53-bit truncation (`0x0e7f`). The limb implementation
handles cases outside its range. Unread flags in a fault dump may be stale.

### Build and verify Quake II Test

From the repository root in PowerShell, use Python 3.12 with the kit dependencies,
VS 2022 MSVC 14.44, Windows SDK and an x64 SDL3 SDK (`W32_SDL` or configured vcpkg).
Set `W32_Q2TEST` to the extracted test directory containing all four PEs and
`baseq2/pak0.pak`. Use a fresh private output directory. Only run the build and
game gates on a reserved build machine.

```powershell
$env:W32_JOBS = '2'
$tools = 'targets/win32_x86/port/tools'
$media = (Resolve-Path $env:W32_Q2TEST).Path
$out = Join-Path $env:TEMP ("q2-" + [guid]::NewGuid())
python "$tools/gen_win32_x86.py" "$media/q2test.exe" --out $out `
  --dll "$media/ref_soft.dll" --dll "$media/ref_gl.dll" --dll "$media/gamex86.dll" `
  --packs "ddraw,dsound"
if ($LASTEXITCODE) { throw "Generation failed" }
$m = Get-Content "$out/port.json" -Raw | ConvertFrom-Json
if ($m.emitted -ne 3236 -or $m.refused -ne 0 -or $m.hook_count -ne 0 -or
    ($m.packs -join ',') -ne 'ddraw,audio,gdi,net') { throw "Unexpected manifest" }

$job = @('python', "$tools/w32_build.py", $out)
python tools/jobreg.py check -- @job
if ($LASTEXITCODE) { throw "Check the existing build registration" }
python tools/jobreg.py run --why "Quake II Test four-image build" -- @job
if ($LASTEXITCODE) { throw "Build failed" }

$opt = '+set vid_ref soft +set vid_fullscreen 0 +set sw_mode 0'
$markers = @('0042f010','0042a6e4','1001ad50','1000b303','100096e4')
python "$tools/w32_gate.py" $out $media --resource pak0.pak --markers @markers `
  --guest-args "$opt +demomap demo1.dm2" --seconds 240
if ($LASTEXITCODE) { throw "Startup gate failed" }
python "$tools/w32_gate.py" $out $media --resource pak0.pak --markers @markers `
  --guest-args "$opt +map demo1" --m2 220 170 250 --seconds 240
if ($LASTEXITCODE) { throw "Rewind gate failed" }
```

[The gate](port/tools/w32_gate.py) runs twice with fresh saves, checks ordered
calls, open/seek/read evidence and the first visible frame, then compares the
traces. `--m2` adds preview cancellation, rewind, replayed frames and audio
progress. Retain the results and remove the private output after verification.
Keep the game inputs and generated workspace out of Git.

## Runtime pack matrix

See [fast onboarding](port/ONBOARDING.md) for parallel generation, private caches and import verification.
Every plan links 74 [core](port/runtime/core/) C files. Units include core and
the selected packs. Six support files, generated registration and guest C and the host are separate.

| Game | Additional packs | Runtime units | System + guest IAT slots |
|---|---|---:|---:|
| Fallout Demo | ddraw audio input | 90 | 93 + 0 |
| Quake II Test Stage 1 | ddraw audio gdi net | 97 | 331 + 0 |
| Quake II Test Stage 2 | ddraw audio gdi net gl | 101 | 331 + 0 |
| Project IGI | ddraw audio input gdi avi d3d_common d3d7 | 111 | 128 + 0 |
| Halo Trial | ddraw audio input gdi net d3d_common d3d9 | 117 | 1,117 + 129 |
| Fable TLC | ddraw audio input gdi net d3d_common d3d9 d3dx9 | 127 | 717 + 219 |
| Warlords III | ddraw audio gdi net | 97 | 790 + 332 |
| Black & White 1 | ddraw audio input gdi net d3d_common d3d7 | 111 | 1,893 + 678 |
| Black & White 2 | ddraw audio input gdi net d3d_common d3d9 d3dx9 | 127 | 849 + 23 |
| Ultimate Spider-Man | audio input gdi net d3d_common d3d9 | 113 | 494 + 217 |

[`select_packs`](port/tools/w32_build.py) combines imports with additive
`--packs` declarations for dynamically loaded services. D3D7 pulls in DirectDraw
and common 3D code. D3DX9 pulls in D3D9, which requires common 3D code.
A D3D9 title can use DirectDraw detection without linking D3D7.
Live D3D7 Flip and primary Blt resolve on the GPU. Lock, explicit capture,
fixed-clock verification and trace still read pixels. F6 rebuilds selected
live frames on demand. For the offline BW1 profile, use the shared verifier
with `-Game bw1` and the original installation directory.
Stage 1 uses `ref_soft.dll`. Stage 2 adds `--packs ddraw,dsound,gl` for
`ref_gl.dll`, WGL and OpenGL 1.1. The [GL](port/tools/verify_q2_gl.ps1),
[Halo](port/tools/verify_halo.ps1), [Fable](port/tools/verify_fable.ps1) and
[BW2](port/tools/verify_bw2.ps1) verifiers use clang-cl for generated code
by default, with `/W4 /WX /fp:strict`. Keep the scripts together. On a reserved
desktop, `--trace-route` records loads, imports, media and frame evidence while
allowing fast dispatch. Full `--trace` forces precise calls for debugging.

The nine plans bind 7,630 import slots (7,299 counting Quake II once). The 3,060
system slots from the Halo, Fable and six-image BW2 audit include BW2 helpers
outside its four-image play plan. The [DirectShow graph](port/runtime/audio/w32_graph.c)
connects guest renderers and signals completion after 25 guest ms for an existing
movie. It skips video and audio decoding. The core supplies a virtual registry, extensionless module lookup
and sliding views for large archives.

[Warlords III](tests/test_w32_warlords3.py) checks the linker response for
absence of every 3D pack. A linked service can return an explicit unsupported
result. In particular, `net/` does not establish online play.

## Static translation and differential checks

The 29 December 2026 census at `0d9b4482`, rechecked at `77353221`, counts
proven function owners at preferred addresses. **213,470/213,470 (100.000%)**
emitted across 56 images for IGI through Black & White 2, with zero refusals.
The first two games are tracked separately. Port generation can select fewer
modules and prove additional callbacks, named CRT entries or XLAT tails. Compare columns only
within the stated scope.

| Game | Census images | Static emitted / proven | Port emitted | Port scope |
|---|---:|---:|---:|---|
| Fallout Demo | 1 | 2,426 / 2,439 | 2,434 | 5 port refusals, 13 in the unseeded census |
| Quake II Test | 4 | 3,227 / 3,227 | 3,236 | EXE, two renderers and game DLL |
| Project IGI | 1 | 5,582 / 5,582 | 5,604 | EXE with additional entry evidence |
| Halo Trial | 11 | 17,448 / 17,448 | 18,634 | 11 code images plus resource-only SETUPENU |
| Fable TLC | 10 | 56,155 / 56,155 | 55,949 | Six startup images |
| Warlords III | 8 | 18,677 / 18,677 | 16,162 | Four images, excluding four compatibility DLLs |
| Black & White 1 | 20 | 62,035 / 62,035 | 43,607 | 12 offline images |
| Black & White 2 | 6 | 53,573 / 53,573 | 51,938 | Four M60 play images, 53,578 in the earlier six-image inventory |

The six play plans from IGI through BW2 translate **191,894** functions with
zero refusals. An earlier audit counted 213,505 functions across the play plans
and 18 inventory-only images. Fallout retains five refusals covering one jump
table, three RET continuations and one `rep outsb`. Quake II has zero in either stage.

The closure resolved 115 prior refusals. Of these, 69 owners emitted and 46
roots proved to be data. Another 165 previously emitted data objects lost
credit and four new starts were proven. The six main executables alone account
for 143,749 owners. Emission counts do not measure execution coverage.

### Gap Corpus · MSVC VC8–14+ and MinGW

All six strict loads and catalogs passed at `77353221`. Discovery now keeps
proven `.rdata` switch cells out of pointer roots and rechecks independent
references. EH3 handles cookie validation, displaced frames and modern catch
metadata. Shared x86 changes cover SSE3/SSSE3 and SSE4.1 forms, TZCNT, and the
implicit EBP pop in `xbref._leave`. All seven historical LEAVE cases passed.

| Image | Emitted / proven | Refused | Previously blocked C++ catch owners emitted |
|---|---:|---:|---:|
| zdoom.exe | 17,021 / 17,022 | 1 | 36/36 |
| dhewm3.exe | 17,471 / 17,478 | 7 | 9/9 |
| base.dll | 8,618 / 8,630 | 12 | 143/143 |
| openttd.exe | 15,519 / 15,545 | 26 | 312/312 |
| chocolate-doom.exe | 1,646 / 1,648 | 2 | — |
| quake3e.exe | 2,847 / 2,852 | 5 | — |
| **Total** | **63,122/63,175 (99.916%)** | **53** | **500/500** |

- Refusals fell from 586 to 53 as the root set changed. Remaining blockers
  include 19 unlisted calls, nine overlaps and eight unproven switch bounds.
- **Differential judge** selected 270 functions, compiled 268 and passed 251
  on 4,887 valid vectors, with **zero C failures** and zero oracle exceptions.
  Seventeen had no valid vectors. Two `base.dll` owners emitted only in port
  mode. The judge discarded 204 invalid inputs.
- **Compiler coverage** was 291/291 generated units per compiler under
  `/TC /Zs /W4 /WX /fp:strict` with MSVC 14.38, MSVC 14.44 and clang-cl.
  All three also ran the EH fixtures. SIMD probes matched xbref in 8,568 C
  and 7,089 raw x86 comparisons.

## Live status

Results belong to the cited builds. Gameplay, video, advancing audio and at least
30 fps are required for staging. Quake II has separate software and OpenGL plans.

| Game | Verification stage | Evidence and next gate |
|---|---|---|
| Fallout Demo v2 | **Live verified and staged** | RTX 2080 laptop `425cd7a2`, Junktown, 62.70 fresh uploads/s |
| Quake II Test Stage 1 | **Live verified and staged** | Test laptop `78546b78`, headless demo1 gameplay, 49.32 and 41.22 fps |
| Quake II Test Stage 2 | **Local GL fixtures** | WGL and F6 checked. Confirm real `ref_gl.dll` selection and gameplay on a remote desktop |
| Project IGI | **Live verified and staged** | RTX 2080 laptop `b09f543e`, Trainyard, 30.01 fps. Launcher and hands-on checks pending |
| Halo Trial | **Live verified and staged** | Test laptop `19e41412a`, The Silent Cartographer. Select NO VSYNC in the game to lift the 30 fps cap |
| Fable TLC | **Live verified and staged** | RTX 2080 laptop `66fe67c45`, Oakvale. F6 replay matched, but checkpoint stalls exceeded 2 ms |
| Warlords III | **Launcher only** | Test laptop `43d424a3`, 44/44 launcher frames replayed. Single Player disabled before Tutorial |
| Black & White 1 | **Live verified and staged** | Test laptop `85e257e36`, Land 1 from the beach to the temple. Below the 60 fps target |
| Black & White 2 | **Live verified and staged** | RTX 2080 laptop `545371617`, Land 1 at 75.2 fps and Land 3 at 47 fps. F6 replays from boot |

### Verified captures

The images show the verified frames. Timings and captures can come from different runs.

#### Fallout Demo v2 · 640 × 480

| Menu · frame 390 · `57dd5155` | Junktown before movement · frame 3250 · `ec67eea5` |
|---|---|
| ![Fallout Demo main menu](docs/showcase/fallout_menu.jpg) | ![Fallout Demo gameplay in Junktown](docs/showcase/fallout_gameplay.jpg) |

- 1,095 fresh uploads in 17.462988 s. The display presented 144.02 times/s
  including repeats. Palette changes can leave RGB unchanged. The 34.29 ms p99
  frame production time missed the stricter 16.67 ms budget.
- WASAPI peak 0.441716, zero clipped samples, underruns or missing time.
  Production replay matched all 3,885 frames, ending at PCM `88e78927`.
- F6 at frame 3270 took 15.918 ms for 128 cached seeks, worst 0.304 ms.
  Nine probes returned draw ID 1 and exact RGB. Two fixed runs matched all
  3,480 records including 30 replayed frames after rewinding 3350 to 3320.

#### Quake II Test Stage 1 · 320 × 240

| Main menu · `d5838df1` | Firing on demo1 · frame 223 · `3ade4218` |
|---|---|
| ![Quake II Test main menu](docs/showcase/quake2_menu.png) | ![Quake II Test firing on demo1](docs/showcase/quake2_gameplay.png) |

- Two 120-present wall-clock windows (241–360) yielded 93 and 92 distinct
  XRGB hashes. PCM advanced in 120/120 intervals in both runs by 26,823 and
  32,093 sample frames. Physical audio delivery and display pacing remain open.
- Cancel at 220 preserved `a25c51a3 / ea83e2eb` (XRGB / PCM). Rewind to 170
  restored `b49310e2 / cff73ec1`. All 50 replayed frames matched video, audio
  and timestamps. No live pixel-pick result was reported.

#### Project IGI · Wave 2 · 640 × 480

| Main menu | Trainyard gameplay |
|---|---|
| ![Project IGI main menu](docs/showcase/igi_menu.png) | ![Project IGI at Trainyard](docs/showcase/igi_gameplay.jpg) |

- RTX 2080 laptop production build `b09f543e` delivered 301 distinct pictures over 300
  intervals in 9.995 s. Median 33 ms, p99 35 ms, max 36 ms. Gameplay follows
  the guest's 30 Hz tick. Mission loading still had a hitch of about 1.1 s.
- Main-thread CPU per frame fell from **56.91 to 21.55 ms** on the same 95
  replayed frames (**2.64×**). Baseline and optimized recordings matched
  **336/336 frames in each direction**, zero differences in video, guest time,
  audio hash or sample count. This compares two port builds.
- Physical WASAPI reported zero gaps or missing time at readings from frames
  400–1,200. The measured gameplay interval had 220,500 nonzero samples.
  Listening and mouse feel still need user checks.
- F6 ScrubPick callbacks distinguished world and HUD draws at 335 on the
  diagnostic build. Production also passed pick, cancel to 336 and commit to
  335. The physical F6 key was untested.
- Escape reached the guest for scene skip and pause. F10 opens the host menu.
  The staged Fallout and Quake II binaries predate that shared fix.

#### #4 Halo Trial · The Silent Cartographer (b30) · 2560 × 1600

| [Main menu](docs/showcase/halo_menu.jpg) | [Beach gameplay](docs/showcase/halo_gameplay.jpg) |
|---|---|
| ![Halo Trial main menu](docs/showcase/halo_menu.jpg) | ![Campaign HUD on the beach](docs/showcase/halo_gameplay.jpg) |

- Build `19e41412a` emitted **18,634/18,634** functions and bound **1,246/1,246**
  imports with 0 refusals and 0 hooks.
- Two 20-second runs on a test laptop averaged **85.2 / 86.4 fps** with **0 WASAPI
  audio gaps**. The p99 frame times of 20.38 / 22.30 ms exceeded the 16.67 ms budget.
- F6 replayed **2,190 frames** with matching pixels and PCM when rewinding
  from frame 2,250 to 2,190. Draw picking distinguished depth-tested world
  geometry (8, 9, 19, 622) from the HUD (630, 651, 693).
- A separate F6 check after 100 seconds took about a minute to open and had
  one 38 ms audio gap. The staged Fallout, Quake II and IGI builds predate
  the default save-folder fix.

#### #5 Fable: The Lost Chapters · Oakvale · 1024 × 768

| [Main menu](docs/showcase/fable_menu.jpg) | [Oakvale gameplay](docs/showcase/fable_gameplay.jpg) |
|---|---|
| ![Fable profile menu](docs/showcase/fable_menu.jpg) | ![Fable gameplay in Oakvale](docs/showcase/fable_gameplay.jpg) |

- The six-image build emitted **55,949/55,949** functions and bound **936/936**
  imports with 0 refusals and 0 hooks.
- The RTX 2080 laptop averaged **91.9 fps** in a 1920 × 1080 window and **58.3 / 56.0 fps**
  headless. The timed window run and both staged launches had **0 audio underruns**.
  The second launch offered Continue Game for the Default profile.
- Two 1,700-frame replays matched the recording's video and PCM hashes. F6
  replayed **1,799 frames** exactly and distinguished world draws from HUD draws.
  Active workers forced replay from boot. The longest checkpoint stall was
  **4.97 ms** against a 2 ms target. Verification covers early Oakvale only.

#### #7 Black & White 1 · Land 1 · 2560 × 1600

| [Main menu](docs/showcase/bw1_menu.jpg) | [Beach to temple](docs/showcase/bw1_gameplay.jpg) |
|---|---|
| ![Black & White main menu](docs/showcase/bw1_menu.jpg) | ![Land 1 gameplay](docs/showcase/bw1_gameplay.jpg) |

- Official port #1 at `85e257e36` emitted **43,527/43,527** functions and bound **2,571/2,571** imports across 12 images with 0 refusals and 0 hooks.
- Two 120.6 s runs averaged **36.9 / 36.8 fps** with non-silent 22,050 Hz WASAPI audio and **0 gaps**.
- F6 rewound from frame 11,612 to 11,611 with exact pixel and PCM hashes. After quitting at the temple, the second launch resumed there.

#### #8 Black & White 2 · Land 1 · 1920 × 1080 game mode

| [Main menu](docs/showcase/bw2_menu.jpg) | [Opening scene](docs/showcase/bw2_gameplay.jpg) | [Player control](docs/showcase/bw2_land1_hud.jpg) |
|---|---|---|
| ![Black & White 2 main menu](docs/showcase/bw2_menu.jpg) | ![The two advisors on Land 1](docs/showcase/bw2_gameplay.jpg) | ![Land 1 objectives and HUD](docs/showcase/bw2_land1_hud.jpg) |

- Official port #2 at `545371617` emitted **51,938/51,938** functions and bound **872/872** imports across four images with 0 refusals and 0 hooks.
- The RTX 2080 laptop displayed the game in a 1776 × 999 window. The images keep that size. Land 1 averaged **75.2 fps** twice with 0 audio gaps and 20.2 ms p99 frame time. Land 3 averaged **47 fps**.
- A separate staged launch had one 26 ms audio gap during loading. The second launch remembered the profile and loaded the save via Continue.
- F6 rewound 8,399 frames with exact pixels (`89692550`) and PCM (`579b2fe5`). Picking identified world draws through the glow layer and the HUD separately.
- Open effects prevent checkpoints, so rewinding from boot can take over 100 seconds.

## Boundaries and Win64 carry-over

- BW1 omits `Plug Ins/LanguageR.dll`, which needs the missing `LHMultiplayerD.dll`.
  No shipped script uses `LOAD_LANGUAGE`. Forcing it on a test map returned error 126 and Land 1 still ran.
- Black & White 2 uses the M60 input. The installed M54 executable has 29
  refused owners involving the excluded `stxt774` region. That region remains
  excluded in M60. The census makes no equivalence claim for M54.
- The separate `win64-x64-p0` branch contains `targets/win64_x64/` and
  `x64_core`. At `a8cb2bbe` five EXEs emitted **270,490/270,490** roots.
  Companion DLLs have separate counts. Chocolate Doom x64 with Freedoom reached
  **82.2825 fps** on E1M1, 80.2962 on repeat, headless with music disabled.
  The host, replay and proof workflow carry over. The guest ABI is different.

## Reviewer checks

Use the Win32 tests in an x64 VS prompt with `W32_DEMO` and `W32_IGI` pointing
to the respective demo executables and `W32_Q2TEST` to the extracted directory.
Use an x86 VS prompt for the core hardware probes and x64 for inline x87. Install Unicorn 2.1.4,
Capstone and pefile alongside pytest. After a shared core edit regenerate
forwarders with `python targets/x86_core/forward.py` before running checks.

```powershell
$env:W32_JOBS = '2'
$env:W32_MATRIX = '1'
python -m pytest -p no:cacheprovider -p no:faulthandler -q -ra targets/win32_x86/tests
python -m pytest -q targets/x86_core/tests/test_inline_x87.py
# In the x86 prompt, also set W32_JOBS to 2.
python -m pytest -p no:cacheprovider -p no:faulthandler -q -ra targets/x86_core/tests --ignore=targets/x86_core/tests/test_inline_x87.py
python targets/x86_core/forward.py --check
python tools/gen_codebase_map.py
python tools/merge_check.py --fast
python tools/merge_check.py --hooks-only
```

For standalone analysis see the [target design](../../docs/WIN32_X86_TARGET.md),
[discovery tool](tools/find_starts.py) and [catalog builder](tools/catalog_inputs.py).
To inspect a single function without building a runner, choose a proven address
from the generated TSV and substitute its address and candidate C file below.

```powershell
python targets/win32_x86/tools/find_starts.py GAME.exe LIST.tsv
python targets/win32_x86/tools/catalog_inputs.py GAME.exe LIST.tsv WS
python decomp.py --project WS prepare ADDR
python decomp.py --project WS check ADDR --work C_FILE
```
