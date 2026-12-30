# Win64 x64 · W64_PORT

W64_PORT translates Windows AMD64 executables and guest DLLs to restartable C.
All **279,824** EXE roots across eight ramps and **85,904** historical ecosystem roots emitted C.

## Live showcase · Chocolate Doom 3.1.1

| Menu | Freedoom Phase 1 · E1M1, frame 211 |
|---|---|
| ![Chocolate Doom menu](docs/showcase/chocdoom_x64_menu.png) | ![E1M1 gameplay](docs/showcase/chocdoom_x64_gameplay.png) |

At `a8cb2bbe` (MSVC 14.44, Freedoom 0.13.0, music off), two headless E1M1 runs measured **82.28 / 80.30 fps**
over presents 175–315. SDL input drove movement, turning and firing. Each run produced 116 distinct frames
and 149,452 nonzero stereo samples at 44.1 kHz with zero hooks.
F6 restored frame 280. All **35/35 frames and PCM blocks** replayed exactly.
Replay PCM SHA-256 was `f0f5664fdb01439e7c6aa0fc43fb4050a73e164515a24906fce96cdb4af803b2`.

## Live showcase · vkQuake 1.38.0 x64

| Menu · frame 85 | LibreQuake · `start.bsp`, frame 305 |
|---|---|
| ![vkQuake menu](docs/showcase/vkquake_x64_menu.jpg) | ![LibreQuake start map and HUD](docs/showcase/vkquake_x64_gameplay.jpg) |

At `9e751e06` the translated guest used SDL3 and real Vulkan 1.1 on an
RTX 4070 Laptop at 1280×720. Two runs with the NVIDIA driver selected
measured **42.36 / 42.72 fps** during gameplay (presents 151–305).
Including restore, replay and final capture, the runner measured
**37.175 / 37.520 fps**. The route opened the menu, moved and fired
on LibreQuake v0.09-beta with `+snd_filterquality 1`.

F6 restored frame 270 after frame 305. All **35/35 BGRA frames** and the
non-silent **44.1 kHz stereo PCM** replay window matched byte for byte.
The verification used `--headless --no-dialog --w64-verify --w64-trace`.

## Live showcase · SuperTuxKart 1.5

| Menu | Lighthouse race |
|---|---|
| ![SuperTuxKart menu](docs/showcase/stk_x64_menu.jpg) | ![Lighthouse gameplay](docs/showcase/stk_x64_gameplay.jpg) |

At `410aaa8b7`, two OpenGL runs measured **72.99 / 71.10 fps** over
frames 721–900, about 6.6× the 10.83 fps control. Both replayed **35/35**
Lighthouse frames and matching non-silent OpenAL PCM after F6. The build
had zero hooks, unresolved imports, refusals or `/W4 /WX` warnings.

All **21/21** tracks raced. Cornfield Crossing differed on the first
rewound frame. Keyboard play sustained **60.0 fps at 2560×1600** fullscreen
for 2:25. A 35–55 ms frame about once per second still misses the pacing
target. Use the keyboard only and leave **Connect to the Internet** off.
Enabling it exits the game. Settings and kart selection persist.

## Live showcase · Ramp #4 · Factorio 2.1.23 demo

| Main menu | Tutorial gameplay |
|---|---|
| ![Factorio main menu](docs/showcase/factorio_x64_menu.jpg) | ![Factorio tutorial](docs/showcase/factorio_x64_gameplay.jpg) |

At `00feb00a5`, two 1280×720 D3D11 runs on the test laptop measured **58.3 / 56.6 fps**
excluding checkpoint capture and restore, **19.8 / 20.4 fps** by wall clock.
Frames 1900–2265 had medians of 15.87 / **15.80 ms**. Each run produced
**275,714 nonzero PCM samples** in the gate window. F6 matched **35/35**
frames, draw counts and PCM. The build had zero hooks and zero warnings.

Wave A removed the repeated full copy behind the roughly six-second pause.
Cold checkpoints and dirty GPU resources can still block. The live pause
and both rates await remote remeasurement on the merged build.

## Live showcase · Ramp #5 · The Witcher 3 DX12

| Main menu · New Game | Kaer Morhen · 3D gameplay |
|---|---|
| ![DX12 main menu](docs/showcase/witcher3_x64_menu.jpg) | ![Kaer Morhen with HUD and minimap](docs/showcase/witcher3_x64_gameplay.jpg) |

