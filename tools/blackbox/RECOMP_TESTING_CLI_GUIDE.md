# Automated Testing & QA CLI Guide for Native Recomp Authors

<!-- Nearest existing: README.md - describes operating the runner, not the CLI contract for recomp authors. -->

Static recompilations (N64Recomp / `ultramodern` / `RT64`, GameCube/Dreamcast/Saturn/Xbox native ports, and multi-ROM compositions) run orders of magnitude faster than cycle-accurate emulators, which makes them ideal candidates for automated regression testing, reference-emulator parity diffing, and vision-model (VLM) playtesting.

In practice, however, desktop-first builds frequently resist automation for reasons unrelated to core emulation accuracy: **launcher UI handoffs, multi-process hub wrappers, global `%APPDATA%` state pollution, non-deterministic clocks, default widescreen/60fps enhancements, silent swapchain freezes, and modal crash dialogs**.

This guide specifies a practical, incremental CLI contract divided into three tiers. Implementing **Tier 1** takes an afternoon and makes a build CI-safe; **Tier 2** unlocks deterministic replay, headless batching, and emulator pixel/audio diffing; **Tier 3** enables automated GPU draw-call and netplay desync triage.

---

## Core Design Principles

1. **One invocation = one OS process.** When launched with CLI automation flags, the invoked executable must own the game lifecycle directly. Do not spawn a detached hub/launcher child process and exit PID 1 (test harnesses treat early parent exit as a crash and lose process-tree watchdogs).
2. **Zero implicit host mutation.** Automated runs must never read or overwrite a user's real saves, keybindings, `mods.toml`, or pipeline caches in `%APPDATA%` / `~/.local/share`.
3. **Measure presented output, not just core ticks.** A recompiled CPU/RSP core can run at 60 VI/s while the visible window stays stuck on a launcher splash screen or flashes stale swapchain buffers. Always track and hash the **final presented image**.
4. **Separate baseline parity from modern enhancements.** Enhancements (16:9, 60fps interpolation, HD textures, debug HUDs) are flagship user features, but automated emulator diffing requires a single switch that restores strict retail console behavior.

---

## Quick Reference Matrix

| Tier | Capability | Recommended CLI Flags | Primary Failure Mode Prevented |
| :--- | :--- | :--- | :--- |
| **Tier 1** | Direct single-process boot | `--rom [<slot>=]<path> --skip-launcher [--entry <id>]` | Brittle UI coordinate clicking; launcher-to-game window handoff hangs; parent PID exit |
| **Tier 1** | Isolated state & config | `--data-dir <dir> --settings none [--save <path>]` | Parallel worker races; corrupting developer/user saves and `mods.toml` |
| **Tier 1** | Unattended crash safety | `--no-dialog --no-update-check [--crash-dump <dir>]` | Modal `MessageBox` / WER / auto-updater dialogs hanging CI workers indefinitely |
| **Tier 1** | Bounded execution | `--stop-after <frames> --watchdog-seconds <sec>` | Runaway processes; infinite hangs when guest VI interrupts stop firing |
| **Tier 1** | Structured log & exit codes | `--log <file> [--summary-json <file>]` | Exit `0` masking missing host functions, unimplemented stubs, or frozen swapchains |
| **Tier 1** | Silent audio with accounting | `--audio off` *(keeps mixer active, silences OS sink)* | Headless audio-device failures hiding dropped samples, digital silence, or clipping |
| **Tier 2** | Headless offscreen render | `--headless [--gpu-backend vulkan\|d3d12] [--gpu-device <N>]` | Desktop focus contention; SSH/service session failures; wrong iGPU selection |
| **Tier 2** | Retail-parity baseline | `--retail-parity` *(4:3, 1x scale, native FPS, mods/HUD off)* | Widescreen, 60fps interpolation, or scale readouts ruining emulator pixel diffs |
| **Tier 2** | Full determinism boundary | `--fixed-clock --seed <u64> --rtc <iso> --live-input off` | Replay drift from wall-clock delta, RTC reads, async threads, or stray OS input |
| **Tier 2** | Controller & Pak topology | `--pads <1..4> [--pak <seat>=none\|mempak\|rumble\|transfer]` | Multiplayer/Pak prompts failing due to undeclared controller seats |
| **Tier 2** | Frame-indexed input replay | `--input-record <file>` / `--input-replay <file>` | Wall-clock macro scripts landing on wrong menus when frame pacing shifts |
| **Tier 2** | Frame, WAV & hash dumps | `--screenshot-frames <spec> --audio-dump <wav> --dump-hashes <txt>` | 8+ GB PNG bloat; missing 1-frame stale-buffer flashes or stuck-frame freezes |
| **Tier 2** | Frozen-clock Step-IPC | `--step-ipc <pipe_or_host:port>` | Game advancing while external VLM/script thinks; needing OS thread-suspend hacks |
| **Tier 2** | CLI save-states | `--load-state <file>` / `--save-state <file> [--save-state-at <N>]` | Re-running multi-minute unskippable intros on every test case |
| **Tier 3** | In-process RenderDoc trigger | `--rdc-frame <N> [--rdc-out <dir>] [--rdc-domain vi\|present]` | External RenderDoc attach missing device init or capturing launcher UI instead |
| **Tier 3** | Per-pass target dumps | `--dump-passes <frame> --dump-passes-dir <dir>` | Knowing a frame mismatches an emulator without knowing *which* draw pass broke |
| **Tier 3** | RAM / VFS level forcing | `--ram-write <addr=hex[@frame]>` / `--vfs-override <g=h>` | Binary save-states breaking on every recomp codegen rebuild |
| **Tier 3** | Periodic guest-state hashes | `--state-hash-every <frames>` | Late netplay or host-boundary desyncs with no pinpoint divergence tick |

