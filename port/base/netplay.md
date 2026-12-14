# Netplay v2 adapter guide

## Live rooms

Register an `NpGame` and `NpConfig` with `np_live_register` before the base builds
the menu. The active room overlay renders over live frames. Call `np_live_poll(&session, &controller)`
at a guest safe point every frame, including offline. Keep pumping the window
during `NP_WAIT` without advancing the guest. A null session means offline.
The UI owns this session. Unregister with `np_live_register(NULL, NULL)` at shutdown.

App > Online and native menu callbacks use `host_open_online()` from
`netplay_ui.h`. It queues the panel for the next window pump. In a room it
opens status without pausing play. Use Ctrl+Left/Right or the controller
shoulders to switch tabs. Escape or B returns to the game or cancels a join.

The controller is a local zero-based pad index. Read it after the regular
host pad poll. The network seat comes from `np_slot`. The host owns seat 0.
Choose a port from 1 through 65534. The discovery socket uses the next port.
Direct join accepts a Join Code, IPv4 or a host name with an optional port.
The live poll services pending admissions at the guest safe point while room
status is open. A custom paused lobby must call `np_service(session)` at
the same safe point every UI frame. Never run it on the transport thread.

Set the game digest, code digest and mod manifest SHA-256 when preparing the
config. The core reads the executable build, console, game and active add-on
mask. The config and game structs are copied. Callback contexts must remain
valid until close. A legacy adapter can keep its existing `np_start`,
`np_set_setup`, `np_join` and `np_knock` lifecycle.

## Playing over the internet

1. Select **Host a room** with **Internet play** enabled. Start hosting.
   Wait for **Public address**, then use **Copy code** in Room status.
2. Share the code privately. The guest pastes it in **Join a room** and
   selects **Join**. Both public and LAN endpoints are tried from the same
   socket that will carry the game.
3. If the guest is still connecting, have them copy their **Return code**
   and send it back while joining. Paste it in Room status and choose
   **Connect peer**. Both copies now send timed UDP probes. This exchange
   supplies the second endpoint without a rendezvous service. A return
   code is valid only for that room. Retry after changing networks.

Codes contain IPv4 addresses, UDP ports, a room nonce and a checksum.
The nonce correlates probes. It provides no access control or encryption.
Share only with trusted peers. Endpoint-dependent mappings, carrier NAT
and firewalls can still prevent a connection. No relay is included.
LAN and Radmin discovery and direct IP entry remain available.

The UI starts discovery only after Host or Join. Clear **Internet play**
to avoid router and STUN requests. Standalone configurations default to
zero. Set `NpConfig.internet = 1` to enable discovery. The host tries
a renewable UDP lease via NAT-PMP, then UPnP IGD on the default gateway,
and requests removal on close. The lease expires after ten minutes if
the removal is lost. Public discovery uses RFC 5389 Binding requests on
the bound game socket. `stun_servers` accepts up to four comma-separated
hostnames with optional ports, defaults to Google and Cloudflare, and
accepts an empty string to disable STUN alone. The server sees the source
IP and port. A public endpoint does not guarantee reachability.

## Deterministic games

1. Start at `np_first_tick(session)`. Each tick submit a quantized pad to
   `np_tick`, then run one guest tick with the returned seat records.
2. Set `rollback.step_silent` to advance exactly one guest tick without
   presenting, polling devices or reentering netplay. The base suppresses
   audio submission and shared save writes during this callback. Override
   `predict` for edge-triggered controls. Keep persistent side effects out of
   predicted ticks. Use `confirmed` for work that can only run once.
3. Choose synchronous RAM callbacks as described below. Without portable
   state the adapter uses delayed lockstep, replays history from tick 1
   and treats a mismatch as fatal. Both copies must agree on capabilities.
4. Set `hash_every` to the desired interval, for example 60. Hash the state
   immediately before the tick. The host compares confirmed hashes and sends
   a compressed, ordered snapshot to each divergent client. A prediction
   holds a pre-tick token, hash and recording cursor. Up to eight tokens
   can coexist. Confirmations advance independently, with no wait for a
   matching hash reply. Repairs use a new pre-tick boundary, with ordered
   input delivery until the client acknowledges applying the snapshot.
