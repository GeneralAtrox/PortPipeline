# Win32 x86 target

Machine code of a 32-bit Windows executable turned into C that is judged to behave the same. Milestone 1: function lists,
the x86 core shared with the original Xbox, and a translate and judge pass. No port kit, and no game is run.

## 1. Function lists

`tools/find_starts.py` needs only the PE. Each start has its evidence and a grade:

- **proven**: called or jumped to from proven code, pointed at by relocated or vtable data, named by an exception table, the
  entry point, an export, or seen running (`--seeds`);
- **candidate**: only looks like a prologue. Listed, never translated.

Ends come from walking the code. Exception blocks are rows of their own kind (`ehstub`, `unwind`, `catch`, `filter`,
`handler`, `finally`) with the function that owns them. `tools/check_starts.py` measures a list against a known one.

## 2. The loader

`winx86/pe.py` reads headers, sections, imports, delay-load imports, relocations and TLS. It refuses a protected file and
says why. `tools/catalog_inputs.py` writes the image at its preferred base with import slot k holding `0x80000000 | k`, so a
call through a slot is recorded under its import on both sides of the judge. In a port build (`W32_PORT`) `xb_import` stops
the program and names the import on stderr (`import_names.c`, written beside the image): no message box and no guessed result.

## 3. What differs from the original Xbox

Each difference is a flag or method of the core's `Workspace`, off for the Xbox, whose C must not move.

| Seam | Win32 |
|---|---|
| `imports` | name-based slots from the PE, in place of kernel ordinals |
| `threads` | `lock` and `xchg` with memory are blockers: Xbox fibers never run at once, Win32 threads do |
| `inline_helpers` | `__chkstk`, `__EH_prolog`, `__SEH_prolog`, `__SEH_epilog` are found by their stack effect and translated into the caller |
| `wide` | `int3` as a stop, transcendental x87 instructions as mocked calls, more jump table proofs, argument sizes of unknown callees |
| `xbref/place.py` | the judge's scratch and stack move when the image covers their usual addresses |

## 4. What a PASS does not say

- **Transcendental instructions are mocked.** `fsin`, `fcos`, `fptan`, `fpatan`, `f2xm1`, `fyl2x`, `fyl2xp1`, `fscale`, `fprem1`
  and `fxtract` get scripted results on both sides. The operands and all code around them are judged; the instruction's own
  result is not. `oracle_summary.json` counts them as `mocked_x87`.
- **One reference.** The expected results come from our own interpreter (`xbref`) alone. Ghidra is a second one only where
  the image leaves its fixed addresses free, and it ignores the x87 control word.
- **An exception frame is memory.** `fs:[0]` reads and writes are compared; nothing is ever raised.
- **Not every instruction runs in every function.** The check reports the coverage.

## 5. Design note: exceptions, C++ unwinding, longjmp, atomics (not built)

What is judged today: a function that sets up and takes down a frame. Its unwind blocks are functions of their own and are
judged. A function that owns a `catch`, `filter`, `handler` or `finally` block is refused, since its walk never reaches it.

**Exception state.** The guest chain at `fs:[0]` stays the truth. A port build needs no host exceptions: `RaiseException` and
`_CxxThrowException` become C that walks the guest chain and reads the function's own tables (`FuncInfo`, unwind map, try
map, scope table).

**Leaving a function from below.** The translated function is a host C frame, so the resume needs a host jump. A function that
owns a try gets a `setjmp` at entry and a dispatcher at its top: `switch (c->resume)` to the label of the continuation
address. The walk of the chain runs each unwind block as a call with the owner's `ebp`, restores `esp` and `ebp` as the
real runtime does, then jumps to the owner's host frame. Host frames are found by guest `esp`: a stack of (guest esp, host
`jmp_buf`) per thread, popped when `esp` passes it. A `setjmp` per call has a cost, so only owners of a try get one.

**The blocks.** `catch` and `finally` blocks run on the owner's `ebp` with their own `esp`: they become functions
`void xb_fn_ADDR(XbCpu *)`, as the unwind blocks are now. A catch block returns its continuation address in `eax`.
`filter` returns its verdict in `eax`. All of them can be judged as plain functions with a random frame.

**longjmp.** The same host-frame stack. `_setjmp3` records the guest registers and the call site; the owner's dispatcher
resumes at the site. The Xbox port's `xbp_sj.c` does the simple form of this.

**How it can be judged.** Blocks: as functions, now. The unwinder: written once in the runtime and judged against the
executable's own statically linked `__CxxFrameHandler`, `__except_handler3` and `__local_unwind2`, run by `xbref` over
the same frames. The resume: a small program of ours, built with the same compiler family, whose trace of blocks run must
match. Until these exist the functions stay refused.

**Atomics.** `lock` and `xchg` with memory: C with the host's `_Interlocked` operation of the same width. Values and flags are
judged like the plain instruction; that it is atomic cannot be judged by one thread and must be read in the lifter, one
place per operation. Plain loads and stores need nothing on an x86 host (volatile access keeps the order).

**Threads.** Each has its own `XbCpu`, guest stack and `fs` block (TLS slot array at `fs:[2Ch]`, filled from the PE's TLS directory).

## 6. Not done

SSE2 beyond what the core has, `rdtsc`, `cpuid`, `fxsave`, the approximate reciprocals (processors differ), self-modifying code and
a port kit. No function of the two games measured so far writes a fixed `.text` address, but Black & White 1 keeps a
`SELFMOD` section of about 3 KB in its data: the code written there at run time is not in the list and is not translated.

## 7. First whole passes, 2026-12-28

Every proven function of two shipped games, translated and judged by the kit (`wave.py run --game WS --stop-after translate`):

| | Functions | PASS | FAIL | Too few valid inputs | Not translated | PASS, bytes |
|---|---:|---:|---:|---:|---:|---:|
| Black & White 1 1.20 | 27,852 | 26,161 (93.9%) | 0 | 1,617 | 74 | 83.0% |
| Black & White 2 1.2 | 48,100 | 45,913 (95.5%) | 0 | 1,879 | 308 | 80.1% |

- **What stops a test**, by bytes: reads outside the test memory first in both games, then pointer repair giving up, the call limit
  and the step limit. What stops the translator: C++ catch blocks, SEH filters and handlers, MMX, unproven jump tables.
- **A vector that overwrites the function's own bytes** (`Fn.end`, `ops_int._jmp`): the edge search may poke a constant switch
  table. The C then stops on a case that is not in its table, while the reference used to run on into the body: a false FAIL.
  Such a vector is invalid now. The rule needs a poke inside the function: a target outside the proven table on any other
  vector is still a FAIL, so a table proven too short is not hidden (checked by planting one).
- **Time**: about 600 functions without loops a minute, and 3 s of prepare for each one with a loop, whose batch reports only when it
  ends. Use a small `--tx-chunk` (240) for those: a RAM guard kill loses the batch.
- **Do not edit the tree a pass runs from**: the judge stamps the target's files, the finder included, and refuses the verdicts.
