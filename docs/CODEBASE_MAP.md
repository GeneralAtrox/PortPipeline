# Codebase map

Start with the entry files below. Parentheses give file length in lines. Section counts include unlisted files.
Use these commands to search the tracked first-party sources, including files omitted here.

```text
py -3.12 tools/gen_codebase_map.py --find audio_out_steer
py -3.12 tools/gen_codebase_map.py --list port/base
```

`--find` matches definition names by substring, exact first. `--list` accepts any path fragment.
Stage new sources, run `py -3.12 tools/gen_codebase_map.py` and include this generated file in the commit.
Both merge gates check each section’s source fingerprint. See [TOOLS.md](TOOLS.md) for operator commands.

## Pipeline commands (3 files)

<!-- f434e780cd619668 -->
- `decomp.py` (219) PortPipeline: behaviour-checked function decompilation with… `main, retire_removed`
- `refine.py` (372) Readable stage commands `main, addresses`
- `xproject.py` (284) Reuse an earlier project's work in a new one `main, target_of`

## core (204 files)

<!-- 287de206334a1776 -->
- `core/agent.py` (553) One agent attempt: build a sealed sandbox `run_attempt, ret_reg`
- `core/agent_cli.py` (184) How one agent attempt's session starts with the claude preset `OutputCap, SpendMeter`
- `core/check.py` (462) The official judge `build, run_check`
- `core/doctor.py` (212) Workspace consistency `run_notes, check`
- `core/ghidra.py` (347) Headless Ghidra: one-time project setup and per-function… `whole_timeout, write_fsca_table`
- `core/lint.py` (191) Anti-cheat rules for the agent's C file `lint, strip_comments`
- `core/orch.py` (400) Orchestrator: a pool of workers `Worker, Orchestrator`
- `core/paths.py` (402) Locations, config and small shared helpers. `ghidra_base_for, ghidra_link`
- `core/port_map.py` (355) Port readiness map `Workspace, text_sha`
- `core/refine.py` (390) Readable stage, one function `refine, PassNotRecorded`
- `core/server.py` (114) Local web UI + JSON API (127.0.0.1 only). `serve, port_taken`
- `core/translate_stage.py` (189) The translator stage `translate, source_of`
- `core/ghidra_serve/TcHold.java` (152) TcServe's hold on TcPrepare's class `TcHold, write`
- `core/ghidra_shared/decode/TcDecode.java` (250) Ghidra's emulator decodes the instruction at the pc again on… `TcDecode, Kept`
- `core/ghidra_shared/emu/TcKeep.java` (148) Small per-step costs of the oracle `TcKeep, Fpu`
- `core/ghidra_shared/ppc/TcNaN.java` (55) NaN results on PowerPC `TcNaN`
- `core/rtx/job.py` (84) One function's facts for core/rtx/lift `make`

## port/addons (7 files)

<!-- 5e01dcf1b9791908 -->
- `port/addons/lua_mods/addon.c` (143) One VM on the guest thread. `mod_option, mod_profile`

## port/base (286 files)

<!-- 16ca6be086121209 -->
- `port/base/audio_out.c` (400) The sound output (audio_out.h) `audio_out_open, audio_out_steer`
- `port/base/game_options.c` (207) Per-game options (console.h PortOption) `port_option_find, port_options_option`
- `port/base/host_main.cpp` (187) The program's entry `main, option`
- `port/base/host_menu.cpp` (222) Shared menus and shortcuts for the Phangrade title bar. `menu_attach, pause_locked`
- `port/base/input.c` (375) Host input for players 1..8 `input_key_code, input_option`
- `port/base/perf.c` (400) The Core's sampler and per-frame record: see perf.h. `perf_thread_stack, perf_thread`
- `port/base/port_addon.c` (245) Static tables and recorded menu picks follow game_options.c. `port_addon_register, port_addons_init`
- `port/base/present.c` (400) Present the aspect-fitted frame with borders. `present_show, gfx_back_rtv`
- `port/base/save_state.c` (381) Save states: the file (save_state.h). `save_state_provider, save_state_has_provider`
- `port/base/session.c` (395) The session recording `session_option, session_put`
- `port/base/media/adx.c` (133) CRI ADX ADPCM, from the format's public descriptions `adx_open, adx_coefs`
- `port/base/template/console_template.c` (157) A new console's side of the port base `port_main, port_vblank_count`
- `port/base/tests/test_rewind.cpp` (287) From a scratch directory in an MSVC developer shell `main, session_replaying`