### Standard Exit Codes

| Exit Code | Meaning | Harness Action |
| :---: | :--- | :--- |
| `0` | Clean termination at `--stop-after` target or Step-IPC `quit` | Proceed to log, hash, visual, and audio gates |
| `1` | Guest/runtime fault (crash, unhandled stub/exception, failed ROM verification, zero presents) | Mark run **FAIL**; archive `--log` and `--crash-dump` |
| `2` | Invalid CLI flag, missing file, or unsupported GPU/backend capability | Mark run **BLOCKED** (configuration/environment error, not a game regression) |
| `124` | Internal `--watchdog-seconds` expired (deadlock or stalled VI loop) | Mark run **FAIL (HANG)**; dump thread stacks if possible |

---

## Tier 1: Essential Quick Wins

Tier 1 requires minimal invasive changes to an existing SDL2 / `ultramodern` / `RT64` codebase and immediately unlocks reliable smoke testing and black-box automation.

### 1.1 Direct, Single-Process Launch & Multi-ROM Support

```powershell
GameRecomp.exe --rom .\roms\game.z64 --skip-launcher

# Multi-cartridge / crossover compositions (e.g., OoT + MM):
ComboRecomp.exe --rom oot=.\roms\oot.z64 --rom mm=.\roms\mm.z64 --entry oot --skip-launcher
```

* **Why it matters:** Automated runners should never have to guess `[0.88, 0.93]` window coordinates to click a launcher's "Play" button, wait on native file-picker dialogs, or survive a launcher-to-game window swap. In live N64Recomp testing, two major failure modes came directly from launcher architecture:
  1. **Bootstrapper PID handoff:** A thin launcher binary exited `0` and delegated the game window to a background hub process, causing the process-tree harness to record an immediate crash.
  2. **Swapchain handoff freeze & preparer timeouts:** Multi-ROM titles running background extraction (`prepare.exe`) timed out fixed window waits or committed game activation on an SDL window whose visible surface remained frozen on `"Preparing game"` while the core rendered hundreds of unseen frames behind it.
* **Implementation contract:**
  * Run ROM validation and asset preparation synchronously before creating the game swapchain (or expose `--prepare-only` as an explicit build/preflight command), and keep execution inside the invoked PID.
  * Accept repeated or `slot=path` `--rom` flags plus `--entry <id>` when a binary hosts multiple titles.

