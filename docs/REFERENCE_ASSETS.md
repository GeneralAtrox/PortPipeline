# Local reference assets

Checked 2026-12-12 under `<WORKSPACE>`. Use `I` = `Integrations`, `E` = `External` and `T` = `Tools` below.
Sizes are bytes. A directory total includes its companion files. Brackets are literal parts of names. Use PowerShell `Get-ChildItem -LiteralPath '…' -File -Recurse | Select-Object FullName,Length` on **one set** for individual paths and sizes.

**3,596 files by extension, 4,259,406,694 bytes** in the game symbol collections below (205 PDB, 3,387 MAP, 4 SYM, 0 IDC). This counts paths, including mirrors, damaged files and the Frogger disc layout. All PDBs have Microsoft headers. Host files are excluded.
ELF/DWARF, executables, archives, signatures and other references are separate. This was a targeted scan of game and reference folders, skipping `.work`, asset trees and archive contents. Keep the files local and out of Git.

## Before using an address

1. Identify the exact region, revision, executable and loaded module. Distinguish a host crash PC from a guest PC.
2. Check the PDB identity against the linked image or verify map sections and code bytes. Resolve a guest PC relative to the loaded section, then report the function and offset.
3. For another build, match code, callers and library versions first. Record uncertain names as candidates. Use [reference emulators](REFERENCE_EMULATORS.md) to check behaviour.
4. For public decompilations, follow each `CLEANROOM.md`. Use `gc_truth.py` for GameCube comparisons. Keep their code, names and types out of pipeline inputs, agent hints and translators.

## Xbox 360

**Too Human, 20 July 2007 development build** — match each PDB to its same-stem XEX2 in the same folder.

| Local PDB | PDB bytes | Companion | XEX bytes |
|---|---:|---|---:|
| `<WORKSPACE>/Integrations/Xbox360/TooHuman/reference/th1-2007-07-20/TH1-Release.pdb` | 96,644,096 | `TH1-Release.xex` | 20,168,704 |
| `<WORKSPACE>/Integrations/Xbox360/TooHuman/reference/th1-2007-07-20/TH1-Profile.pdb` | 99,929,088 | `TH1-Profile.xex` | 22,953,984 |

Retail `I/Xbox360/TooHuman/game/data/Default.xex` (20,135,936) has a different layout. Use `pdb_names.py` matches validated against retail for crash stacks.
For UE3 render passes, correlate matched functions with draw order and render targets in a GPU trace. See `I/Xbox360/TooHuman/plan/TH_TRANSLATOR_HANDOVER.md` and `LOCATIONS.md` in the game root.

- `I/Xbox360/Prodigal/Prodigal-Zero-Debug-06-01b/` — 31 May 2007 prototype, `Prodigal.exe` (XEX2, 10,792,960), `Prodigal.pdb` (32,754,688), XDK 4929. Two PIX files in `rtdXenon/` total 46,944,256.
- `I/DreamCast/PDBs/[X360] Crazy Taxi [2010-08-18] (PDB)/` — `Crazy Taxi.pdb` (19,565,568), EXE and XDB.
- `I/DreamCast/PDBs/[X360] Sonic Adventure [2010-08-01] (PDB+XDB)/` — `SonicApp.pdb` (103,992,320), EXE and XDB.
- Both ports have `names.tsv` under `I/DreamCast/PDBs/Extracted/<same folder>/`. Sonic also has `types.txt` for comparing Ninja layouts. Recheck pointer fields on SH-4.

**14 local sets** under `T/Xbox360/reference/symbols/` (31 PDBs, 18 maps). The [XDK and middleware catalogue](XBOX360_BUILD_VERSIONS.md) also lists archives beyond this machine.