## port/imgtool (10 files)

<!-- cc8db567c0fe31c5 -->
- `port/imgtool/include/dpimg.h` (105) dpimg: PortPipeline's small image library `dpimg, dpimg_cmp`
- `port/imgtool/src/dpimg_io.c` (149) dpimg images and files `dpimg_copy, dpimg_error`

## port/native (1 file)

<!-- 791e5b418731529b -->
- `port/native/console_native.c` (238) The game-owned renderer mode's kit `port_main, port_vblank_count`

## port/pvr (49 files)

<!-- a0499e91605afb2f -->
- `port/pvr/pvr_draw.c` (400) Draws a scene into the frame target `pvr_render, pvr_render_buffered`
- `port/pvr/pvr_tex.c` (383) Decoded textures, cached by what the texture unit reads `pvr_tex_option, pvr_tex_writes`
- `port/pvr/tools/replay_host.c` (115) Standalone host for the PVR tool `main, rdc_pre_device_init`

## port/runtime (115 files)

<!-- 1ddb9f5a930cef44 -->
- `port/runtime/aica.c` (395) The AICA's voices and CD input (aica.h), mixed in software. `aica_next_frames, aica_limit_mix`
- `port/runtime/console_dc.c` (255) The Dreamcast kit's side of the port base `MenuCheck, console_guest_ptr`
- `port/runtime/dispatch.c` (301) Calls into guest code. `dispatch_count, dispatch_report`
- `port/runtime/guest_mem.c` (396) Guest RAM: one 16 MB shared section mapped at 0x8c000000 `guest_mem_init, dc_utlb_array`
- `port/runtime/main.c` (396) Dreamcast port kit `port_main, port_exit`
- `port/runtime/gfx/dc_draw.c` (127) The base owns frame and draw lifetimes. `dc_draw_copy, dc_draw_configure`
- `port/runtime/tx/tx_rt.c` (396) Translator C in the port `TxWord, port_tx_u2f`

## port/saturn (137 files)

<!-- e0b3e9501e810a33 -->
- `port/saturn/sat_audio.c` (219) The sound out: the SCSP's mixed samples `sat_audio_silent, sat_audio_ahead`
- `port/saturn/sat_input.c` (173) The control pad: the Saturn digital pad's 16 buttons `sat_pad_attach, console_actions`
- `port/saturn/sat_main.c` (374) Saturn port kit: the machine's start-up `port_main, KitRun`
- `port/saturn/sat_mem.c` (377) The Saturn's SH-2 bus for translated code `sat_mem_init, sat_mem_cpu`
- `port/saturn/sat_vdp1.c` (398) VDP1 rasterizes the list into its drawing framebuffer. `Pt, Draw`
- `port/saturn/sat_vdp2.c` (362) VDP2: composes the picture from the scroll planes NBG0..NBG3 `Top, sat_v2_word_rgb`
- `port/saturn/none/sat_hooks_none.c` (7) The empty game table
- `port/saturn/tools/test_seek.c` (64) Check the CD command and its next periodic position report on a… `main, sat_disc_open`

## port/sdk (42 files)

<!-- 39a102132b216bba -->
- `port/sdk/gdfs.c` (340) Platform layer: the gdFs file system `gdfs_lba, Gd_StreamGetStat`
- `port/sdk/kamui2_scene.c` (259) Platform layer: Kamui 2's scene `Km_WaitVSync, Km_GetFrameCounter`
- `port/sdk/maple_pad.c` (378) Platform layer: the Maple bus peripherals `MapleInfo, MapleDevice`
- `port/sdk/sy_sys.c` (207) Platform layer: Shinobi's system services on the host. `Sy_CfgInit, Sy_CfgExit`

## port/shell (2 files)

<!-- dccc378c1e604b63 -->
- `port/shell/shell.c` (86) The empty game window

## port/tools (143 files)

