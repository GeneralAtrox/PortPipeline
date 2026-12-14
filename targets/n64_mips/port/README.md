# N64 port

The kit builds a 64-bit Windows executable for a local CIC 6101, 6102, 6103 or 6105
cartridge. The Wave 1.5 routes use NTSC, 4 MiB RDRAM and 4 Kbit EEPROM.
The build selects the following defaults from the cartridge header.

| US cartridge | Graphics | Audio | Accessory | Headless route |
| --- | --- | --- | --- | --- |
| Super Mario 64 | Fast3D | ABI1 | Controller Pak | Castle Grounds and Bob-omb Battlefield |
| Mario Kart 64 | F3DEX 0.95 | Nead | Controller Pak | Luigi Raceway and Wario Stadium |
| Star Fox 64 | F3DEX 1.21 | Nead | Rumble Pak on port 1 | Corneria and cockpit view |
| Pilotwings 64 | Fast3D | ABI1 | Controller Pak | First hang-glider test |

6101 and 6102 use the same post-IPL3 seed and entry transfer. The OS enables
COP1 lazily on the first use by a thread. Both execution paths deliver the
unusable exception, including the branch PC for faults in a delay slot.
All generated files, cartridge bytes, instruction traces, task captures and
executable files stay in the integration folder.

## Wave 2 routes

The generator selects these defaults by cartridge ID. Keep the generated
cart.h with its own runtime build. The 6103 entry uses the adjusted PC and
6105 receives the installed memory size at offset 0x3f0.

| US cartridge | Graphics | Audio | Storage | Observed route |
| --- | --- | --- | --- | --- |
| Harvest Moon 64 | F3DEX2 | N_AUDIO | SRAM | New file and farmhouse movement |
| Super Smash Bros. | F3DEX2 | N_AUDIO | SRAM | One-player first match |
| Banjo-Kazooie | F3DEX1 | N_AUDIO | EEPROM 4K | Boot stalls after two graphics tasks |
| Ocarina of Time v1.2 | F3DZEX subset | Nead | SRAM | Name entry and incomplete opening |
| Paper Mario | F3DEX2 | N_AUDIO | FlashRAM | New file and movement in the castle |
| Pokémon Stadium | F3DEX2 | N_AUDIO | FlashRAM | Rental selection and Poké Cup battle |

Use the generated defaults for these cartridges. Passing `--f3dex`
forces the older decoder. Multiple F3DEX2 tasks in a VI share a render
target. A capture contains only one task, so a replay of the clear or
sync list alone cannot reproduce a composite frame.

SRAM and FlashRAM use n64.sra (32 KiB) and n64.fla (128 KiB) in the
save directory. Rewind includes pending FlashRAM commands and speculative
writes. Disk states restore the command buffer and leave save bytes alone.

The N_AUDIO mixer supports the packed DMA, ADPCM, resampling, envelope
and stereo commands seen here. Its volume ramps and effects are approximate.
SP task type 4 and S2DEX are unsupported. Stadium has corrupt menu
backgrounds and Ocarina has missing scenery. These are bounded routes.

## Build

Run from the pipeline root with Python 3.12. The build reads the configured
x64 vcvars script, SDK options and vcpkg packages/sdl3_x64-windows. The
shared C and C++ host compiles in the output directory. Use --host when
rebuilding after shared source changes. The generated guest uses the Wave 0
instruction decoder and lowering functions. A 512-byte page table dispatches
to compiled switches. Word guards on the entry and its delay slot send
unknown or replaced code to the interpreter.

Set $rom to the source cartridge and $out to the absolute integration folder.
With a local profile the build command is

~~~powershell
$kit = 'targets/n64_mips/port/tools'
python -B "$kit/gen_n64.py" $rom --out $out --profile "$out/wave15.profile"
~~~

To collect a profile from scratch, first build with --discover in place of
--profile and its value. Run the input sequence below with --trace first.bin.
Then build with --profile "$out/first.bin". Each later trace contains only
the missed PCs and words. Pass all profiles to the generator with repeated
--profile arguments. A new profile replaces the old compiled table.
A profile may contain several words for the same PC across level overlays.
The generated dispatch checks each variant and its live delay word.
Generated guests export `install_blocks_cop1`. A library from before lazy
COP1 support must be regenerated from profiles before linking. Otherwise a
thread can use floating-point registers without the guest OS saving them.
A profile covers only the paths exercised. A first boot with initialized
EEPROM follows a different path from a boot with an empty save.

