# Black-box VLM playtester

A local vision model plays a game window from screenshots alone. It needs no hook in the game: the
runner captures the window, asks `llama-server` for one button, and presses it. Use it to smoke-test
menus and early play on builds you cannot instrument. For our own ports, which can be frozen and
stepped, use `tools/qa/vlm_explore.py`.

It counts decisions and records what happened. **It does not score how good the decisions are.**

**It opens game windows and takes keyboard focus.** Run it on a test machine only, never on the PC
someone is working on. `desktop.py` refuses to load unless `COMPUTERNAME` matches `BLACKBOX_HOST`
(default `magnus`).

This copy was repackaged from the benchmark scripts after Round 6. It has **not** yet been run live on
a GPU. The figures below come from the benchmark's own copies.

## Setup

- Windows, with a logged-in desktop session.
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

`server.py` starts it hidden and stops it cleanly:

```powershell
py -3.12 server.py --run-dir <run> --server <path to llama-server.exe>
```

The command it runs, with its defaults:

```text
llama-server --host 127.0.0.1 --port 11568 --no-webui
  -m Lumine2-EN.Q4_K_M.gguf --mmproj Lumine2-EN.mmproj-Q8_0.gguf
  -ngl 99 --parallel 2 --cont-batching --ctx-size 8192
  --cache-type-k q8_0 --cache-type-v q8_0 --flash-attn on -b 1024 -ub 512
  --cache-ram 0 --fit off --reasoning off --alias lumine2-en
  --image-max-tokens 256 --slots --slot-save-path .
```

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
| `--sessions N` | one per slot, at most 4 | Game windows at once. |
| `--endpoint URL` | `http://127.0.0.1:11568` | Repeatable: least loaded healthy server, with failover. |
| `--erase-slots` | off | Empty every server slot first, for timed trials. |
| `--console NAME` | guide's `console` or `n64` | Console profile override (`n64`, `dreamcast`, `saturn`, `gamecube`, `gba`, `genesis`, `xbox`, `xbox360`, `pc`). |
| `--attach TARGET` | off | Attach to an already-running game by PID or window/process substring (skips launch and close). |
| `--max-decisions` | 45 | Per job. |
| `--max-seconds` | 120 | Per job, plus the request in flight. |
| `--input foreground\|post` | foreground | `post` sends keys without focus. Some games ignore them. |
| `--freeze-think` | off | Suspend the game while the model thinks. |
| `--no-guard` | off | No transition skip and no loop breaking (baseline). |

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

The runner refuses to click a Play button that is not lit (ROM not accepted). A game that can skip its
launcher, as the later rounds did:

```json
"launch": {"exe": "DonkeyKong64/DonkeyKong64.exe", "play_button": null,
           "args": ["--skip-launcher", "--internal-scale", "1",
                    "--state-dir", "{state}", "--rom", "{run}/dk64.z64"],
           "env": {"SDL_RENDER_DRIVER": "vulkan"}}
```

The `launch` block is new in this copy (the rounds used one-off scripts for it).

## Self-map

A self-map is a recorded route to replay before the model takes over (`<game>_self_map.json`):

```json
{"game": "smash", "settle_s": 1.6,
 "inputs": [{"origin": 1, "action": "START", "hold": 0.11, "replay_s": 5.05},
            {"origin": 2, "action": "A", "hold": 0.11, "replay_s": 7.25}]}
```

`replay_s` is seconds after Play (or after launch with no launcher). `origin` is the decision it came
from. Every trial 1 writes `<game>_candidate.json` with each input's `sent` time. To make a self-map,
keep the inputs you want, rename `sent` to `replay_s` and add `settle_s`. Replay corrects nothing: if
the game is slower than when recorded, later keys land on the wrong screen.

## How it works

- **Capture** (`blackbox_win.py`): `PrintWindow` reads each window's own picture, so windows may cover
  one another. It passed on fully overlapping Direct3D 12 and Vulkan windows. Frames go to the model
  at 320×240. A minimised window cannot be captured.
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
exact frames sent), `f####.png` and `frames.jsonl` (about 4 a second), `gpu.jsonl` and `game.log`.
`<first label>_pool.json` holds the pool counts.

The frames are large: Round 6's run folder was 8.15 GB. Keep the verdict and a few frames, then delete
the rest. **Never commit frames, storyboards, ROMs or recordings.**

## Models

**Tested: Lumine 2 EN 9B, `Q4_K_M`, with the `Q8_0` projector.** It is the only model measured.

| File | SHA-256 |
|---|---|
| `Lumine2-EN.Q4_K_M.gguf` | `49084c95912fcca144dd53f4805d4aa7e0f15ac21b5cfd5f7348bfb687591187` |
| `Lumine2-EN.mmproj-Q8_0.gguf` | `61a74ddc282f6cea1cc49e30ab4942dc9cc9cef55a718be559eb22b9947816f3` |

With two slots, the device peaked at 6,262 MiB (about 6.1 GiB), including both games rendering.

### Image tokens

| Setting | Tokens for 320×240 | Used by |
|---|---:|---|
| cap 256, no minimum | about 80 | this tool: menus, cards, choosing a button |
| minimum 256, cap 320 | 266 (19×14) | `tools/qa/magnus_vlm.py`: judging where things are on screen |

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
| RTX 5080 Laptop, 16 GiB | 4 slots, 4 windows | Estimate, not run |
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

Hardware: the machine called MAGNUS, one RTX 2080 with Max-Q design, 8,192 MiB, one `llama-server`.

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
| Star Fox 64 | Launcher only | ROM refused: needs USA 1.1. |
| Ocarina of Time | Launcher only | ROM refused: needs USA 1.0, had 1.2. |
| Yoshi's Story | Launcher only | ROM refused: European copy, needs USA. |
| Zelda 64 Time Unraveled | Not launched | Needs Ocarina of Time 1.0. |
| Hey You, Pikachu! | Not tested | No binary published. |

The forced-repeat runs prove the guard fires in a live game. They do not show how often the model
loops by itself. One known false positive: it flagged A during the Donkey Kong 64 intro movie.

The full reports and frames are with the benchmark run, outside this repository.
