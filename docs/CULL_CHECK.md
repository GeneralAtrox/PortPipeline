# The widescreen cull check

A 4:3 game shown wide can still cull against its old 4:3 view: an object whose box lies wholly in a side strip is
never submitted, so it pops in and out at the old edge. The cull check finds that from a headless replay, names the
functions that decide it where it can, and writes one line into the game's gap report.

## One command per game

```
py -3.12 port/tools/cull_check.py --qa GAME [--exe BUILD] [--game-json PATH] [--project GAME_FOLDER] [--out DIR]
```

It runs the game's deepest in-game QA scene (`tests/qa_scenes/GAME.json`, the command line `tools/qa_sweep.py` builds)
at 16:9 with `--wide-check`, then:

| Step | What | Verdict? |
|---|---|---|
| Three-way | `wide_cull_signals.py`: the same scene again at 4:3. Where the 4:3 run's draws wholly past its view stop sharply (a drop of 5x or more over 0.1 of width) at c inside (1, 1/e), the game culls there; if the wide run stops drawing at c·e too (inside the frame), objects are missing in the strips. No knowledge of the game's code is needed | yes, for every game: CLEAN, MISSING OBJECTS, or NOT TESTABLE (no drop to judge, no objects) |
| Statistic | `wide_cull_check.py scan`: objects followed frame to frame; moving objects that appear or vanish wholly in a side strip against those that do so at the frame's edge | a hint only |
| Oracle | where the cull can be switched off (game.json `wide_cull`, the N64's G_CULLDL, the Saturn's SGL window): the same scene with `--wide-check-cull-off`; every object drawn in the wide run and missing in the 4:3 run, wholly in a side strip, is a cull | yes where it exists: 10 or more objects is MISSING OBJECTS |
| Picture | the three frames with most missing area, run again with `--wide-check-shots`, 4:3-cull beside wide, missing objects boxed | |

Output: `OUT/cull_check.json`, a stage result (`stage`, `status` pass/fail/unknown, `message`, `numbers`, `paths`),
copied to `GAME_FOLDER/.work/onboard/cull_check.json` with `--project`. AutoOnboard's gaps stage adds its message to
GAPS.md and its `wide culls` number to `gaps.json` (`tools/AutoOnboard/onboard_cull.py`), which the Game Monitor reads.

## Finding the functions that cull

```
py -3.12 port/tools/wide_cull_search.py --qa GAME --game-json PATH [--viewport ADDR | --probe-exe BUILD] --gen-dir BUILD_gen --out DIR
```

Without `--viewport`, one run of any build dumps guest RAM in play and the address is found: every address the
translated C names whose four floats read as a 4:3 screen rectangle (640, 480 and 0, 0 or 320, 240).

Given the guest address of the four floats the game culls against (W, H, X, Y), it takes every translated function
whose C names them, plus the entries just before one, builds a copy of the port with all of them wrapped and each
switchable (game.json `wide_cull` with `"search": true`, `--wide-cull-only`), and runs the oracle once per candidate.
`search.json` ranks them by the objects each one brings back; `cull_check.py` puts the chosen ones in its line.
Dreamcast builds only for now.

## The record (what the analysis reads)

The analysis (`port/tools/wide_cull_check.py`) needs Python and numpy only and imports nothing of any console. Any
renderer, ours or another project's, can feed it by writing these two files into one folder per run.

`objects.bin`: one 48-byte little-endian record per 3D object drawn, in draw order:

| Field | Type | Meaning |
|---|---|---|
| frame | u32 | the presented frame, 1 the first; every record of one picture shares it |
| verts | u32 | vertex count (0 if not known) |
| id | u64 | the object's identity, stable across frames: a hash of what it looks like (render state, texture), never of where it is; 0 is not recorded |
| x0 y0 x1 y1 | f32 x4 | its screen box in the whole wide frame's normalised coordinates: -1..1 across, -1..1 up or down |
| z0 z1 | f32 x2 | depth range (1/w or w), 0 if not known |
| order | u32 | its number in the frame |
| vblank | u32 | the console's tick when it was drawn (for a reader's own use) |

Only perspective objects go in: flat 2D (HUD, menus, fades) is left out by the recorder. Boxes wider or taller than 80%
of the frame (skies, backgrounds) are dropped by the analysis.

`objects.json`: `{"format": 1, "edge": E, "frames": N, "objects": M, "console": "...", "game": "..."}`, where E is the
old 4:3 view's edge in frame half-widths (0.75 at 16:9).

Two runs of the same input, one wide-culled and one 4:3-culled, give the oracle; one run gives the statistic.

## Per-console recorders

| Console | Hook | What an object is |
|---|---|---|
| Dreamcast | `port/pvr/pvr_wide_check.c` | a textured, non-flat PowerVR batch (list, ISP, TSP, TCW) |
| N64 | `targets/n64_mips/port/runtime/n64_wide_check.c` | a batch's perspective triangles grouped by guest vertex address |
| Original Xbox | `targets/xbox_x86/port/runtime/xbp_wide_check.c` | a full-screen perspective draw after `widen_projection` (textures, shaders) |
| GameCube | `targets/gamecube_ppc/port/runtime/gc_wide_check.c` | a perspective GX primitive while the Hor+ display copy is drawn |
| Saturn | `port/saturn/sat_wide_check.c` | one VDP1 polygon or distorted sprite (screen space, no depth) |
| Xbox 360 | none | vertices are transformed by the game's own shader on the GPU: no CPU box |

The switch that keeps the 4:3 cull for the oracle is `g_wide_cull_off` (`port/base/present_wide.c`), read by
`port_wide_cull_begin` (game.json `wide_cull`), `port/runtime/dc_wide_clip.c` (its `sdk` functions), the N64's `outside()` (`n64_gbi.c`) and the Saturn's
`sat_wide_cull_at`.
