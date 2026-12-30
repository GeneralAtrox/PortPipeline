# Porting Wiki Home

Start with a local game image. Translate one function, check it against the original, then
verify a reproducible scene before using it to measure changes. Game data and captures stay
in the game's workspace.

## Start Here

1. Follow [New game](NEW_GAME.md) for prerequisites, a workspace and the first boot.
   [Reference assets](REFERENCE_ASSETS.md) explains how to use local symbols and build evidence.
2. Check [Project status](PROJECT_STATUS.md) for existing work and the
   [codebase map](CODEBASE_MAP.md) for the implementation.
3. Use the [definition of done](DEFINITION_OF_DONE.md) and [runtime target](RUNTIME_TARGET.md)
   to decide what evidence the game still needs. Read [Lessons](LESSONS.md) before repeating a study.

## Translation & Readable Stage

| Task | Guide |
|---|---|
| Generate C and triage failures | [Translator stage](TRANSLATOR_STAGE.md) |
| Check vectors, mutations and call sites | [Proof gates](PROOF_GATES.md) · [Call coverage](CALL_COVERAGE.md) |
| Name and type a function selected for work | [Readable stage](READABLE_STAGE.md) · [Saturn and GameCube](READABLE_SATURN_GAMECUBE.md) |
| Build the shared host | [Port kit](../port/README.md) · [Host contract](../port/CONTRACT.md) · [Compiled native C](../port/NATIVE_C.md) |

## Automated QA & Oracles

- [Reference emulators](REFERENCE_EMULATORS.md) lists stock renderers and commands to compare
  matched PNG and PCM captures. Keep the reference's provenance with it.
- [Scene QA](TOOLS.md#multi-level-qa-sweep) covers F9 promotion, importing baselines and running
  fast or full sweeps. [Proof gates, section 8](PROOF_GATES.md) explains failures and missing evidence.
- [Level toolkit](LEVEL_TOOLKIT.md) helps select checkpoints. [Test rules](proofs/test-rules.md)
  explains which comparisons establish fidelity.

## Runtime Performance & Nativisation

Measure a fixed route with the [performance toolkit](PERF_TOOLKIT.md). Use the
[optimisation playbook](OPTIMISATION_PLAYBOOK.md) to assess the result and the
[nativiser guide](NATIVISER.md) to judge and admit a generated replacement. The
[shared maths library](MATHS_LIBRARY.md) answers standard matrix routines on every console.

## Console Playbooks

| Platform | Target and bring-up | Build evidence |
|---|---|---|
| N64 | [VR4300, graphics, audio and Wave 1.5 routes](N64_TARGET.md) | [External inventory](external/n64/N64_BUILD_VERSIONS.md) |
| Saturn | [SH-2](../targets/saturn_sh2/README.md) · [Recompilation study](SATURN_RECOMP_STUDY.md) | [Discs](SATURN_BUILD_VERSIONS.md) |
| Dreamcast (DC) | [SH-4](../targets/dreamcast_sh4/README.md) · [AICA ARM7](CLEANROOM_AICA_ARM7.md) | [Builds](DREAMCAST_BUILD_VERSIONS.md) |
| GameCube (GC) | [PowerPC](../targets/gamecube_ppc/README.md) · [Port](../targets/gamecube_ppc/port/README.md) | [Builds](GAMECUBE_BUILD_VERSIONS.md) |
| Xbox | [x86 target](XBOX_X86_TARGET.md) · [Port](../targets/xbox_x86/port/README.md) | [Builds](XBOX_BUILD_VERSIONS.md) |
| Xbox 360 (X360) | [PowerPC](../targets/xbox360_ppc/README.md) · [XDK matching](XDK_LIBRARY_MATCHING.md) | [Builds](XBOX360_BUILD_VERSIONS.md) |
| Mega Drive / Genesis | [68000](../targets/genesis_m68k/README.md) · [Audio](../targets/genesis_m68k/audio/README.md) | [Stock references](REFERENCE_EMULATORS.md) |

## Operator Tools

[Tool index](TOOLS.md) lists commands and switches. Use [Dashboard](DASHBOARD.md) to track
work, [dpimg](IMGTOOL.md) to inspect images and [AGENTS.md](../AGENTS.md) for operating rules.

## Machine tables in [data/](data/)

The five build guides above contain the human-readable tables. Use the matching CSV or JSON
in `data/` for automation. The externally sourced [N64 files](external/n64/SOURCE.md) retain
their own layout and provenance.

## Historical records in [archive/](archive/)

The [performance checklist](archive/PERFORMANCE_CHECKLIST.md), [M1](archive/NATIVISER_M1.md),
[M2](archive/NATIVISER_M2.md), stage reports and [agent workflow](archive/HAIKU_WORKFLOW.md)
record decisions at the time. Use the current guides above for commands and acceptance criteria.
