# Target: ps2_ee

PlayStation 2 programs on the R5900 "Emotion Engine". A function goes in, the target's own translator writes C, and the
judge says PASS or FAIL on vectors whose answers come from the original words. There is no port runtime here: graphics,
sound, files and booting are not part of this target.

## Parts

| Part | What it does |
|---|---|
| `ee_image.py` | Reads ELF programs, Metrowerks `MWo3` overlays and archives of them, and links a program with one overlay |
| `eeref/` | The reference: a Python interpreter of the original words. Shares nothing with the translator |
| `eetranslate/`, `translate.py` | The translator: control flow, decoder, C. Uses the N64 target's plain MIPS III modules unchanged |
| `runtime/` | What the C calls: memory, 128-bit instructions, the console's floats, VU0, and the vector runner |
| `ee_compare.py`, `ee_steer.py` | Vectors: inputs, repair of inputs that lead nowhere, steering to untried branches, expected answers, comparison |
| `ee_check.py`, `ee_agent.py`, `hooks.py` | The judge, the agent's sandbox, and the pipeline's hooks |
| `ee_bounds.py` | Function bounds from a project's entries file or the file's symbols |
| `ghidra_scripts/` | `Tc*.java`: import, catalogue and p-code cases. `Ps2*.java`: stand-alone research scripts |
| `tools/` | See "Tools" |

## Machine model

- Little-endian. General registers, HI and LO are 128 bits; ordinary instructions write the low 64 and keep the rest.
  The second multiplier uses the upper halves (HI1, LO1).
- Memory: RAM 0x00100000 to 0x02000000 and its uncached and kernel windows, and the scratchpad at 0x70000000. Hardware
  registers (0x10000000 up) are not simulated: every access is recorded, in order, and compared; a read gets the
  vector's value.
- Floats follow the console, not IEEE: exponent 255 is an ordinary number, denormals are zero, results are cut rather
  than rounded, overflow gives the largest number and underflow zero, with their flags. The adder keeps one bit below
  the last place. The hardware multiplier can be one unit lower in the last place for some operands: **not modelled**.
