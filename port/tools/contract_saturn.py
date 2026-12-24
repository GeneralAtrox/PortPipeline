"""Saturn game.json keys shared by the port generator and the contract tables.

Nearest existing: contract_doc.py - its Saturn table moved here alongside contract_sdk.py.
"""
# game.json "saturn", the Saturn kit's (tools/gen_saturn.py and the gen_saturn_*.py it calls): key -> meaning
SATURN_KEYS = {
    "name": ("The game's name: the log, setup's messages and online play's check that both copies are the same game "
             "(`SAT_GAME_NAME`; default `Saturn game`)"),
    "image": ("The code image the port loads (a composite of the disc's code files until the disc loader replaces "
              "it); `--image` overrides"),
    "image_base": "Where it loads in work RAM",
    "image_files": ("Optional: the disc files of the code image, `[[\"/0\", \"0x06010000\"], ...]` (disc path, load address), as onboarding "
                    "composed `image`. With `image_sha256`, a run without `--image` makes the image from `--disc` (`sat_image.c`): a release has no "
                    "image.bin, and setup and verify refuse a disc that makes another (exit code 5). AutoOnboard writes both. Absent: the `image` file"),
    "image_sha256": "The SHA-256 of the image `image_files` makes (64 hex digits); required with it",
    "fallback": "Optional: `\"on\"` or `\"off\"`: `--fallback`'s default in this build (`sat_interp.c`), as the boot proved it: a launcher passes no flags",
    "allow_stubs": ("Optional: guest addresses (8-digit hex) the game may call with no translated function there, each returning 0; any "
                    "other such call ends the run (exit code 3; `--allow-stubs` for bring-up). `fallback` `on` interprets it instead"),
    "product": ("Optional: the disc header's product number; setup and verify refuse a disc with another (exit code "
                "5, `console_sat.c`). Without it, any Saturn disc is accepted"),
    "region_label": ("Optional: the disc this build accepts as setup's refusal names it (exit code 5), e.g. `USA (NTSC-U) "
                     "MK-81070 V1.003`; without it the refusal names the product or the code image's hash"),
    "region": "Optional: `PAL`, `NTSC-U` or `NTSC-J`, copied into `variants.json` by `package_release.py --variant`",
    "entry": "The guest function the port calls first (on the game's thread)",
    "entry_sp": "Its initial stack",
    "entry_gbr": "Optional: its initial GBR (default: `entry_sp`)",
    "boot_dir": ("Optional: the folder of the program the image starts at when it replaces the disc's first-read "
                 "loader (`/BOMSS`); the CD block's file system and the boot ROM's words at 06000ccc..06000cce hand "
                 "that folder to the game's file system, as the loader left them (`sat_cd.c`)"),
    "slave_sp": ("Optional: the slave SH-2's stack top (the game loads it from its own memory, which the translated "
                 "slave program does not run)"),
    "frame_hz": "50 (PAL) or 60 (NTSC); the vertical blank comes on the real clock",
    "exit_regs": ("The registers a function hands on at return besides r0 (the SH-2 asm of the game's library reads "
                  "them after a call): r4..r7 and r1..r3; a callee that never writes one hands the caller's back"),
    "vblank_flags": ("Optional: offsets from GBR of the bytes only the vertical-blank handler sets: a loop that "
                     "reads one waits for the vertical blank (`sat_vblank_wait`) instead of spinning"),
    "main_loops": ("Optional: the game's main loop functions: each call is a turn with nothing to do yet, and "
                   "enough of them in one vertical blank wait for the next (`sat_idle_turn`, `sat_sys.c`)"),
    "controller": ("Optional: `\"saturn\"`: the Saturn pad on the host's controller by default (A B X Y as they are, RB C, LB Z, "
                   "LT L, RT R, Start, the d-pad; the stick clicks, Back, Guide and the right stick unassigned), by the "
                   "host button each action reads (`sat_input.c`). The keyboard is game.json `keys`. The pad is still "
                   "named dreamcast in the log: the base has no per-console name (a proposal is in the handover). Absent: "
                   "the layout games made before it keep (C on RT, Z on LT, L on LB, R on RB)"),
    "confirm": ("Optional: the game's own button that moves on in its menus (`\"A\"` `\"B\"` `\"C\"` `\"X\"` `\"Y\"` `\"Z\"` "
                "`\"L\"` `\"R\"`), found by AutoOnboard's menu probe (`onboard_sat.py`): the kit puts it on the host's A "
                "(keyboard Z), and the Saturn button that had host A takes the host button confirm had, so every button keeps "
                "one (`sat_input.c`). Absent: the layout above unchanged"),
    "cancel": ("Optional: the game's own button that backs out of a menu (same values, not confirm's), found by the same "
               "probe: the kit puts it on the host's B (keyboard X) the same way. Absent: the layout above unchanged"),
    "smpc_intback": ("Optional: `\"hardware\"`: the SMPC's INTBACK peripheral report as the hardware gives it (SR bit 7 PDE, 6 "
                     "PDL, 5 NPE, 4 RESB never; the report per port, 32 bytes a packet; a CONTINUE is IREG0 bit 7 "
                     "inverted from the last one, a BREAK wins), which SBL games need to take the pad (`sat_smpc.c`). "
                     "Absent or `false`: the older report (SR 0x90, one packet, only a CONTINUE with bit 7 set), which a "
                     "game made before it, with its recordings, keeps"),
    "sound_cpu": ("`true`: SMPC SNDON starts a 68000 on the driver the game loaded into sound RAM, and the SCSP's "
                  "timers, interrupts and 32 voices run each frame (`sat_m68k*.c`, `sat_scsp*.c`); the mixed sound "
                  "goes to the wave device and, with `--wav FILE`, to a WAV file. `sound_clear` and `sound_stream` "
                  "are then unused. Emulated hardware: for bring-up and as the answer key for a native sound "
                  "driver, not the play path to keep (RUNTIME_TARGET.md)"),
    "sound_thread": ("With `sound_cpu`: absent or `true`, each frame's sound (the 68000 and the SCSP) runs on a worker "
                     "thread beside the game's next tick, the same as in step: the SH-2 side waits for it wherever it "
                     "reaches sound RAM, the SCSP's registers, SNDON/SNDOFF or a save state (`sat_scsp.c`). `false`: "
                     "in step on the game's thread, the answer key. Env `DP_SOUND_THREAD=0` or `1` overrides it for a run"),
    "sound_clear": "Sound-RAM mailbox bytes the missing 68K driver would clear",
    "sound_stream": ("The driver's stream-progress report: `start_addr`, `start_cmd`, `status_addr`, "
                     "`status_count`, `status_step`, `block`, `rate`"),
    "ground_shadows": ('The game\'s floor-shadow quads, `{"pmod": "0x0128", "srca": "0xa4ec"}`: VDP1 distorted '
                       "sprites with that draw mode and texture. Play runs draw them before the rest of the list, "
                       "so nothing standing on them is darkened (Display > Shadows, `--ground-shadows "
                       "under|original`; `sat_vdp1_list.c`). Check runs keep the game's order"),
    "widescreen": ("Optional: the picture composed wider than the screen in play runs (`sat_wide.c`, "
                   'RUNTIME_TARGET.md "Any aspect ratio"): `true` every picture, `"rbg0"` only pictures that show '
                   "RBG0 (a 3D floor)"),
    "wide_cull": ('Optional: `{"sgl": SGL\'s work area, "at": [the functions that read its window]}`: the game\'s '
                  "culling widened with the picture as those are entered (`sat_wide.c`). Robo Pit leaves it out: "
                  "its replay shows it changes the game"),
    "movie": ('Optional: the native movie player (`sat_movie.c`, `--movie-native`): `{"call", "name_arg", '
              '"skip_after_arg", "skipped", "screen", "open_blanks", "close_blanks", "reset_call"}` '
              "(`tools/gen_saturn.py` `movie_h`), and `skip_logos`, the opening logos `--skip-logos` skips "
              "(`sat_logos.c`)"),
    "twin_stick": ('Twin-stick in the game\'s fights, `{"fight": "0x0605acd0", "turn": ["LEFT", "RIGHT"], "strafe": '
                   '["L", "R"]}`: while the game runs `fight` (a function it runs only in a fight), the right stick '
                   "presses the `turn` buttons and the left stick held sideways the `strafe` buttons, by the pad's "
                   "action names (base `pad_twin.c`)"),
    "auto_load": ('The game\'s own load path, driven at boot when its save file is there, `{"file": "ROBO_PIT___", '
                  '"steps": [...]}`: each step waits for the game to enter (`enter`) or leave (`leave`) a function, '
                  'pressing `press` until then (one button, or several joined by `+` pressed together: `"UP+A"`), '
                  "and may put a 16-bit `poke: [address, value]` before it runs (base `autoload.c`, `sat_bup.c`)"),
    "netplay": ('Optional: online play for two (`sat_net.c`): `{"pad", "delay", "hash_every", "port", '
                '"test_byte"}`, and `menu`, `drop_ms`, `leave` and `show` for online play started from the game\'s '
                "own menus (`tools/gen_saturn.py` `netplay_h`, `gen_saturn_menus.py` `net_menu_h`); without it the "
                "build has none"),
    "team_fight": ("Optional: a four-robot fight played two against two (the game's `sat_team.c`, `--team-fight`): the game's "
                   "addresses and sizes (`tools/gen_saturn.py` `team_fight_h`)"),
    "level_edit": ('Optional: `{"schema": the game\'s level schema, relative to game.json, "level": its level '
                   "(default: the first)}`: the edited arena and the level editor's Saturn side (`sat_level.c`, "
                   "`tools/gen_saturn_level.py`)"),
    "menus": ("Optional: the kit's entries in the game's own menus (`sat_menus.c` and the game's `sat_lobby.c`, `sat_ladder.c`): "
              "the hub, its draw, box, cursor bar, text and sound, with `fight_choice` and `online` "
              "(`tools/gen_saturn_menus.py` `menus_h`)"),
    "menu_panel": ('Optional: `{"pmod", "color"}`, the menus\' half-transparent panel drawn by the presenter '
                   "(`sat_panel.c`, `--menu-panel`)"),
    "vdp2": ('Optional: `"gpu"`, `"resolution"` or `"soft"` (the default), where VDP2\'s planes are composed by default '
             "(`sat_v2p.c`, `--vdp2 gpu|soft|check`); `\"gpu\"` only once the game's check and shot proofs pass. `\"resolution\"`: "
             "a play run without `--vdp2` composes them on the GPU while the High Resolution add-on is on and VDP1 is drawn there, "
             "sampled at the picture's size (`sat_v2s.c`, `--vdp2-sharp on|off`), with the menu panel mixed there too; off, and in "
             "checks, the CPU as before"),
    "vdp1": ('Optional: `"gpu"` or `"soft"` (the default). `"gpu"`: a play run without `--vdp1` draws VDP1 on the GPU '
             "(`sat_v1g.c`) while the High Resolution add-on (`saturn_resolution`) is on, at its picture's size; off, and in "
             "checks, the software VDP1 as before"),
    "part_choice": ('Optional: a model part the player picks (`sat_part.c`, `--part-choice`): `{"title", "object", '
                    '"pdata", "points", "polygons", "drop_points", "max_points", "original", "choices": [[value, '
                    "label, edits], ...]}` (`tools/gen_saturn_heads.py` `part_choice_h`)"),
    "heads": ("Optional, needs `part_choice`: new head types after the game's own, from part_choice's versions "
              "(the game's `sat_heads.c`, `--new-heads`; `tools/gen_saturn_heads.py` `heads_h`)"),
}