<!-- 12fe0ca42e0ec57e -->
- `port/tools/build.py` (391) Generate, configure and build a game's port `run, main`
- `port/tools/gen_port.py` (378) Generate a game's port files from its decomp workspace and… `main, args_parse`
- `port/tools/gen_saturn.py` (398) Saturn port generator `main, check_keys`
- `port/tools/nativiser.py` (400) The nativiser (docs/NATIVISER.md) `main, make_copy`
- `port/tools/perf.py` (384) The Core's performance toolkit `main, run_exe`
- `port/tools/regress.py` (200) The regression run `main, parse_script`
- `port/tools/replay_compare.py` (384) Two builds (or one build with two sets of switches) against each… `main, pad_bytes`
- `port/tools/tests/test_gfx_oracle.py` (181) Positive controls, planted defects and CLI checks for time-… `GraphicsOracle, scene`

## targets/dreamcast_sh4 (198 files)

<!-- dbe9463ecaf35069 -->
- `targets/dreamcast_sh4/hooks.py` (62) Dreamcast hooks (core/target_hooks) `stamp_scope`
- `targets/dreamcast_sh4/translate.py` (70) DP's translator contract `main, bodies_of`
- `targets/dreamcast_sh4/ghidra_lang/install_lang.py` (162) Install the patched SH-4 language "SuperH4:LE:32:tcfix" into the… `main, frchg_new`
- `targets/dreamcast_sh4/ghidra_scripts/TcCatalog.java` (339) Writes a JSON catalog of every function with difficulty features `TcCatalog, readString`
- `targets/dreamcast_sh4/ghidra_scripts/TcOracle.java` (395) The emulator oracle `TcOracle, Result`
- `targets/dreamcast_sh4/ghidra_scripts/TcPrepare.java` (401) Prepares one function for decompilation `TcPrepare, calledBy`
- `targets/dreamcast_sh4/port/wince/startup.c` (211) Native Windows CE startup probe. `WinCE_Start, CeSection`
- `targets/dreamcast_sh4/runtime/runner.c` (305) Test runner: executes the decompiled function on every vector… `main, thunk_args`
- `targets/dreamcast_sh4/runtime_rd/rd_runner.c` (270) Readable-C test runner `main`
- `targets/dreamcast_sh4/template/TcInputs.java` (333) Test-input generation `TcInputs, Vec`
- `targets/dreamcast_sh4/tools/prs.py` (101) Sega's PRS compression `main, PrsError`
- `targets/dreamcast_sh4/translator/sh4translate/translate.py` (212) SH-4 machine code -> C `FunctionTranslator, translate_function`
- `targets/dreamcast_sh4/translator/tools/regress.py` (154) Rerun DP's judge on every matched function of the Dreamcast… `main, judge`
- `targets/dreamcast_sh4/xemu/xe_sq.c` (150) xemu's store queues `xe_sq_callee, xe_sq_entry`

## targets/gamecube_ppc (196 files)

<!-- 2161565141674fd5 -->
- `targets/gamecube_ppc/hooks.py` (275) GameCube PowerPC hooks `run_check, stamp_scope`
- `targets/gamecube_ppc/translate.py` (99) DP's translator contract `main, summaries_ready`
- `targets/gamecube_ppc/ghidra_scripts/TcCatalog.java` (167) Writes a JSON catalog of every function with difficulty features `TcCatalog, readString`
- `targets/gamecube_ppc/ghidra_scripts/TcOracle.java` (398) The emulator oracle `TcOracle, Result`
- `targets/gamecube_ppc/ghidra_scripts/TcPrepare.java` (319) Prepares one PowerPC function for decompilation `TcPrepare, summary`
- `targets/gamecube_ppc/match_include/gc_types.h` (19) Fixed-width types for original-style C compiled by CodeWarrior
- `targets/gamecube_ppc/port/runtime/gc_gx_efb.c` (370) EFB copies `gx_efb_copy, gx_efb_clear`
- `targets/gamecube_ppc/port/runtime/gc_gx_submit.c` (195) Track GX's immediate-context bindings and submit adjacent… `gx_submit_init, gx_submit_map`
- `targets/gamecube_ppc/port/runtime/gc_main.c` (291) The kit's start-up `port_main, gc_state_main`
- `targets/gamecube_ppc/port/runtime/gc_mem.c` (316) Guest memory for the port form `gc_mem_init, gc_mem_dma`
- `targets/gamecube_ppc/port/tools/gc_lua.py` (30) GameCube map selection and dependencies. `prepare`
- `targets/gamecube_ppc/runtime/runner.c` (189) Test runner: executes the decompiled function on every vector… `main, thunk_args`
- `targets/gamecube_ppc/runtime_rd/rd_runner.c` (154) Readable-C test runner `main`
- `targets/gamecube_ppc/template/TcInputs.java` (479) Test-input generation for the GameCube PowerPC target `TcInputs, Vec`
- `targets/gamecube_ppc/tests/display_efb.c` (398) Run against the GX replay host. `gc_gpu_replay`
- `targets/gamecube_ppc/tools/rvz.py` (649) Random-access reads from a WIA or RVZ GameCube disc image `main, ZstdError`
- `targets/gamecube_ppc/translator/ppctranslate/translate.py` (785) PowerPC 750CL (Gekko) machine code -> C `Facts, Signature`
- `targets/gamecube_ppc/translator/tools/regress.py` (57) Regression check: translate and judge again `main`