### 1.2 Isolated Per-Run State & Settings

```powershell
GameRecomp.exe --rom game.z64 --skip-launcher --data-dir .\runs\job_04\data --settings none
```

* **Why it matters:** Running 2–8 concurrent test windows on one machine fails immediately if every instance shares `%APPDATA%\<Game>\config.json`, SRAM/FlashRAM/Controller Pak files, `mods.toml`, and Vulkan pipeline caches.
* **Implementation contract:**
  * `--data-dir <dir>` redirects **all** writable runtime artifacts (saves, Controller Paks, shader/pipeline caches, temporary extracted assets) into `<dir>`.
  * `--settings none` ignores any existing user configuration file and boots with deterministic factory defaults, allowing explicit CLI flags to layer cleanly on top.
  * Optional `--save <file>` seeds `<data-dir>` with a specific SRAM/EEPROM/FlashRAM file before boot.

### 1.3 Unattended & Crash-Safe Execution

```powershell
GameRecomp.exe --rom game.z64 --skip-launcher --no-dialog --no-update-check --crash-dump .\runs\job_04\dumps
```

* **Why it matters:** On headless CI agents or SSH-driven test hosts, a Win32 `MessageBoxW` ("Update available", "Vulkan 1.2 required", assertion failure, or Windows Error Reporting dialog) blocks the worker thread forever with zero log output until an external watchdog force-kills the process.
* **Implementation contract:**
  * Suppress all modal UI popups and self-updaters. Print fatal errors to `stderr` and `--log`.
  * On Windows, call `SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX)` and `_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT)` at startup.
  * Register a top-level unhandled exception filter / signal handler that writes a minidump (`.dmp`) to `--crash-dump <dir>`, flushes `--log`, and terminates immediately with exit code `1`.

### 1.4 Bounded Runs with Dual Watchdogs (Frames + Wall-Clock)

```powershell
GameRecomp.exe --rom game.z64 --skip-launcher --stop-after 1800 --watchdog-seconds 90
```

* **Why it matters:** `--stop-after <N>` (measured in guest vertical blanks / VI fields, e.g., `1800` = 30.0s at 60 Hz) gives deterministic test length. However, if a deadlock halts the CPU or VI interrupt thread, the frame counter never reaches `N`. Pairing `--stop-after` with `--watchdog-seconds <S>` guarantees self-termination (exit code `124`) with flushed diagnostics before an external CI runner hard-kills the process with `taskkill /F`.

### 1.5 Machine-Readable Runtime Log, Swap Liveness & Silent-Fault Counters

```powershell
GameRecomp.exe --rom game.z64 --skip-launcher --stop-after 600 --log .\runs\job_04\run.log --summary-json .\runs\job_04\summary.json
```

* **Why it matters:** A process exit code of `0` does **not** prove the game worked. A recomp can exit `0` after hitting unimplemented function stubs, falling back to a slow interpreter, failing to load audio assets, or—as observed in *Time Unraveled*—completing 2,506 guest VI fields while presenting **zero** visible gameplay frames to the window.
* **What to emit in `--log` / `--summary-json`:**
  * **Boot header:** Executable version/git SHA, verified ROM SHA-256, active mod/enhancement fingerprint (`addons_mask=0x0`), selected GPU device & backend, and save/pak layout.
  * **Runtime fault lines (greppable):** Explicit prefixes for `FAULT`, `STUB #<count> <guest_pc>`, `MISSING_HOST <guest_pc>`, `UCODE_REFUSED`, or `FALLBACK`.
  * **Exit summary:** Separate **`vi_fields`** (guest vertical blanks) from **`presents_completed`** (frames actually composited and presented to the swapchain/offscreen target), alongside `make_ms_p50` / `make_ms_p99` / `make_ms_max`, `stubs_hit`, and `interpreter_insns`. If `vi_fields > 60` and `presents_completed == 0`, fail the run automatically.