| Folder | Set bytes | Useful comparison |
|---|---:|---|
| `Bourne_2008-01-13_PDB` | 313,291,776 | UE3 debug, release and LTCG PDB/XEX pairs |
| `GearsOfWar_2006-09-21_PDB` | 129,810,944 | Early UE3, two WarGame PDB/PE pairs |
| `Gears_of_War_2_2008_09_14_PDB` | 438,759,482 | UE3 release variants under `Binaries/Xenon/Lib/`, PDB/XEX/XDB |
| `Highlander_2008-04-08_PDB` | 173,255,680 | UE3 XeRelease PDB/XEX |
| `Godfather2_MP_2008-11-18_PDB` | 659,891,397 | Four multiplayer MAP/PDB/XEX groups |
| `Godfather2_SP_2008-11-07_PDB_MAP` | 906,119,210 | Single-player XDK 7776, four maps and five PDBs |
| `Halo3_2007-03-09_MAP` | 16,513,695 | Early Havok, `halo3_cache_profile.map` and XEX |
| `MassEffect2_JAP_2010-09-10_PDB` | 92,781,568 | Wwise, BioGame LTCG PDB/XEX |
| `NFSUndercover_2008-08-19_MAP_PDB` | 118,434,906 | XDK 6995, SpeedMilestoneOpt-enUS MAP/PDB/EXE |
| `Saboteur_2008-06-26_MAP_PDB` | 289,025,719 | Havok and Wwise, Saboteur PDB and WildStar maps |
| `SilentHillHomecoming_2008-06-19_MAP_PDB` | 467,949,008 | XDK 6534, Slayer d/f/r MAP/PDB sets |
| `Skate2_2008-11-05_PDB_MAP` | 358,847,515 | Use `sk82_na_f.map`, `sk82_na_r.map` or `sk82_na_zd.map`. Too Human notes flag all three PDBs as damaged |
| `xamd.dll_2015_04_22_PDB` | 13,496,320 | Debug XAM DLL/PDB for system frames |
| `xboxkrnld.exe_2015_04_22_PDB` | 2,946,560 | Debug kernel EXE/PDB for system frames |

- `E/XenonRecomp` — compare Xbox 360 executable translation to C++.
- `E/xenon-translate` — check Xenon PowerPC, AltiVec and VMX128 translation to C.
- `E/xenon-dp` — local Too Human experiments, switch tables and judge design.

## Original Xbox

Start with the game's `LOCATIONS.md` and the [XDK table](XBOX_BUILD_VERSIONS.md). Match XBE section addresses to the linker map and check the library/object column.

| Folder under `I/Xbox/` | Symbols and sizes | Image or limitation |
|---|---|---|
| `ATV3Lawless/ATV` | `Default.pdb` 6,302,720, `Default.map` 1,122,440 | 7 May 2005 prototype, `Default.exe` and `Default.xbe` |
| `CrustyDemons/symbols` | `Crusty.pdb` 15,789,056, `Crusty.map` 3,687,333 | `Crusty.exe` present. Map matches `Default.xbe` libraries only. `.text` differs |
| `FIFA2003Proto/map` | `FifaXboxz.map` 1,606,846, `fifaxboxd.map` 2,568,125 | 16 Sep 2002 `default.xbe` matches the first. Debug XBE absent |
| `MiamiVice/symbols` | `MiamiVice.map` 1,202,513 | Carved from Data1.AIF, check against `default.xbe` |
| `PredatorConcreteJungle/symbols` | `Predator.map` 3,192,858 | `DEFAULT.XBE` |
| `RedStarProto/symbols` | `default.map` 5,723,375 | `default.xbe`, 18 Aug 2004 prototype |
| `Sphinx/symbols` | `Sphinx.map` 1,998,068 | `default.xbe` |
| `WrathUnleashed/symbols` | `xbox_wrath.map` 4,586,505 | `default.xbe` |
| `XMenOfficialGame/symbols` | `XmenViewer.map` 6,032,195 | Viewer only. `DEFAULT.xbe` is XmenFINAL |
| `Xyanide2003Proto/symbols` | `XyanideD.pdb` 19,260,416, `XyanideD.map` 4,774,599 | `XyanideD.xbe`, XDK 5233 debug. Libraries match. `.text` differs |

- `I/Xbox/PhantomCrash/Phantom Crash (Sep 28, 2002 prototype)/Xbox - Phantom Crash beta version.bin` (1,526,800,384) has a sibling CUE. Compare beta behaviour with retail.
- `I/Xbox/Xyanide2003Proto/archive/Xyanide (May 7, 2003 prototype).7z` (213,338,839) is a source snapshot. `I/Xbox/Red Star, The (USA) (Proto) (2004-08-18).7z` (679,982,891) holds the Red Star build.
- `I/Xbox/Deathrow/research-output/reference/` holds original and comparison captures for visual checks.

Under `T/Xbox/reference/symbols/` use these folders for build-specific comparisons.

