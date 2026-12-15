# Deathrow PAL v2 desktop add-ons

These four Author's Selection entries follow `deathrow_8p` and
`deathrow_sprint` in the Xbox bundle. They are enabled for ordinary play.
Use `--addons off` for the original game. Check runs require explicit
`--addon NAME` switches.

## Controls

* `deathrow_desktop` controls local player one. Move the mouse to aim.
  Left click shoots or kicks, right click passes or punches and middle click
  pauses. The game still controls possession, animations and camera follow.
  Orbit modes use look yaw and pitch. Court modes also turn the player's
  targeting direction. The physical right stick retains strafe.
* Scroll through menus, left click to confirm and right click to go back.
  Click a team or a footer button on the controller assignment screen.
  The pause menu accepts clicks on Resume, Options and Quit. In nested
  menus use the wheel and confirm. With `deathrow_online_ui` enabled,
  select Online on the wheel. Choose Host Room or select an open room
  to join. Start begins play with the current seats. B leaves the room.
* Type letters, digits and spaces on the offline Xbox name keyboard.
  Backspace deletes, Enter accepts and Escape cancels. The game enforces
  name length and validation. The on-screen keys also accept clicks.
* `deathrow_prompts` adds a local hint strip for the default keyboard,
  Xbox or PlayStation buttons. It follows the host controller style.
  Custom bindings and unknown pad types may need different labels.
  The original artwork stays in place. Disable Controller pictures to
  hide the hints. Match hints are suppressed in network play.

## Game menu

`deathrow_tools` is offline only. Cheats uses the game's HUD flag and
three profile unlock routines. Select a profile before unlocking.
Accepting an unlock can change your saved profile when the game saves.

Level select can substitute any of 18 Action or 14 Sports archives on
the **next Single Match**. Use game selection cancels an override.
The screen shortcuts go through the Xbox menus and normal save flow.
From Main Menu choose Intro, Title, User Profile, Practice match (the
retail Tutorial) or Single match. From Choose View select Main menu.
Dismiss any first-use dialog first. These shortcuts never interrupt a match.

The old native screen runner could also jump straight to Tip of the day
and Riot. Xbox boot shows the tip during first-time resource setup
(0x14199D checks the cached resource at 0x2A7A74). Re-entering that
setup with live resources is unsupported. The port-only eight-a-side Riot
mode has no Xbox menu destination. Eight local controllers remain a
separate feature of `deathrow_8p`.

## Online Mode A

Both peers must agree on `deathrow_desktop`. Mouse buttons travel as pad
input. Signed X and Y movement uses the last two bytes of the existing
12-byte tick input, limited to 127 pixels per axis in either direction.
Each peer applies the same samples to the same human controllers. Direct
text entry and profile edits are unavailable online.

`deathrow_online_view` is a live local display option. During
Single Match with two to four human players, it looks up the local
controller's camera and enlarges the center of its viewport. The final
blit restores the shared score and clock. Lineup, pause and menus remain
shared. Turn this option off to see the whole split screen.

Each machine renders all cameras for rollback and checkpoint repair.
The crop can lose peripheral detail and show scene edges around the HUD.
The HUD samples assume the original 640 x 480 layout.

## Verification

Run the following scripts through jobreg with `--exe`, `--iso` and a
fresh `--out` per run. They create isolated game data.

* `tests/check_deathrow_desktop.py` exercises typing, device changes,
  all cheats, Single Match, a Sports arena, mouse controls and pause.
  Add `--shortcuts` for front-end transitions or `--reference EXE` for
  a 16-frame disabled-add-on comparison.
* `tests/check_deathrow_room.py` checks a 2,460-tick session with an
  injected divergence. Add `--local-views` to check synchronized client
  mouse turns after repair, a shared lineup and separate camera captures.