5. Call `np_confirm` before starting a load. When local loading finishes,
   call `np_barrier` on each copy with the same tag, state hash and timeout.
   Advance only on `NP_GO`. Drain predictions before comparing final states.
6. To record a match, enable `session_netplay_inputs(1)` before the first
   local pad read. In `confirmed`, decode the seat records into HostPads
   and call `session_confirmed_pads` with the original VBlank and seat mask.
   Disable deferred input recording on leave.

## Portable state contract

Register callbacks on `NpGame.rollback` before starting a room. Explicit
`pack` and `unpack` certify a complete portable snapshot. Alternatively,
set `portable_ram = 1` to certify the registered `SaveStateProvider` and
use its checked encoder and in-memory snapshots. Replay-only providers
are excluded from this shortcut. No rewind provider is selected implicitly.
Prediction additionally needs synchronous `capture`, `restore`, `release`
and `step_silent`. A silent step alone grants no capability.

The game thread must be at a repeatable pre-tick safe point during
admission, simulation and repair. Park other guest workers first. Capture
RAM, processors, timers, device state and all deterministic scheduler state
needed for the next tick. Use portable offsets or IDs for references.
`pack` returns malloc-owned bytes (1 byte through 64 MiB). Validate before
applying. Restore and unpack must return normally with the guest already
restored. Never unwind across the caller, queue a restore, change recording
cursors, or depend on offline rewind being enabled. Tokens are locally
owned until release and must survive intervening captures and restores.

| Adapter | Required before opting in |
| --- | --- |
| Saturn | Run at the master SH-2 safe point with the slave parked. Restore both CPUs and RAM synchronously. Keep any resume jump outside netplay calls. |
| Dreamcast | Park guest fibers at every network boundary even with online rewind locked. Use unthrottled capture and immediate restore. A pending rewind request cannot serve as restore. |
| GameCube | Supply synchronous PPC, RAM and device snapshots independent of the rewind UI. Boot replay and controller tapes cannot restore the current tick. |
| Original Xbox | Restore x86, guest memory and devices synchronously. Exclude boot-input tapes and deferred loading. |

## Authoritative add-ons

An active `PORT_ADDON_NETPLAY` add-on may set `PortAddon.net`, or a game
can set `NpGame.addon` directly. Call `np_chan_pump` on each game thread at
the same logical tick rate. Start a late client at
`np_first_tick`. The host advances simulation in `host_tick`. Publish
state for that tick inside the callback or before the host pump returns.
Check-tick state and its end marker travel in order. Clients buffer later
deltas until the marker and hash the host tick it names.
Use `np_chan_send_input` for client commands, `np_chan_send_event` for
ordered RPCs, and `np_chan_send_state` for host deltas. Read the source
seat and interpolation metadata from `np_chan_stamp` inside `client_apply`.

A bucket's canonical encoding must be deterministic and fit in 64 KiB.
The default CRC64 hashes this encoding once per second. A custom hash must
describe the requested tick. Keep presentation-only state out of it. The
host compares reports against matching historical ticks and sends a full
reliable baseline for each dirty bucket on its next pump. Delivery time
depends on packet loss, baseline size and the reliable queue.

## Verification

From an x64 MSVC developer shell in an empty output directory, set `ROOT`
to the checkout and run

```bat
cl /nologo /std:c11 /W4 /WX /O1 /MD /fsanitize=address /Zi /I"%ROOT%\port\base" "%ROOT%\port\base\np_*.c" "%ROOT%\port\base\net*.c" "%ROOT%\port\base\save_state.c" "%ROOT%\port\base\session*.c" "%ROOT%\tests\netplay_check.c" /Fenp.exe
.\np.exe 4 6000 1 37840
.\np.exe 3 600 1 37840 1
```

The last argument selects legacy lockstep. The impaired profile adds 15%
loss, 60 ms lag, up to 25 ms jitter and a 500 ms blackout. Test executable
parity by starting `build-host PORT` and `build-client PORT` on separate
builds. A headless port with a D3D device accepts `--netplay-shot PATH.bmp`
to render the Join overlay without a visible window. Use `host:PATH.bmp`
for Host, or `menu:PATH.bmp` to wait for the game's menu to open Online.
These captures do not start a room or access the clipboard.