At `e207ded13`, the test laptop reached the menu and Kaer Morhen with movement, camera input and
non-silent Wwise audio. The EXE and PhysX translated **152,731 functions** and bound
**1,044/1,044 imports** with zero refusals or hooks. Both captures predate the sound fix.
**HOLD** at **4.1–4.6 fps** against 30 fps. Audio varied across runs and one of 14 runs hung
on entering gameplay. That build could not save far allocations. The asynchronous presenter
and wide F6 path have synthetic coverage only. Live play defaults to OS threads unless `--mt-live off`, record, replay or `--w64-trace` is set.

## Live showcase · Ramps #7 and #8

| Coverage run on the test laptop at `fbb40ee2a` | Menu | Gameplay |
|---|---|---|
| Zemeroth 0.6.0 · AI turn | ![Zemeroth menu](docs/showcase/zemeroth_x64_menu.png) | ![Zemeroth battle](docs/showcase/zemeroth_x64_gameplay.png) |
| Teeworlds 0.7.5 · offline demo | ![Teeworlds menu](docs/showcase/teeworlds_x64_menu.png) | ![Teeworlds demo](docs/showcase/teeworlds_x64_gameplay.png) |

Both games ran in a 1280×720 window capped at 60 Hz with a Corsair keyboard attached. Startup times below begin at process launch.
Zemeroth opened no audio stream and paused 67–240 ms on clicks. Teeworlds played generated demos on `dm1` and `ctf2`.
With `snd_async_loading 0`, loading paused about 5 s, then 28 s of PCM played in 28 s with zero device gaps.

## Eight native AOT ramps

EXE totals exclude supplemental callbacks, EH and DLLs. The walker adds two SuperTuxKart thunks to the 270,490 at `4fb87d9b`.

| Stage | Input | .pdata rows | Roots translated | Refused | Runtime evidence |
|---|---|---:|---:|---:|---|
| 1 | Chocolate Doom 3.1.1 | 1,554 | 1,769 / 1,769 | 0 | Live headless E1M1, audio and F6 |
| 2 | vkQuake 1.38.0 x64 | 5,242 | 2,312 / 2,312 | 0 | Live headless Vulkan, audio and F6 |
| 3 | SuperTuxKart 1.5 | 28,572 | 29,827 / 29,827 | 0 | Live Lighthouse, OpenAL, F6 and 21 tracks |
| 4 | Factorio 2.1.23 demo | 102,604 | 87,600 / 87,600 | 0 | Live D3D11 tutorial, PCM and F6 |
| 5 | The Witcher 3 DX12 | 228,934 | 148,984 / 148,984 | 0 | Live menu, Kaer Morhen and Wwise. HOLD on fps and F6 |
| | **Stages 1–5** | | **270,492 / 270,492 (100.000%)** | **0** | |
| 6 | Vampire Survivors · IL2CPP | 315 | 374 / 374 | 0 | Unity D3D11 plan, one extra LEA callback. Individual module translation checks only |
| 7 | Zemeroth 0.6.0 | — | 6,393 / 6,393 | 0 | WGL · **59.0 fps**, first frame 0.60–0.92 s, 35-frame F6 pixels exact (silent) |
| 8 | Teeworlds 0.7.5 | — | 6,887 / 6,887 | 0 | SDL2/OpenGL · **60.0 fps**, first frame 1.75–2.21 s, 35-frame F6 pixels and PCM exact |