- VU0 in macro mode, with its MAC, status and clip flags. A `vdiv` result read before `vwaitq` makes a vector invalid.
- Calls are not followed: target, a0 to a3, t0 to t3, f12 to f19 and sp are compared, and the vector gives v0 and f0.
  Every other register a callee may change is spoilt on both sides (at, v1, a0 to a3, t0 to t9 with
  their upper halves, HI, LO, SA, f1 to f19, the accumulators, VU0's vf and vi), so a value that had to be loaded
  again after a call must be. Q, I, R and the flag registers are not spoilt.
  Flow that leaves the function's bounds (a `j`, or a `jr` that is no jump table) is a tail call.
- Memory the original did not read holds a pattern, not zero, so C that reads too much or elsewhere fails.
- Half the vectors (all but 48 for a big function) are steered: the reference notes what each comparison compared and which
  inputs it came from, and `ee_steer.py` changes them so that it goes the other way, is equal, or takes the next case
  of a jump table. A function gets 96 vectors, or two for each block up to 600.

Refused by name, never guessed: `syscall`, `eret`, `tlb*`, `mtc0`, `mfc0` other than Status, branches on coprocessor 0
and 2, `vcallms`, `vcallmsr`, VU memory and random-number instructions (`vlqi vsqi vlqd vsqd vilwr viswr vrnext vrget
vrinit vrxor`), `phmadh`, `phmsbh`, FPU control registers other than 31, VU control registers above 22, and jump tables
without a readable limit. `ei` and `di` are recorded as events; `cache`, `pref` and `sync` do nothing.

## Calling convention

Settled from the code of programs with symbols, where two compilers meet in one file: Metrowerks for the game, Sony's
GCC for the libraries.

- Integers in a0 to a3 then t0 to t3, floats in f12 to f19, each counted on its own; more on the stack from sp+0.
  Results in v0 and f0. s0 to s7, s8, gp, sp, ra and f20 to f31 are kept by the callee.
- Metrowerks saves s registers with `sq` (all 128 bits) and starts functions on 16 bytes; Sony's GCC saves with `sd`
  and starts on 8. The judge compares all 128 bits at the exit, so either is held to what it does.
- gp is a constant the entry code sets; the judge finds it there.

## Tools

Run with `py -3.12`; each prints its use with `--help`.

| Tool | Use |
|---|---|
| `tools/catalogue.py` | Find functions in a program without symbols; `--truth` measures it against symbols or a table |
| `tools/project.py` | Make a workspace: program plus one overlay, entries file, library functions listed as host work |
| `tools/sample.py` | Judge a seeded sample spread by size, or given addresses |
| `tools/corpus.py` | Judge one made-up program per accepted instruction |
| `tools/plants.py` | Plant one fault at a time in the runtime or in translated C; the judge must reject each |
| `tools/known.py` | Run a program's own C and vector library in the reference and check the answers against arithmetic |
| `tools/pcode.py` | Integer instructions against Ghidra's p-code. Its 128-bit instructions are only named there |
| `tools/driver.py` | One workspace through the pipeline's stages; `--ghidra` adds the import and catalogue |

## A workspace, from the disc

S.L.A.I. (PAL, SLES-52940) as the example. The disc image, everything taken from it and the workspace stay out of git.

1. Take two files off the disc image: `7z e -oextracted GAME.iso SLES_529.40 PC2PRG.STM`.
2. See the overlays: `py -3.12 targets/ps2_ee/tools/project.py --main extracted/SLES_529.40 --overlays
   extracted/PC2PRG.STM --list`. They share one address, so a workspace holds one of them.
3. Make the workspace. `--overlay` takes the number the list shows, not the place in the archive; `--range` gives the
   main program's code (the overlay's is known); `--library` is DecompilePipeline's `ps2-functions` list, then any table
   of candidates. Functions with a proven library name are listed in `host_work.tsv` instead of being translated:

   ```
   py -3.12 targets/ps2_ee/tools/project.py --main extracted/SLES_529.40 --overlays extracted/PC2PRG.STM --overlay 1
       --name "SLAI 1" --out .work/slai1 --range 100008-2ac188 --range 2b3008-2b4528 --range 434980-434e08
       --library functions.tsv --library sdk_names.tsv
   ```
4. Judge: `py -3.12 targets/ps2_ee/tools/sample.py .work/slai1/program.elf --entries .work/slai1/entries.txt --count 50
   --seed 1 --work .work/sample`, or through the pipeline with `tools/driver.py .work/slai1 --addr 002243d0,0019a400`.

`DECOMP_PROJECT` names the workspace for the pipeline's own commands. The program in it is an ELF with the main file's
segments and the overlay's, so it has one hash.

## Overlays

An `MWo3` file starts with a 64-byte header that is loaded with it: magic, number, load address, sizes of text, data and
bss, start and end of the static-constructor list, and a name. The game clears the bss and runs the constructors.
A `Wpbb` archive holds a count, a sector size, then an offset and a size for each file.

## Ghidra

Language `r5900:LE:32:default` from the extension ghidra-emotionengine-reloaded (v2.1.38, for Ghidra 12.1.2 exactly: a
Ghidra upgrade needs the matching release). Its messages about failed GameCube REL or RSO loading, and "Failed to add
language defined memory block ... rom0", are harmless. Ghidra is used for the catalogue only. Its p-code is not an answer
key: the 128-bit instructions have no meaning in it, floats are IEEE, and `mult`, `multu`, `madd`, `maddu` and the 64-bit
variable shifts disagree with the processor (`tools/pcode.py` shows how).

## Compilers

None is needed or included. To compare compiled output byte for byte one would need Metrowerks CodeWarrior for
PlayStation 2 for the game code (S.L.A.I.: a 3.0 or 3.0.1 build of 2003, not settled) and Sony's `ee-gcc`
2.9-ee-991111 for the libraries. Both are published at github.com/decompme/compilers; the 2003 builds ask for a licence.
