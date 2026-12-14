# Phangrade project status

**12 December 2026 · PortPipeline `join4` through `b047f6ac` · Phangrade Base `main` at `dfe5492`.**
Six active consoles, GBA retired. Seven local publication trees. **No public push approved.**
Update the relevant row when a proof, launcher, regional comparison or publication changes. Record the tested build and keep uncommitted work in the backlog.

## 12 December milestones

- **Toy Commander** moved 20 enhancements into 10 optional add-ons with separate VMU profiles (`f12049b`, kit `d0d2d57b`). Campaign and battle controls matched frame hashes, WAVs and cards with add-ons off.
- **Sonic 3** live PAL fixes keep widescreen drawing independent of gameplay. Fire Breath now eases into pillarboxing, rescued Flickies fly through the margins and Blue Spheres extends the stage from the original camera (`1c0abe59`, `f3e191bf`, `988ad108`, `2d82f5da`).
- **Skies of Arcadia** expands solid textured backdrops while keeping lettering in place (`edcbad7a`). The fixed 16:10 frame passes the seam check.
- **Display and audio** updates include a seven-entry resolution dropdown (Desktop, Original and five fixed sizes, `310b5ab4`). Phangrade’s **▶ Preview** plays through XAudio2 and follows slider changes live (Base `756ea23`).
- **Fast Forward** works across all active consoles, with 17 fresh installs. Fixed-clock checks stay at normal speed (`86196ef1`, `6939a221`).
- **Phangrade library** added Saturn Bomberman EU and passed 37/37 launch checks. [sync_installed_games.py](../tools/sync_installed_games.py) checks installed revisions with `--check` and refreshes stale builds with `--sync` (`7447e13d`).
- **Xbox 360** received Baldur rendering and audio fixes in Too Human, plus bird rendering fixes in Viva Piñata. The garden run reached 59.3 fps. Sustained frame timing remains open.
- **Graphics oracle** now checks native boundaries for seams and backdrop bleed with `--check-wide-seam`. `--check-addon-crop` compares the native area pixel for pixel at the same tick with add-ons on and off. For raw Sonic 3 captures use `--native-aspect 320:224`.

## Console matrix

M4 means a documented gameplay route. Static counts describe the named runs or dispatch tables only.
A matching replay checks regression. Original-console fidelity and sustained 60 fps need separate evidence.
Hashes below identify banked `join4` changes. Installed games can lag the kit.

| Console | Milestone and static coverage | `port_addon` and Universal Display | `audio_stems` | Open polish |
|---|---|---|---|---|
| GBA · retired | Three games, 207/207 save cases without fallback `7f5d3b1d` | Frozen, no rollout | No rollout | Retain regression fixtures |
| Mega Drive | Sonic 3 M4, 89 workloads with zero 68000 fallback. 552 carts × 2 routes completed separately | Cartridge hooks and Sonic 3 wide scanout `e5440c20` | 17 incl. debug FM/PSG `c52a3dc5`, filtering `a904da05` | Audio gate 4/24, continue timing and pixel comparisons |
| Sega Saturn | Five M4 games, nine routes with zero SH-2 fallback, stubs or faults `c5347dde`. 68000 audio separate | Registry gates wide mode and VDP1 scaling `71ddf49f` | CD, direct SCSP and DSP returns `33dba932` | More chambers, battle timing and independent sound checks |
| Dreamcast | Five gameplay ports, 3,171 prior passes recovered, 11 routes matched `c5e566df` | Registry, aspect, resolution and MSAA `4a233af5` | AICA mixer and mute checks `4a233af5` | Missing indirect calls in Power Stone 2 and Spawn. Logging stubs remain |
| GameCube | Five M4 ports, Skies balance `69d7e72b`. Two false text starts removed, SA2B 95 modules, Wind Waker 415 RELs | Registry `a638cf69`, Hor+, scaled EFB and MSAA `e1396b0d` | MusyX banks `1ece3022` | Skies Field p99 13.12 ms quiet, 29.58 ms under contention. Recheck UI and audio |
| Original Xbox | Four M4 ports, 404 → 0 port refusals after translation and exclusions `989da656`. Raw non-OK rows remain | Registry `859c2a82`, Hor+ and scaled MSAA `ad57c519` | DirectSound `46fcaa29` | Franchise loading, eight-player camera and training arena |
| Xbox 360 | Five linked games. 174,908 starts accounted for, 1,391 by replacement ranges only | Registry and Xenos scaling `777204a6`, oversized composites `9986aba9` | Nine stems per title and wide layers `c8e933d4` | Off-mode live parity unresolved even on repeated controls. Retest Soulcalibur IV at ultrawide ratios |

## Game readiness and retail media

