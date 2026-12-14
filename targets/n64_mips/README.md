# Nintendo 64

See [Wave 1](port/README.md) for the x64 port and headless replay.

## Wave 0 judge

This target translates a bounded VR4300 function to C and checks it against
a separate Python interpreter. Ghidra supplies an independent disassembly
and p-code check. The judge runs independently of the port.

## Data and ABI

* Use Python 3.12, MSVC x64, JDK 21 and Ghidra 12.1.2. The tools read the
  checkout's local settings for vcvars, vcvars_args, java_home and ghidra_home.
* Run `python tools/n64rom.py CART --main --out MAIN.bin` from this directory.
  The CLI reports the CIC and entry PC after sniffing the header. Without
  `--main`, output is the normalized big-endian cartridge. The main segment
  starts at ROM offset 0x1000 and spans up to one MiB. Unknown saves are
  reported as unknown. A known IPL3 is required for automatic translation.
* For DP, use target `n64_mips`, the normalized main image, and the entry
  PC in hex as load_address. Set game_ranges to the loaded code ranges and
  copy template/TcInputs.java into the project's oracle directory. The
  translator and Python prepare hook also accept a cart directly.
* o32 uses a0â€“a3, stack arguments at sp+16 and paired floating registers.
  Set calling_convention to n32 to use eight integer slots, 8-byte stack
  arguments and FR=1 in the judge. The address space is 32-bit, GPRs are
  64-bit and words sign-extend unless the instruction specifies otherwise.
  In FR=0 the even register supplies the low word and the odd register
  supplies the high word. The runtime consults Status.FR on each access.

## Ghidra

Run `python ghidra_lang/install_lang.py` to build the private
`MIPS:BE:64:n64_fr0` module under translator/out/N64. N64Headless registers
that module with the installed Ghidra application for the target's checks.
This leaves the shared processor installation unchanged. A regular Ghidra
launcher needs an installed module in its own processor search path.
The installer accepts `--module PATH` for that deployment.

| Concern | Implementation |
| --- | --- |
| 64-bit GPRs and 32-bit addresses | MIPS64 constructors and the truncated RAM space |
| Paired FPRs | Four-byte FREGSIZE with paired double operands and DMFC1/DMTC1 |
| Integer conversion overflow | TcFixups rounds before range checking and saturates invalid results |
| Denormals, LWL/LWR and COP0 | TcFixups handles FS arithmetic, word merges and register transfers |
| Branch delay slots | Ghidra p-code and the static translator resolve control flow independently |

TcSetup maps RDRAM and its KSEG1 mirror. TcCatalog exports instruction and
call counts, live inputs and range files. TcSwitchPass accepts a jump PC,
table PC and entry count for a validated absolute table. TcPrepare writes a
separate p-code trace. DP's prepare hook creates the authoritative vectors
and expected answers from n64ref. The p-code cross-check covers selected
cases, not all ROM executions.

## Verification

Run these entry points from the repository root through the job registry.
Here `$tool` is `targets/n64_mips/translator/tools` and `$roms` is the directory
containing the three cartridges named in corpus.py.

```powershell
py -3.12 tools/jobreg.py run --why "VR4300 vectors and mutants" -- py -3.12 "$tool/regress.py"
py -3.12 tools/jobreg.py run --why "DP and Ghidra hooks" -- py -3.12 "$tool/check_driver.py"
py -3.12 tools/jobreg.py run --why "Ghidra parity" -- py -3.12 "$tool/check_decoder.py" "$roms"
py -3.12 tools/jobreg.py run --why "MSVC ROM sample" -- py -3.12 "$tool/compile_all.py" "$roms" --count 128
py -3.12 tools/jobreg.py run --why "ROM judge" -- py -3.12 "$tool/dp_judge.py" "$roms"
```

The decoder checks unique instruction addresses from the first 128 recovered
returning bodies per game in address order, with a 128-word window. It
compares operands as well as mnemonics after normalizing aliases. Discovery
follows direct call destinations in the main image. Bodies outside the
window, reserved instructions, indirect jumps without a resolved return,
and branches in delay slots are outside this sample.

The ROM judge fixes the first 80 returning bodies of at least three
instructions per game in a 32-word window before scoring. An incomplete
reference set counts as a failed function. Each function needs all 48 dev
and 48 hidden vectors. Failed pointer inputs can be regenerated with
initialized scratch objects and are rerun from entry. Callee calls use
scripted results. The runner compares registers, HI/LO, FCSR, exit PC,
COP0 state except free-running Count and Random, final bytes at every written
address and ordered IO and call records. Every build uses /W4 /WX /fp:strict.
The five compiled negative controls target word extension, delay ordering,
annulment, FPR lane aliasing and invalid float conversion.

This is a function-level model. CACHE and SYNC assume coherent memory,
Count advances once per two instructions, and IO is recorded without
emulating devices. The handoff simulator initializes the main segment
without running IPL3. Timing, cache contents and whole-game boot are
outside these checks.

## External truth

`python tools/n64_truth.py REFERENCE CANDIDATE` accepts CSV or JSON arrays
with numeric start, optional end or size, optional numeric overlay ID and
optional abi. Use decimal or 0x-prefixed addresses and exclusive ends.
Keep the reference outside this checkout. Only aggregate scores leave the
scorer. No pipeline stage reads the reference table or its symbol names.
