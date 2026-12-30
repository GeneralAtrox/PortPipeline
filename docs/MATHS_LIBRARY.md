# The shared maths library

Games spend real time in a few standard routines: a 4x4 matrix product, a rotation from a quaternion, an inverse. The
library answers a whole call with one host routine that gives the original's exact bits. It has three tiers.

| Tier | Where | Knows |
|---|---|---|
| 1. Shared | `port/base/port_math.h`, `.c` | arithmetic on host floats; no guest memory, registers, byte order or game |
| 2. Console | original Xbox: `targets/xbox_x86/port/runtime/xbp_math.h`, `.c` | how that console passes arguments and what the original leaves behind |
| 3. Game | `game.json`, `"native_math"` | which of the game's functions each routine answers, and why |

Every console kit compiles `port/base/*.c`, so tier 1 is already in every build. A game without the key builds the same
generated code as before.

## What is there

| Tier 1 | Tier 2 name | Original |
|---|---|---|
| `port_mat4_mul` | `xbox.d3dx.mat4_mul` | D3DXMatrixMultiply |
| `port_mat4_from_quat` | `xbox.d3dx.mat4_from_quat` | D3DXMatrixRotationQuaternion, XGMatrixRotationQuaternion |
| `port_mat4_inv` | none yet | Gauss-Jordan with a pivot search, MechAssault's (not D3DXMatrixInverse, which uses cofactors) |
| `ml_mat4_mul_pc53` (`ml_math.h`) | `xbox.x87.mat4_mul` | a 4x4 product inside a larger function, found by shape |

`port_mat4_inv` has no adapter because the function it comes from also returns its answer's determinant and leaves about
0x120 bytes of locals on the stack. Both have to be reproduced before it can stand in.

## Exactness

Products of two binary32 values are exact in binary64; every sum rounds once to binary64; a value rounds to binary32
only where the original stores it. That is the x87 at 53-bit precision, which the Xbox's games run at. The order of the
sum is a parameter: `(p0 + p2) + (p1 + p3)` and `((p0 + p1) + p2) + p3` give different bits.

A routine refuses what this does not cover (a denormal, infinite or NaN input, a stored value outside binary32's normal
range) and writes nothing. The adapter then runs the translation. It also refuses the wrong x87 control word, an x87
stack that is not empty, buffers that overlap partly or lie in the callee's frame, memory outside ordinary RAM, and a
call during which an interrupt would fall due.

## A game's profile

```json
"native_math": {
  "mode": "on",
  "functions": {
    "0023a6b9": {
      "routine": "xbox.d3dx.mat4_mul",
      "calling_conv": "stdcall(out, m1, m2), ret 12, eax = out",
      "why": "0.81 ms a tick, 1,090 calls",
      "proof": "none yet"
    }
  }
}
```

The build stops with a message when a routine is unknown, a field is missing, `calling_conv` is not the routine's, or
the game's code at that address is not a body the routine was written from (its bytes and its constants are checked). A
new body goes into `ROUTINES` in `xbp_math_profile.py` after someone has read it.

At run time `XBP_NATIVE_MATH` is `on` (times both paths and keeps the faster), `native`, `off`, or `check` (runs both on
every call, compares registers, flags, x87 words, memory and tick count, and counts differences). The counts go to the
port log and to `XBP_NM_REPORT=FILE`. A listed function is taken from `native_lib` and `native_x87`, so its measured
rival is the plain translation, not the `native_lib` answer it replaces: compare those two builds when judging a gain.

An adapter body is `int body(XbCpu *c)`: 1 when it answered in full, 0 when it refused having written nothing. That is
the form a handwritten rewrite uses, so a body can move between the two.

## Original Xbox XG maths

With no function allowlist, `--native-math on` or `--native-math check` discovers six XG routines at translated
entries. The profile names are `xbox.xg.inverse`, `multiply`, `transpose`, `coord`, `normalize` and `epsilon` (each with the
`xbox.xg.` prefix). The default remains off. `targets/xbox_x86/port/tools/xbp_xg.py` verifies complete bodies,
including every relocated call target and constant. A D3DX alias can qualify by identical code. A different
callee, an unavailable translation or a conflicting native entry disqualifies the caller.

The inverse keeps binary32 spills and rounds operations at PC24 or PC53. The vector routines retain both
division layouts and the normalizer's single backward jump. A pending slow tick runs through the translation.
Check mode compares the optional determinant, stack bytes, XMM lanes and all eight physical x87 slots.
Only the translated side of a check records nested calls.

From a Visual Studio developer shell, run `py -3.12 targets/xbox_x86/tests/xg_proof.py PORT/recomp/ws` for a
fresh single-title differential test. Add `--clang` or `--asan` for compiler coverage, or `--optimized --bench`
for alternating batches against port-optimized C. This harness does not start a game or establish replay parity.

## Another console

Tier 1 does not change. A console adds one adapter file, a table of names, and the same wrapper idea around its
translated function. The adapter's work, by console:

- **Xbox 360.** Pointers arrive in r3 to r5. Memory is big endian: read with `rdf32`, write with `wrf32`, one float at a
  time. `fmadds` rounds the exact `a * c + b` once to single, and VMX code has its own dot products and flushes
  denormals, so a routine built from either needs a new sum rule in tier 1. Leave `tc_fpscr` as the original does.
- **GameCube.** The same registers and byte order. The kit's `fmadds` rounds to single after every term, and paired
  singles do two lanes at once: also a new sum rule.
- **Dreamcast.** Pointers arrive in r4 to r6 and memory is little endian. `fipr` and `ftrv` are single operations with
  their own rounding (`sh4_fipr`, `sh4_ftrv`), so a routine built on them should call those, not `port_mat4_mul`. FPSCR's
  PR, SZ and FR bits are part of the entry state to check.

Only code that multiplies singles in double precision, adds in double and stores once can use the present routines as
they are. A new sum rule is a new value of `PortSum4` or a new routine; never widen what an existing one accepts.

## Proof a change needs

A `port/base` change needs the base gates (ASan and route lines) when it lands. A new routine or body needs a `check`
build with 0 differences on a route that calls it, then a replay against the live build with 0 differing frames. Record
where that is in the entry's `proof`.