## targets/gba_arm7 (44 files)

<!-- 3daf03fe751bff63 -->
- `targets/gba_arm7/port/runtime/gba_main.c` (281) gba main module `port_main, gba_host_frame`
- `targets/gba_arm7/port/tools/gba_ppu_ref.py` (261) Render recorded GBA scanlines using NumPy layer masks and… `Scanline, half`
- `targets/gba_arm7/tools/gba_sps_to_sav.py` (141) Convert GameShark Advance / Action Replay SharkPortSave `main, detect_rom_save`
- `targets/gba_arm7/translator/gba_translate.py` (128) Translates a flat GBA ROM's ARM and Thumb code to portable C `translate, main`
- `targets/gba_arm7/translator/rt/gba_cpu.h` (152) the guest state and helpers the GBA ARM7TDMI translator's C `gba_cpu`

## targets/genesis_m68k (55 files)

<!-- 3d2ec73e03444e46 -->
- `targets/genesis_m68k/build.py` (149) Build the native dispatcher for a supplied cartridge and… `build, audio_objects`
- `targets/genesis_m68k/differential.py` (189) Single-step compiled Genesis cases against an external Musashi… `setup, classify`
- `targets/genesis_m68k/gen_host.c` (393) gen host module `genesis_open, port_main`
- `targets/genesis_m68k/session.cpp` (7) session module `genesis_attach_session`
- `targets/genesis_m68k/translate.py` (221) Bounded vector-rooted discovery and native C emission for linear… `CartInsn, decode`
- `targets/genesis_m68k/addons/sonic3_widescreen/build.py` (13) Only the three verified 2 MiB retail revisions share these…
- `targets/genesis_m68k/audio/audio.cpp` (347) audio module `Synth, ChipState`

## targets/n64_mips (90 files)

<!-- 646a24ed05fe7317 -->
- `targets/n64_mips/hooks.py` (60) DP target hooks. `prepare, oracle_files`
- `targets/n64_mips/translate.py` (32) One invocation or many core.tx_child requests. `main`
- `targets/n64_mips/ghidra_lang/install_lang.py` (94) Build a private Ghidra language module from the operator's… `run, config`
- `targets/n64_mips/ghidra_scripts/TcCatalog.java` (45) TcCatalog module `TcCatalog`
- `targets/n64_mips/ghidra_scripts/TcOracle.java` (101) TcOracle module `TcOracle, Trace`
- `targets/n64_mips/ghidra_scripts/TcPrepare.java` (33) TcPrepare module `TcPrepare`
- `targets/n64_mips/n64ref/cpu.py` (288) Direct MIPS III execution from guest words `CPU, divide`
- `targets/n64_mips/port/runtime/n64_ai.c` (91) n64 ai module `audio_open, audio_clear`
- `targets/n64_mips/port/tests/test_wave2.c` (81) Synthetic PI, FlashRAM, mapped execution and packed audio checks. `main, voice_gain`
- `targets/n64_mips/port/tools/gen_n64.py` (111) Build a cartridge-specific N64 port in the integration directory. `build, copy_asan`
- `targets/n64_mips/runtime/runner.c` (44) runner module `main`
- `targets/n64_mips/template/TcInputs.java` (12) TcInputs module `TcInputs`
- `targets/n64_mips/tools/n64rom.py` (70) Identify a cart by bytes `normalize, metadata`
- `targets/n64_mips/translator/mipstranslate/ir.py` (23) Scalar expression widths distinguish sign-extended words from… `Expr, literal`
- `targets/n64_mips/translator/tools/regress.py` (123) Check hand-specified outcomes `main, examine`