Paths start at the Phangrade workspace root. **Root** means `Integrations/<console>/<game>/Start Game.bat` with an installed build.
**Port** and **Recomp** mean that launcher under `port/` and `port/recomp/`. A script alone does not establish a usable build.
**Diff** means a recorded comparison. **→** identifies a requested second retail edition, subject to distinct image and build verification.
A slash joins regions on one image. A donor listed as local still needs a load test. **None** means no suitable donor verified.
**Live** means a public repository on [GeneralAtrox GitHub](https://github.com/GeneralAtrox), including documentation-only projects.
**Staged** refers to the exact local trees below. Blocked rows list the immediate obstacle. All release rules still apply.

### Mega Drive and Sega Saturn

| Game | M4 evidence | Donor or fixture | Regional comparison | Launcher | Public repo |
|---|---|---|---|---|---|
| Sonic 3 | Acts, bonus and special stages | Cleared EU SRAM tested, absent from stage | Diff EU, US, JP/KR + four variants | Root, 3 hosts | [Live](https://github.com/GeneralAtrox/Sonic3_MD_NativePort) + staged |
| Dragon Force | US battle, EU campaign | Wein and Goldark bundled, cross-load rejected | Diff US, EU, JP Rev A | Root US + EU | Staged |
| Dragon Force II | Battle and orders | Two generated Gangas saves bundled | JP V1.007 vs Verve v1.04 patch only. Seek original V1.006 for revision check | Root JP + English | Staged, retail gate open |
| Saturn Bomberman | Battle and Stage 5 boss | Three US slots bundled | Diff US, EU, JP SegaNet | Root US + EU via Base | Staged |
| Robo Pit | Fight | Saturn fixture, PS1 donors incompatible | EU → US CUE + tracks | Root + static | Blocked on US disc and donor |
| Blast Chamber | Chamber 101 | None | EU → US CUE + tracks | Root | Blocked on US disc and donor |

### Dreamcast

| Game | M4 evidence | Donor or fixture | Regional comparison | Launcher | Public repo |
|---|---|---|---|---|---|
| Toy Commander | Mission play, co-op | 11 bundled VMU pairs | Diff EU, US + prototype | Root via shared play folder | [Live](https://github.com/GeneralAtrox/ToyCommander_DC_NativePort) |
| Power Stone 2 | Four-player Battle Royal | 18 verified, 16 distinct bundled | Diff EU, JP | Root EU | Staged |
| Spawn In the Demon's Hand | Boss Attack, Battle Royal | 18 verified, 14 distinct system saves bundled | Diff EU, JP | Root EU | Staged |
| Vigilante 8 Second Offense | Arcade and Quest | 12 VMUs read, 11 distinct | EU → US Second Offense | Root EU | Blocked on US disc |
| SoulCalibur | Combat and Versus | 3 of 9 VMUs load on US | US → EU | Root US | Blocked on EU disc |
| Crazy Taxi | Unverified | None | US → EU | Root onboard | Blocked on M4 and diff |
| Dynamite Cop | Unverified | 12 local VMS | EU → US | Root onboard | Blocked on M4 and diff |
| Giga Wing | Unverified | 3 local VMS | EU → US | Root onboard | Blocked on M4 and diff |
| Hydro Thunder | Missing targets | 11 local VMS | EU → US | Root onboard | Blocked on M4 and diff |
| Marvel vs. Capcom 2 | Translation recovery only | None | EU → US | Root onboard | Blocked on M4 and diff |
| Pen Pen TriIcelon | 629 bare starts in audit | None | EU → US | Root onboard | Blocked on M4 and diff |
| Sonic Adventure 2 | JP black frames | 134 local VMS | JP and US archive, diff pending | Script only | Blocked on M4 and diff |
| Tech Romancer | Unverified | 4 local VMS | EU → US | Script only | Blocked on build and diff |
| Record of Lodoss War | Separate legacy port, no join4 proof | None verified | EU, US and JP import notes, diff pending | Root build script | Blocked on verification and diff |

### GameCube

| Game | M4 evidence | Donor or fixture | Regional comparison | Launcher | Public repo |
|---|---|---|---|---|---|
| Skies of Arcadia Legends | Flight and battle | Three US GCIs bundled | Diff JP, US | Root US + Base | Staged |
| The Wind Waker | Ganon's Tower, Outset dialogue | US and two retagged copies load | Korea-labelled GZLE01 → JP | `port/build/gc_run.exe` only | Blocked on diff and launcher |
| Sonic Adventure 2 Battle | Chao Garden | Retagged 180-emblem story + Chao pair | JP → US | Root + Port | Blocked on US disc |
| PSO Episode I & II Plus | Pioneer 2 walk | Fresh HUmar card reloaded | JP Rev 5 → US Plus | Port | Blocked on US Plus and donor |
| Tales of Symphonia | Iselia and combat | None | JP disc 1 → US disc 1, also need disc 2 for traversal | Port | Blocked on media and donor |

### Original Xbox and Xbox 360

| Game | M4 evidence | Donor or fixture | Regional comparison | Launcher | Public repo |
|---|---|---|---|---|---|
| Deathrow | Single Match, optional 8P | SouthEnd rejected, fresh profile works | EU v2 → US | Recomp | Blocked on US disc and donor |
| NHL Hitz 2003 | First-period match | Settings only, need FRANCHISES | EU v2 → US | Recomp | Blocked on US disc and franchise load |
| Phantom Crash | Shinjuku East combat | SkyHigh via isolated import | EU v4 → US, prototype control only | Recomp | [Live](https://github.com/GeneralAtrox/PhantomCrash_Xbox_NativePort) · legacy, recomp diff open |
| MechAssault | Grinder combat | Dante and Jim copies loaded | US/EU v1 → JP | Root | Blocked on JP disc |
| Full Auto | Gauntlet race | Padded private copy read | US/EU → seek distinct JP build if issued | Root | Blocked on second retail build |
| Kameo | Climbing, Enchanted Kingdom | Save and DLC list read | Diff EU Rev 1, JP, US/Canada | Root | [Live](https://github.com/GeneralAtrox/Kameo_X360_NativePort) · research |
| Soulcalibur IV | Arcade Stage 1 | PS3 donor incompatible, fresh 360 save | World → verify distinct regional pressing exists | Root | Blocked on retail pair and 360 donor |
| Too Human | Tech9 movement | Six slots read | JP/EU → US | Root | Blocked on US disc |
| Viva Piñata | Garden loading verified, control unconfirmed | Repaired donor settings only, separate garden fixture | Diff US/EU, JP/KR | Root | [Live](https://github.com/GeneralAtrox/VivaPinata_X360_NativePort) · research |

### Retired GBA baseline

| Game | M4 / save sweep | Regional comparison | Launcher | Public repo |
|---|---|---|---|---|
| Pokémon FireRed Rev 1 | Player's room, 75 cases | US/EU → JP | Root | Blocked on retirement and diff |
| Pokémon Pinball Ruby & Sapphire | Ruby table, 32 cases | EU → US | Root | Blocked on retirement and diff |
| Yu-Gi-Oh! GX Duel Academy | Duels, 100 cases, 13 native saves + 3 GameShark files | Diff US, EU | Root | [Live](https://github.com/GeneralAtrox/YuGiOhGX_DuelAcademy_GBA_NativePort) |

## Publication inventory

Workspace-relative paths. Tracked files counted with `git ls-tree -r --name-only HEAD`. All seven local trees were clean with no remote.
The Sonic 3 public HEAD was `89a22f25`. Reconcile it before refreshing the separate staged tree.

| Staged in | Files | Local HEAD |
|---|---:|---|
| `.work/publish/SkiesOfArcadia_GC_NativePort` | 280 | `86ed2f94fe66c6c1affd24540b5d99301ae45887` |
| `.work/publish/Sonic3_MD_NativePort` | 184 | `01c8dc2e96dffe8af31c61f8fb56788f401b4cfb` |
| `.work/publish/DragonForce_Saturn_NativePort` | 334 | `9d827259292909ad1974205e83d2733b95e08c10` |
| `.work/publish/SaturnBomberman_Saturn_NativePort` | 310 | `c02e8b4ef5ce8f0924adb0833125116005f98005` |
| `.work/publish/DragonForce2_Saturn_NativePort` | 314 | `e8a98ecf44c606e1546e17503b1de686c23158c5` |
| `.work/publish/PowerStone2_DC_NativePort` | 483 | `f611b2f0f91b193b88d54b74734100bf82af15f5` |
| `.work/publish/Spawn_DC_NativePort` | 716 | `2acf86bf4dc37abe3f0013b6fcf29f647553fbe5` |

## Shared platform and Phangrade

| Component | Banked behavior and limits |
|---|---|
| [port_addon](../port/base/port_addon.h) | Up to 32 modules, CLI, menu, lifecycle and active mask. Check support in the actual binary with `--list-addons`. |
| Seam A · guest calls | Optional function hooks, including GameCube and Xbox. Port and prove each call site per executable. |
| Seam B · hardware and assets | Display, input, texture and audio interception vary by kit. Deathrow 8P `f0237013` and Phantom Crash training textures are opt-in pilots. |
| Seam C · save isolation | Script-specific GameCube cards and separate Phantom Crash pack profiles. Verify isolation for each new add-on. |
| Seam D · [lua_mods](../port/addons/lua_mods/README.md) | Bounded Lua 5.4.8 with reviewed build maps `c040501e`. Skies `69d7e72b` covers encounters, XP, gold, player/enemy damage and round spirit. |
| [audio_stems](../port/base/audio_stems.h) | Startup gain registry `1ece3022`. Discover via `--list-audio-stems`. Debug channels stay out of the player mixer. |
| [gfx_oracle.py](../port/tools/gfx_oracle.py) / [audio_oracle.py](../port/tools/audio_oracle.py) | PNG/BMP error and SSIM with planted controls. Wide checks default to 4:3. Use `--native-aspect 16:9` for Xbox 360. Compare matched-tick PCM WAVs for timing, level, spectrum and clicks `e5cde220`. |
| [causal_probe.py](../tools/causal_probe.py) | Paired replays and writer interventions `5ef6302f`. Four Sonic 3 effects verified, one rejected on visual evidence. |
| [region_diff.py](../tools/region_diff.py) / [save_sweep.py](../tools/save_sweep.py) | Retail headers, tracks, code and assets to Markdown/JSON `36217b55`. Grammar-based save replay and diverse pair selection, 68-scene Skies proof `d0a194ee`. |
| [CODEBASE_MAP.md](CODEBASE_MAP.md) / [REFERENCE_EMULATORS.md](REFERENCE_EMULATORS.md) | Generated source index and capture recipes refreshed at `724b511e`. Regenerate the index with source changes. |
| Base · Experience Customiser | Local Sonic 3 region routing, isolated Skies presets and discovered mixes on Play. Player-only stems and Vector Narration under Display `cde987d`. Six balance sliders replace HP controls `6f20206`. Local stem preview and cross-build control discovery `338c924`. |

## Next work in priority order

- [ ] **P0 · Finish the active wave.** Compare headless captures against Dolphin, Mednafen, FlycastRedux, xemu and Xenia. Bank only reviewed changes with off-mode controls.
- [ ] **P0 · Verify each pilot.** Compare Toy Commander rendering to console captures. Check Saturn RAM probes, Wind Waker Lua, Skies ship input, Deathrow camera, Xbox display and Soulcalibur IV wide composition. Recheck Too Human’s top and bottom margins at 16:10.
- [ ] **P1 · Preserve private history.** Confirm a private destination for `join4` before pushing. Its only configured remote is public PortPipeline. Reconcile Base `main` with private `origin/main` (cached +12/−16), then push privately.
- [ ] **P1 · Refresh all seven stages** from reviewed builds. Recheck launcher paths, clean builds, save packs, regional reports and every tracked file. Recount files and update HEADs.
- [ ] **P1 · Close media gaps** in the game tables with owner-supplied retail images. Resolve single-release cases explicitly. Test each supported build and save independently.
- [ ] **P2 · Future targets** are PS1, N64 and PS2. Planning budget **$44.07 AWS**. Confirm remaining credit before scheduling compute.

## Permanent release rules

1. Keep the retail base sacred. Isolate game-specific work in opt-in add-ons. `--addons off` must leave zero hooks or guest patches and zero RGBA and PCM differences against the retail baseline.
2. Require a documented multi-region retail diff before public release. A patch, prototype, bonus disc or second copy of one build cannot close that gate.
3. Bundle verified donor saves with provenance and safe import instructions. Test on isolated copies. Preserve player data.
4. Keep each new source/header file **≤ 400 lines**. Target 99% of gameplay frames within 16.67 ms at 2560×1600 on the user's laptop.
5. Keep disc data, keys, private captures and working history out of public packages. **No public push without explicit approval.**

### Where to refresh the evidence

From `join4/wt`, reports live one directory up. Start with `../COMPLETENESS_AUDIT.md` for the 11 December census.
Later results supersede that snapshot. Under `../`, use the following folders and the staged trees' `docs/` and `saves/` inventories.

- **Mega Drive and Saturn** — `sonic-coverage`, `md-552-complete`, `md-audio-oracle-fix`, `saturn-df2-slave-and-stage`, `saturn-region-diffs-all`.
- **Dreamcast and GameCube** — `dc-completeness-sweep`, `dc-land1212`, `dc-stage3-addons`, `dc-toycommander-refactor/verification.md`, `gc-completeness-ww-sweep`, `gc-field-60fps`, `gc-*-bringup`.
- **Xbox and Xbox 360** — `xbox-mechassault-gfx-sweep`, `xbox-stage2-addons`, `x360-catalog-dlc`, `x360-kameo-sky-saves`, `x360-addons-wide-res`.
- **Customiser** — `phangrade-customiser-audio-stems`, `skies-real-balance`, `phangrade-audio-preview`. Recheck installed binaries and GitHub visibility separately from the source commits.
