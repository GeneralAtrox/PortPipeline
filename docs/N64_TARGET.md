# Nintendo 64 porting playbook

Use the [VR4300 target](../targets/n64_mips/README.md) for function checks and the
[Wave 1.5 kit](../targets/n64_mips/port/README.md) for x64 builds and headless replays.
Keep cartridge bytes, profiles, traces, saves and generated code in the local integration.

## Prepare the image and ABI

Configure Python 3.12, MSVC x64, JDK 21 and Ghidra 12.1.2 in the local setup. The port
also needs SDL3. From the repository root, set `$rom` to the cartridge and `$out` to an
existing absolute integration directory.

```powershell
py -3.12 targets/n64_mips/tools/n64rom.py $rom --main --out "$out/MAIN.bin"
```

Record the detected CIC and entry PC. The normalized big-endian main segment starts at
cartridge offset `0x1000` and spans up to 1 MiB. Automatic translation needs a known IPL3.
Set `target` to `n64_mips`, `load_address` to the entry PC in hex and `game_ranges` to
the loaded code ranges. Copy the target's `template/TcInputs.java` into the workspace oracle.

The VR4300 has 64-bit GPRs and 32-bit addresses. Check word sign extension, branch delay
slots and annulment. For o32, arguments start in a0–a3 and continue at sp+16. With FR=0
the even FPR holds the low word and its odd partner the high word. For n32 select eight
integer slots, eight-byte stack arguments and FR=1. The runtime follows Status.FR on access.

## Check the translator independently

1. From `targets/n64_mips`, run `py -3.12 ghidra_lang/install_lang.py` to build the private
   `MIPS:BE:64:n64_fr0` paired-FPR module. N64Headless registers it for target checks.
   `TcSetup` maps RDRAM and its KSEG1 mirror. `TcCatalog` reports live inputs and ranges.
2. Resolve switch tables with known bounds. Compare decoded operands and delay-slot control
   flow using the Ghidra checks. `TcPrepare` supplies a separate p-code trace. The Python
   `n64ref` interpreter supplies expected results for the generated C.
3. Use the [Wave 0 verification commands](../targets/n64_mips/README.md#verification) through
   the job registry. The ROM sample in `translator/tools/dp_judge.py` fixes the first 80 eligible
   returning bodies per game. Require 48 dev and 48 hidden vectors per function. Compare registers,
   HI/LO, FCSR, exit PC, COP0 except Count/Random, written bytes and ordered calls and I/O.
   Keep the negative controls for extension, delay ordering, annulment, FPR lanes and conversion.

That sample uses scripted callees and bounded discovery. Boot, device timing and overlays
need separate runtime evidence.

## Build and close a replay route

From the root use `targets/n64_mips/port/tools/gen_n64.py` with `$rom --out $out --discover`
for first discovery. Run the resulting `n64_run.exe` from `$out` with `--headless`,
a bounded `--frames` count, the route's `--pad` sequence and `--trace first.bin`.
Use `--volatile` for empty storage or a private `--save-dir` copy matching the recording.
The [kit walkthrough](../targets/n64_mips/port/README.md#headless-reproduction) gives the SM64 inputs.

Rebuild with `--profile "$out/first.bin"` in place of `--discover`. Later traces contain
only misses. Repeat `--profile` for **every** retained trace on each build. Use `--host`
after shared host changes. Preserve the entry-word and delay-word guards on each 512-byte
dispatch page so overlay replacements fall back safely. Verify the same route with an
empty trace and `fallback=0`. Check both first boot and initialized EEPROM when relevant.

Regenerate older guests to export `install_blocks_cop1`. Both translated code and the
interpreter must deliver the first-use COP1 unusable trap per thread, with the branch PC
for delay-slot faults. Otherwise the guest OS can switch threads without saving live FPRs.

## Verified Wave 1.5 routes

The documented headless checks cover these US NTSC routes with 4 MiB RDRAM and 4 Kbit
EEPROM on CIC 6101/6102. The generator reads cartridge defaults from the header.

| Game | Graphics and audio | Route and accessory |
|---|---|---|
| Super Mario 64 (SM64) | Fast3D, ABI1 | Castle Grounds → Bob-omb Battlefield, Controller Pak |
| Mario Kart 64 (MK64) | F3DEX 0.95, Nead | Luigi Raceway and Wario Stadium, Controller Pak |
| Star Fox 64 | F3DEX 1.21, Nead | Corneria and cockpit view, Rumble Pak on port 1 |
| Pilotwings 64 | Fast3D, ABI1 | First hang-glider test, Controller Pak |

For MK64 include 24,500 VIs of no-input attract mode alongside the two course profiles.
Check the Stadium monitor separately. Its 128×96 guest copy comes from rotating RGBA16
buffers and requires the native scalar pass even during rollback. Route coverage alone
cannot establish whole-game accuracy, live multiplayer or physical accessory support.

## Trace a graphics difference

- **Fast3D and F3DEX** use object-space light directions. Transform and normalize them before
  lighting. Align filtered perspective UVs at texel centers and use three-point filtering
  for bilerp. Weld shared positions during interpolation while preserving distinct UVs.
  Keep `COPY` rectangles discrete with inclusive endpoints and four pixels per S step.
- **RDP and VI** operate at different stages. Clamp scalar channels to `[0,255]` before
  UNORM blending. Resolve first, then apply enabled VI gamma once at scanout. Preserve
  guest framebuffer reads. A `--capture` task records an endpoint. Use `--present tick`
  to avoid comparing an interpolated midpoint with the following VI.
- **Hor+** widens the camera, `outside()` guard and fullscreen scissors together. Use the
  fullscreen test (`cover` in `n64_gbi.c`) to expand overscan-inset rectangles while
  preserving local clips. Extend sky strips along their axes with matching UV phase and
  extend sky/ground gradients to both edges. Keep cloud sprites rigid and HUD runs anchored
  by the outer digit. Check rolled views, cockpit edges and multi-digit counters with
  `gfx_oracle.py --check-wide-seam` and inspect both wings.
- **Texture rectangles** follow the RDP. One/two-cycle edges round outward to any pixel a
  quarter-pixel sample reaches. FILL and COPY include the lower-right pixel. S/T step from each
  pixel's top-left corner, so mirrored sprites (negative DsDx) read the RDP's texel. G_TF_BILERP
  and G_TF_AVERAGE use the 3-point filter where it blends (scaled or fractional S/T). 1:1
  sprites stay whole-texel at any output size.
- **Independent evidence** comes from [stock N64 captures](REFERENCE_EMULATORS.md). Gate 2A
  of `qa_sweep.py --console n64` scores every scene against ares-64 (`tools/qa_ares.py`).
  GPU and scalar paths share GBI and TMEM decoding. Their 99% RGB agreement within three
  levels checks consistency only. Synchronous DMA, approximate timing, single-tile combiner
  selection and limited blending constrain the model.

## Check audio and state

Select ABI1 or the supported Nead subset for the route. Check predictive sample decoding,
linear resampling and volume ramps against matched PCM. Keep online group gains at unity
because the mixer can affect guest memory. Compare the same tick range with
`audio_oracle.py`. A headless WAV captures submitted samples and cannot measure live device
queue starvation. Inspect transitions separately.

Keep the original EEPROM and Pak files with a replay fixture. File states exclude both.
Use `--rewind-check` to restore and repeat eight VIs and compare guest hashes.
`--measure-from` measures input, CPU and completed draws, excluding pacing and PNG writes.
Use the [runtime target](RUNTIME_TARGET.md) for the final playability verdict.