## targets/saturn_sh2 (117 files)

<!-- 27ee806fc1cf390c -->
- `targets/saturn_sh2/hooks.py` (13) Saturn hooks (core/target_hooks) `stamp_scope`
- `targets/saturn_sh2/translate.py` (78) DP's translator contract `main, entries_of`
- `targets/saturn_sh2/games/dragon_force_us/validate.py` (131) Verify Dragon Force US battle setup using the disc overlay and… `require, digest`
- `targets/saturn_sh2/ghidra_scripts/TcCatalog.java` (346) Writes a JSON catalog of every function with difficulty features `TcCatalog, readString`
- `targets/saturn_sh2/ghidra_scripts/TcOracle.java` (413) The emulator oracle `TcOracle, Result`
- `targets/saturn_sh2/ghidra_scripts/TcPrepare.java` (385) Prepares one function for decompilation `TcPrepare, calledBy`
- `targets/saturn_sh2/port/sat_call_check.inc` (111) Interpreter equivalence checks `sat_check_counts, sat_check_report`
- `targets/saturn_sh2/runtime/runner.c` (184) Test runner: executes the decompiled function on every vector… `main`
- `targets/saturn_sh2/runtime_rd/rd_runner.c` (221) Saturn SH-2 readable-C test runner `main`
- `targets/saturn_sh2/template/TcInputs.java` (335) Test-input generation `TcInputs, Vec`
- `targets/saturn_sh2/tools/nativise.py` (193) Select Saturn nativiser passes for a port generated by… `main, parse_passes`
- `targets/saturn_sh2/translator/sh2translate/translate.py` (1711) SH-2 machine code -> C `TranslateError, TargetFacts`
- `targets/saturn_sh2/translator/tools/cdiff.py` (109) Which functions' C a translator change moves `main, load`

## targets/xbox360_ppc (400 files)

<!-- 71b050b6ed31b932 -->
- `targets/xbox360_ppc/hooks.py` (64) Xbox 360 hooks (core/target_hooks) `run_check, build_sandbox`
- `targets/xbox360_ppc/translate.py` (90) DP's translator contract `main, summaries_ready`
- `targets/xbox360_ppc/ghidra_scripts/TcCatalog.java` (178) Writes a JSON catalog of every function with difficulty features `TcCatalog, readString`
- `targets/xbox360_ppc/ghidra_scripts/TcOracle.java` (400) The emulator oracle `TcOracle, Result`
- `targets/xbox360_ppc/ghidra_scripts/TcPrepare.java` (369) Prepares one Xbox 360 function for decompilation `TcPrepare, summary`
- `targets/xbox360_ppc/port/games/mega_man_10/xb_game.h` (12) What the kit knows of this game by address.
- `targets/xbox360_ppc/port/games/puzzle_quest_2/rebuild.py` (60) Rebuild the Puzzle Quest 2 host against the verified local guest… `prepare, rebuild`
- `targets/xbox360_ppc/port/games/renegade_ops/join.py` (105) Join translated Renegade Ops XEX workspaces before compiling the… `join, shader_bundle`
- `targets/xbox360_ppc/port/games/too_human/xb_native_th.c` (148) Too Human: native rewrites of translated game functions. `fn_82a03608`
- `targets/xbox360_ppc/port/games/viva_pinata/refresh_shaders.py` (36) Rebuild the paired Viva Pinata shader inputs for the cached-… `refresh`
- `targets/xbox360_ppc/port/runtime/xb_main.c` (393) Kit startup: --image IMAGE.bin --entry HEX `port_main, KitRun`
- `targets/xbox360_ppc/port/runtime/xb_mem.c` (350) Guest memory: one 4 GB host reserve; the regions the game has… `xb_mem_init, xb_mem_readable`
- `targets/xbox360_ppc/port/tests/run_xb_net.py` (90) Run a test-instrumented Xbox 360 title twice with isolated data… `main, fixture`
- `targets/xbox360_ppc/port/tools/survey.py` (97) Survey of a loaded Xbox 360 image `survey, main`
- `targets/xbox360_ppc/runtime/runner.c` (195) Test runner: executes the decompiled function on every vector… `main, thunk_args`
- `targets/xbox360_ppc/runtime_rd/rd_runner.c` (140) Readable-C test runner `main`
- `targets/xbox360_ppc/template/TcInputs.java` (393) Test-input generation for the Xbox 360 PowerPC target `TcInputs, Vec`
- `targets/xbox360_ppc/tools/pe.py` (82) The PE image inside an Xbox 360 executable `PeError, pe_sections`
- `targets/xbox360_ppc/tools/vote_ghidra/TcVote.java` (204) Leg B of the instruction vote `TcVote, Case`
- `targets/xbox360_ppc/translator/tools/regress.py` (63) Regression check: translate a fixed list of functions again `main`
- `targets/xbox360_ppc/translator/xenontranslate/translate.py` (152) Xenon (Xbox 360) PowerPC machine code -> C `FunctionTranslator, translate_function`
- `targets/xbox360_ppc/xemu/xe_fpu.c` (120) xemu (Xenon): the floating-point instructions `xe_lfs_bits, xe_exec_fpu`