| Folder | Contents and bytes |
|---|---|
| `GauntletDarkLegacy_2002-03-25_PDB` | `shell3D.pdb` 6,685,696 and `Default.xbe` |
| `Halo_2001-01-14_PDB` | `cachebeta.pdb` 5,628,928 with EXE/XBE. Check the link date in the XDK table |
| `Halo_2001-09-25_MAP` | `cache.map` 1,518,392 and `cachebeta.map` 2,131,276 with respective XBEs |
| `Halo_2276_2001-10-12_debug_executables` | Three debug XBEs totalling 8,499,200 under `Halo (Debug Executables 2276 2001-10-12)/` |
| `KellySlaterProSurfer_beta_2002-07-14_PDB` | `KELLYSLATERXB_BOOTABLE.PDB` 11,781,120 and `DEFAULT.XBE` |
| `NHLHitz2003_GC_EUR_GN3P5D` and `NHLHitz2003_GC_USA_GN3E5D` | `nhlhitzr.elf` 5,540,672 and 5,537,504. Compare PPC symbol names with Xbox call chains |
| `NHLHitzPro_PS2_USA_2003-09-08_DWARF` | `SLUS_206.91` 25,653,724 and `ELF.MAP` 2,222,131. Check related types across versions |

- `E/xboxrecomp` — compare XBE loading, x86 translation, D3D8 and kernel behaviour.
- `E/xbox-x86-dp` — local x86 judge design, scripts and results.

## GameCube

`I/GameCube/PDBs/` holds **319 sets** (6,095 files, 7,461,150,038 bytes), including 3,329 MAP, 462 ELF, 56 DOL, 2,218 REL, 4 PLF and 1 SYM.
Every [CSV](data/GAMECUBE_SYMBOL_SETS.csv) `set` matches a literal folder and `size_bytes` matches its total. Filter by `game_id`, region and revision, then check [SDK, compiler and symbol coverage](GAMECUBE_BUILD_VERSIONS.md). For overlays, use the loaded REL section base and its own map. Check DOL hashes before applying main executable symbols.

| Folder under `I/GameCube/PDBs/` | Files or set detail |
|---|---|
| `[GC] Legend of Zelda, The - The Wind Waker (Korea) [GZLE01]` | `maps/framework.map` 2,007,392, 416 maps including overlays. USA shares the ID |
| `[GC] Legend of Zelda, The - Twilight Princess (USA) [GZ2E01]` | `map/Final/Release/frameworkF.map` 2,087,072, 758 maps |
| `[GC] Animal Crossing (USA) [GAFE01]` | `static.map` and `foresta.map` total 5,402,048 |
| `[GC] Pikmin (USA) (v1.01) [GPIE01]` | `build.map` 7,346,231 |
| `[GC] Pikmin 2 (USA) (v1.00) [GPVE01]` | `pikmin2UP.MAP` 14,858,331 |
| `[GC] P.N.03 [GPNE08] [2003-05-08]` | `MEKA.sym` 345,090 |
| `[GC] BattleBots (Alpha 4.6 Prototype) (Unreleased)` | `BattleBots_GC.elf` 2,122,188 |
| `[GC] Crash Bandicoot - The Wrath Of Cortex [12-17-2001] (Prototype) (DWARF)` | `crashwoc.elf` 18,170,700 |
| `[GC] Disney-Pixar Ratatouille (Heavy Iron) (Jan 18, 2006 Prototype) (DWARF+MAP)` | Four ELFs and five maps totalling 365,017,944 |
| `[GC] Galleon (USA) (Prototype, Unreleased) [2001-08-03]` | `GCNDefault.elf` 6,637,248 |
| `[GC] LEGO Super Soccer Adventure (Prototype) [2003-06-05] (DWARF)` | `LegoSoccerNGC.elf` 3,303,712 and `main.dol` |
| `[GC] Mario Kart - Double Dash (USA) [2005-07-04] (Debug) [GM4E01]` | `game.dol` 3,881,728 and `debugInfoM.MAP` / `debugInfoS.MAP` |
| `[GC] Need for Speed - Underground (Preview) [2003-09-10] [GNDP8P] (DWARF)` | `Speed.elf` and `SpeedR.elf` total 7,811,556 |

