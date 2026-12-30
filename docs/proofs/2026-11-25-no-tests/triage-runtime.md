# Port kit and runtime test decisions, 2026-11-25

[Full triage and totals](triage.md)


| File | Group | Tests | Decision | Why |
|---|---|---|---|---|
| `tests/test_aica_bank.py` | port kit and runtime | 13 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_arm7_native.py` | port kit and runtime | 1 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_arm7_scan.py` | port kit and runtime | 2 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_asan_landing.py` | port kit and runtime | 16 | CHECK | merge_check `landing` (a kit host-C change without an ASan: line, via tools/asan_landing.problems) |
| `tests/test_autoload.py` | port kit and runtime | 0 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_build_gc.py` | port kit and runtime | 19 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_dc_gdi_tracks.py` | port kit and runtime | 1 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_dc_state.py` | port kit and runtime | 0 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_dpimg.py` | port kit and runtime | 3 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_export_copy.py` | port kit and runtime | 2 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_fault_plant.py` | port kit and runtime | 1 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_file_menu.py` | port kit and runtime | 5 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_fn_values.py` | port kit and runtime | 8 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_game_log.py` | port kit and runtime | 4 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_game_o2.py` | port kit and runtime | 3 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_game_options.py` | port kit and runtime | 10 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_game_speed.py` | port kit and runtime | 13 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_gen_hw_alias.py` | port kit and runtime | 4 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_gen_port_fresh.py` | port kit and runtime | 2 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_gfx_aspect.py` | port kit and runtime | 7 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_host_libm.py` | port kit and runtime | 3 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_host_pace.py` | port kit and runtime | 6 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_kbm.py` | port kit and runtime | 0 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_kit_bu_game.py` | port kit and runtime | 5 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_kit_buimage.py` | port kit and runtime | 4 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_kit_diag.py` | port kit and runtime | 3 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_kit_gdfs.py` | port kit and runtime | 3 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_kit_guest_mirrors.py` | port kit and runtime | 3 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_kit_kamui1_flip.py` | port kit and runtime | 2 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_kit_kamui2.py` | port kit and runtime | 3 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_kit_media.py` | port kit and runtime | 6 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_kit_pad.py` | port kit and runtime | 7 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_kit_small.py` | port kit and runtime | 2 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_kit_vmulcd.py` | port kit and runtime | 6 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_live_input.py` | port kit and runtime | 6 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_lockstep.py` | port kit and runtime | 20 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_lockstep_emu.py` | port kit and runtime | 6 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_motion_check.py` | port kit and runtime | 4 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_move_tables.py` | port kit and runtime | 8 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_net_inputs.py` | port kit and runtime | 2 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_net_link.py` | port kit and runtime | 2 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_netplay.py` | port kit and runtime | 1 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_overlay_native.py` | port kit and runtime | 4 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_overlay_slots.py` | port kit and runtime | 12 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_overlays.py` | port kit and runtime | 11 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_pack_builds.py` | port kit and runtime | 10 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| retired frame test | port kit and runtime | 5 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_perf_late.py` | port kit and runtime | 5 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_perf_report.py` | port kit and runtime | 12 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_play_stats.py` | port kit and runtime | 8 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_port_arm7.py` | port kit and runtime | 6 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_port_audio.py` | port kit and runtime | 7 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_port_buttons.py` | port kit and runtime | 6 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_port_c.py` | port kit and runtime | 5 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_port_commit_stamp.py` | port kit and runtime | 4 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_port_coop.py` | port kit and runtime | 5 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_port_map.py` | port kit and runtime | 31 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_port_pad_assign.py` | port kit and runtime | 3 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_port_regress_filled.py` | port kit and runtime | 4 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_present_nowait.py` | port kit and runtime | 0 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| retired frame test | port kit and runtime | 12 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_pvr_decode_same.py` | port kit and runtime | 1 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_pvr_depth.py` | port kit and runtime | 1 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_pvr_modvol.py` | port kit and runtime | 1 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_pvr_pack.py` | port kit and runtime | 8 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_pvr_pack_bundled.py` | port kit and runtime | 9 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_pvr_pack_mips.py` | port kit and runtime | 7 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_pvr_palette.py` | port kit and runtime | 6 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| retired frame test | port kit and runtime | 15 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_pvr_shading.py` | port kit and runtime | 5 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_pvr_vram_dump.py` | port kit and runtime | 2 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_sat_perf.py` | port kit and runtime | 4 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_save_state.py` | port kit and runtime | 0 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_scene_dump_console.py` | port kit and runtime | 4 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_scene_dump_states.py` | port kit and runtime | 4 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_session_resume.py` | port kit and runtime | 2 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_show_count.py` | port kit and runtime | 0 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_sq_queue_only.py` | port kit and runtime | 2 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_ta_digest.py` | port kit and runtime | 10 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_tx_port.py` | port kit and runtime | 22 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_tx_stack.py` | port kit and runtime | 1 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_vram_init.py` | port kit and runtime | 2 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_vramread.py` | port kit and runtime | 10 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_window_place.py` | port kit and runtime | 9 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_work_counts.py` | port kit and runtime | 7 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_x360_call_perf_hook.py` | port kit and runtime | 2 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_x360_cb_delta.py` | port kit and runtime | 6 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_x360_eh.py` | port kit and runtime | 6 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_x360_hash_kept.py` | port kit and runtime | 3 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_x360_kit_pool.py` | port kit and runtime | 4 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_x360_mem_readable.py` | port kit and runtime | 4 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_x360_native_82a03608.py` | port kit and runtime | 2 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_x360_replay_race.py` | port kit and runtime | 6 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_x360_replay_stream.py` | port kit and runtime | 3 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_x360_setjmp.py` | port kit and runtime | 5 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_x360_shader_bytecode.py` | port kit and runtime | 6 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_x360_stencil.py` | port kit and runtime | 2 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_x360_tex_fast.py` | port kit and runtime | 2 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_x360_tex_gamma.py` | port kit and runtime | 4 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_x360_thread_list.py` | port kit and runtime | 1 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_x360_vconv.py` | port kit and runtime | 2 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
| `tests/test_x360_vtx_rows.py` | port kit and runtime | 3 | COVERED | port behaviour: a replay of a game compared with the live build shows it |
