# Genesis sound board

This is a bring-up model with a C ABI. The caller owns the machine, cartridge,
64 KiB work RAM and playback device. No file access or device thread is needed.

## Build

Use external source directories. The verified revisions are
[floooh/chips](https://github.com/floooh/chips/tree/7ef8776f637a6424ac615da64de6b968b06de791)
(zlib/libpng, keep the notice in chips/z80.h) and
[aaronsgiles/ymfm](https://github.com/aaronsgiles/ymfm/tree/7c14828549bcfc0fde5347aa32518eb25386d68b)
(BSD-3-Clause, retain its LICENSE and reproduce it in binary distribution
materials). No upstream sources are tracked here. Only audio.cpp defines CHIPS_IMPL.

From an x64 MSVC developer prompt in a private build directory, set AUDIO to
this directory, CHIPS to the directory containing z80.h and YM to ymfm/src.

    cl /nologo /c /O2 /EHsc /std:c++17 /I"%CHIPS%" /I"%YM%" "%AUDIO%\audio.cpp" "%YM%\ymfm_opn.cpp" "%YM%\ymfm_adpcm.cpp" "%YM%\ymfm_ssg.cpp"

Link audio.obj, ymfm_opn.obj, ymfm_adpcm.obj and ymfm_ssg.obj into the runner
with cl. Compile machine.c as C with audio.h on the include path.

## Output model

Each chip has its own one-pole low-pass at its native rate. The nominal
3.39 kHz RC cutoff and PSG full-scale level of 1/14 of the PCM range use
BlastEm's default mix as a reference. These are approximations. Hardware
revisions and emulator output chains differ. The YM2612 keeps ymfm's DAC
ladder. The PSG gates a unipolar signal. Averaging adjacent PSG ticks
suppresses the period-one carrier while retaining volume changes. The
mixer interpolates each source at the crystal-derived 48 kHz edge, sums
the sources, then removes DC before master gain and saturation.

The host saves filter history in version 2 of the mix block. Older states
seed the new filters from restored chip levels. The first samples after
loading an old state can differ while the filters settle.

Basic Music, Sound effects and Voices route FM, PSG and DAC respectively.
They select physical sources. Games can borrow music channels for effects
and use the PSG or DAC for parts of the score.

To check carrier rejection, stem gains and save/restore across both clocks,
link the test with the objects from the build above.

    cl /nologo /O2 /MT /EHsc /std:c++17 /W4 /WX "%AUDIO%\mixer_test.cpp" audio.obj ymfm_opn.obj ymfm_adpcm.obj ymfm_ssg.obj
    mixer_test.exe

## Runner wiring

1. After loading the cartridge and choosing the region, create one board with
   gen_audio_create(rom, length, ram, io[1] & 64, sink, context). Check for
   NULL. Keep both memory buffers alive until gen_audio_destroy.
2. Replace the runner's Z80 RAM and bus flag with gen_audio_read/write on
   0xA00000 through 0xA0FFFF, 0xA11100 and 0xA11200. Split control words
   big endian so bit 8 reaches the even byte. Request the bus with 1,
   release reset with 1, wait for BUSREQ bit 0 to clear, upload through
   0xA00000 and return the bus with 0. Reset preserves uploaded RAM.
3. Before VDP dispatch, send odd byte writes in 0xC00010 through 0xC00017
   to gen_audio_write. For a word send the low byte at address OR 1.
4. Advance to each sound access, including BUSREQ and RESET. Split the
   first inactive line at vint_cycle() * 7 and pulse gen_audio_vblank
   even when the 68000 masks the interrupt. Finish each line at 3420
   master clocks, including stopped CPU time. gen_audio_advance returns
   the number of 68000 clocks stolen by Z80 cartridge reads.
5. Buffer the synchronous signed 16-bit left/right pairs at 48 kHz. A NULL
   sink discards PCM while keeping the driver running. Read gen_audio_stats
   for cumulative counters. Destroy the board on teardown.

## Private replay evidence

Laptop2 jobreg 20261212-011314-c5f4386f-9866, 2026-12-12. A private C runner
with interpreter dispatch and the supplied Sonic The Hedgehog 3 (USA) retail
cartridge ran 600 NTSC frames with scripted Start. The callback measured
absolute values and consecutive differences every 60 frames without saving
audio. It received 480,618 pairs, matching floor(600 * 262 * 3420 * 48000 /
53693175). The driver ran 35,244,012 Z80 ticks and made 61,280 bank reads.
There were 63,202 YM data writes including 58,119 DAC writes and 3,565 PSG
writes. Left-channel peak was 14,654. The last 60 frames had a summed
absolute left/right difference of 37,872,131. These are observations of
driver execution and changing stereo output, not a waveform reference.

Bus grant is immediate. The nine-bit serial bank maps linear ROM and mirrored
work RAM only. Each cartridge read costs three Z80 wait ticks and one 68000 clock.
FM timers and chip events are quantized to Z80 ticks. PSG noise phase
remains approximate. The original replay above predates the output filters.
Emulator comparisons do not establish agreement with physical hardware.
