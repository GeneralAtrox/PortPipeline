# NHL Hitz 2003 (European Xbox)

These modules register only for the European executable identified in
[build.py](build.py). The existing controller art keeps its registry position.
Use Author's Selection, or pass individual switches such as
`--addon hitz_desktop=on`. `--addons off` restores stock input, art and files.

## Local controls

* **Keyboard and menu pointer** (`hitz_desktop`, live) reads the Core's
  text and pointer at P1's XInput sample. On Choose Teams, select User Name,
  then NEW, and type a four-character name. Backspace edits, Enter accepts
  and Escape backs out. Advanced Options also supports X to rename a custom
  slot, with the retail text keyboard's own characters and length. Paste
  goes through a bounded queue. Control keys keep their place in that queue.
* **Online** is drawn and driven by `nhlhitz_online_ui`: a lowercase button at the top of the main
  menu's stack (Up from exhibition, Down from options, or click it) opening one screen with Host Room
  over the open rooms. With that add-on off, Online sits below the helmet as before: click it, press Y,
  or move left and press A or Start. App > Online also works during play.
* On the main menu move over a mode to highlight it or click to select.
  A stationary pointer leaves the pad's choice alone. Wheel up/down navigates,
  right click goes back, and left click confirms. Choose Teams also has
  regions for the side panels, user area and bottom prompts. The Advanced
  Options rename grid has clickable keys. Other front-end screens use the
  current selection. They do not have the standalone engine's full hit map.
  Mouse coordinates are in the original 640 by 480 picture.
* **Local multiplayer** (`hitz_local_pads`, restart) routes the four Xbox
  handles to separate Core seats. A gamepad claims the lowest free player
  when first used. The keyboard shares P1.
* **Modern controller icons** (`hitz_controller_icons`, live) follows each
  assigned device in automatic style. The build reads the integration's
  data/ui/setup.json and its PNG and SVG files with Pillow and resvg-py.
  Art credits are in data/ui/controllers/sources.json. The pack is bound to
  the executable by SHA-256. Missing legacy data at build time retains the
  geometric prompt sets. A bad runtime pack leaves retail art intact.
  To label an adapter manually set `DP_HITZ_DEVICES=keyboard,ps5,,xboxone`
  before launch. Each of the four comma-separated entries is a catalogue
  key. Empty entries follow SDL. This does not connect devices. Explicit
  pad styles still force the original uniform sets.

## Lock goalie

**Lock goalie** (`hitz_lock_goalie`, live, off by default) stops your seat ever
taking your goalie: holding Switch, the goalie picking up the puck and the
shootout all leave the computer in goal. Switching between skaters is unchanged.
It is the last row of **Options -> Game Options**, from the main menu or the pause menu (with
`hitz_desktop` on; A keeps it, B drops it) and is also in the port's Game menu.
Both players of an online room must have the same setting, and it then applies
to both. The Hockey School step that hands you the goalie still does.

## Game menu

**Practice shortcuts** (`hitz_practice`, restart) adds **Game â†’ Practice and
scrimmage**. Use it from the main menu. Skating practice opens Hockey School.
Choose Skating & Turbo or another lesson. Scrimmage opens Exhibition.
Pick sides, teams, players and a stadium as usual. Both paths run the Xbox
game's own screens, rules, renderer and simulation.

**Editable disc overlays** (`hitz_mods`, restart, off by default) reads
`mods/hitz` under the Core data directory. Put an Xbox-format replacement
at the same relative path as its file on disc, for example
`mods/hitz/Movies/Midway.avi`. Restart after editing. Only existing files
can be replaced. Executables are refused. Unknown names are logged and
skipped. The pack is limited to 256 files, 256 MiB total and 12 nested
folders. A load or registration failure rolls back the mounts. Each set
of replacement paths and bytes has an isolated HDD profile. Disable the
module and restart to return to the original files and saves.

Online rooms require matching add-on choices. Local overlays are bypassed
during room play. No text, menu actions or practice commands are sent to
remote peers. The Core and Mode A continue to own seat assignment and repair.

## Boundary and verification

The old Core adapters in bbaef13 and e44ab93 fed a separate C++ front end.
Its extracted JSON packages, PNG/glTF assets, simulation tuning, prototype
SkatingScreen, HockeyScreen scrimmage and LAN implementation depend on that
standalone engine. These files cannot be substituted for Xbox binary
packages. This kit uses the guest name editors and original modes instead.

Run `targets/xbox_x86/tests/check_hitz_desktop.py` through jobreg with
`--exe EXE --iso ISO --out NEW_DIR --stock PREVIOUS_EXE`. Give each
executable its adjacent SDL3.dll. The walkthrough checks ten stock images
and audio, both text paths, mouse movement, wheel and back, three four-seat
art sets, both modes and a temporary movie overlay. Inspect the output
PNGs for the intended screens. The previous executable is optional for a
same-build comparison.
Pass --room-port 28865 to run two peers with different overlays, jitter
and one forced checkpoint repair.
