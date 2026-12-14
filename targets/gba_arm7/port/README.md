# GBA ARM7 port

This kit runs translated GBA code against the GBA bus and renders a 240×160
frame through the shared Windows port host. The host handles controller
bindings, Tab fast-forward, Game Speed, and audio output. The kit detects
SRAM, 64 KiB Flash, 128 KiB Flash, and EEPROM from the cartridge library
marker. DMA3 command length distinguishes the two EEPROM capacities.
Saves are keyed by the cartridge's four-byte game code under the host's
save directory.

From the PortPipeline root, translate a cartridge image and link the result.
Pass extra entry points to the translator for indirect targets it cannot
discover, such as a guest IRQ handler.

~~~powershell
py -3.12 targets/gba_arm7/translator/gba_translate.py game.gba --out game_arm.c
py -3.12 targets/gba_arm7/port/tools/gba_port_build.py --exe build/gba_port.exe --write-launcher --rom game.gba game_arm.c
build/gba_port.exe --rom game.gba --headless --warp --fixed-clock 1 --frames 1 --fcap-pack build/pack:1 --audio-dump build/audio.wav
~~~

Translation defaults to `--nativise off`. Use `--nativise on` to enable all
passes or give a comma-separated selection, such as `--nativise direct_call,dead_flags`.

| Pass | Transform |
|---|---|
| `inline_mem` | Inline ordinary ROM reads and EWRAM accesses between scheduled bus events. Special cartridge addresses, MMIO and event boundaries use the CPU bridge. |
| `direct_call` | Skip the dispatch loop after a static BL whose register-only callee is proven to return through its unchanged link register. |
| `dead_flags` | Elide flag writes that are guaranteed to be overwritten before any observer along the straight-line path. |

Pass the same selection to `translator/gba_equiv.py` to check it against the
reference CPU. For replay comparisons, `--gba-frame-dump FILE` writes one
240×160 RGBA8 image per guest frame, consecutively with no header. Pair it
with `--audio-dump`, matching saves and scripted inputs, and `--fixed-clock 1`.

Use `--play-frames build/trace.frames.csv` for the CPU/PPU split. The companion
`trace.ticks.csv` records both times in microseconds for every guest frame.
CPU-side time includes bus, timer and APU work. PPU time covers the software
scanline renderer. Both exclude host presentation, I/O and pacing. The log also
reports aggregate milliseconds per guest frame and guest FPS from real elapsed
time, including the time spent on host work between frames.

The frame capture writes **gba_scanlines.bin**. It stores LCD registers and
effective affine references on all 160 lines, plus initial VRAM, palette RAM,
and OAM and replacement data for banks that change between lines. This
preserves the visible effects of HBlank DMA and other writes between scanlines.

~~~powershell
py -3.12 targets/gba_arm7/port/tools/gba_gpu_oracle.py --build --pack build/pack --exe build/gba_gpu_replay.exe --out build/replayed.rgba --heatmap build/diff.png
py -3.12 -W error -m unittest tests/test_gba_gpu_oracle.py
~~~

The replay player needs no window or GPU. It also accepts a raw pack path and an
output path directly. The oracle compares all four RGBA8 channels exactly and
reports the first differing pixel. Hardware behavior is based on [GBATEK](https://rust-console.github.io/gbatek-gbaonly/).

The mGBA oracle compares the capture pack's final PNG with a 240×160
screenshot from the same emulator frame. Supply an existing mGBA screenshot
or pass `--rom` and `--step run:N` to capture one with the headless
mGBA-based `gba-walk` helper on PATH.

~~~powershell
py -3.12 targets/gba_arm7/port/tools/gba_mgba_oracle.py --probe laptop2
py -3.12 targets/gba_arm7/port/tools/gba_mgba_oracle.py build/pack mgba.png
~~~

The GPIO RTC uses the host clock, including the base's deterministic
`--fixed-clock` calendar in headless replays. The APU mixes PSG and Direct
Sound at 32,768 Hz and can capture WAV without opening an audio device.
The translator ABI advances time at bus and dispatch boundaries. BIOS calls
are high-level implementations, with hardware vectors in the runtime check.