## targets/xbox_x86 (339 files)

<!-- 39e312fba6fc70d4 -->
- `targets/xbox_x86/hooks.py` (43) Original Xbox hooks `run_check, prepare`
- `targets/xbox_x86/translate.py` (43) DP's translator contract `main`
- `targets/xbox_x86/ghidra_scripts/XbFloat.java` (25) The xmm side of the slice judge's answer key `XbFloat`
- `targets/xbox_x86/port/addons/deathrow_8p/build.py` (6) Only the European v2 executable has a verified controller and… `generate`
- `targets/xbox_x86/port/addons/deathrow_desktop/build.py` (8) Append desktop controls and presentation without shifting legacy… `generate`
- `targets/xbox_x86/port/addons/deathrow_online_ui/build.py` (7) PAL v2. `generate`
- `targets/xbox_x86/port/addons/deathrow_sprint/build.py` (6) The movement call sites and decoded stick layout are specific to… `generate`
- `targets/xbox_x86/port/addons/hitz_controller_icons/build.py` (140) Draw both prompt sets and pack the matching integration's… `tile, catalogue`
- `targets/xbox_x86/port/addons/hitz_desktop/build.py` (8) European NHL Hitz 2003. `generate`
- `targets/xbox_x86/port/addons/mechassault_coop_campaign/build.py` (7) Campaign co-op for MechAssault retail. `generate`
- `targets/xbox_x86/port/addons/mechassault_online/build.py` (7) Enable original menu networking on the verified MechAssault… `generate`
- `targets/xbox_x86/port/addons/mechassault_pads/build.py` (6) Route the second local controller on the verified MechAssault… `generate`
- `targets/xbox_x86/port/addons/nhlhitz_online_ui/build.py` (9) European NHL Hitz 2003: online play in the game's own menus. `generate`
- `targets/xbox_x86/port/addons/pc_slai_content/build.py` (114) European v4 Phantom Crash add-ons and offline conversion of the… `generate, read`
- `targets/xbox_x86/port/addons/phantomcrash_online_ui/build.py` (8) European v4 Phantom Crash: online play in the game's own menus. `generate`
- `targets/xbox_x86/port/runtime/xbp_display.c` (186) Menu and command line share the same settings words. `xbp_display_register, xbp_display_option`
- `targets/xbox_x86/port/runtime/xbp_dsound_mix.c` (378) DirectSound's buffers as voices `xds_pcm_open, xds_stems_begin`
- `targets/xbox_x86/port/runtime/xbp_main.c` (400) Boot the XBE and pace the guest at Swap. `port_main, rw_main`
- `targets/xbox_x86/port/tools/xbp_tx.py` (78) Translates every catalogue function of an original Xbox… `rev, translate_all`
- `targets/xbox_x86/runtime/xb_x87.c` (373) The x87 instructions of translated original-Xbox code `xb_fpush, xb_fpop`
- `targets/xbox_x86/runtime_rd/rd_rt.h` (7) rd rt interface
- `targets/xbox_x86/tests/test_rewind.c` (173) Real Win32 write watch and scratch journal with a synthetic… `main, rw_main`
- `targets/xbox_x86/tools/coff.py` (181) Original Xbox XDK static libraries `LibError, field_size`
- `targets/xbox_x86/translator/xbx86/dispatch.py` (118) Additional port switch proofs for jumps whose predecessors are… `edge_table, closed_table`
- `targets/xbox_x86/xbref/fpu.py` (351) xbref: the x87 state and instructions (arithmetic: x87.py). `reset, st`