### 1.6 Silent Sink with Deterministic Audio Accounting (`--audio off`)

```powershell
GameRecomp.exe --rom game.z64 --skip-launcher --audio off --stop-after 1800 --log run.log
```

* **Why it matters:** Parallel test runners and Windows Server / container CI nodes frequently lack a working audio endpoint or suffer WASAPI contention. Yet if `--audio off` disables the guest audio mixer completely, total audio regressions and buffer underruns go undetected.
* **Implementation contract:** `--audio off` must mute/bypass only the **OS audio device sink** while running the guest RSP/DSP audio HLE and mixer normally on the guest clock, emitting a final health line at exit:
  ```text
  audio_frame verdict: status=ok submitted=144000 expected=144000 audible=138210 gaps=0 silent_runs=0 clipped=0
  ```
  This lets automated gates catch digital silence (`audible=0`), sample-rate/clock drift (`submitted != expected`), dropouts (`gaps > 0`), and severe mixer clipping without writing large WAV files on every run.

---

## Tier 2: Deterministic & Headless Automation

Tier 2 turns a testable build into a **reproducible oracle** suitable for parallel headless CI, exact input-route replay, reference-emulator diffing, and frozen-clock VLM playtesting.

### 2.1 Headless / Offscreen Rendering & Explicit GPU Selection

```powershell
GameRecomp.exe --rom game.z64 --skip-launcher --headless --gpu-backend vulkan --gpu-device 0
```

* **Why it matters:** Even when hidden or overlapped, desktop windows steal keyboard focus, fail inside non-interactive SSH sessions, and cap multi-window foreground input testing at ~6 decisions/second per desktop.
* **Implementation contract:**
  * `--headless` creates no OS window (`SDL_WINDOW_HIDDEN` at minimum; ideally a true offscreen `VkDevice` / D3D12 device rendering into a readback-capable color target) and never claims foreground focus.
  * `--gpu-backend <vulkan|d3d12|null>` and `--gpu-device <index>` prevent silent fallback to underpowered integrated GPUs (e.g., an Intel iGPU lacking Vulkan 1.2 timeline semaphores). Use `null` only for pure CPU/logic fuzzing when pixel hashes are not under test.

### 2.2 Retail-Parity / Enhancement-Off Mode

```powershell
GameRecomp.exe --rom game.z64 --skip-launcher --headless --retail-parity
```

* **Why it matters:** Community recomps understandably default to widescreen (`16:9`), `3x` internal resolution, 60fps camera/matrix interpolation, custom texture packs, and top-left scale/FPS readouts. Every one of those breaks automated pixel/SSIM comparison against reference emulators (`ares`, `ParaLLEl-N64`, `Dolphin`, `Flycast`) and can either hide or mimic real edge-column defects (such as 2-pixel right-edge garbage strips during 4:3 narration scenes).
* **Implementation contract:** `--retail-parity` acts as a strict preset equivalent to:
  * `--internal-scale 1` / `--res native` (`320x240` or game-native VI output)
  * `--aspect 4:3` (no widescreen frustum expansion or pillarbox cropping)
  * `--fps native` (disable high-framerate matrix/pose interpolation)
  * `--addons off --mods off` (disable mod packages, HD textures, and guest hooks; log `addons: active 0`)
  * `--hud off` (suppress all debug text, scale indicators, FPS counters, and toast notifications)

  *(Individual flags like `--aspect 16:9` placed **after** `--retail-parity` should override that single dimension so QA suites can run dedicated widescreen-wing and seam checks against a clean baseline.)*

### 2.3 Full Determinism Boundary (`--fixed-clock`, `--seed`, `--rtc`, `--live-input off`)

```powershell
GameRecomp.exe --rom game.z64 --skip-launcher --headless --retail-parity `
  --fixed-clock --seed 1 --rtc 2000-01-01T00:00:00Z --live-input off