`I/GameCube/SkiesOfArcadia/Legacy/research/external-symbol-candidates.json` (177,319) holds research candidates. See Dreamcast below for the prototypes.
Dolphin host symbols under `I/GameCube/SkiesOfArcadia/Legacy/dolphin-master/Binary/x64/` are `Dolphin.pdb` (219,107,328) and `DolphinNoGUI.pdb` (163,459,072).
Use `I/GameCube/TRUTH_GAMES.md` for revision hashes. The current external root is `<WORKSPACE>/External`.

- `E/ac-decomp` — Animal Crossing USA, main DOL and Foresta REL comparisons.
- `E/melee` — Super Smash Bros. Melee USA 1.02 function boundaries.
- `E/pikmin` — Pikmin revision-specific DOL comparisons.
- `E/pikmin2` — Pikmin 2 regional DOL comparisons.
- `E/pso-decomp` — Phantasy Star Online Episode I & II Plus USA 1.02 coverage.
- `E/tp` — Twilight Princess GameCube DOL and REL coverage.
- `E/DolRecomp` — GameCube/Wii PowerPC static recompilation comparison.
- `E/dolrecomp-dp` — local DolRecomp judge adapter and results.
- `E/ppc-translate` — Gekko instruction translation and regression cases.

## Dreamcast

`D` = `I/DreamCast/PDBs`. Start with `D/README - already processed.md` and [Dreamcast build versions](DREAMCAST_BUILD_VERSIONS.md) for known matches. `D/Extracted/INDEX.tsv` (85,402) gives paths, sizes and SHA-256 for disc extracts. `D/Libs/INDEX.tsv` (1,478) covers 12 Windows CE libraries.

| Under `D/Extracted/` | Use |
|---|---|
| `Armada (USA)/WINCE/` | 81 PDBs (37,718,016) and `WSEGACD.MAP` 46,956 for CE modules |
| `Taxi 2 - Le Jeu (France)/WINCE/` | 81 PDBs (39,061,504). Check DLL builds against Armada |
| `Urban Chaos (USA) (En,Fr)/` | `NK.PDB` 757,760 and `NK.MAP`, `NKNODBG.MAP`, `NKSCIFKD.MAP` for kernel variants |
| `Rune Jade (Japan)/WINCE/` | `IWLOBBYENGINE.MAP`, `IWLOBBYENGINEEXP_RJ.MAP`, `IWNETENGINE.MAP` total 86,396 |
| `Floigan Bros. - Episode 1 (May 28, 2001 prototype)/` | `GAME.ELF` 15,588,077 and `1ST_READ.BIN` for prototype comparison |
| `Memory Card Utility (Jan 12, 1999 Dreamcast Version)/` | `0VMSUTIL.MAP` 254,395 with BIN and ELF for early Sega library matches |
| `mvsc2/` | `map_fragments.tsv` 29,116 and `source_files.txt` 2,231 for Marvel vs. Capcom 2 research |

Seven `[Dreamcast]` sets under `D` also have copies under `T/DreamCast/reference/symbols/`. These are the latter folder names.

| Folder | Use |
|---|---|
| `Crazy_Taxi_2000_04_28_MAP_SYM` | `t.map` 443,672 and `t.sym` 117,233 for names/order. The BIN fails the map check |
| `Dragons_Blood_2000_04_03_DWARF` | `RELEASE.ELF` 13,763,106 for DWARF |
| `Ecco_the_Dolphin_Defender_of_the_Future_2000_06_01_DWARF_MAP` | `ecco.elf` 13,166,002 and `0.map` 1,090,977 for types and addresses |
| `Heroes_of_Might_and_Magic_III_The_Restoration_of_Erathia_2000_08_11` | `H3.EXE` 8,425,752 for Windows CE comparison |
| `NFL_2K_1999_12_27_MAP` | `MAIN.MAP` 1,360,808 for names only. `MAIN.BIN` fails the map check |
| `NHL_2K_2000_01_04_DWARF` | `DC00.ELF` 23,609,758 for DWARF |
| `Space_Channel_5_1999_08_11_DWARF` | `1ST_READ` and `ROUND1` through `ROUND4` ELF/MAP pairs, 24,171,216 total. Select the active overlay |