## tools (171 files)

<!-- 5b363e0769b3168f -->
- `tools/doctor.py` (39) Workspace consistency check `main`
- `tools/game_setup.py` (399) One command from a Dreamcast `main, sha256`
- `tools/gen_codebase_map.py` (228) Locate source definitions and generate the tracked codebase… `main, sources`
- `tools/jobreg.py` (518) Job registry: every heavy job `main, settings`
- `tools/landing_gate.py` (265) The two-tier landing gate `run, main`
- `tools/merge_check.py` (380) the checks a merge to master must pass `main, read`
- `tools/port_map.py` (189) Port readiness map `main, private_copy`
- `tools/regress.py` (275) Pattern regression suite `main, auto_jobs`
- `tools/route_check.py` (295) Route check: one game's disc through the Game Monitor's own steps `run, Route`

## tools/AutoOnboard (66 files)

<!-- 9e509746f9df08f3 -->
- `tools/AutoOnboard/autoonboard.py` (621) New-game onboarding in one resumable command `main, Ctx`
- `tools/AutoOnboard/onboard_selfcheck.py` (277) Self-check of the kit's imports for each console's steps `run, main`
- `tools/AutoOnboard/onboard_stages.py` (474) The stages of tools/AutoOnboard/autoonboard.py `StageError, NotBuilt`

## tools/GameMonitor (126 files)

<!-- e57b3f34c6ff751e -->
- `tools/GameMonitor/Start Game Monitor.bat` (7) Start Game Monitor module
- `tools/GameMonitor/app/gm_jobs.py` (209) which machine holds each live game's inputs for steps 2-4 and 6 `moved, ws_row`
- `tools/GameMonitor/app/gm_onboard.py` (240) step 1 (Onboard): can it start `disc_seen, disc_of`
- `tools/GameMonitor/app/gm_queue.py` (190) the fix queue, one JSON file per item under .data/queue/ `load, waiting`
- `tools/GameMonitor/app/server.py` (367) Game Monitor helper `main, H`
- `tools/GameMonitor/app/web/main.js` (97) Game Monitor, slice 1: the shell (menu, routing, clicks). `route, draw`
- `tools/GameMonitor/app/web/nativiser.js` (41) Game Monitor, slice 4: step 4 (Nativiser). `nativTop, nativSlow`
- `tools/GameMonitor/app/web/perf.js` (81) the Performance page. `perfLoad, perfChart`
- `tools/GameMonitor/live/gitssh.py` (10) ssh for git (GIT_SSH_COMMAND) when the remote is laptop2

## tools/blackbox (25 files)

<!-- 74edd75584f02126 -->
- `tools/blackbox/blackbox_vlm.py` (163) Black-box VLM playtester `main, arguments`
- `tools/blackbox/server.py` (82) Start llama-server hidden for the black-box runner and stop it… `serve, main`

## tools/design_discover (6 files)

<!-- 3ca8490db84abc4e -->
- `tools/design_discover/axes.py` (72) Pair a movement field with the neighbouring field the same… `read, response`

## tools/fid_scripts (5 files)

<!-- 65cebbd821387e38 -->
- `tools/fid_scripts/SdkFidPrep.java` (49) Post-import step for one SDK library object `SdkFidPrep, isCode`

## tools/ghidra_tools (5 files)

<!-- cb2f66941ea44d18 -->
- `tools/ghidra_tools/TcOverlay.java` (64) Load a Dreamcast overlay binary into an already-analyzed main-… `TcOverlay`

## tools/qa (49 files)

<!-- a83d835d2734d787 -->
- `tools/qa/ref_xemu.py` (297) Stock xemu as the Original Xbox reference `main, StartupInfo`

## tools/tests (3 files)

<!-- a69b978dc2320c83 -->
- `tools/tests/test_gen_codebase_map.py` (137) Check the tracked codebase guide `run, LiveDefinitions`