```

* **Why it matters:** `--fixed-clock` alone is rarely sufficient for deterministic replay. Replays still diverge across runs or machines if the runtime:
  1. Seeds RNG or guest `osGetTime()` / `CP0 Count` from `QueryPerformanceCounter` or real-time system clock (`--seed <u64>` and `--rtc <ISO-8601>` pin both).
  2. Runs asynchronous background RSP/RDP/shader-compile worker threads that allow draw or asset completion order to vary by CPU load (`--fixed-clock` should force synchronous frame completion, e.g., `async=off workers=1`).
  3. Polls physical keyboards, mice, or connected XInput controllers while a replay runs (`--live-input off` disconnects all host HID polling so only `--input-replay` or `--step-ipc` drives guest pads).

### 2.4 Explicit Controller & Peripheral Topology

```powershell
GameRecomp.exe --rom stadium.z64 --skip-launcher --pads 2 --pak 1=mempak --pak 2=none
```

* **Why it matters:** Many console titles branch at boot based on how many controllers are plugged in or whether Seat 1 holds a Controller Pak, Rumble Pak, or Transfer Pak (e.g., *Majora's Mask*, *Ocarina of Time*, *Pokémon Stadium 1 & 2*, co-op arcade ports). `--pads <1..4>` and `--pak <seat>=<type>` make controller seats explicit and initialize blank formatted Paks inside `--data-dir` automatically.

### 2.5 Frame-Indexed Input Recording & Replay

```powershell
# Record a golden boot-to-gameplay route interactively:
GameRecomp.exe --rom game.z64 --skip-launcher --fixed-clock --seed 1 --rtc 2000-01-01T00:00:00Z --input-record boot_route.jsonl

# Replay headlessly in CI:
GameRecomp.exe --rom game.z64 --skip-launcher --headless --retail-parity `
  --fixed-clock --seed 1 --rtc 2000-01-01T00:00:00Z --live-input off --input-replay boot_route.jsonl --stop-after 3600
```

* **Why it matters:** Wall-clock input macros (`replay_s: 5.05`) break whenever shader compilation or disk I/O shifts startup by 100 ms—later button presses land on the wrong menu. Keying recorded pad states to **guest vertical blank (`vblank`) index** makes replays speed-independent and 100% deterministic.
* **Format tip:** Support a simple delta JSONL (or compact binary) listing only frames where pad state changes:
  ```json
  {"vblank": 0, "p1": {"buttons": [], "lx": 0, "ly": 0}}
  {"vblank": 180, "p1": {"buttons": ["START"], "lx": 0, "ly": 0}}
  {"vblank": 186, "p1": {"buttons": [], "lx": 0, "ly": 0}}
  ```

### 2.6 Frame Ranges, Guest-Clocked Audio Dumps & Per-Frame Hashes

```powershell
GameRecomp.exe --rom game.z64 --skip-launcher --headless --retail-parity `
  --fixed-clock --seed 1 --input-replay route.jsonl --stop-after 2400 `
  --dump-hashes .\runs\job_04\frames.txt `
  --screenshot-frames 590-602,1200,2399 --screenshot-dir .\runs\job_04\shots `
  --audio-dump .\runs\job_04\mix.wav
```

* **Why a single `--screenshot-at <N>` is not enough:**
  * **Disk bloat vs. full-run visibility:** Dumping every frame as PNG during multi-game sweeps quickly consumes **8+ GB per run**. `--dump-hashes <file>` hashes the final presented RGBA buffer every frame in memory and writes one lightweight line per frame (`000181 320x240 sha256:9f86d08...`). That tiny text file proves bit-exact replay determinism, catches frozen displays (hundreds of identical hashes while the game progresses), and catches **intermittent stale-framebuffer flashes** (such as *Donkey Kong 64* flashing an identical SHA-256 file-select menu image during six later scene transitions).
  * **Burst captures for flicker & transitions:** Supporting ranges (`590-602`) and strides (`every:60`) in `--screenshot-frames` allows automated **A/B/A flicker gates** (which require ~12 consecutive frames to measure single-frame layer/depth reversals) without saving thousands of unneeded PNGs.
  * **Deterministic `--audio-dump <out.wav>`:** Write 48 kHz, 16-bit stereo PCM clocked strictly by guest frame advancement (800 stereo frames per 60 Hz guest field), never by host wall-clock audio callbacks.

