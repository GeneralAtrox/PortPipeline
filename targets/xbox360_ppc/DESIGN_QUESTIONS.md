# Xbox 360 design decisions and open questions

Part of the [Xbox 360 target design](DESIGN.md).

## 8. Open questions (each needs a decision or a measurement)

1. **fma rounding. Decided 2026-10-24: `fused`.** The IBM books define fmadd and the rest with a single rounding (a
   fused multiply-add); Ghidra models two roundings. The user chose `fused`, as for the SH-4 fmac on 2026-10-21:
   `target.json` `"fma"`, `TcFixups.FMA_FUSED` and the runtime's `TC_FMA_FUSED` (the build's `/DTC_FMA_FUSED`, from
   `target.json`) say so together, and the first two must agree. In a check of the helpers, 84 of 2,480 fma cases give
   different bits under the two models; on Too Human, 1 of the 11 prepared functions with multiply-adds does
   (`fma_sensitive`).
2. **Hardware-undefined upper words.** After mulhw/mulhwu, divw/divwu and fctiw[z] (in a register), the
   architecture leaves the upper word undefined. Ghidra picks one value. If the original code later uses that upper
   word, the oracle's value is not the hardware's. **Proposal:** treat a function whose r3 comes straight from one
   of these as returning `u32`/`s32` (the compare's hint already points there), and record which upper-word rule
   the oracle used in the harness.
3. **Input upper words and the width probe.** Random 64-bit inputs exercise upper words, but most parameters are
   32-bit. **Proposal:** the oracle generates zero-extended, sign-extended and random upper words for each integer
   input. A width probe marks a parameter 32-bit when no result depends on its upper word. The signature then says
   u32/s32, and the agent need not handle the bits the original ignores.
4. **Stack arguments at r1+0x50.** The parameter save area follows the 64-bit PowerPC ELF layout: 8 doublewords at
   0x30 for r3..r10, so the 9th argument is at 0x50. This has to be confirmed on a real call with 9 or more
   arguments in Too Human before a function that uses stack arguments is judged.
5. **r13, PCR and TLS.** r13 points at the processor control region. TLS lives through a pointer in it, and
   `.tls` / `tls_info` give the template. Phase 1 gives r13 a fixed value and a zeroed 64 KB region. The proof's r13
   picks will show which PCR offsets the game reads, and whether the TLS block needs a seeded pointer.
6. **LZX titles.** Done: `lzx.py` is PortPipeline's own decoder (written from the published LZX format; Renegade Ops
   expands in about 1.5 s and passes every block's SHA-1). The E8 call translation and uncompressed blocks are
   implemented from the format but not yet seen in a real title.
7. **CA in 64-bit mode.** Carry comes from the 64-bit result, which matches both Ghidra and the architecture in
   64-bit mode. A title running 32-bit code in 64-bit mode would see a different CA for `addc` on 32-bit values. Too
   Human's compiler output does not rely on it (it re-extends), but the first carry functions in the proof should
   confirm this.
8. **Address truncation.** The runtime takes `u32` addresses. If a computed address had a non-zero upper word, the
   hardware (in 64-bit mode with 32-bit translation) would ignore it, and C truncates it the same way. The judge
   does not test addresses at or above 2³². This is acceptable while no title builds 64-bit pointers.
9. **fres / frsqrte.** Refused until the estimate tables are known, either from hardware or from a published
   description.
10. **Language choice.** `64-32addr` is chosen. `A2ALT-32addr` would only matter if Ghidra later adds VMX128 there.
    The phase-2 Sleigh include is planned against `ppc_64_be`.
11. **NaN words in memory (judge decision).** Closed on branch `x360-judge-gaps` (section 3, expected.txt `FN`), as
    `judge-gaps` closes it on GameCube. Lands with the user's yes.
12. **Indirect-call arguments (judge decision).** Closed on branch `x360-judge-gaps` (section 3, expected.txt `CA`).
    Stack arguments of such calls stay uncompared.
13. **mfocrf: the fields it did not select (2026-11-15, open, no translator change).** The ISA leaves RT outside the selected
    field undefined. The oracle (Ghidra p-code) writes 0 there; the translator copies the whole CR. That is the one FAIL of
    the full judge (82dc05b0: r11 expected 0x0, got 0x0ab16000 on 112 of 112 vectors; r3 matches). Census of Too Human
    (`.work/tx1112/mfocrf/census.py`, forward dataflow): 194 mfocrf, all `0x2` (cr6), plus 1 mfcr (82ec5478). 143 are
    masked before any use, 34 leave the whole CR only in r0/r4..r12 at a return (dead by the ABI), 17 escape: four are
    stored whole with `stw` (82e078a0, 82e078dc, 82e0c63c, 82e0c678), 13 reach a call or an indirect branch with the value
    still live in a register (not proved). Game code can store the unselected fields, so the translator is NOT changed to
    zero them: zeroing is the oracle's choice, not known hardware behaviour. Xenia Redux
    (`src/xenia/cpu/ppc/ppc_emit_control.cc`, `InstrEmit_mfcr`, read only, nothing copied): with one field selected it
    loads that field alone, at its CR position (`PPCHIRBuilder::LoadCR(n)` in `ppc_hir_builder.cc`), so the unselected fields
    are 0; with none or several selected it returns 0; plain mfcr loads all 32 bits. Xenia agrees with the oracle, not with
    the translator, but it is a behaviour reference, not hardware. The way to close 82dc05b0 is a judge-side or
    function-level decision, not a translator change; the user decides.

14. **Exit state vs exit frame: reconcile (2026-11-15, open).** Two mechanisms check the state a function leaves:
    the Xbox 360 line's `exit_state` (TcExit, `core/strict_judge.EXIT_CLASSES`, per class with proven plants, off by
    default) and master's `exit_frame` (TcStrict, expected.txt `XR`, one of the six pre-wave flags). x360-land keeps
    `exit_state` and keeps `exit_frame` off on this target. They overlap: with both on, the seeded exit run gives r14..r31
    values that are not 0 while the runtime's `XR` line prints zeros, and `writeVector` keeps the exit lines of the first
    run; that pairing is untested (x360-land CONFLICTS.md, "For the proof step" 3). In the end there should be one
    mechanism: fold `exit_frame`'s checks into the per-class `exit_state`, or the reverse, with plants for each class.
