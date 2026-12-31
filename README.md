# PortPipeline

> **Looking for matching decompilations?** See **[DecompPortPipeline](https://github.com/GeneralAtrox/DecompPortPipeline)** — workflow scripts for multi-version matching decompilations, with a profile per game.

Turns a game's machine code into C that behaves exactly like the original, one function at a time, and builds that
C into a native port.

Start with the **[Porting Wiki](docs/README.md)** for setup, console playbooks, verification and performance.

- **Translator first.** Each CPU's translator writes C for every function. A judge runs the original code in an
  emulator and the C on the same inputs, and gives one verdict: PASS or FAIL. Locked-down agents only fix what fails.
  No particular agent program is needed: without one, each fix is a job folder any agent or person can take.
- **Port kit:** `port/` builds a game's C as a native program ([port/README.md](port/README.md)).
- **No game data here.** Each game is its own workspace folder.

### Supported Platform Examples

| [Win64 (`win64_x64`)](targets/win64_x64/README.md) — *The Witcher 3: Wild Hunt* | [Win32 (`win32_x86`)](targets/win32_x86/README.md) — *Black & White* |
| :---: | :---: |
| ![Win64 — The Witcher 3: Wild Hunt](docs/screenshots/win64_witcher3.jpg) | ![Win32 — Black & White](docs/screenshots/win32_black_and_white.jpg) |

| [Win32 (`win32_x86`)](targets/win32_x86/README.md) — *Black & White 2* | [Win32 (`win32_x86`)](targets/win32_x86/README.md) — *Fable: The Lost Chapters* |
| :---: | :---: |
| ![Win32 — Black & White 2](docs/screenshots/win32_black_and_white_2.jpg) | ![Win32 — Fable: The Lost Chapters](docs/screenshots/win32_fable.jpg) |

| [Win32 (`win32_x86`)](targets/win32_x86/README.md) — *Halo* | [Win32 (`win32_x86`)](targets/win32_x86/README.md) — *Fallout* |
| :---: | :---: |
| ![Win32 — Halo Trial](docs/screenshots/win32_halo.jpg) | ![Win32 — Fallout Demo](docs/screenshots/win32_fallout.jpg) |

| [Dreamcast (`dreamcast_sh4`)](targets/dreamcast_sh4/README.md) — *Power Stone 2* | [Sega Saturn (`saturn_sh2`)](targets/saturn_sh2/README.md) — *Blast Chamber* |
| :---: | :---: |
| ![Dreamcast — Power Stone 2](docs/screenshots/dreamcast_powerstone2.jpg) | ![Sega Saturn — Blast Chamber](docs/screenshots/saturn_blastchamber.png) |

| [GameCube (`gamecube_ppc`)](targets/gamecube_ppc/README.md) — *Skies of Arcadia Legends* | [Original Xbox (`xbox_x86`)](targets/xbox_x86/README.md) — *MechAssault* |
| :---: | :---: |
| ![GameCube — Skies of Arcadia Legends](docs/screenshots/gamecube_skies_of_arcadia.jpg) | ![Original Xbox — MechAssault](docs/screenshots/xbox_mechassault.jpg) |

| [Xbox 360 (`xbox360_ppc`)](targets/xbox360_ppc/README.md) — *Soulcalibur IV* | [Nintendo 64 (`n64_mips`)](docs/N64_TARGET.md) — *Super Mario 64* |
| :---: | :---: |
| ![Xbox 360 — Soulcalibur IV](docs/screenshots/xbox360_soulcalibur4.jpg) | ![Nintendo 64 — Super Mario 64](docs/screenshots/n64_super_mario_64.jpg) |

| [Genesis (`genesis_m68k`)](targets/genesis_m68k/README.md) — *Sonic the Hedgehog 3* | [Game Boy Advance (`gba_arm7`)](targets/gba_arm7/port/README.md) — *Pokémon Pinball: Ruby & Sapphire* |
| :---: | :---: |
| ![Genesis — Sonic the Hedgehog 3](docs/screenshots/megadrive_sonic3.png) | ![Game Boy Advance — Pokémon Pinball: Ruby & Sapphire](docs/screenshots/gba_pokemon_pinball.png) |

Translator-only (no port runtime): [PlayStation 2 Emotion Engine (`ps2_ee`)](targets/ps2_ee/README.md).

### Extra tooling
- **Console frontends (`console frontends/`):** standalone Dreamcast and Saturn BIOS/system menu frontends.
- **Game Monitor (`tools/GameMonitor/`):** local web UI for multi-machine and cloud Linux batch queues, S3 disc/result sync, cost guards, and idle auto-stop.
- **AutoOnboard (`tools/AutoOnboard/`):** end-to-end disc-to-C onboarding (`autoonboard.py`), remote Linux/Windows worker setup (`machine_setup.py`), and coverage-only batch runs.
- **Ghidra Query (`tools/ghidra_query.py`):** paged JSON queries (`info`, `funcs`, `callers`, `callees`, `xrefs`, `strings`, `decompile`) against a warm `TcServe` Ghidra server.
- **Native C gate (`tools/native_c_judge.py`, `tools/native_c_runner.py`):** judges hand-written native replacements against the original function's recorded test vectors; `tools/merge_check.py --hooks-only` refuses new runtime hooks and code patches.
- **Save tooling (`tools/save_discover.py`, `tools/save_bootstrap.py`, `tools/save_synthesize.py`, `tools/save_checksum_solver.py`):** works out a game's save format, captures a fresh save headlessly, finds checksum candidates and builds test save profiles without a donor save.
- **Cloud spot workers (`tools/AutoOnboard/spot_server.py`, `tools/AutoOnboard/spot_job.py`):** plan, launch and end a rented AWS spot analysis server, run games on it, copy results home as it goes and carry on after an interruption.
- **Windows program tools (`targets/win32_x86/`, `targets/win64_x64/`):** EXE/DLL to C generators and builders, plus a judge for hand-written Win32 C/C++ (`targets/win32_x86/tools/w32_cpp_judge.py`).
- **Workspace compare (`tools/ws_compare.py`):** checks function by function that two machines or compilers gave the same analysis of a game.
- **Repo hygiene (`tools/wt_tidy.py`, `tools/sizes.py`):** trunk-first worktree checks and file-size tracking (full index: [docs/TOOLS.md](docs/TOOLS.md)).
- **Blackbox & VLM QA (`tools/blackbox/`, `tools/qa/`):** external recomp testing, RenderDoc pass inspection (`rdc_inspect.py`), bone/mesh & rollback parity gates (`rig_sanity_gate.py`, `parity_rollback_gate.py`), and numeric emulator parity diffing (`emu_parity_diff.py`; see [tools/blackbox/README.md](tools/blackbox/README.md) and [tools/blackbox/RECOMP_TESTING_CLI_GUIDE.md](tools/blackbox/RECOMP_TESTING_CLI_GUIDE.md)).
- **Emulator QA Helper Forks (`Phangrade-Ports`):** headless reference-oracle forks built specifically to aid port verification — they export structured draw/shader state, per-render-pass snapshots, dirty RAM page deltas, and raw PCM audio (`port/base/qa_export_common.h`) so `tools/qa/emu_parity_diff.py` can pinpoint visual, rigging, audio, and logic divergences numerically instead of inferring from screenshots alone: [FlycastHelpers](https://github.com/Phangrade-Ports/FlycastHelpers) (Dreamcast), [XemuHelpers](https://github.com/Phangrade-Ports/XemuHelpers) (Original Xbox), [XeniaHelpers](https://github.com/Phangrade-Ports/XeniaHelpers) (Xbox 360), [DolphinHelpers](https://github.com/Phangrade-Ports/DolphinHelpers) (GameCube / Wii), and [YmirHelpers](https://github.com/Phangrade-Ports/YmirHelpers) (Sega Saturn).

This repository is run by agents. Everything they need, and the full reference, is in **[AGENTS.md](AGENTS.md)**.
A new game, from disc to port: [docs/NEW_GAME.md](docs/NEW_GAME.md). Progress at a glance: run `Dashboard.bat`
([docs/DASHBOARD.md](docs/DASHBOARD.md)).
Optimisation lessons that apply to other projects too: [docs/OPTIMISATION_PLAYBOOK.md](docs/OPTIMISATION_PLAYBOOK.md).

Needs Python 3.12, a JDK that matches the Ghidra release (21 for Ghidra 12.1.x; see docs/NEW_GAME.md step 0), Ghidra 12 and Visual Studio 2022 (C++). `python -m pip install -r requirements.txt`; machine
paths go in a git-ignored `config.local.json`.
