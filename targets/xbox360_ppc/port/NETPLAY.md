# Xbox 360 network bridge

Set `XB_NETPLAY=1` **before launching both copies** so titles that cache
sign-in state or create sockets during startup see the network immediately.
Without it, ordinary offline launches keep the old imports. Starting or
joining an overlay room also enables the bridge for the rest of the process.
Restart with the variable unset to return to offline mode.

Use the same game and build on every machine. Use separate save directories
for simultaneous copies. The bridge never changes the save directory.
The local XUID for mask 1 and the saved-content creator remain
`E000000000000001`. A request including mask 2 gets an online XUID with
a random 48-bit suffix per process. The shared v2 identity compares builds
and provides no player identifier.

## Connecting

* On LAN or Radmin VPN, start a peer session in the host game. The kit
  opens an advertised LAN room automatically. Search in the other game or
  select Join beside the host in Nearby rooms. The preferred adapter supplies
  both IPv4 fields and the last four bytes of the locally administered MAC.
* For internet play, **host in the overlay first**, then start the game's
  peer session. Share the join code privately. The other player joins through
  the overlay. The [v2 guide](../../../port/base/netplay.md) explains the
  optional return code and router limitations. Only play with trusted peers.
  This bridge does not implement Live authentication or encryption.
* The base discovery reply contains a room address and game name. The
  default LAN ports are UDP 27840 for v2, 27841 for discovery and 27842
  for title-scoped session data and QoS. Native System Link sockets also
  use the game's own ports. A custom overlay port changes the v2 and
  discovery ports. Native search uses the default ports.
* The v2 adapter shares one host's session and QoS record through a state
  bucket. A new session ID posts an invite to Live listeners. The title
  must request the accepted invite and enter its own lobby. A title that
  ignores invites on the current screen may need its multiplayer menu.

## Scope and limits

The adapter targets Full Auto, Kameo, Soulcalibur IV, Too Human, Viva
Piñata, Puzzle Quest 2 and Renegade Ops. A clean boot or a synthetic session
does not establish that a game's matchmaking UI or gameplay works.

Direct sockets use Winsock. For overlay peers, loopback sockets forward
traffic as ordered v2 events through the host. Members of a room receive
the same events and filter them by destination. Matching private IPv4
addresses use per-seat loopback aliases for replies. Frame pumping adds
latency. UDP delivery over v2 is ordered and reliable. The v2 host remains
the transport owner even if the title changes its session host.

This implementation publishes one peer session per process, up to 16
contexts and 16 scalar properties. Search returns room metadata and supports
ID matching. It does not implement publisher-specific ranking, weighted
matching, cloud stats, arbitration services, Post Office delivery or party
services. QoS performs one bounded probe per target. Event-based overlapped
socket operations are supported. Guest completion-routine dispatch is not.
XAM task scheduling uses the guest thread launcher. Rescheduling and
cancellation are stubs. Use a private test room for validation.

## Two-instance regression

Build in a scratch directory with the normal title-specific includes,
compiled guest objects and shared base. For the test executable only,
compile `runtime/xb_main.c` with `/DXB_NET_TEST`, add
`tests/test_xb_net.c` and replace the base's `netplay_ui.obj` with
`tests/xb_net_overlay.cpp`. The latter includes the actual overlay source
so a headless test can invoke the Join button action. Use `/W4 /WX` on
the runtime and tests. Keep this executable separate from the installed game.

Run the following from the kit's port directory with paths adjusted to
the local build and extracted Viva Piñata copy.

```powershell
py -3.12 tests/run_xb_net.py --exe C:/scratch/vp/test.exe --scratch C:/scratch/vp --image C:/games/VivaPinata/game/image.bin --game-dir C:/games/VivaPinata/game/data --entry 826b8b48
```

The harness opens isolated existing save fixtures and checks both files'
SHA-256 hashes. It injects guest import calls at frame boundaries, checks
the notification queue and accepted invite, and exchanges TCP and fragmented
UDP payloads over the room. It does not automate garden selection or
exercise physical controllers.
