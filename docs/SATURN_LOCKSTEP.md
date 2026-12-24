# Saturn lockstep: the port against BizHawk, frame by frame

The judge checks each translated function on its own, on made-up inputs. This check runs the whole game: BizHawk (its
Saturnus core is Mednafen's Saturn) plays the disc from power-on, the port replays the same frames, and the tool names
the first game frame and watched word where the two differ, then the guest function that wrote it. The port's run also
lists every function it entered (coverage), set against the translator's function map.

It is the Saturn's side of the Dreamcast check (`port/tools/lockstep.py` with Flycast). The pieces they share:

| Piece | File | Used by |
|---|---|---|
| Watch list (`lockstep.spec`: `name words address [flags]`) | `port/base/lockstep_spec.c`, `lockstep_spec.h` | both; guest memory comes from the console (`LsMem`) |
| Emulator frames file (`label on r l x y rtc jump key..`) | `port/base/lockstep_emu.c` | both |
| Counter-mode port half (frames end where the game's own counter moves) | `port/base/lockstep_vb.c` | the Saturn; any console whose game reads no timer |
| Compare, report (first divergent frame and words) | `port/tools/lockstep.py` `compare`, `report` | both |
| Emulator half | `lockstep_emu.lua` (Flycast) / `lockstep_bizhawk.lua` (BizHawk) | per emulator |
| Driver | `lockstep.py` / `lockstep_bizhawk.py` | per emulator |

The Saturn adapter is `port/saturn/console_sat.c` (work RAM high and low, big-endian; pads and the SMPC clock from the
emulator's frame), with hooks in `sat_vdp.c` (each vertical blank), `sat_call_feat.c` (each guest call: coverage and the
write watch), and `sat_smpc.c` (the clock). Nothing in the kit names a game.

## Where it runs

- **The emulator half needs a Saturn BIOS**, so it runs on a machine that has one, with BizHawk 2.11.1 and a `config.ini`
  of its own (GDI+ display, sound off, unthrottled, `LastWrittenFrom` and `SkipSuperuserPrivsCheck` set so no dialog stops
  a run nobody is watching). It runs about 150 frames a second with no window on the desktop, and three runs gave the same RAM.
- **The port half and the compare run wherever the port is built.** `emu.txt` and `emu.txt.rtc` are all they need.

## Running it

A new game first needs its watch list. `find` dumps raw RAM at runs of frames and suggests one:

    py -3.12 port/tools/lockstep_bizhawk.py find --spec none.spec --disc GAME.cue --bizhawk EmuHawk.exe --config config.ini --out OUT

It lists frame-counter candidates (slowest steady one first: the game's main loop, not a vertical-blank counter) and writes
`OUT/lockstep.spec.suggested`: the counter, then the words that changed, outside the stack and pages where most words move
(buffers). Check it by hand; keep the spec in the game's own folder (`<game>/port/lockstep.spec`). Mark a clock copy `time`
and leave stacks out: the port lays guest stacks out apart, so their words never match.

Then, on the machine with the BIOS (the emulator half):

    py -3.12 port/tools/lockstep_bizhawk.py emu --spec GAME/lockstep.spec --disc GAME.cue --bizhawk EmuHawk.exe --config config.ini --out OUT --frames 3600 [--input START@2400,A@2600+10]

and, with `OUT/emu.txt` and `OUT/emu.txt.rtc` copied over, where the port is (the port half and the compare):

    py -3.12 port/tools/lockstep_bizhawk.py port --spec GAME/lockstep.spec --out OUT --disc GAME.cue --port-exe game.exe --port-args "--image image.bin" --functions WS/state/catalog.json

`run` does both on one machine. `compare` re-reads a finished run. `watch --at W@N` reruns the port and logs each change of
trace word W around trace line N with the guest function that was running (`lockstep watch:` lines in its log). Every
process is bounded by `--seconds` and killed by its PID.

## How the two halves line up

- **Boot.** BizHawk boots through the BIOS; the port starts at the game's entry. Recording starts at the anchor: the first
  frame where the game's entry (`--anchor`, default 06006000) holds code and the spec's counter has moved. Saturnus has no
  execute callback (BizHawk's `event.onmemoryexecute` never fires there), so the anchor is read from RAM.
- **Frames.** A frame is one value of the game's counter (flag `counter`). Its state is the sample at the last vertical
  blank before the counter moves, on both sides. Frames pair by that label, searched forward; a label the console ran
  through inside one of its frames (two loops in one blank, at start-up) has no sample and is set apart, counted.
- **Time.** On the fixed clock the port's blanks fall where its own safe points put them, not where the console's did. The
  drive's `jump` field carries how many blanks each frame lasted on the console, and the trace's `time` items show the port's;
  the gap is reported, not held. Holding a blank back stalls a game whose work waits on the blank (tried on Bomberman: the
  run stopped at frame 1026). `--time-trace on` names what brought each blank (a wait, with its function and caller, or
  the clock's safe points); `sat_blank.c` raises VBlank-out at its own line, as the console does (`--vblank-out together`
  is the old model).

## What the check must not make a port copy

Accuracy is checked without inheriting the console's slowdown. The check proves the game's results per game frame. It never
asks a port to be as slow as the console.

- **Pair by game frame, never by clock time.** A port may make each frame far faster than the console and still pass.
- **Match designed timing.** That is timing the game is built around and that shows: the waits on a blank, the frame's
  hand-over between VBlank-in, VBlank-out and draw end, movie and music speed, and CD data as the game sees it. A gap here
  changes what the player sees or hears, so it is fixed in the kit, game-agnostically and switchably.
- **Never copy lag.** Frames where the console took extra blanks because its CPUs or VDP1 could not finish in time are
  hardware limits, not design. The report counts them as timing-only differences, and a gap made of them is left alone. No
  delay is added to a port to reproduce them. Before closing a pacing gap, name the wait that causes it. If the extra blanks
  come from the console's work running long, not from a wait the game asked for, it is lag.
- **Off the play path, and checked against the 60 fps bar.** BizHawk, the TAS readers and the lockstep hooks run only in
  proof runs, and the hooks cost nothing when they are off. A timing fix still has to meet the frame-time bar
  (`RUNTIME_TARGET.md`).
- **Input and clock.** Pads come from the input timeline (`--input`, power-on frames); the SMPC clock is the one BizHawk's
  `SMPC RTC` domain showed at each frame (BizHawk starts it at 2010-01-01 00:00 and runs it with the frames).

## Inputs for later steps

The emulator half takes a plain timeline of `(frame, button, length)`. A TAS importer is a reader that turns a movie into
that timeline: a `.bk2` reader (BizHawk's own movies) first, and a `.ltm` reader (libTAS, for Flycast on the Dreamcast)
can sit beside it without touching the rest, since the Dreamcast driver takes the same `--input` form. The published Saturn
Bomberman TAS was made on BizHawk 1.6.1's Yabause core, so it may not sync on Saturnus; it needs a check before it is
trusted. Real argument values for the judge would come from the same coverage hook (`lsv_enter`), widened to log a
function's arguments.

## The first result: Saturn Bomberman attract mode (2026-12-05)

No input, 3,600 console frames from power-on. BizHawk reached the anchor at frame 1505 and recorded 1,691 game frames; the
port replayed them in 27 s and traced 1,692 (1,691 paired by label, port frame 0 has none).

- **First divergent frame: port frame 4 (label 4), emulator frame 3.** Labels 1-3 are load frames, set apart.
- Most watched words differ from the first frames on and stay different. Three differ in every frame from label 1
  (`w002f2000`, `w002f31e4`, `w060d6c1c`); the port never changes `w060d6c1c` in that window, so it is set before the anchor
  or by something other than a guest function (a DMA, the BIOS).
- **Writer named:** `w002f007c` first differs at label 5; the watch shows `060ab228` (CPU 0) stepping it 0 -> 0x800 ->
  0x1000 at its return in that frame. `w060bc28c` showed no change around label 6, so it too differs from before.
- **Pacing:** the port took 4,292 blanks for what the console did in 3,600 frames, 2.42 a game frame against the
  console's 2.117. (An earlier note said "about 1"; that was wrong.) The cause was VBlank-out raised together with
  VBlank-in, which cost Bomberman's frame hand-over (0609da34, then 0600b494) one blank. With `sat_blank.c` (2026-12-05)
  the port takes 3,603 blanks, 2.012 a frame (221 one-blank frames against the console's 533). The rest is probably the CD
  wait 060a52e8 and the movie decoder's timer waits 060acb2c and 060acc02. Close only what is designed timing (above).
- **Coverage:** 555 guest functions entered, 427 before the first divergence; 406 of the map's 4,967 (8.2%), plus 21 not in
  the map.