### 2.7 Lockstep Step-IPC (`--step-ipc`) — Minimal Wire Protocol

For AI playtesters, fuzzers, and interactive assertion scripts, launching a fresh process per test or suspending OS threads (`NtSuspendProcess` risks deadlocking GPU/audio drivers) is slow and fragile. With `--step-ipc`, the game boots headless and **pauses cleanly between commands**: while an external controller or VLM takes 400–1,300 ms to choose the next action, **zero guest frames elapse**, and screenshots transfer straight over the pipe with zero temporary PNG disk I/O.

Crucially, **"Step-IPC Lite" works even if your recomp does not support save-states yet**: `pads`, `advance`, `shot_rgb`, `read_ram`, and `quit` are enough to run multi-player VLM exploration and deterministic route distillation.

#### Afternoon-Implementable `--step-ipc` Wire Sketch (Little-Endian Binary)

```c
// CLI: GameRecomp.exe --headless --fixed-clock --live-input off --audio off --step-ipc \\.\pipe\recomp_step_1
// Transport: Windows Named Pipe (\\.\pipe\<name>), Unix domain socket, or TCP 127.0.0.1:<port>.
// Lifecycle: Boot paused at vblank 0; loop reading 36-byte StepReq + payload[len], executing, writing StepResp.
struct StepPad  { uint32_t buttons; uint8_t lt, rt; int8_t lx, ly, rx, ry; uint16_t _pad; }; // 12B (sticks -128..127)
struct StepReq  { char verb[16]; uint32_t arg; uint32_t len; StepPad p1; };                  // 36B + uint8_t payload[len]
struct StepResp { uint32_t len; uint32_t vblank; }; // 8B + uint8_t payload[len]; len == 0xFFFFFFFF signals error
```

| `verb` (NUL-padded) | `arg` | Request `payload` | Response `payload` & Behavior |
| :--- | :--- | :--- | :--- |
| `"advance"` | `N` (vblanks) | *(empty)* | Latches `p1` (and held `p2..p4`), steps `N` guest frames, returns `len=0` + new `vblank`. |
| `"pads"` | `0` | `StepPad` × `(K-1)` | Holds controller states for players `2..K` across subsequent `"advance"` calls. |
| `"shot_rgb"` | `(W << 16) \| H` | *(empty)* | Downsamples/reads back last presented frame as `W*H*3` packed `RGB24` bytes (`0` => native size, prefix `u16 w, h`). |
| `"read_ram"` | `guest_addr` | `uint32_t byte_len` | Returns `byte_len` raw bytes from guest RAM (bounds-checked; `0xFFFFFFFF` on bad range). |
| `"save_state"` | `0` | UTF-8 file path | *(Optional)* Writes state snapshot to path; returns `len=0` (or `0xFFFFFFFF` if unsupported). |
| `"load_state"` | `0` | UTF-8 file path | *(Optional)* Restores state snapshot from path; updates `vblank` in `StepResp`. |
| `"quit"` | `0` | *(empty)* | Replies `len=0`, flushes `--log` / recordings, and exits cleanly with code `0`. |

*(In Python, the entire client header is `REQ = struct.Struct('<16sIIIBBbbbbH')` and `RESP = struct.Struct('<II')`—about 30 lines of stdlib code with zero dependencies.)*

### 2.8 CLI Save-State Checkpoints

```powershell
# Capture a reusable checkpoint right after a 6-minute intro sequence:
GameRecomp.exe --rom dk64.z64 --skip-launcher --headless --fixed-clock --input-replay intro_skip.jsonl `
  --save-state-at 21600 --save-state .\states\dk64_treehouse.state --stop-after 21601

# Boot directly into gameplay for downstream visual/audio tests:
GameRecomp.exe --rom dk64.z64 --skip-launcher --headless --retail-parity --fixed-clock `
  --load-state .\states\dk64_treehouse.state --stop-after 600 --screenshot-frames 599
```