Stage 5 uses RSDS GUID `C592332D-580A-4A0D-BF6A-826181B23306`, age 1. Stage 6 has static coverage only.
Stage 8 includes the client (2,565), SDL2 (3,102) and FreeType (1,220). Its separate server resolves 118/118 imports.
Besiege (Unity Mono), Slay the Spire 2 (Godot C# with CoreCLR) and Bannerlord
(Mono or CoreCLR) remain coverage probes. Their managed JIT paths fall outside pure AOT.

## Crucible host imports

Across 31 titles and 65 images, the [resolver](port/tools/imports64.py) covered
**1,522/1,522 host pairs** (537 existing and 985 opt-in). Of 31,497 static slots,
2,957 required guest DLLs in that inventory. Host closure excludes guest exports,
computed lookups, live SDK behavior and startup. [Pack tests](tests/test_w64_crucible.py)
exercise the offline contracts.

## Local Steam translation census

The first six rows include supplemental callbacks and exception paths.
The final three count baseline roots. These static checks cover C emission only.
Slay retains the pinned **125,537/125,537** and adds three direct callees
and one callback, for **125,541/125,541** on the merged walker.

| Image | Emitted / walked | Coverage |
|---|---:|---:|
| Bannerlord.Native.exe | 66 / 66 | 100% |
| Bannerlord · TaleWorlds.Native.dll | 22,593 / 22,593 | 100% |
| VampireSurvivors.exe | 375 / 375 | 100% |
| Vampire Survivors · UnityPlayer.dll | 71,669 / 71,669 | 100% |
| Besiege.exe | 54,935 / 54,935 | 100% |
| SlayTheSpire2.exe | 125,541 / 125,541 | 100% |
| Vampire Survivors · GameAssembly.dll | 372,666 / 372,666 | 100% |
| FortressCraft Phoenix · UnityPlayer.dll | 62,450 / 62,450 | 100% |
| King of Crabs · UnityPlayer.dll | 56,718 / 56,718 | 100% |

[Switch bounds](translator/winx64/bounds.py) recover scheduled Clang guards
and distinguish adjacent signed tables. [Unsigned qword maximum](../x64_core/translator/x64/evex.py)
covers both VPMAXUQ sites in GameAssembly owner `18081a9e0`.

## Ecosystem hardening

The historical ecosystem audit loaded **10/10** binaries strictly. [Loader tests](tests/test_win64_ecosystem_hardening.py)
cover out-of-order Go `.pdata` rows, DevilutionX padding, chain identity, overlap rejection and switch targets
inside instructions. Discovery tracks the index through copies, masks, reloads and byte remaps.
Register writes and calls invalidate stale bounds.

| Image | Emitted / roots | Refused |
|---|---:|---:|
| Witcher 3 msvcp110.dll | 1,729 / 1,729 | 0 |
| SteamVR dxil.dll | 3,641 / 3,641 | 0 |
| Slay the Spire 2 clrjit.dll | 3,994 / 3,994 | 0 |
| vkQuake libcurl-x64.dll | 6,011 / 6,011 | 0 |
| GZDoom openal32.dll | 5,717 / 5,717 | 0 |
| DOSBox Staging 0.83.1 | 8,289 / 8,289 | 0 |
| Zemeroth 0.6.0 | 6,389 / 6,389 | 0 |
| Bannerlord TaleWorlds.Native.dll | 20,750 / 20,750 | 0 |
| DevilutionX 1.5.5 | 8,082 / 8,082 | 0 |
| Go replication-server.exe | 21,302 / 21,302 | 0 |
| **Total** | **85,904 / 85,904 (100.000%)** | **0** |

Replaying discovery from `86cee8ce` with the current emitter yields
**85,847/85,847**. The unified decoder retained every original libcurl
root. No input hit an incompatible instruction boundary or switch overlap.

[EVEX](../x64_core/runtime/x64_evex.h) and [SHA](../x64_core/runtime/x64_sha.h)
helpers cover observed forms without requiring host AVX-512 or SHA-NI.
[EVEX tests](../x64_core/tests/test_evex.py) compare 118 encodings × 144 inputs
per compiler. The ecosystem judge passed 10,080 comparisons across 280 functions
on three compilers. Another 68 bodies passed compilation only.
[CPU state tests](../x64_core/tests/test_ecosystem.py) cover status bits,
MMX and x87 aliases, FXSAVE/FXRSTOR and the virtual RDTSCP clock.

## Shared performance changes

* **Wave A** added [write-watch checkpoints](port/runtime/core/arena_snapshot.c),
  D3D11 resource shadows, [GL interop and triple PBOs](port/runtime/opengl/live.h)
  and status-bit liveness.
* **Wave B** tracks [D3D12 upload changes](port/runtime/d3d12/queue.c) and
  specializes proven calls with a [guarded indirect cache](port/runtime/core/fast_call.h).
* **Wave C** bounds [generated shards](port/tools/w64_shards.py) and
  [compiler bundles](port/tools/w64_compile.py). [Worker replay](tests/test_w64_waits.py)
  verifies F6 across parked waits and wakeups.
* **Wave D** skips unchanged [D3D11 setters](port/runtime/d3d11/bindings.c) before
  context exchange and dispatches [typed GL calls](port/tools/gl_codegen.py) by token.
  [GL state](port/runtime/opengl/submission.h) stays host-only and resets on restore.
  [Hot imports](port/runtime/core/hot.c) specialize TLS and FLS access. Register
  frames omit stores for XMM operands used only as values.

* [Status-bit liveness](../x64_core/translator/x64/flags.py) follows local
  successors across blocks and preserves observable flags at exits and calls.
* The [Win64 scalar mapper](port/runtime/core/w64.h) checks in-page
  1/2/4/8-byte accesses against the live arena break or a whole-page
  section permission table. Cross-page, partial-section, disallowed and
  custom-mapped accesses go to the original mapper. Stores retain Vulkan
  dirty tracking. The host permission table stays outside guest snapshots.
* Worker saves and F6 include ZMM0–31 and k0–7. Legacy XMM writes preserve
  higher lanes. VEX/EVEX destinations clear above their active width.
  Rewind buffers use the expanded layout and must come from the same build.

## From PE bytes to the shared host

1. [PE32+ reader](translator/winx64/pe.py) maps sections without starting a
   Windows process. It reads ordinary and delay imports, exports, DIR64
   relocations, TLS, CFG, CodeView and AMD64 runtime function records.
2. [Discovery](translator/winx64/discover.py) follows calls beyond `.pdata`,
   joins chained records and uniquely owned funclets, and bounds switch
   tables. [Language metadata](translator/winx64/eh.py) adds landing sites.
   DIR64 pointers seed executable roots independent of alignment. After
   strong roots, RIP-relative LEAs can add validated leaves when a bounded
   decode reaches a return or tail dispatch without crossing known code,
   operands, switch data or a section boundary.
   The decoder uses iced-x86. A separate Capstone audit is available.
3. [x64_core](../x64_core/translator/x64/lift.py) lifts decoded functions.
   The [differential judge](validate.py) compares generated C with independent
   references on closed slices. Guest registers, memory, flags and traps
   remain explicit.
4. [Module layout](port/tools/modules64.py) assigns disjoint guest addresses
   and applies DIR64 before decoding. [Generation](port/tools/gen_win64_x64.py)
   emits the mapped image, C units, bounded includes and `port.json`. Each
   guest call pushes a guest return PC. Direct calls to proven register-only
   leaves can spend a second dispatch in the caller. Guest exports bind
   directly. Import services and COM methods use guest tokens.
5. [Build planning](port/tools/w64_build.py) validates the manifest against
   [import allow-lists](port/tools/imports64.py) and [late lookup contracts](port/tools/contracts64.py).
   Unknown static bindings block the build. Guest callbacks execute through
   the dispatcher. Official paths use no runtime hooks or game patches.
6. The [desktop boundary](port/runtime/core/desktop.c) uses the shared
   [port/base](../../port/base) SDL3 host, D3D11 presentation, WASAPI output,
   input and F6 provider. Checkpoints include guest registers, image, heap,
   worker state and file offsets. Host pointers stay outside snapshots.

The generator accepts `--arena-mib` (16–4096). Defaults are 2048 for Factorio,
4096 for The Witcher 3 and 768 otherwise. Small F6 states keep v4. [V5](port/runtime/core/rewind64.h)
uses 64-bit offsets, committed runs and write watch. Snapshots share unchanged 64 KiB
blocks. Restore reopens files without reverting disk writes. File slots retain PGSTATE limits.

[Register frames](../x64_core/translator/x64/frame.py) preserve the dispatch budget
and yield at [polling loops](../x64_core/translator/x64/spin.py). Set `W64_REGISTER_FRAMES=off`
for the checked [local pass](../x64_core/translator/x64/locals.py). `W64_CALLS=off` disables
[direct-call pruning](../x64_core/translator/x64/interproc.py) and the per-site indirect cache.
`W64_VERIFY_LEAVES=auto` checks register-only integer and SIMD leaves against their
standalone bodies. Use `off` or a comma-separated list of guest VAs to limit it.
`w64_build.py --thin-lto` selects clang-cl and lld-link with `W64_JOBS` or `--jobs`.

## Guest pack isolation

All eight plans disable addons and have zero hooks. The table lists guest packs beyond `core` for the first five.
The [planner](port/tools/w64_build.py) validates each slot and late lookup. The shared host presents via D3D11.

| Input | Bound slots | Guest packs beyond core |
|---|---:|---|
| Chocolate Doom | 318 / 318 | sdl2, gdi, winmm, net |
| vkQuake | 479 / 479 | sdl3, vulkan, codecs, net |
| SuperTuxKart, 14 modules | 1,684 / 1,684 | opengl, audio, gdi, net |
| Factorio demo | 565 / 565 | winapi, ui, gdi, net, opengl, audio, eh, d3d11, platform |
| Witcher 3 DX12, EXE + PhysX | 1,044 / 1,044 | winapi, ui, gdi, net, audio, eh, d3d12, input, xaudio2, offline, vendor, platform |

### Stages 1–3

1. [SDL2](port/runtime/sdl2/) supplies Chocolate Doom's guest video,
   input and audio through the shared host. [Fixture](tests/test_w64_port.py).
2. [SDL3](port/runtime/sdl3/) and [Vulkan](port/runtime/vulkan/) handle
   vkQuake's window, device and offscreen swap chain. The live build
   added 107 address-taken leaves beyond the census and recovered switches
   with scheduled register restores. Mapped shadows upload dirty pages.
   Readback prefers host-cached memory. The [fixture](tests/test_w64_vkquake.py)
   exercises a synthetic backend and, with a configured SDK, the host ICD.
3. [OpenGL](port/runtime/opengl/) serves SuperTuxKart's 14-image plan.
   [Cross-DLL tests](tests/test_w64_stk.py) exercise DIR64 relocation,
   a MinGW C++ typed catch, WGL bitmap replay and audio.

### Stage 4 runtime boundary

Factorio has no direct D3D11 or DXGI imports and no delay slots.
The 42 late lookup candidates include five D3D11/DXGI creation names,
D3DCompile and XInput probes. The generator requires a library string,
procedure name and GetProcAddress import. Unused alternatives may
qualify. Unknown dynamic lookups return null.

* [AMD64 unwind](port/runtime/core/unwind.c) follows chained unwind codes
  to the primary record. [FH4](port/runtime/core/fh4.c) recognizes MSVC
  RaiseException arguments, searches compressed IP/state and try maps,
  runs guest cleanup actions, matches catchable types and resumes at the
  catch continuation. Nested rethrows, virtual-base adjustments, full SEH
  and epilogue decoding remain unsupported.
* [Static TLS](port/runtime/core/modules.c) puts the module vector at
  `gs:[0x58]`. A module's 32-bit index selects an eight-byte pointer to its
  thread-local template and zero fill. Dependency-first attach and reverse
  detach run guest callbacks. Dynamic TlsAlloc slots are separate.
* The [D3D11 pack](port/runtime/d3d11/warp.c) maps guest COM objects to
  the base D3D11 device and a separate context state. It supports one
  offscreen swap chain, D3DCompile, DXBC shaders, resource and state
  creation, drawing, dispatch and queries. Normal presentation stays on
  the GPU. [Rewind](port/runtime/d3d11/snapshot.c) reuses clean resource
  shadows and reads back GPU changes on demand. Restore rebuilds views,
  bindings and outstanding guest maps.
  In-flight GPU query results and multisample snapshots are unsupported.
* The [translated WARP test](tests/test_w64_d3d11_render.py) checks
  all 768 pixels of a textured quad with depth rejection, scissoring
  and blending. Four draw variants produced 960 passing samples.
  Compute wrote 123–126 to a UAV. Staging maps verified full and
  regional copies. The first GPU post avoided readback. Two restores
  reproduced the frame and draw count after a mapped vertex buffer,
  context clear, overwrite and resize.
* [Synthetic tests](tests/test_w64_factorio.py) check MSVC exceptions,
  per-thread TLS and a restored red target after a blue overwrite.

### Stage 5 runtime boundary

The EXE contributes 901 imports, including 362 guest PhysX bindings.
PhysX contributes 143 more. Both delay directories are empty.
The current plan lists 30 late lookup pairs separately.

* [Loader](port/tools/modules64.py) follows named and ordinal exports across
  guest images and explicit services. It rejects cycles, excessive chains
  and missing targets. Ordinary and delayed slots use the same resolver.
  Selecting guest curl also exercises the shipped Normaliz forwarder.
* [D3D12](port/runtime/d3d12/) supports direct and Streamline service
  imports. The SDK's `d3d12.dll` ordinal 101 binds to D3D12CreateDevice.
  Guest objects, GPU addresses and descriptors stay separate from host
  pointers. [Command lists](port/runtime/d3d12/commands.c) forward graphics
  and compute work, barriers, copies and resolves. [Submission](port/runtime/d3d12/queue.c)
  harvests write-watch pages and preserves pending writes across F6. Fence
  completion updates guest events and readback.
* [Presentation](port/runtime/d3d12/swapchain.c) rotates buffers on a
  single SDR chain. Three fenced slots hand off to D3D11 with GPU waits.
  [Rewind](port/runtime/d3d12/snapshot.c) rebuilds device resources and
  descriptors and restores the last frame. Closed lists are reconstructed
  on resubmission.
* The [translated WARP test](tests/test_w64_d3d12_render.py) checks both
  root signatures, graphics and compute PSOs, depth, fences, mapped constants
  and exact replay after resize. A [second fixture](tests/w64_dx12.c) checks PCM.
* [Contracts](port/tools/services64.py) include offline failures for HTTP,
  cloud and optional GPU features. The input pack uses recorded host pads.
  DirectInput8 exposes keyboard, mouse and an attached virtual pad through
  immediate state reads. XInput vibration stays virtual. WASAPI and XAudio2 share a [mixer](port/runtime/audio/mixing.h).
  Host pointers never enter the guest vtables.
* [Streaming](port/runtime/core/completion.c) completes disk I/O inline.
  Guest events, completion queues, processor affinity and timers rewind with
  the machine. Documents and AppData resolve below the portable saves/User tree.
  The [translated startup fixture](tests/test_w64_red.py) checks a queued bundle
  read, controller state, a WARP PSO, WASAPI, waveOut and exact sparse replay.
  Set W64_SHEX_IMAGE to the DX12 image to supply an embedded shader pair.
* Multisample snapshots, arbitrary heap aliasing, in-flight split
  barriers, DXR, DXC and complete audio graphs are outside the verified
  subset. White Orchard was not reached.

[Remote verifier](port/tools/verify_witcher3.ps1) checks cold and warm
runs before an optional White Orchard [route](port/runtime/core/route.c).

## Run the bounded checks

Run from here with Python 3.12, [requirements.txt](requirements.txt), pytest and an AVX2/FMA/F16C CPU.
Use VS 2022 Community (x64 MSVC 14.38, 14.44 and clang-cl) or set `VCINSTALLDIR` to the VC directory.

```powershell
$env:W64_TEST_GL = '1'
$env:W64_TEST_SDK = $env:VULKAN_SDK
python -m pytest -q ../x64_core/tests tests -p no:cacheprovider -p no:faulthandler
python validate.py --samples 55 --vectors 20 $doom $quake $kart $factorio $witcher
python witness.py --recovered $doom $quake
python witness.py $kart $factorio $witcher
python witness.py --vectors 20 --leaf 0x8f6920 $kart
python witness.py --vectors 20 --leaf 0x1e37440 $factorio
python witness.py --vectors 20 --leaf 0x15037f0 --leaf 0x1670be0 --leaf 0x1ad4780 $witcher
```

Set `W64_SHADER_DIR` to exercise DXBC and HLSL against WARP. At `df587cfe`
the five-image judge passed 20,784 C comparisons across the three compilers.
It checks registers, mapped pages, traps, defined flags, DF and MXCSR controls.
Sticky FP flags and internal x87 state are excluded.

## Generate and inspect in a fresh output directory

```powershell
python port/tools/gen_win64_x64.py $image $gen --addons off
python port/tools/w64_build.py $gen --exe $exe --addons off --plan-only
```

For SuperTuxKart supply the complete distribution. The EXE and OpenAL alone leave 125 unbound slots.
`--audit` permits a diagnostic plan only.

```powershell
python port/tools/gen_win64_x64.py "$bin/supertuxkart.exe" $gen --dll "$bin/OpenAL32.dll" --guest-dir $bin --addons off
```

Run full builds on assigned remote hosts only, with x64 SDL3. Keep `guest-args.txt` and `image.bin` beside the EXE.
Drive G overlays `assets` with `data/saves` in play, or `saves` under `--data-directory`.

```powershell
python port/tools/w64_build.py $gen --exe $exe --addons off --sdl $sdl
```

Supply Vulkan headers, loader and registry XML via `--sdk` or `VULKAN_SDK`. Use `W64_TEST_SDK` for the host ICD
or `W64_TEST_GL=1` for offscreen WGL. Restore requires the same live driver resources and open files.
The offline profile disables networking and compressed music playback.