For Mario Kart 64 the two playable courses alone omit code used by the
no-input demos. The local Wave 1.5 profile includes both gameplay and
24,500 VIs of attract mode. To reproduce that coverage from a gameplay-only
build, collect the missing words without a controller script and include
them alongside the gameplay profile. Keep the original word and delay-slot
guards. A zero-byte verification trace and `fallback=0` cover this route.

~~~powershell
$demo = @('--headless','--volatile','--disc',"$out/cart.z64",'--frames','24500',
          '--size','320x240','--render-from','12800')
& "$out/n64_run.exe" @demo --trace "$out/demo.bin" --log "$out/demo.log"
python -B "$kit/gen_n64.py" $rom --out $out --profile "$out/wave15.profile" --profile "$out/demo.bin"
& "$out/n64_run.exe" @demo --trace "$out/check.bin" --log "$out/check.log"
~~~

## Headless reproduction

Run the executable from its output directory. Omit --headless for normal
interactive play. The shared host supplies the title bar, settings and
controller bindings. The left stick moves, the right stick maps to C, and
the left trigger maps to Z. The raw pad format is a half-open range of
vertical interrupts followed by hexadecimal button, signed X and signed Y
bytes packed as BBBBXXYY. The route chooses file A and dismisses two text
pages before running and jumping.

~~~powershell
$pad = @('--pad','580-590:10000000','--pad','750-765:80000000',
         '--pad','3910-3916:80000000','--pad','3980-3986:80000000',
         '--pad','4070-4160:50','--pad','4160-4178:80000050','--pad','4178-4240:50')
Push-Location $out
.\n64_run.exe --headless --volatile @pad --frames 4300 --shot 540,M2.png --shot 730,M3.png --shot 4176,M4.png
.\n64_run.exe --headless --volatile @pad --frames 4300 --size 2560x1600 --aspect fit --measure-from 4000 --rewind-check 3970 --wav M5.wav --shot 4176,M5-jump.png --capture 4174,M5.cap
.\n64_run.exe --headless --volatile --replay-task M5.cap --size 1920x1080 --aspect fit --msaa 4 --png M5-169.png
Pop-Location
python -B "$kit/n64_gpu_oracle.py" "$out/n64_run.exe" "$out/M5.cap" --warp
~~~

### 120-star File A

Use a separate empty directory for the test EEPROM. The generator writes
512 bytes, including backup copies of the four files and menu preferences.
The following route enters the painting and selects the first star.

~~~powershell
$fixture = New-Item -ItemType Directory -Force "$out/fixture"
python -B targets/n64_mips/tools/sm64_test_save.py "$fixture/n64.eep"
$pad = foreach ($key in @(
    '580-590:10000000','750-765:80000000','1050-1250:50','1250-1330:1a50',
    '1330-1390:50','1390-1500:ed50','1500-1660:50','1830-1890:b0',
    '1900-1950:50','1950-1980:bc24','1980-2100:50','2100-2130:4540',
    '2130-2310:50','2380-2470:f050','2470-2610:1250','2540-2560:80001250',
    '2850-2870:80000000','2990-3000:80000000')) { '--pad'; $key }
Push-Location $out
.\n64_run.exe --headless --save-dir fixture @pad --frames 3250 --shot 730,file-a.png --shot 950,grounds.png --shot 3160,course.png
Pop-Location
~~~

--volatile starts without persistent storage and suppresses save writes.
For a recording made with an existing EEPROM, pass
`--replay FILE --save-dir DIR` with a copy of the original save. Replay leaves the files
unchanged. Omitting the directory starts replay with empty storage.

A normal run uses n64.eep and n64.mpk under --save-dir or the working
directory. File states exclude these saves. --rewind-check captures the
running machine, runs eight VIs silently, restores, repeats, compares
hashes of all guest bytes and restores the starting point. Identical RAM
pages share storage across tokens. The online adapter uses separate
complete snapshots for resynchronization and suppresses disk writes after
receiving a remote state.