* **Implementation tip:** Include a magic header, guest ROM SHA-256, recomp binary/ABI version hash, and the exact `vblank` counter inside the state file header. Refuse mismatched states with exit code `2` and a clear log message rather than crashing mid-restore.

---

## Tier 3: Deep Visual, Audio & Netplay Triage

When Tier 2 flags a visual diff against a reference emulator or a state divergence between two runs, Tier 3 flags isolate the root cause automatically without manual debugger attachment.

### 3.1 Programmatic In-Process RenderDoc Trigger (`--rdc-frame`)

```powershell
GameRecomp.exe --rom oot.z64 --skip-launcher --headless --retail-parity --fixed-clock `
  --load-state kokiri.state --rdc-frame 120 --rdc-domain present --rdc-out .\triage\oot_edge --stop-after 130
```

* **Why external `renderdoccmd capture` isn't enough:** External injection often hooks the launcher's UI device instead of the game renderer, requires interactive target-control scripts to queue a specific frame, and frequently confuses **guest VI fields** (e.g., 60 Hz VI interrupts on a 20 fps N64 game) with **GPU `Present()` calls**.
* **Implementation contract:**
  * When `--rdc-frame <N>` is passed, dynamically load `renderdoc.dll` / `librenderdoc.so` **before** creating the Vulkan/D3D12 instance (`RENDERDOC_GetAPI`), disable RenderDoc's overlay/crash-handler keys, call `StartFrameCapture` / `EndFrameCapture` around frame `N`, and copy/set the capture path into `--rdc-out <dir>`.
  * Support `--rdc-domain present|vi` (defaulting to `vi` if `--stop-after` uses `vi`, and logging both `vi_field` and `present_index` when the capture fires).

### 3.2 Per-Pass Render Target Dumps (`--dump-passes`)

```powershell
GameRecomp.exe --rom oot.z64 --skip-launcher --headless --retail-parity --fixed-clock `
  --load-state kokiri.state --dump-passes 120 --dump-passes-dir .\triage\oot_passes --stop-after 125
```

* **Why it matters:** Full `.rdc` replay requires matching GPU drivers and hardware. Dumping intermediate render-pass color/depth images (`pass_00_draws_0000_0042.png`, ...) plus a small `passes.json` manifest at a single flagged frame allows automated diff tools to intersect the pixel-error mask against each pass delta (IoU ranking) and name the exact culprit draw range in seconds.

### 3.3 Save-State-Free Level Forcing & RAM Inspection

```powershell
GameRecomp.exe --rom game.z64 --skip-launcher --headless --fixed-clock `
  --ram-write 0x80123450=0012@60 --vfs-override "stage01.bin=.\assets\stage18.bin" --stop-after 600
```

* **Why it matters:** Static recomp save-states often invalidate whenever recompiled C/Rust structs or stack layouts change, forcing testers back through 6-minute unskippable intros (like *Donkey Kong 64*) or multi-hour RPG saves just to re-verify Stage 18.
* **Implementation contract:**
  * `--ram-write <guest_addr>=<hex_bytes>[@<vblank>]` applies deterministic guest RAM patches (either at boot or on a target `vblank`) to trigger native level-select tables or debug warps.
  * `--vfs-override <guest_asset>=<host_path>` redirects virtual filesystem/ROM table lookups where supported, enabling automated 100%-level sweeps from a single Stage 1 boot route.

### 3.4 Periodic Guest-State Hashes for Determinism & Netplay Lockstep

```powershell
GameRecomp.exe --rom game.z64 --skip-launcher --headless --fixed-clock --seed 1 `
  --input-replay match.jsonl --state-hash-every 60 --stop-after 3600 --log peer_a.log
```

