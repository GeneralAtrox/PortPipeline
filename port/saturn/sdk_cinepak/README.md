# Saturn Cinepak B6 package

The kit never compiles this folder automatically. Leave it empty of C until the verified SH-2 bodies arrive. The generator stages an independent pair of native translation units for the existing Saturn loader. There is no fallback implementation.

Supply `cinepak_play.c` and `cinepak_reset.c` with the definitions below. Each file includes `sat.h`, uses the four-argument SH-2 ABI and must compile independently. The generated manifest supplies the entry PCs as `SAT_CINEPAK_PLAY_PC` and `SAT_CINEPAK_RESET_PC`. External RAM literals use `SAT_CINEPAK_PLAY_SLOT_0` through `_4` and `SAT_CINEPAK_RESET_SLOT_0` through `_1`, in the audit's first-use order. The internal player jump stays relative to the player PC. The play fingerprint includes its startup sequence and the code after that jump.

```c
u32 sat_cinepak_play(u32 a0, u32 a1, u32 a2, u32 a3);
u32 sat_cinepak_reset(u32 a0, u32 a1, u32 a2, u32 a3);
```

Record the reviewed DecompilePipeline handoff in `verified.json`. Each key, `cinepak_play` and `cinepak_reset`, needs these fields.

| Field | Value |
| --- | --- |
| provider | DecompilePipeline |
| verified | true, only for a verified delivery |
| source_sha256 | SHA-256 of the exact delivered C file |
| signature | Masked digest for this entry in the image audit |
| tier | Author's CPU and continuation safety label from sat_native_c.py |

The evidence is an author attestation. The tool checks digests and eligibility, and cannot verify gameplay equivalence.

Run from the kit root with a game port directory, extracted disc root or cue, current roster and fresh staging directory.

```powershell
py -3.12 port/tools/sat_sdk_pack.py --game $port --disc $disc --roster $roster --out $out
```

Supply each additional resident image with `--overlay FILE@HEX_BASE` or `--overlay FILE@HEX_BASE:OFFSET:SIZE` for a decimal byte range. The six FLIRT sets live in the console's shared reference/symbols directory. The TSV lists unique, unoccupied candidates. JSON includes rejected sites and slot values.

After retiring conflicting registrations and refreshing the roster, repeat with `--enable-cinepak`. Both entries must be unique, resident, unclaimed and in the expected relative layout. Pass the staged `native_c/manifest.json` to generation and build with `--native-c on --native-c-manifest PATH`. The Tier 1A loader still requires original flat translations for frame metadata and rejects legacy call features. Regenerate with `--native-c off` for comparison.
