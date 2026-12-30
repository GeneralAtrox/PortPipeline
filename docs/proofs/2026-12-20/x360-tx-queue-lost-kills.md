# Xbox 360 translation queue: the 11 lost mutant kills, accepted by the owner

The owner, 2026-12-20: "accept the 11". These are the lost kills from the mutation check in commit "xbox360 switch
tables: an out-of-line offset table ends before the next offset table..." (8e31108f oracle -> the final oracle of the
x360-tx-queue branch, the same 10 seeded mutants per function, seed 1, of the final C, judged by
`tools/mutation_check.py` on each oracle's harnesses). Kills went 122 -> 142 over 43 compared functions: 31 gained, 11 lost.

None of these workspaces (Soulcalibur IV, Viva Pinata, Kameo, Full Auto) is in the standing mutation audit
(`tools/mutation_audit/baseline.json` holds Too Human as its only Xbox 360 key), so this file is the record; it plays
the part of `mutation_audit.py baseline --accept-lost` for these scratch workspaces.

Each lost mutant was re-judged on its base (8e31108f-oracle) harness twice: whole, and with only the vectors the final
oracle accepts as valid input (no patch of read-only image bytes; Kameo 820d9a50: switch index r5 inside its 18 cases).
K = killed, S = survived.

| Game | Function | Mutant | Change | Base harness, whole | Base harness, valid vectors only | Why it is lost |
|---|---|---|---|---|---|---|
| Full Auto | 8223e2a8 | m00 | `==` -> `!=` | K | K | random sample moved |
| Full Auto | 8223e2a8 | m04 | `176u` -> `177u` | K | K | random sample moved |
| Full Auto | 825d90a0 | m09 | `!=` -> `==` | K | K | random sample moved |
| Kameo | 820d9a50 | m03 | `<<` -> `>>` | K | K | random sample moved |
| Kameo | 82135658 | m00 | `<` -> `<=` | K | K | random sample moved |
| Kameo | 821e6d48 | m01 | `+` -> `-` | K | no valid vectors | killed only by refused inputs |
| Soulcalibur IV | 82214878 | m05 | `if (c)` -> `if (!(c))` | K | no valid vectors | killed only by refused inputs |
| Soulcalibur IV | 822c0e48 | m00 | `==` -> `!=` | K | K | random sample moved |
| Soulcalibur IV | 822c0e48 | m02 | `&` -> `\|` | K | S | killed only by refused inputs |
| Soulcalibur IV | 822c0e48 | m05 | `if (c)` -> `if (!(c))` | K | S | killed only by refused inputs |
| Viva Pinata | 8219e710 | m07 | `wr32` address and value swapped | K | K | random sample moved |

- **Killed only by refused inputs (4):** the old harness killed these only with vectors that set read-only image bytes
  or jumped outside a switch's cases. The original game can never run that way, so those kills were not evidence.
- **Random sample moved (7):** the base harness still kills them on valid inputs. Once refused inputs are replaced,
  the one Random stream per set draws different vectors, and this draw misses them. They are coverage luck, not a
  weaker judge: 31 other kills were gained the same way.

Accepted as is. A later re-prepare with more vectors (or hints for these functions) may win them back; nothing is owed.
Scratch evidence: `.work/x360-tx-queue/out/mut/lostchk.json` and `lc_*_{whole,valid}.json` (main laptop, not committed).