* **Why it matters:** Framebuffer hashes only reveal desyncs once corrupted state reaches the screen. Hashing guest RAM + CPU registers + audio/RSP state every `K` vertical blanks (`state_hash vblank=600 hash=4b227777d4dd1fc6`) enables two high-value gates:
  1. **Host-boundary purity:** Re-running the same replay under perturbed host conditions (different resolution/aspect ratio, muted vs. active audio, different OS/GPU, perturbed wall-clock timers) and verifying that `state_hash` stays bit-identical at every checkpoint.
  2. **Netplay / co-op lockstep:** Comparing `peer_a.log` and `peer_b.log` to pinpoint the exact 1-second window where guest memory diverged before any visual glitch appears.

---

## Copy-Paste Invocation Recipes

### 1. Fast CI Boot, Log & Audio Smoke Gate (Tier 1)
Runs 30 guest seconds unattended with isolated state, no OS audio sink, and strict fault/present verification:
```powershell
GameRecomp.exe `
  --rom .\roms\game.z64 `
  --skip-launcher `
  --data-dir .\ci\work\run_01\data `
  --settings none `
  --no-dialog --no-update-check `
  --crash-dump .\ci\work\run_01\dumps `
  --audio off `
  --stop-after 1800 `
  --watchdog-seconds 60 `
  --log .\ci\work\run_01\run.log `
  --summary-json .\ci\work\run_01\summary.json
```
*Gate criteria:* Exit code `0`, `presents_completed > 0`, `stubs_hit == 0`, `audio_frame verdict` shows `submitted == expected`, `audible > 0`, `gaps == 0`.

### 2. Reference-Emulator Visual & Audio Parity Check (Tier 2)
Replays a deterministic input script in strict 4:3 retail-parity mode, emitting per-frame hashes, a 12-frame flicker burst, and guest-clocked WAV audio for comparison against `ares` / `ParaLLEl-N64`:
```powershell
GameRecomp.exe `
  --rom .\roms\game.z64 `
  --skip-launcher --headless --retail-parity `
  --data-dir .\ci\work\parity_01\data --settings none `
  --no-dialog --no-update-check `
  --fixed-clock --seed 1 --rtc 2000-01-01T00:00:00Z --live-input off `
  --pads 1 --pak 1=mempak `
  --input-replay .\qa\routes\intro_to_level1.jsonl `
  --stop-after 2400 --watchdog-seconds 90 `
  --dump-hashes .\ci\work\parity_01\frames.txt `
  --screenshot-frames 2388-2399 --screenshot-dir .\ci\work\parity_01\shots `
  --audio-dump .\ci\work\parity_01\mix.wav `
  --log .\ci\work\parity_01\run.log
```

### 3. Frozen-Clock Multi-Player VLM / Scripted Harness (Tier 2 Step-IPC)
Starts a 4-player headless session paused at frame 0, ready for an external Python/VLM director to step frames and read RGB buffers in memory:
```powershell
GameRecomp.exe `
  --rom .\roms\smash.z64 `
  --skip-launcher --headless `
  --data-dir .\ci\work\vlm_01\data --settings none `
  --no-dialog --no-update-check `
  --fixed-clock --seed 42 --rtc 2000-01-01T00:00:00Z --live-input off `
  --audio off --pads 4 `
  --step-ipc \\.\pipe\pg_step_smash_01 `
  --log .\ci\work\vlm_01\run.log
```

### 4. Automated GPU Triage on a Flagged Checkpoint (Tier 3)
Replays from a saved checkpoint to capture both per-pass color targets and an `.rdc` trace on exact frame `60`:
```powershell
GameRecomp.exe `
  --rom .\roms\oot.z64 `
  --skip-launcher --headless --retail-parity `
  --data-dir .\ci\work\triage_01\data --settings none `
  --no-dialog --fixed-clock --live-input off --audio off `
  --load-state .\qa\states\oot_narration.state `
  --dump-passes 60 --dump-passes-dir .\ci\work\triage_01\passes `
  --rdc-frame 60 --rdc-domain vi --rdc-out .\ci\work\triage_01\rdc `
  --stop-after 65 --watchdog-seconds 60 `
  --log .\ci\work\triage_01\run.log
```
