# Black-box VLM playtester

`blackbox_vlm.py` uses one decision loop (`blackbox_session.Session`), endpoint pool, loop guard
and evidence report. Each game profile selects the transport that supplies screenshots and inputs.

| Transport | Capture and input | While the model thinks |
|---|---|---|
| `window` (default) | `blackbox_win.GameWindow` uses PrintWindow and keyboard events. Unmodified N64Recomp works here. | The game runs unless `--freeze-think` is set. |
| `step_ipc` | `blackbox_step.StepGame` serves RGB and pad input over a private named pipe. | Guest time stops. Only inputs and explicit waits advance it. |

**Window jobs take focus.** Use a logged-in test desktop. `desktop.py` checks `BLACKBOX_HOST`
(no default; set it to the test machine's name) against `COMPUTERNAME`. Step jobs bypass the desktop and window recorder.
Both use the same [QA modules](../qa/README.md) for visual comparison, RenderDoc and server commands.
The historical benchmarks below report the original runs. The runner counts decisions without grading them.

## Setup

- Windows. Only window jobs require an interactive desktop.
- A llama.cpp `llama-server` recent enough for `--cont-batching`, `--slots`, `--flash-attn on`,
  `--fit`, `--reasoning` and `--image-max-tokens`.
- Python 3.12 with `Pillow`, `numpy` and `psutil`. `nvidia-smi` for the memory log (optional).
- The model and its vision projector (see [Models](#models)).

### Run folder

Keep games, models and results outside the repository. Run everything from one folder:

```text
<run>/
  profiles/<console>.json   optional console profile overrides
  guides/<console>/<game>.json  or guides/<game>.json (one guide per game)
  <game>_self_map.json        only for trial 2 (replay)
  <game>/<game>.exe           or wherever the guide's launch.exe points
  Lumine2-EN.Q4_K_M.gguf      and Lumine2-EN.mmproj-Q8_0.gguf
  <label>/                    one output folder per job
```

### 1. Start the model server (one GPU)

`server.py` runs the local desktop task with marker files. It shares `vlm_server.server_command`
and presets with the SSH supervisor and four-stage runner. Use `--print-command` for the JSON argv.

```powershell
py -3.12 <repo>\tools\blackbox\server.py --run-dir <run> --server <path to llama-server.exe>
py -3.12 <repo>\tools\blackbox\server.py --preset rtx5080-volume --print-command
```

The default is two slots on port 11568 with 8192 context tokens and a 256-token image cap.
`interactive` uses one slot. `rtx5080-volume` uses eight slots and 256–320 image tokens.

- `--ctx-size` is shared by the slots. Give each slot 4096: `--ctx-size` = 4096 × `--parallel`.
- `--cache-ram 0` stops the prompt cache churning (31 evictions in Round 4, none after).
- `--slot-save-path` is needed for slot erase, even though erase writes nothing there.
- The server stops after `--seconds` (default 1800), or when a file `server.stop` appears.

### 2. Run games

```powershell
py -3.12 <repo>\tools\blackbox\blackbox_vlm.py smash 1 smash_p1 starfox 1 sf_p1
```

Run it from the run folder. Jobs are triples of `GAME TRIAL LABEL`, and labels must differ. Trial 1
plays from a cold start. Trial 2 first replays the game's self-map.

| Flag | Default | Meaning |
|---|---|---|
| `--parallel K` | 2 | Each server's `--parallel`. It must match the server. |
| `--sessions N` | one per slot, at most 4 | Concurrent jobs. |
| `--endpoint URL` | `http://127.0.0.1:11568` | Repeatable: least loaded healthy server, with failover. |
| `--erase-slots` | off | Empty every server slot first, for timed trials. |
| `--console NAME` | guide's `console` or `n64` | Console profile override (`n64`, `dreamcast`, `saturn`, `gamecube`, `gba`, `genesis`, `xbox`, `xbox360`, `pc`). |
| `--attach TARGET` | off | Attach to an already-running game by PID or window/process substring (skips launch and close). |
| `--max-decisions` | 45 | Per job. |
| `--max-seconds` | 120 | Per job, plus the request in flight. |
| `--input foreground\|post` | foreground | `post` sends keys without focus. Some games ignore them. |
| `--freeze-think` | off | Suspend the game while the model thinks. |
| `--no-guard` | off | No transition skip and no loop breaking (baseline). |
| `--macro-steps N` | 2 | One to three actions per play decision. Menus use one. |
| `--no-lookahead` | off | Disable planning during the last action. Stepped jobs always disable it. |
| `--camera-nudge` | guide | Pan every fourth play decision if camera keys exist. |
| `--save-self-map` | off | Also save `GAME_self_map.json` when Trial 1 reaches play. |
| `--self-map FILE` | `GAME_self_map.json` | Replay this map before Trial 2. |
| `--ref-dir DIR` | off | Match evidence images to exported references. `--ref-emu` selects a subfolder and `--window N` searches ±N frames (default 2). |
| `--rdc` | off | Launch under RenderDoc for F12 capture or inspect the profile's in-process capture. `--rdc-cmd` selects renderdoccmd. |
| `--rdc-input FILE` | off | Inspect an existing RDC, capture directory or XML file after the job. |

`--freeze-think`, `--input post` and a second endpoint have not been used in any timed round.

### Driving it over ssh

An ssh session cannot open windows. Start `desktop.py --run-dir <run>` as a scheduled task in the
logged-in session, then write commands to `<run>\go`. It writes `result` and `desktop.log`.

```text
run smash 1 smash_p1          snap NAME      launch GAME    click X Y     key VK
wait SECONDS                  pick ROM       close          quit          (join with ';')
```

The loop ends itself after `--seconds` (default 1800).

## Console and game profiles

Settings resolve in order (later overrides earlier):

1. **Built-in console profile** (`blackbox_profiles.py`): `n64` (default if omitted), `dreamcast` (`dc`), `saturn`, `gamecube` (`gc`), `gba`, `genesis` (`md`), `xbox`, `xbox360` (`x360`), `pc` (`windows`). Each supplies `system_role`, `frame_size`, `play_button`, `keys`, `tap_buttons`, `hold`, and default `controls`.
2. **Optional console override**: `<run>/profiles/<console>.json`.
3. **Game guide**: `<run>/guides/<console>/<game>.json` (infers `console` from the subfolder) or `<run>/guides/<game>.json`.

```json
{
  "schema": "phangrade.qa_route.v1",
  "console": "pc",
  "game": "vampire_survivors",
  "title": "Vampire Survivors",
  "frame_size": [384, 216],
  "rules": "Screen -> scene -> best input: ...",
  "launch": {"attach": "Vampire Survivors"},
  "controls": {
    "buttons": ["CONFIRM", "CANCEL", "UP", "DOWN", "LEFT", "RIGHT", "WAIT"],
    "keys": {"CONFIRM": "ENTER", "CANCEL": "ESC"},
    "prompts": ["CONFIRM selects, CANCEL backs out/pauses. WASD moves. WAIT releases keys."]
  },
  "steps": [
    {"id": "entry", "goal": "Dismiss warnings and start a run."},
    {"id": "play", "goal": "Move around enemies and collect XP gems."}
  ]
}
```

- `steps[0]` is used until the model calls a screen `play`, then `steps[1]`. Write both.
- `title` and `rules` are optional. With the system text, schema and controls they form the fixed
  prefix the server caches, so keep anything that changes in `steps`.
- `controls.keys` overrides the console profile's key bindings per game; values accept Win32 VK integers or key names (`ENTER`, `ESC`, `SPACE`, `W`, `A`, `S`, `D`, `LSHIFT`, `F1`, etc.).
- `controls.hold` optionally overrides `tap`, `menu`, `play`, or per-button `buttons` hold durations.
- Omitting `console` keeps full backward compatibility with existing N64 guides (`n64` profile, `320×240`, N64 key map, `[0.88, 0.93]` launcher button).

`launch` is optional:

| Key | Default | Meaning |
|---|---|---|
| `exe` | `<game>/<game>.exe` | Relative to the run folder. |
| `args` | none | `{run}` and `{state}` (a fresh folder per job) are filled in. |
| `env` | none | Extra environment variables, filled the same way. |
| `play_button` | `[0.88, 0.93]` | The launcher's Play button, as fractions of its window. `null`: no launcher. |

### CLI capabilities

Add a `capabilities` object to a console profile or game guide. Game values override individual
console defaults. Omitted switches stay off. The [recomp CLI guide](RECOMP_TESTING_CLI_GUIDE.md)
defines the flags and pipe format. For a build supporting the full contract, add these fields to a guide.

```json
{
  "capabilities": {
    "transport": "step_ipc", "skip_launcher": true, "rom_arg": true,
    "data_dir": true, "settings_none": true, "no_dialog": true,
    "fixed_clock": true, "retail_parity": true, "load_state": true,
    "save_state": true, "audio_dump": true, "dump_hashes": true, "rdc_frame": true
  },
  "launch": {
    "exe": "Demo/Demo.exe", "rom": "{run}/demo.z64",
    "load_state": "{run}/intro.state", "rdc_frame": 120,
    "args": ["--headless", "--live-input", "off"]
  }
}
```

- `step_ipc: true` also selects the pipe. The runner supplies the pipe name. Use `launch.protocol`
  set to `port` for the kit's older wire format and specify its flags in `launch.args`.
  Stepping uses 60 blanks/s unless the guide sets `vblank_hz`. `--attach` requires `window`.
- `rom_arg: true` emits `--rom` for each `launch.rom` string or list item, including `slot=path`.
  A flag string such as `"--iso"` changes its name. `skip_launcher` disables the Play click.
  Without capabilities the original N64 launch and lit-button check still apply.
- `load_state` and `rdc_frame` need values in `launch`. The capture directory defaults to the job folder.
  `data_dir`, `save_state`, `audio_dump` and `dump_hashes` default to `data/`, `save.state`,
  `mix.wav` and `frames.txt` there. Override paths in `launch`. Explicit `args` take precedence.
- `settings_none` emits `--settings none`. `no_dialog`, `fixed_clock` and `retail_parity` emit
  their corresponding switches. Use `{run}` for inputs relative to the run folder.

## Self-map

A self-map is a recorded route to replay before the model takes over (`<game>_self_map.json`):

```json
{"game": "smash", "settle_s": 1.6,
 "inputs": [{"origin": 1, "action": "START", "hold": 0.11, "replay_s": 5.05},
            {"origin": 2, "action": "A", "hold": 0.11, "replay_s": 7.25}]}
```

Trial 1 writes `LABEL_self_map.json` with the inputs before the first play decision.
Trial 2 requires a map that reached play. `replay_s` measures seconds from launch or Play on
windows and elapsed guest time on the pipe. Window replay can drift with load times.

### Offline comparison and GPU triage

```powershell
py -3.12 <repo>\tools\qa\ref_compare.py --native sf_p1 --ref-dir refs --window 2 --out diff
py -3.12 <repo>\tools\qa\rdc_inspect.py --exe Demo/Demo.exe --out trace
py -3.12 <repo>\tools\qa\rdc_inspect.py --rdc-input frame.xml --out trace
```

`visual_diff.json` lists offsets, unmatched frames and 8×6 error grids. Warnings and failures
get a Reference | Game | 4x Heatmap sheet. `passes.json` groups draws, targets, viewports and
scissors. External capture waits for F12 and exit. The VLM flags use these same functions and
link results or report errors in `summary.json`.

## How it works

- **Capture** (`blackbox_win.py`): `PrintWindow` reads each window's own picture, so windows may cover
  one another. It passed on fully overlapping Direct3D 12 and Vulkan windows. Frames go to the model
  at the profile size. A minimised window cannot be captured.
- **Transition skip**: black (over 90%), flat, fading or mostly-moving frames are not sent, at most 12
  in a row. Motion does not count during `play`.
- **Loop breaking** (`cycle_guard.py`): finds repeated actions at returning screens, loops of up to 8
  decisions, and see-through HUDs (compared tile by tile with brightness removed). The culprit button
  is banned for 3, 6, 12, then 24 turns in which it was on offer. The prompt says so, and a banned
  answer is replaced. It also overrides some ordinary menu and dialogue presses.
- **Pool** (`blackbox_pool.py`): at most K+1 requests in flight per server, so one is always waiting
  when a slot frees. Identical frame and prompt are answered once. Gameplay windows go first.
- **Slot erase**: `POST /slots/{id}?action=erase`. A repeated request reused 385 tokens before and 0
  after, with the vision projector loaded. It took 15–32 ms (median 16).
- **Short replies**: the model answers `{"s":"menu","a":"A"}` under a grammar with no spaces.

### Outputs

Each `<label>/` holds `run.json`, `actions.jsonl` (prompt, reply, latency, override), `d###.png` (the
exact frames sent), `f####.png` and `frames.jsonl` (about 4/s on windows, by vblank on the pipe), `gpu.jsonl` and `game.log` (windows).
`<first label>_pool.json` holds the pool counts.

The frames are large: Round 6's run folder was 8.15 GB. Keep the verdict and a few frames, then delete
the rest. **Never commit frames, storyboards, ROMs or recordings.**

## Models

**Default: Lumine 2 EN 9B, `Q4_K_M`, with the `Q8_0` projector.** Measured head-to-head against Lumine Q8, Qwen3-VL 8B Q4, and Gemma 3 12B Q4 on RTX 5080 Laptop (see [Measured results](#measured-results)).

| File | SHA-256 |
|---|---|
| `Lumine2-EN.Q4_K_M.gguf` | `49084c95912fcca144dd53f4805d4aa7e0f15ac21b5cfd5f7348bfb687591187` |
| `Lumine2-EN.mmproj-Q8_0.gguf` | `61a74ddc282f6cea1cc49e30ab4942dc9cc9cef55a718be559eb22b9947816f3` |

With two slots, the device peaked at 6,262 MiB (about 6.1 GiB), including both games rendering.

### Image tokens

| Setting | Tokens for 320×240 | Used by |
|---|---:|---|
| cap 256, no minimum | about 80 | this tool: menus, cards, choosing a button |
| minimum 256, cap 320 | 266 (19×14) | `tools/qa/vlm_server.py`: judging where things are on screen |

- Rounds 3 and 4 forced at least 1024 tokens (about 1,300 per prompt). Rounds 5 and 6 capped at 256
  with no minimum (about 400 per prompt). Prefill fell from 2,778 ms to about 710 ms per decision, with
  prompt order and caching also changed. The smaller image still drove the menu and card routes.
- llama.cpp warns that this model family needs at least 1024 image tokens for grounding tasks. Do not
  trust an 80-token reading for coordinates or left/right judgements: use the higher setting.
- A floor equal to the cap (256/256) conflicts on frames that need more than the cap.
- Accuracy at either setting was not scored. A probe of 36 frames only compared reply formats.

### Other sizes (not measured)

- **4B–7B**: worth trying under about 6 GB of free memory, or when you want more slots or speed and
  the screens are simple menus. Expect weaker reading of small text and cluttered screens.
- **9B**: the tested size, and the sensible default on 8 GB.
- **12B–14B**: consider on 16 GB or more when wrong choices, not speed, are the limit.

Before switching, replay the same saved frames through both models and compare the choices.

## What more hardware means for testing

More video memory buys slots, so more games at once. A faster GPU shortens reading the frame
(prefill) and writing the reply (decode), so each game gets more decisions per second.

| GPU | Start with | Status |
|---|---|---|
| RTX 2080 Max-Q laptop, 8 GiB | 2 slots, 2 windows | **Measured**: 0.948 decisions/s |
| RTX 5080 Laptop, 16 GiB | 8 slots (`--ctx-size 16384`) | **Measured**: 94.1 prod decisions/min (1.57/s, 8.4 GiB) |
| RTX 4090 desktop, 24 GiB | 6 slots, 6 windows | Estimate, not run |
| RTX 5090 desktop, 32 GiB | 6 or more | Estimate, not run |

- **Match windows to slots** (`--sessions` = `--parallel`), and set `--ctx-size` to 4096 × slots.
  With 3 windows on 2 slots, reused prompt tokens fell from about 147 to 18 per request, decode went
  from 686 to 1,224 ms, and throughput fell from 0.948 to 0.822 decisions/s. The two causes (lost
  cache, extra rendering) were not separated.
- Each extra slot costs its own KV cache. That cost was not measured on its own: check `nvidia-smi`
  after loading, and leave room for the games, which render on the same GPU.
- Above 4 windows, pass `--sessions` yourself.
- With `--input foreground`, windows take turns at the keyboard for about 150 ms per decision. That
  caps one desktop near 6 decisions/s whatever the GPU (worked out from the timings, not measured).
- A second GPU or machine can serve another `--endpoint`. Not benchmarked.

## Measured results

Hardware: a laptop with one RTX 2080 with Max-Q design, 8,192 MiB, one `llama-server`.

### Throughput, Rounds 3–6 (steady state)

| Round | Windows | Decisions/s | Slot occupancy | Peak MiB | What changed |
|---|---:|---:|---:|---:|---|
| 3 | 1 | 0.251 | 82.9% | 6,286 | one game after another |
| 4 | 2 | 0.273 | 66.4% | 6,579 | two windows, `PrintWindow`, loop guard |
| 5 | 2 | 0.770 | 58.8% | 6,254 | image floor 1024 dropped (cap 256), flash attention, no RAM cache |
| 6 | 3 | 0.822 | 94.3% | 6,328 | shorter waits, frame reuse, short reply |
| 6 | **2** | **0.948** | 68.3% | **6,262** | same code, two windows |

- Round 6 with two windows is **3.78× Round 3** and 1.23× Round 5. From launch to last frame it was
  0.892 decisions/s.
- Rounds 3 and 4 rendered the games at 3× internal scale and Rounds 5 and 6 at 1×, so the ratios
  measure the whole setup, not one change.
- GPU memory returned to **0 MiB** after each round's teardown.

Rounds 1 and 2 measured routes rather than throughput (about 6,230–6,490 MiB peak).

### RTX 5080 Laptop (16 GiB) benchmarks (2026-12-16)

Hardware: a laptop with an `RTX 5080 Laptop GPU` (`16,303 MiB`), driver `621.24`, `llama.cpp b13265` CUDA 13.5, `-ngl 99 -fa on -ctk q8_0 -ctv q8_0`, 256–320 image tokens, reasoning off.

#### Overnight volume sweep (`Lumine 2 EN 9B Q4_K_M`, sticky `id_slot` KV cache)

Recommended overnight setting: **`--parallel 8 --ctx-size 16384`** (`py -3.12 tools/qa/vlm_server.py --preset rtx5080-volume ...`; 480/480 plans valid, 34/34 layers on CUDA, peak `8,424 MiB`, VRAM returned to `1,780 MiB`).

| Slots | Prod dec/min (39.7 tok) | Prod p95 s | Long dec/min (98 tok) | Long p95 s | Peak MiB | 5-min runs/h (with the RTX 2080 laptop) |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 56.3 | 1.26 | 29.9 | 2.45 | 8,101 | 27.9 (46.1) |
| 2 | 78.3 | 1.79 | 43.1 | 3.19 | 8,216 | 38.8 (57.0) |
| 4 | 87.7 | 3.11 | 47.2 | 5.82 | 8,683 | 43.5 (61.7) |
| 6 | 90.3 | 4.92 | 53.6 | 8.23 | 8,668 | 44.8 (63.0) |
| **8** | **94.1** | **6.60** | **55.1** | **9.98** | **8,424** | **46.7 (64.9)** |

#### Single-slot speed & accuracy head-to-head (`--parallel 1`, 4 real QA frames)

12 timed requests per model across Dynamite Cop menu OCR + combat and Deathrow duplicate-portrait + upper-half glare defect frames (no thermal throttling during interactive runs; VRAM returned to `1,429 MiB`).

| Model | p50 ms | p95 ms | Decode tok/s | Image ms | Peak MiB | Batch req/min | Score /10 |
|---|---:|---:|---:|---:|---:|---:|---:|
| **Lumine 2 EN 9B Q4_K_M** | **1,310** | **2,170** | 99.3 | 270 | **8,288** | 44.4 | **5.5** |
| Lumine 2 EN 9B Q8_0 | 1,536 | 3,465 | 68.8 | 249 | 11,150 | 19.7* | 5.0 |
| Qwen3-VL 8B Instruct Q4_K_M | 1,327 | 2,316 | **104.0** | 367 | 9,159 | **46.3** | 3.0 |
| Gemma 3 12B IT Q4_K_M | 1,835 | 3,329 | 69.6 | **156** | 10,804 | 19.9* | 2.2 |

- **Takeaways:** `Lumine 2 EN 9B Q4_K_M` wins interactive QA and is the best default for both gameplay and overnight volume (Q8 added no defect detections; `*` Gemma and Lumine Q8 hit thermal slowdown in uninterrupted consecutive batch tests).
- **Defect-detection limit:** Only the Lumine variants spotted mirrored team portraits; **every** model missed the smaller center portrait clone and upper-half glare. Local 7B–12B VLMs drive gameplay well, but cannot independently clear frames of visual defects without paused emulator diffs and collage inspection.

### Games, and how far each got

| Game | Furthest point | With what help |
|---|---|---|
| Super Smash Bros. | A live Stage 1 fight against Link, **32.8 s** after Play | Replayed a 9-input self-map assembled by hand from three runs. With no replay it never passed the character grid. In the fight it only pressed B. |
| Pokémon Stadium | 3D battle, four turns resolved | Hand-written move cards. All four turns were Growth. |
| Pokémon Stadium, loop guard | **3 of 3** live runs changed a repeated Growth to another move | Replayed setup, then told to keep proposing one move. |
| Donkey Kong 64 | Walking about the treehouse; no exit seen | Replayed setup. |
| Donkey Kong 64, loop guard | **1 of 1** pause/resume loop broken | Same forced-repeat instruction. |
| Pokémon Stadium 2 | Poké Cup tiers and Rental Only highlighted; no battle | Guide cards. Used as the third window in Round 6. |
| Majora's Mask | Name entry, 16.8 s; no file made | Guide with `WAIT` removed. |
| Star Fox 64 | Live flight in Mission 1, Corneria (Former Army Base). The hit counter stayed at `000`. | USA Rev 1 verified. The first run stopped at the prologue. A 90-decision run with a START reminder reached flight, then kept pressing UP. |
| Ocarina of Time | Live play in Link's house after Navi woke him. Link walked from the bed to the lower wall and stayed inside. | Retail USA 1.0 verified. An A/START guide opened File 3 after a Copy menu loop. A thin vertical line appeared on the right during the opening narration and fades. |
| Yoshi's Story | Live play as green Yoshi in Page 1, Treasure Hunt. Paused, resumed and paused again. | USA ROM verified. Story Mode guide, 45 decisions. |
| Zelda 64 Time Unraveled | Both launches stalled visually at “Preparing game” with a full bar and “Majora's Mask: Ready”. No gameplay was visible. | Both USA 1.0 ROMs verified. The game logged Ocarina of Time activation and recorded the name A. The screen stayed on the dialog through 155 decisions and 32 more after relaunch. |
| Hey You, Pikachu! | Not tested | No binary published. |

The forced-repeat runs prove the guard fires in a live game. They do not show how often the model
loops by itself. One known false positive: it flagged A during the Donkey Kong 64 intro movie.

The full reports and frames are with the benchmark run, outside this repository.

## Several players on one headless port (`blackbox_coop.py`)

For our own ports that have `--step-ipc`, a team of VLM players can share one frozen screen instead of one window
each. No window opens, nothing reboots from frame 0, and a Dreamcast game (`PORT_CONSOLE_STATE_REPLAY`) works
too: its step IPC runs "lite" (step, advance, read_ram, `pads`, `shot`; no save states).

- `blackbox_step.py` - `StepGame`: one `port.exe --headless --fixed-clock 1 --step-ipc`, pads for players 1..4 held
  between steps, the picture in memory (`shot_rgb`, no files), a watchdog that stops only its own process tree.
- `blackbox_coop.py` - the runner. One joint model call per plan answers every player at once: three inputs each
  (~2.5 s) in play, one tap outside it. The system prompt is static and the server slot sticky (`id_slot`), so it
  stays cached. The next call goes out while the plan still runs. No video: `timeline_collage.png`, `rounds.jsonl`,
  `session.ptrec.gz` and `summary.json` (~4 MB for 5 game minutes).
- `coop_macro.py`, `coop_hud.py` - plays the plans; a CPU check ends one early on a Continue countdown (START at
  once), a dark screen, a cut with the HUD gone, or a frozen picture.
- `coop_director.py` - stuck detection, a forced march, clone breaking, START blocked in play.
- `blackbox_mapper.py` - `distill` saves the boot and menu route (`<game>_self_map.json` and a recording);
  `verify` replays it and compares the gate picture, with no model calls.
- Model server: `tools/qa/vlm_server.py ... --parallel 1 --image-min-tokens 256`. A second `--endpoint` is asked
  too after `--hedge` seconds. `--mock scripted|clone|stuck` replaces the model with a seeded script.
- Measured 2026-12-15 (Dynamite Cop, 4 players, 5 game minutes, RTX 2080 laptop): 249.5 s. Lumine2 mostly repeats its role
  hints, so the play is far less varied than one call per player. Replies without JSON keys made every player copy
  the others; `--lookup-ngram-min` was lossless but slower.
- `guides/dreamcast/DynamiteCop.json` - controls (X punch, B kick, A jump, Y special), rules (ignore the
  "PRESS START / CREDIT(S)" banner), roles, the add-ons to switch on and the boot script to 3-player play.