--measure-from times input, CPU execution and rendering through a D3D11
completion query on each guest tick. PNG writes and pacing are outside the
interval. The report counts missing or duplicate draws and ticks over
1/60 second. A headless result measures rendering capacity only.
`--present tick` and `--present off` disable midpoint rendering.
`--present interp` matches perspective vertices by address across tasks
and shares each resulting position across triangle boundaries. Rectangles
and orthographic geometry use the current guest coordinates. The GPU and
scalar reference apply three-point filtering to perspective tiles when
the guest selects bilerp. The guest-visible monitor pass keeps point sampling.

`--capture` saves the first graphics task starting at or after the requested
VI. A task replay gives the original endpoint, which may follow the
interpolated image by one VI. The GBI1 file now appends the 32-bit VI
control register after RDRAM. Older captures retain their raw RDP output.
When the guest enables gamma correction, the display applies the VI curve
once after blending and resolving, without random dithering. This leaves
guest framebuffer reads unchanged.

## Limits

* RCP DMA and SP tasks complete synchronously. Count and interrupt timing
  are deterministic approximations. The idle shortcut handles self-loops
  and selected register and RAM flag polls. Mapped overlay fetches require
  valid guest TLB entries backed by RDRAM.
* --expansion selects 8 MiB, --f3dex selects F3DEX1, --nead selects the
  alternate audio command subset, --eeprom chooses 4K or 16K, and
  --rumble-pak takes a decimal bit mask of controller ports.
* F3DEX1 and Nead cover the two listed routes. Other microcode revisions
  and game paths are unverified. The combiner uses one bound tile for both texel
  selectors. TMEM uses a linear representation and the blender implements
  source alpha. The widened orthographic sky reflects its outer tiles.
  Perspective sky strips continue at their original texture scale. Black
  shadow-volume writes into the depth image use a near-depth mask. This
  models the observed two-pass shadow. Other color-to-Z conversions remain
  unverified.
* The Stadium monitor uses the 128 by 96 area copied by the guest from
  rotating RGBA16 color images. A native-resolution scalar pass writes the
  area before presentation, including during rollback.
* The scalar comparison shares GBI and TMEM decoding and clips triangles
  at the near plane. It checks RGB agreement within three levels on
  at least 99% of pixels and rejects blank references. It gives no measure
  of original hardware fidelity.
* Run `python -B tests/test_n64_wave15.py` from the pipeline root for
  synthetic overlay, save, pak and Nead tests. The machine state version
  changed to include the accessory bank selected by each controller.
* Audio uses predictive decoding, linear resampling and approximate volume
  ramps. Mixer groups follow RSP state addresses. Online simulation uses
  unity per-group gains to keep guest RAM deterministic. Headless runs
  exercise WAV output without opening a device. Live multiplayer and
  physical accessories have not been verified.

For the Wave 2 synthetic probe, compile `tests/test_wave2.c` with
`n64_pi.c`, `n64_save.c`, `n64_audio_hle.c`, `n64_cop0.c`, `tc_tlb.c`
and the shared `path_utf8.c` using the include paths in build.rsp,
`/std:c11 /W4 /WX /O2 /Gy /fp:strict /D_CRT_SECURE_NO_WARNINGS`
and `/link /OPT:REF`. Run in a scratch directory for probe.sra and probe.fla.

## Recovering a stopped Wave 1 audio thread

The opt-in headless switch `--recover-sm64-v1` accepts a Wave 1 state from
the US cartridge with the known stopped audio context. Combine it with
`--state-load 1:FILE` and a `--frames` value beyond the saved VI. The
importer checks the exception, queue and affected voice, resets infinite
pitch and gain values and makes the thread runnable for the guest scheduler.
The original file stays untouched. Normal loads retain the v2 identity.
The first recovered audio mix can differ from a clean boot replay.

Live US SM64 playback primes 150 ms of stereo PCM and uses the host queue
controller to replenish the reserve between transitions. The guest can
skip five AI submissions during a level change. WAV output contains only
submitted PCM. Headless WAV runs do not measure the device queue.

## Interpolation test

The standalone `tests/test_midpoint.c` builds with the include paths from
`build.rsp` under MSVC x64 /std:c11 /W4 /WX /fp:strict. It checks shifted
draw order, shared corners with distinct UVs and ambiguous mesh instances.
