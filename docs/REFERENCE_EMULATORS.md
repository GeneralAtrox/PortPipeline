# Reference emulators

> **Strict Stock Hardware Accuracy Rule**
> Use an independent capture of the original game at stock settings. Disable enhancements,
> widescreen hacks, upscaling and frontend effects. Never auto-bless a port's previous output.
> A native baseline can show a regression only. Record any fallback renderer and leave the
> stock comparison open until the intended backend has been verified.

`<EMULATOR_ROOT>` is the local folder containing your emulator installations. The paths below
illustrate a portable layout. Substitute the actual executable or core from the game's
`LOCATIONS.md`. Use a separate capture profile and check the active settings after launch.

| Console | Reference | Example path | Accuracy settings |
|---|---|---|---|
| Nintendo 64 | ParaLLEl-N64 | `<EMULATOR_ROOT>/parallel-n64/parallel_n64_libretro.dll` | ParaLLEl RSP and RDP, native 1×, stock VI filters and gamma |
| Nintendo 64 | ares-64 | `<EMULATOR_ROOT>/ares-64/build/desktop-ui/rundir/ares.exe` | Angrylion RDP through the fork's headless runner, stock VI output at original aspect |
| GameCube | Dolphin | `<EMULATOR_ROOT>/Dolphin/Dolphin.exe` | `--video_backend "Software Renderer"`, native resolution |
| Saturn | Mednafen | `<EMULATOR_ROOT>/Mednafen/mednafen.exe` | Software VDP1/VDP2, `-video.driver softfb -ss.videoip 0 -ss.special none -ss.shader none` |
| Dreamcast | Flycast | `<EMULATOR_ROOT>/Flycast/flycast.exe` | Vulkan Per-Pixel OIT, `pvr.rend=5`, `rend.Resolution=480`, widescreen off |
| Xbox | xemu | `<EMULATOR_ROOT>/xemu/xemu.exe` | OpenGL, internal resolution 1×, original aspect |
| Xbox 360 | Xenia Canary | `<EMULATOR_ROOT>/Xenia/xenia_canary.exe` | `gpu = "d3d12"`, `render_target_path_d3d12 = "rov"`, both draw resolution scales at 1× |
| Mega Drive / Genesis | BlastEm | `<EMULATOR_ROOT>/BlastEm/blastem_libretro.dll` | Software VDP, keep borders and sprite limits |
| Mega Drive / Genesis | Genesis Plus GX (GPGX) | `<EMULATOR_ROOT>/GPGX/genesis_plus_gx_libretro.dll` | Cross-check with NTSC filter, sprite limit removal and frameskip disabled |
| Game Boy Advance | mGBA | `<EMULATOR_ROOT>/mGBA/mgba_libretro.dll` | 240×160, color correction, interframe blending and frameskip disabled |

### Nintendo 64 (`ParaLLEl-N64` & `ares-64`)

Match cartridge revision, region, save state at boot and controller accessories. Compare at
the same vertical interrupt (VI). Capture after VI processing for a displayed-frame comparison.
A raw RDP image precedes VI gamma. Disable port interpolation for the comparison and record
whether the reference includes borders or an overscan crop. Cross-check a disputed frame
with the second reference before attributing the difference to the port.

ares-64 is the automated Gate 2A reference for N64 scenes. Set `"ares"` in `config.local.json`
to its `ares.exe` or folder, or set `EMULATOR_ROOT`. Each scene's `ares` entry pairs the port's VI
with the emulator's VI and holds RGB MAE and luma SSIM limits. Bless or refresh the references
with `py -3.12 tools/qa_ares.py --game ID [--scene ID] --force`. It replays the manifest's pad route
in `headless/test-runner/ares-serial.exe` (Angrylion, one worker) via `tools/ares_replay.js`. It also
records the emulator, script and ROM hashes in the baseline's `provenance.json`. Re-pair a scene when
boot timing differs: Super Mario 64 without a save reaches the title 116 VIs later in ares than in the port.

The DLLs are libretro cores. Load them with a compatible host and capture the video callback before
frontend scaling or shaders.
For Flycast, confirm [Per Pixel alpha sorting](https://docs.libretro.com/library/flycast/#video) is active.
Record the backend actually used, especially if the GPU cannot run Xenia's ROV path.

## Score a matched capture

Use the same game revision, region, input sequence, original aspect and guest ticks on both sides.
Disable enhancements and keep mixer gains at unity. Save the reference build, settings, game identifier,
input and tick range in `provenance.json` beside the capture. A native baseline only checks for regressions.

Run from the PortPipeline checkout with the **port first** and the **emulator second**.
Both tools need NumPy. Graphics also needs Pillow and audio needs SciPy.

```powershell
py -3.12 port/tools/gfx_oracle.py port.png reference.png --diff mismatch.png
py -3.12 port/tools/gfx_oracle.py --check-wide-seam wide.png --native-aspect 4:3
py -3.12 port/tools/gfx_oracle.py --check-addon-crop addon.png native.png --native-aspect 4:3
py -3.12 port/tools/audio_oracle.py port.wav reference.wav 60 600
py -3.12 port/tools/audio_oracle.py port.pcm reference.pcm 60 600
```

- **Graphics** compares the same frame at equal dimensions without scaling. For a known common viewport
  use `--crop X Y W H`. Use `--pillarbox-width N` to check N black pixels per side. A failed comparison
  writes the diff sheet. Inspect it for local errors even when the overall SSIM is high.
- **Wide and add-on checks** are separate from stock fidelity. `--check-wide-seam` inspects a
  single expanded frame at the old viewport edges. `--check-addon-crop` requires exact RGB
  agreement between the center crop and the native reference. Keep the same pixel height.
- **Audio** accepts signed PCM16 mono/stereo WAV or raw `.pcm` (48 kHz interleaved stereo,
  signed 16-bit little-endian). Supply at least 250 ms. Include pitched sound for the pitch
  check. The example covers 600 ticks at exactly 60 Hz. Substitute the real tick rate and count, or use
  `MASTER_HZ TICKS --clocks CLOCKS_PER_TICK`. A positive `lag_ms` means the port is late.
- Inspect `ambience` and `levels` metrics for RMS, low/mid/high energy, mid/high tilt, crest
  change and ceiling or soft-knee hits. `unmatched_silence_gaps` counts all-channel dropouts
  of at least 10 ms after matching reference silence. [Gate 1](PROOF_GATES.md) enforces the
  scene limits separately from the standalone oracle's `failed` list.
- Both tools print JSON on a completed comparison. Exit 0 with an empty `failed` list means pass.
  Exit 1 with listed checks means a mismatch. A traceback or missing verdict is a run error.
