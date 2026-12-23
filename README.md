# PortPipeline

> **Looking for matching decompilations?** See **[DecompPortPipeline](https://github.com/GeneralAtrox/DecompPortPipeline)** — workflow scripts for multi-version matching decompilations, with a profile per game.

Turns a game's machine code into C that behaves exactly like the original, one function at a time, and builds that
C into a native port.

Start with the **[Porting Wiki](docs/README.md)** for setup, console playbooks, verification and performance.

- **Translator first.** Each CPU's translator writes C for every function. A judge runs the original code in an
  emulator and the C on the same inputs, and gives one verdict: PASS or FAIL. Locked-down agents only fix what fails.
  No particular agent program is needed: without one, each fix is a job folder any agent or person can take.
- **Targets:** Dreamcast SH-4, Saturn SH-2, GameCube PowerPC, Original Xbox x86, Xbox 360 PowerPC,
  [Nintendo 64 VR4300](docs/N64_TARGET.md) and [Mega Drive / Genesis 68000](targets/genesis_m68k/README.md).
- **Port kit:** `port/` builds a game's C as a native program ([port/README.md](port/README.md)).
- **No game data here.** Each game is its own workspace folder.

### Extra tooling
- **Console frontends (`console frontends/`):** standalone Dreamcast and Saturn BIOS/system menu frontends.
- **Game Monitor (`tools/GameMonitor/`):** local web UI for multi-machine and cloud Linux batch queues, S3 disc/result sync, cost guards, and idle auto-stop.
- **AutoOnboard (`tools/AutoOnboard/`):** end-to-end disc-to-C onboarding (`autoonboard.py`), remote Linux/Windows worker setup (`machine_setup.py`), and coverage-only batch runs.
- **Ghidra Query (`tools/ghidra_query.py`):** paged JSON queries (`info`, `funcs`, `callers`, `callees`, `xrefs`, `strings`, `decompile`) against a warm `TcServe` Ghidra server.
- **Repo hygiene (`tools/wt_tidy.py`, `tools/sizes.py`):** trunk-first worktree checks and file-size tracking (full index: [docs/TOOLS.md](docs/TOOLS.md)).
- **Blackbox & VLM QA (`tools/blackbox/`, `tools/qa/`):** external recomp testing, RenderDoc pass inspection (`rdc_inspect.py`), bone/mesh & rollback parity gates (`rig_sanity_gate.py`, `parity_rollback_gate.py`), and numeric emulator parity diffing (`emu_parity_diff.py`; see [tools/blackbox/README.md](tools/blackbox/README.md) and [tools/blackbox/RECOMP_TESTING_CLI_GUIDE.md](tools/blackbox/RECOMP_TESTING_CLI_GUIDE.md)).
- **Emulator QA Helper Forks (`Phangrade-Ports`):** headless reference-oracle forks built specifically to aid port verification — they export structured draw/shader state, per-render-pass snapshots, dirty RAM page deltas, and raw PCM audio (`port/base/qa_export_common.h`) so `tools/qa/emu_parity_diff.py` can pinpoint visual, rigging, audio, and logic divergences numerically instead of inferring from screenshots alone: [FlycastHelpers](https://github.com/Phangrade-Ports/FlycastHelpers) (Dreamcast), [XemuHelpers](https://github.com/Phangrade-Ports/XemuHelpers) (Original Xbox), [XeniaHelpers](https://github.com/Phangrade-Ports/XeniaHelpers) (Xbox 360), [DolphinHelpers](https://github.com/Phangrade-Ports/DolphinHelpers) (GameCube / Wii), and [YmirHelpers](https://github.com/Phangrade-Ports/YmirHelpers) (Sega Saturn).

This repository is run by agents. Everything they need, and the full reference, is in **[AGENTS.md](AGENTS.md)**.
A new game, from disc to port: [docs/NEW_GAME.md](docs/NEW_GAME.md). Progress at a glance: run `Dashboard.bat`
([docs/DASHBOARD.md](docs/DASHBOARD.md)).
Optimisation lessons that apply to other projects too: [docs/OPTIMISATION_PLAYBOOK.md](docs/OPTIMISATION_PLAYBOOK.md).

Needs Python 3.12, a JDK that matches the Ghidra release (21 for Ghidra 12.1.x; see docs/NEW_GAME.md step 0), Ghidra 12 and Visual Studio 2022 (C++). `python -m pip install -r requirements.txt`; machine
paths go in a git-ignored `config.local.json`.