- Under `D/Eurocom Dev Kit Dreamcast/Before and after data recovering/kat/` use `$ROOT00001/NinjaX.FSY` (72,993) for sample symbols and `Root/Hydro/$1S2T25/$/Hydro/$ATA/Hydro.elf` (26,021,258) for DWARF.
- `D/PowerStoneSymbols.txt` (9,088) and `I/DreamCast/Lodoss/docs/SH4_SYMBOLS.md` (3,031) are research labels. `D/FROGGER2.map` (13,749) describes disc layout.
- Prototype discs under `D` include `Floigan Bros. - Episode 1 (May 28, 2001 prototype)/disc.gdi`, `MDK2 (Jan 26, 2000 Dreamcast prototype)/MDK 2.GDI` and `NHL 2K (Mar 21, 2000 prototype)/NHL_2K/NHL_2K.gdi`. Keep each descriptor with its tracks.
- Under `I/DreamCast/` see `Lodoss/Record of Lodoss War - Advent of Cardice (Oct 4, 2000 prototype)/RECODE_OF_LODOSS_WAR/RECODE_OF_LODOSS_WAR.gdi`, `TechRomancer/extracted/Tech Romancer (Nov 17, 1999 prototype)/disc.gdi` and `ToyCommander/Toy Commander (Sep 9, 1999 prototype).7z` (614,629,935).
- `I/GameCube/SkiesOfArcadia/ISOs/` holds `Skies of Arcadia (<date>, 2000 prototype)` folders for May 9, Aug 25, Sep 12, Sep 18 and Nov 15. Aug 25 has two ZIPs totalling 1,460,894,973 bytes. The others have GDI tracks. Compare Dreamcast revisions before checking Legends.
- `I/DreamCast/ToyCommander/decomp/reference/` has four C judge controls. `I/DreamCast/play/` has ten native `port.map` files for PowerStone2, Spawn and ToyCommander host crashes.
- `E/sonic-adventure-2` — Dreamcast Sonic Adventure 2 v1.008 matching project for regional comparisons.
- `E/dcrecomp` — Dreamcast/Naomi SH-4 static recompiler for comparison.
- `E/dcrecomp-dp` — local adapter to judge dcrecomp output.
- `E/dc-extra` — local GD-ROM and SH-4 analysis scripts, Lodoss experiments and results.
- `E/sh4-translate` — historical SH-4 translator and regressions. The active implementation moved into the pipeline.

## Sega Saturn

Match disc stamps in [Saturn build versions](SATURN_BUILD_VERSIONS.md) before applying IDA FLIRT signatures from `I/SegaSaturn/reference/symbols/`.
SBL files are `sbl60.sig` (47,485) and `sbl601.sig` (48,320). SGL files are `sgl20a.sig` (25,741), `sgl21.sig` (11,129), `sgl300.sig` (32,019) and `sgl302j.sig` (31,583).
`E/sh2-translate` covers SH-2 decoding and control flow. `I/SegaSaturn/SATURN_TEST_GAMES.md` lists test games. Dragon Force's 58-byte `AREA.MAP` files are game data.

## Mega Drive

`I/Megadrive/Sonic3/roms/` has `USA.md`, `Europe.md` and `Japan.md` (2,097,152 each). These are cartridge images. Match hashes and header bytes in `I/Megadrive/Sonic3/docs/USA_VS_EUROPE_VS_JAPAN_DIFFERENCES.md` (2,233) before comparing offsets. No dedicated symbol set surfaced here.

## Other local references

- `I/PS2/PDBs/` — eight sets (55,961,636 total) for Shinobi, Kunoichi, Nightshade and Sakura Taisen. Folders starting with `[PS2]` under `D` also cover Code Veronica X, with two `names.tsv` extracts under `D/Extracted/`.
- `D/[PSX] Legacy of Kain Soul Reaver [1999-06-01]/` — `KAIN2.MAP` 151,017 and `KAIN2.SYM` 6,851,540 for PlayStation comparisons.
- `I/Arcade/BonanzaBros/reference/` — ten MAME System 24 source fragments (116,114). `I/Arcade/GainGround/mame-fixtures/` has `gground_corpus_fixture_research.sym` (50,709,016) and `gground_fixture_research.sym` (50,708,257) for host fixtures.
- `E/N64-Decomp-Kit` — Nintendo 64 ROM structure, assets and SDK identification. In total `E` contains 16 Git checkouts and five local experiment folders.
