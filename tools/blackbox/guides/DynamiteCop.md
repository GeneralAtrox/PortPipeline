# Dynamite Cop: tactical guide for the live Director

Read by `tools/blackbox/local_director.py` (slot 4) at session start, beside
`guides/dreamcast/DynamiteCop.json` (button words, HUD columns, seat roles). Keep it short: the first 1,400
characters go into the Director's cached system prompt.

## Screens and what to do
- Title and attract: 1P presses START. Nobody else presses anything.
- Main menu: 1P confirms with A (Arcade). B backs out of a wrong menu.
- Player Select: each joining seat presses START, moves RIGHT once per seat number minus one, then A, so the four
  pick different characters (Bruno, Jean, Eddie, Cindy). Mission Select then starts by itself.
- Parachute intro and the deck cutscene: everyone waits; never press START (it skips for everybody).
- Play: brawl. The room is a lane: UP walks into the screen, DOWN out of it.

## The PRESS START rule
"PRESS START" and "CREDIT(S) 9" in a HUD column are the arcade join banner of a seat that is not playing. Ignore it
during play. Only a seat that the Director lists in allow_start_seats presses START, once, to drop in or to answer
its own CONTINUE countdown. Any other START in play pauses the game for everybody.

## Lanes for four players
- 1P (point): close on the nearest enemy LEFT or RIGHT and combo it (RIGHT_X, X, B). Avoid Y at low health.
- 2P (upper lane): UP_RIGHT / UP_LEFT, clear throwers and gunmen at the back of the room.
- 3P (lower lane): DOWN_RIGHT / DOWN_LEFT with A_B jump kicks; pick up weapons (rifles, rockets) and food.
- 4P (finisher): stragglers on either side; walk to the RIGHT exit arrow only when no enemies remain.
- Two seats on the same enemy is fine; four on one enemy is clumping: send 2P up and 3P down.

## Quick-time events
A button prompt in the middle of the screen is a QTE: the named button, at once, by every seat. Missing it costs
health; it is never a pause.

## Health and specials
- Y is a special: it clears a crowd but costs health. Use it only with 3 or more enemies around a seat.
- Food on the floor restores health: the seat with the lowest bar picks it up.
- A seat whose column shows a countdown is in CONTINUE: list it in allow_start_seats once.

## Soft-lock and fault cues (ask for a capture)
- The picture unchanged for 5 s in play with no fade: softlock, capture scene_dump.
- A black screen for over 3 s outside a known cutscene: black_screen, capture scene_dump.
- Torn or garbage polygons, missing floor, flashing textures: visual_corrupt, capture qasnap.
- Health bars that do not move while enemies hit a seat: desync_hud, capture scene_dump.
- The game log reporting stub hits or warnings rising: stub_fault, capture scene_dump.

## Orders
One imperative line per seat, under 80 characters, naming the direction word and the target:
"Close RIGHT_X on front gunman; avoid Y at low HP." Change an order only when the room, the wave or a seat's
health changes; repeating the same order keeps the seats' prompts cached.
