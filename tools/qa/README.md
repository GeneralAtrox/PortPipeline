# Native-port QA suite

The native sweeps and [black-box runner](../blackbox/README.md) share model presets,
reference comparison and GPU triage. `blackbox_vlm.py` runs the same screenshot-based
session over a real window or `StepGame`. Its console and game profiles declare supported
[CLI flags and pipe protocol](../blackbox/RECOMP_TESTING_CLI_GUIDE.md). Native co-op
and the boot mapper also use `StepGame`. The N64 explorer below adds RAM watches,
checkpoint backtracking and route search.

## Contents

- [End-to-end automation flow](#end-to-end-automation-flow)
- [Blackbox vs. full coverage](#blackbox-vs-full-coverage)
- [Showcase: caught, fixed, rerun](#showcase-caught-fixed-rerun)
- [Four-stage runs](#four-stage-runs) and the reference sections below it

## End-to-end automation flow

```mermaid
flowchart TD
    A["1. Setup and region contract<br/>variants.json, exit code 5"] --> B["2. All-levels sweep<br/>every course, stage and level"]
    B --> C["3. Emulator render-pass comparison<br/>.qasnap vs FlycastHelpers / YmirHelpers / XemuHelpers"]
    C --> D["4. Real-clock checks<br/>60 FPS, silent headless audio, freezes &le; 250 ms"]
    D --> E["5. Multiplayer mandate G1-G6<br/>mp_mandate_runner.py, 2-4 local peers"]
    E --> F["6. Two-machine network gate<br/>host + remote peer over a real LAN"]
    B -- "crash, hang, stub, bad picture" --> X["Fix in the port or the kit"]
    C -- "proven port or exporter bug" --> X
    D -- "late frames, gaps, underruns" --> X
    E -- "desync, wrong camera, lost save" --> X
    F -- "desync under loss" --> X
    X -- "rerun the same stage" --> B
```

Every stage is headless and bounded, and a failure is fixed in the port or the shared kit, then the
**same** stage is run again. Nothing is marked passing by hand.

### 1. Setup and the multi-region contract

A release ZIP may hold one build per region. `port/tools/package_release.py --variant` writes
`variants.json` (`{"schema": 2, "variants": {ID: {region, label, executable, product}}}`, built by
`port/tools/variants_manifest.py`), with each build at `runtime/<ID>/port.exe`. A build that does not
accept the player's disc (game.json `regions` rows for Dreamcast, `product` / `region_label` for Saturn,
`boot_sha256` otherwise) refuses it with **exit code 5**, naming the discs it does accept. The launcher
tries the matching region first and moves to the next build only on exit code 5; any other exit code is
a real failure. See `port/CONTRACT.md` and `port/tools/region_config.py`.

### 2. All-levels sweep

`level_census.py`, `level_finder.py` and `level_sweep.py` ([details](#all-levels-sweep)) load every
reachable level, course or stage headless and gate each one: the frame is reached, no crash or hang, no
stubbed function hit, the picture is not black, flat or flickering, audio is neither silent nor clipping,
and both wings are drawn in a wide frame. `level_collage.py` lays the results out for review.

### 3. Emulator `.qasnap` render-pass comparison

`lockstep_snapshot_runner.py` captures the port at vblank *T*, exports a `.qasnap` (machine state, or a
GPU pack for Xbox), and steps a paused reference helper for the next *K* vblanks:

| Console | Helper | What is replayed |
|---|---|---|
| Dreamcast | `FlycastHelpers` | The machine state at *T* |
| Saturn | `YmirHelpers` | The machine state at *T*, interrupt handlers included |
| Xbox | `XemuHelpers` | A GPU pack (`GPU0`, `RAM0`, `FIFO`): no disc and no guest code |

Each pass is scored with SSIM, MAE and a changed-pixel count. **An emulator difference is a hypothesis,
not a verdict**: emulators have their own bugs. Only a difference traced to a port or exporter bug is
fixed; the rest are recorded with the reason.

### 4. Real-clock 60 FPS and silent headless audio

Fixed-clock runs cannot judge speed or sound, so this stage runs on the real clock
(`mp_mandate_runner.py --check-perf`, `log_and_audio_gate.py`):

- **Frame time:** 99% of frames within 16.67 ms (60 FPS); every stall longer than **250 ms** is a freeze
  and fails the run.
- **Audio:** `--headless` (and `--no-window`) forces SDL's silent dummy audio device, which consumes sound
  at the real device's pace. The mixer's peak, clipping, gap and underrun counts and `--audio-dump` WAVs
  are exactly as in a play run, but nothing reaches the speakers.

### 5. Unified multiplayer mandate (`mp_mandate_runner.py`, G1-G6)

`mp_mandate_runner.py` starts 2-4 isolated local peers per title in `mp_mandate_manifest.json` and drives
each one along its route in `mp_mandate_drivers.py` (inputs in `mp_mandate_inputs.py`, Xbox 360 titles in
`mp_mandate_x360.py`). The checks live in `mp_mandate_checks.py`:

| Gate | Checks |
|---|---|
| G1 | The live `Online` lobby opens, and `Watch Host` gates every guest's pads while the host picks |
| G2 | N-seat (`--seats 2..4`) lockstep: 100% of per-tick state hashes agree across all peers |
| G3 | Rollback parity: rollbacks resolve with 0 resyncs, and every rolled-back tick lands on the agreed hash |
| G4 | Camera mode: own-screen titles give each seat its own full-screen view and FOV; couch co-op titles share one fixed view; the Scrub view is read-only |
| G5 | A confirmed shared save or loot round-trip: what the host writes, every guest reads back |
| G6 | Offline 1P (`peers=0`, `--verify-solo-load`): the guest's synced co-op save reopens solo |

```powershell
py -3.12 tools/qa/mp_mandate_runner.py --list
py -3.12 tools/qa/mp_mandate_runner.py --game <id> --seats 4 --verify-solo-load --check-perf --out .work/qa/mp
```

### 6. Two-machine physical network gate

The last gate repeats a multiplayer session between a host and a remote peer on two physical machines
over a real LAN, with packet loss, and requires zero desyncs. Loopback passes do not replace it.

## Blackbox vs. full coverage

A port gets useful results with no changes at all. Full coverage needs a few hooks from the port.

| Capability | Blackbox mode (no port changes) | Full coverage (the port exposes) |
|---|---|---|
| Boot and scripted inputs | Yes: launch, `--pad` scripts, `StepGame` | - |
| Real-clock FPS and audio telemetry | Yes: frame times, mixer peak, gaps, underruns, WAV dumps | - |
| Frame-diff anomaly detection | Yes: black, flat, flicker and frozen frames | - |
| Crash and fault capture | Yes: exit codes, fault logs, hang detection | - |
| Deterministic lockstep proof | No | A RAM / state hash per tick (`mp_kit.h`) |
| Emulator render-pass comparison | No | A `.qasnap` exporter (machine state or GPU pack) |
| Multiplayer mandate G1-G6 | No | A route in `mp_mandate_drivers.py` and a manifest entry |
| All-levels sweep | Boot route only | Level triggers: `level_force` file swaps or RAM writes |
| Multi-region release | Single build | `variants.json` and region rows that refuse with exit code 5 |

## Showcase: caught, fixed, rerun

Three ports on three consoles, each run through the flow above. Every image comes from the
automation's own output.

### NHL Hitz 2003 (Xbox)

![NHL Hitz 2003: port vs XemuHelpers GPU replay, with the difference x4](docs/showcase/nhlhitz_xemu_parity.png)

![NHL Hitz 2003: host and guest seats at the same ticks with identical state hashes](docs/showcase/nhlhitz_2p_lockstep.png)

- **Caught:** near-zero SSIM on the rink lighting in the XemuHelpers sweep, `26-27.5 ms` p99 tick spikes
  in `xbp_vsh_draw`, and `949` audio gaps.
- **Fixed:** NV097 lighting (now SSIM `0.99476-0.99837` against XemuHelpers); a 4-wide SIMD
  `xbp_vsh_draw` (`12.8-14.6 ms` p99, picture unchanged at SSIM `1.000000`); a `-11%` audio steer
  and a mixer pump in `xb_tick`.
- **Rerun:** `369/369` loopback checks, and a `7,000`-frame 4P physical network gate with `0` desyncs.

### Hydro Thunder (Dreamcast)

![Hydro Thunder: all 14 courses captured by the level sweep](docs/showcase/hydrothunder_14_courses.png)

![Hydro Thunder: port vs FlycastHelpers per course, with the difference x4](docs/showcase/hydrothunder_flycast_diff.png)

![Hydro Thunder: four seats, each with its own full-screen camera](docs/showcase/hydrothunder_4p_own_screen.png)

- **Caught:** dark guest gauges and a crash on a 2-slot message, a 1-frame translucent-effect rollback
  leak in `fv_hide.c`, and gaps in the loading presentation.
- **Fixed and rerun:** all `14/14` courses at `60.0 FPS` with `0` audio underruns and `0` freezes;
  FlycastHelpers render-pass SSIM up to `0.99965`; four independent own-screen cameras with `0` desyncs.

### Blast Chamber (Sega Saturn)

![Blast Chamber: port vs YmirHelpers replay of the same .qasnap](docs/showcase/blastchamber_ymir_parity.png)

![Blast Chamber: four-player gameplay in lockstep](docs/showcase/blastchamber_4p_gameplay.png)

- **Caught:** missing IPL interrupt handlers in the `.qasnap` replay, and a `15-45 ms` hitch once a
  second on the game thread from `port/base/rewind.c`.
- **Fixed:** the IPL handlers are restored (SSIM `0.999108` against YmirHelpers), and rewind compression
  moved to a background worker thread (`3.053 -> 0.611 ms` median capture).
- **Rerun:** `10,650/10,650` 4P hashes matched at `60.0 FPS`, with `0` late frames and `0` audio gaps.

## Four-stage runs

```powershell
py -3.12 tools/qa/run_4stage.py --game all --dry-run
py -3.12 tools/qa/run_4stage.py --game <slug> --stages 1,2,3,4 --minutes 5 --vlm-preset rtx5080-volume
```

`--game` accepts a library key, scene slug or `all` for installed Dreamcast, Saturn, GameCube,
GBA, Xbox and Xbox 360 games. Stage 0 checks freshness and skips prior passes unless `--force` is set.

1. Distil and verify the boot route, or run the Xbox 360 guide script.
2. Sweep levels against emulator references and triage flagged checkpoints.
3. Play solo with add-ons off and check logs and recorded audio on replay.
4. Play co-op with add-ons on, repeat the gates and check declared Dreamcast or Xbox network peers.

Stages 3 and 4 share one local server. Set `LLAMA_SERVER`, `VLM_MODEL` and `VLM_MMPROJ`,
or supply `--endpoint URL` for fallback. `--dry-run` prints commands without launching them.
The default output folder `.work/qa4/` contains `qa_4stage_summary.json` and `QA_4STAGE_REPORT.md`.
Exit 1 indicates failure and 2 indicates blocked checks when none failed.

## Files

| File | Does |
|---|---|
| `lockstep_snapshot_runner.py` | Captures a `.qasnap` at vblank T and compares the next K vblanks with a paused emulator helper. |
| `mp_mandate_runner.py`, `mp_mandate_checks.py` | The multiplayer mandate: 2-4 local peers per title and gates G1-G6. |
| `mp_mandate_drivers.py`, `mp_mandate_inputs.py`, `mp_mandate_x360.py` | Per-title routes and inputs, and the Xbox 360 titles. |
| `ref_compare.py` | Score one native image against `--reference` or `--checkpoint`, or match a `--native` folder to `--ref-dir` within `--window N`. |
| `rdc_inspect.py` | Triage a checkpoint, capture an external `--exe` or extract `passes.json` from `--rdc-input` XML/RDC. |
| `level_census.py` | Finds a disc's 3D level files from their vertex data, offline. |
| `level_containers.py`, `level_vertices.py`, `level_x360.py` | Its unpackers and vertex detector. |
| `level_finder.py` | Decides how each level is forced, and writes the sweep manifest. |
| `level_sweep.py` | Loads every level headless and gates each one. |
| `dual_oracle.py` | Votes an N64 port against ares-64 and ParaLLEl-N64. |
| `route_gen.py` | Drafts a route (goals per step) from game strings and a walkthrough. |
| `vlm_explore.py` | One model-steered session along a route. |
| `vlm_pool.py` | Many sessions on one model server: fanout or beam. |
| `vlm_workers.py`, `vlm_endpoint.py`, `vlm_step.py` | The request queue, endpoints, port processes and step backends. |
| `vlm_steer.py`, `cycle_guard.py` | The ten fixed steering profiles and the loop breaker. |
| `vlm_server.py` | Owns server commands and presets for both runners. Holds a local or SSH server for one job. |
| `playtest_summary.py` | One report of a run for the agent that acts on it. |
| `n64_build.py`, `n64_parallel.py`, `save_fuzz.py` | N64 QA builds, the second N64 reference, bad-save cases. |

The port's side lives in `port/base`:

| File | Port option | Does |
|---|---|---|
| `qa_step.c` | `--step-ipc PIPE` | Stops the guest between commands: step, read RAM, checkpoint, backtrack, emit a recording. Only consoles that set `PORT_CONSOLE_STEP_SAFE`: the N64 and Mega Drive kits. |
| `qa_force.c` | `--qa-vfs`, `--qa-ram`, `--qa-vfs-trace`, `--qa-ram-dump` | Forces a level by swapping files or writing RAM, for the sweep. |
| `scene_radar.c` | none yet | Ranks moving objects from the frame's geometry. The N64, GameCube and Dreamcast draw paths submit to it, but nothing turns it on or reads it yet: the explorer does not use it. |

The explorer's backends, promotion and QA scenes are N64 only today.

## Setup

- Windows, Python 3.12 with `numpy`.
- A port built from this kit. For N64, `py -3.12 tools/qa/n64_build.py` builds the QA copies into
  `.work/qa-builds/n64/<game>` (`n64_run.exe`). Never build over an installed port.
- For the explorer: a llama.cpp `llama-server` and the model files (see [Models](#models)).
- The game's ROM or disc. It stays outside the repository, as do run folders and frames.

Run heavy jobs through the job registry (`tools/jobreg.py`), from the repository root.

## All-levels sweep

```powershell
py -3.12 tools/qa/level_census.py <disc, ROM or folder> --out .work/qa/census.json
py -3.12 tools/qa/level_finder.py <slug> --census .work/qa/census.json --out .work/qa/levels.json
py -3.12 tools/qa/level_sweep.py <slug> --manifest .work/qa/levels.json --out .work/qa/sweep
```

1. **Census.** `--console auto|xbox|x360|dc|gc|sat|n64`. Keeps files whose vertices span a world.
2. **Finder.** A `level_force` block in `tests/qa_scenes/<slug>.json` comes first (file swaps with
   `--qa-vfs`, or RAM writes with `--qa-ram`). Without one it tries a file swap on a group of level
   files and checks that the picture changes. Anything else is reported `needs_level_force`.
3. **Sweep.** Gates: the frame is reached, the picture is not black or flat, no A/B/A flicker, audio
   neither silent nor clipping, and both wings drawn with `--wide`. `DUPLICATE_LOAD` means the force
   did not take. `--only ID` runs one level.

Emulator comparison is optional: `--emu-dir DIR` (one PNG per level id) or `--emu-cmd`, which must
keep the emulator off the desktop. For N64, `dual_oracle.py` votes with two emulators: it reports a
port bug only when both agree and the port matches neither.

## Autonomous explorer

### 1. A route

A route (`phangrade.qa_route.v1`) names watched RAM fields and a list of steps, each with a goal in
words and RAM conditions for success and failure. `tests/qa_routes/sm64.json` is the working example.

```powershell
py -3.12 tools/qa/route_gen.py --game <id> --disc <ROM> --walkthrough guide.md --out route.json
```

The draft has goals only. **Measure the RAM conditions yourself**: an empty `advance_when` never
counts as success. `--gates` carries conditions over from an existing route of the same game.

| Route field | Meaning |
|---|---|
| `watch` | `name: [address, struct format]` of each RAM value read after every move. |
| `stuck` | `fields`, `distance`, `moves`: less than `distance` over `moves` decisions is a stall. |
| `stuck.height` | Optional: one of `fields` to leave out of movement, so jumping in place is a stall and does not outrank walking. Leave it unset where climbing is progress. |
| `steps[].controller` | `menu` or `nav3d`. |
| `advance_when`, `fail_when` | RAM conditions that finish or undo a move. |
| `checkpoint_when`, `near_when`, `wait_when` | Keep a position, steer finely, wait without the model. |

### 2. A starting state

The explorer starts from a save state with a PNG of the same name beside it (`seed.state`,
`seed.png`). Make both in one headless, fixed-clock run of the port: fixed `--pad` inputs to the
starting point, then `--state-save V:1` and `--shot V,seed.png` at the same vertical blank `V`.
Copy the saved state to `seed.state`. Keep the save folder (`--saves`) with it: replays need both.

### 3. The model server

```powershell
py -3.12 tools/qa/vlm_server.py --host vlm-host --server <llama-server.exe> --model <model.gguf> --mmproj <mmproj.gguf> --ttl 3600
```

The paths are on the machine that runs the server. It forwards `http://127.0.0.1:18558`, the
explorer's default endpoint. The server is in a Job Object: it ends when this command ends or goes
silent, so no GPU memory is left behind. `--local` runs it on this machine. A command after `--` runs
while the server is up.

Defaults: `--parallel 2`, `--ctx-size 4096` (raised to 2048 per slot when smaller),
`--image-min-tokens 256`, `--image-max-tokens 320`, alias `lumine2-en`.

### 4. One session

```powershell
py -3.12 tools/qa/vlm_explore.py --route route.json --seed seed.state --saves <dir> --exe <n64_run.exe> --out .work/qa/one --run-qa
```

`--step-ipc PIPE` drives a port that is already waiting instead of `--exe`; add `--verify-exe` for
the replay check. `--limit` is decisions (default 45).

### 5. Ten sessions

```powershell
py -3.12 tools/qa/vlm_pool.py --route route.json --seed seed.state --saves <dir> --exe <n64_run.exe> --out .work/qa/ten --mode beam --slots 2
```

- Every session is its own headless port process, with its own step pipe, data, save and temp folders.
  Only the process handle that started one ever stops it.
- `--mode fanout` (default): independent sessions, one steering profile each. Every completed route
  is replayed without the model, promoted to a QA scene and swept (`--no-sweep` to skip).
- `--mode beam`: all sessions share one position. One model answer is tried ten ways; the best result
  becomes everyone's position. Followers must match the winner's frame count and watched RAM.
- `--sessions` (default 10), `--slots` (default 3: set it to the server's `--parallel`), `--endpoint`
  (repeat for more servers).

### 6. Read the result

```powershell
py -3.12 tools/qa/playtest_summary.py <run folder>
```

It writes `SUMMARY.md` and `summary.json`: what finished, where it stalled, what faulted, which QA
gates failed, and the command that replays each proof tape. A route that "finished" is proven only if
its tape replays with no model (`seed.ptrec` with the same `--state-load` and `--frames`).

## Models

**Lumine 2 EN 9B, `Q4_K_M`, with the `Q8_0` vision projector** is the model measured. Hashes are in the
[black-box README](../blackbox/README.md#models).

The suite runs with `--image-min-tokens 256 --image-max-tokens 320`: a 320x240 frame becomes 266
tokens (19x14), enough to judge left from right in the proof below. A floor equal to the cap is refused
for such a frame. llama.cpp warns that this model family wants at least 1,024 image tokens for
grounding; at that stock floor a decision took about three times as long.

No other model has been shown to steer better. One lobby test against Qwen2.5-VL 3B and 7B ranked
none of them.

## Hardware

| Part | What it limits |
|---|---|
| GPU memory | Model slots. Measured: an RTX 2080 Max-Q (8 GiB), two slots, peaked at about 6.1 GiB. |
| GPU speed | Time per decision. |
| CPU cores and RAM | How many port processes can step at once. Not measured separately. |

- **Beam** sends one request at a time, so more sessions cost CPU, not GPU slots.
- **Fanout** sends one request per session: match `--slots` to `--parallel`, and give each slot
  context (`--ctx-size`).
- The server may be on another machine: ports and game files stay here, only the picture and prompt
  are sent. A second server is a second `--endpoint` (not benchmarked).

## Verified: ten sessions on Super Mario 64 (14 December 2026)

Beam mode, route `sm64.json`, ten headless workers here, the model on an RTX 2080 Max-Q over ssh.

| | 10 workers | 1 worker |
|---|---:|---:|
| Route steps finished | 3 of 3 | 3 of 3 |
| Decisions | 68 | 52 |
| Candidate moves tried | 544 | 52 |
| Candidate moves per second | 5.06 | 0.70 |
| Route wall time | 107.5 s | 74.2 s |

- **75 promotions, 675 of 675 follower comparisons matched** (frame count and watched RAM). All ten
  workers' full RDRAM hashes and recordings agreed at all 75. None dropped.
- **7.23 times the candidate throughput, but not faster:** the ten-worker run took 44.8% longer
  (0.691 times the speed). One pair of runs.
- A fresh replay with no model reached Level 9 with every promoted RAM image matching.
- **The limits of this proof.** It needed one extra server-side instruction about visual alignment;
  without it the beam stopped at 2 of 3. It is a tuned result on a known route. The QA sweep of the
  promoted scene **failed gate 3** (interpreter fallback). Height still counted as movement then:
  repeated jumping kept winning at the painting. `stuck.height` fixes that in the ranker and was
  **not** re-run live.

## What it does not tell you

- A finished route shows the route can be played, not that the game plays well.
- Speed and audio cannot be judged on a fixed clock: measure them on the real clock.
- A route with no measured RAM conditions proves nothing.
