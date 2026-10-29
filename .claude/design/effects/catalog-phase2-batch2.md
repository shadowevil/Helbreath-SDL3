# effects catalog, phase 2 batch 2: the remaining effect paks (section 5c)

_Split out of `.claude/design/effects.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like ".claude/design/effects.md 10c" still resolves - here. Index: `.claude/design/effects.md`._

_KEPT WHOLE on purpose (~12 KB). This is a lookup TABLE, browsed to find the right asset. Split per
pak it would become a ten-file search for "which sheet has X", which is the question it exists to
answer._

## 5c. Phase-2 catalog - batch 2 (the remaining effect paks)

Covers `CruEffect1`, `effect9`, `effect10`, `Effect11`, `effect11s`, `Effect12`, `Effect13`, `yseffect2/3/4`.
All black-bg (clean) - the only real colour keys were effect4 (cyan) and the Effect7 GM tag (blue). The two
`MagicWand` paks are weapon item art (loaded via `MakeSprite`, not `MakeEffectSpr`) - **excluded**. Variant
sets (directional / colour) are given ONE row with a note rather than a row each. `frame_ms` still TBD (from
`m_dwFrameTime`) at pack time.

### CruEffect1 (ids 31-39) - Magic-Storm (MS) + fire aura/explosion

| effect.<name> | src (spr/id) | frames | blend | kind | visual | original use (case) | notes |
|---|---|---|---|---|---|---|---|
| `effect.meteor_strike` | s0 / 31 | 25 | add+blend | projectile | fire comets streak down + impact debris (crystal/rock/dust) | case 181 "MS" | mixed-blend COMPOSITE sheet - split candidate |
| `effect.fire_aura_ring` | s1 / 32 | 16 | add | ground | orange sunburst halo ring on the ground | case 61 "Fire aura on ground" | |
| `effect.fire_explosion` | s2 / 33 | 16 | add | burst | dense red-orange fireball bloom then collapse | case 63 "Fire explosion" | |
| `effect.white_halo_ring` | s3 / 34 | 15 | add | burst | pale blue-white feathery ring expanding | case 64 "whitish halo" | |
| `effect.flame_column` | s4 / 35 | 10 | add | ground | tall yellow/orange fire licking up | case 2 (sub-case) | |
| `effect.flame_small` `[?]` | s5 / 36 | 10 | add | ground | small narrow flame | no case | scaled sibling of flame_column |
| `effect.flame_medium` `[?]` | s6 / 37 | 10 | add | ground | medium flame | no case | scaled sibling |
| `effect.ember_rings` | s7 / 38 | 5 | add | ground | tiny row of small red ember rings | case 4 (sub-case) | |
| `effect.meteor_impact_burst` | s8 / 39 | 15 | add | burst | white flash -> grey dust/smoke + sparks | case 66 "MS explodes on the ground" | |

### effect9 (ids 66-86) - mixed: spark set, Icegolem frost, crop colours, status tags

| effect.<name> | src (spr/id) | frames | blend | kind | visual | original use (case) | notes |
|---|---|---|---|---|---|---|---|
| `effect.spark_{red,yellow,green,cyan,blue,violet}` `[?]` | s0-5 / 66-71 | 19 | add | projectile | tiny single-colour orb twinkle | no case | a 6-colour spark set (one sheet each) |
| `effect.summon_swirl` | s6 / 72 | 30 | add | aura | orange/tan spiral vortex in place | case 6 (generic) | case 6 draws 5 UNRELATED sprites (72,73,79,80,81) -> SPLIT |
| `effect.frost_pinwheel` | s7 / 73 | 24 | add | burst | blue snowflake/pinwheel spinning open | case 6 (generic) | split candidate |
| `effect.smoke_vortex` | s8 / 74 | 15 | add | ground | large grey smoky swirl growing | case 73 | |
| `effect.ground_ring` | s9 / 75 | 21 | add | ground | wide low crescent ring expanding | case 74 | |
| `effect.frost_burst_{small,large}` + `effect.frost_cloud` | s10-12 / 76-78 | 16 | add | burst | white frost puff -> bigger explosion -> diffuse cloud | cases 75-77 "Icegolem" | Icegolem trio, escalating size |
| `effect.spin_slash` | s13 / 79 | 15 | add | burst | white bar rotating like a spinning blade | case 6 (generic) | split candidate |
| `effect.fire_ring` | s14 / 80 | 17 | add | ground | orange flame column from a burning ground ring | case 6 (generic) | split candidate |
| `effect.poison_cloud_small` | s15 / 81 | 21 | add | burst | small green cloud puffs | case 6 (generic) | split candidate |
| `effect.crop_sparkle_{red,mixed,yellow}` | s16-18 / 82-84 | 16-17 | add | ground | scattered red/green/yellow farming sparks | cases 0-2 "color effect for crop" | farming crop-growth colour set |
| `effect.sleep_zzz` `[?]` | s19 / 85 | 17 | blend | overhead | green "Z Z Z" letters drifting up | no case | SPECIAL: sleep-status tag, not a spell |
| `effect.alert_mark_green` `[?]` | s20 / 86 | 16 | blend | overhead | green exclamation/alert marks | no case | SPECIAL: status/emote mark |
| *(unused)* | s21 / - | 16 | - | - | yellow alert marks | - | pak has 22 sprites; client loads only 66-86, so s21 is UNUSED |

### effect10 (ids 87-88) - Hero-item effects

| effect.<name> | src (spr/id) | frames | blend | kind | visual | original use (case) | notes |
|---|---|---|---|---|---|---|---|
| `effect.hero_item_spark` | s0 / 87 | 29 | add | burst | white-blue electric spray bursting up | Hero items (case 242) | |
| `effect.hero_item_flameburst` | s1 / 88 | 19 | add | burst | orange fiery ring -> jagged flame crown | Hero items (case 243) | |

### Effect11 (ids 89-102) - Cancellation / Earth-Shock / Resurrection / StormBlade / Gate ...

| effect.<name> | src (spr/id) | frames | blend | kind | visual | original use (case) | notes |
|---|---|---|---|---|---|---|---|
| `effect.fire_flames` | s0 / 89 | 12 | add | ground | tight column of orange flames | case 1002 | composite w/ s4 (fire+smoke) |
| `effect.cancellation` | s1 / 90 | 27 | add | overhead | blue/purple 6-point star rune spinning + fade | Cancellation (case 176) | |
| `effect.earth_shock_rock` | s2 / 91 | 30 | blend | ground | rocky earth chunk breaking apart | Earth-Shock-Wave (case 196) | composite: 91+92 |
| `effect.earth_shock_dust` | s3 / 92 | 30 | add | ground | grey dust/debris cloud puffing | Earth-Shock-Wave (case 196) | composite w/ s2 |
| `effect.fire_flames_smoke` | s4 / 93 | 12 | add | ground | orange flames + rising grey smoke | case 1002 | composite w/ s0 |
| `effect.inhibition_green` | s5 / 94 | 20 | add | burst | green 4-point star flare | Inhibition-Casting (case 183) | composite: 94+95 |
| `effect.inhibition_cyan` | s6 / 95 | 20 | add | burst | cyan 4-point star flare (variant) | Inhibition-Casting (case 183) | composite w/ s5 |
| `effect.mass_mm_aura` `[?]` | s7 / 96 | 12 | add | aura | soft white glowing orb pulsing | commented-out case | NEVER drawn (case disabled) |
| `effect.spike_burst` | s8 / 97 | 18 | add | burst | green->cyan spiky radial explosion | case 36 | |
| `effect.mass_magic_missile` | s9 / 98 | 32 | add | projectile | small blue ice-shard glinting | Mass-Magic-Missile (case 182) | the flying missile |
| `effect.resurrection` | s10 / 99 | 21 | add | overhead | purple light pillar up + gold sparkles | Resurrection (case 194) | |
| `effect.storm_blade` | s11 / 100 | 27 | add | overhead | white swirling wind/blade vortex funnel | StormBlade (case 81) | |
| `effect.gate_apocalypse` | s12 / 101 | 30 | add | ground | cyan teleport-gate rune ring | Gate/apocalypse (case 82) | |
| `effect.mass_illusion_movement` | s13 / 102 | 20 | add | ground | cyan concentric mandala/rune circle | Mass Illusion movement (case 195) | |

### effect11s (id 104) · Effect12 (ids 148-151) · Effect13 (ids 108-109)

| effect.<name> | src (spr/id) | frames | blend | kind | visual | original use (case) | notes |
|---|---|---|---|---|---|---|---|
| `effect.salmon_burst` | effect11s s0 / 104 | 18 | add | burst | warm salmon orb flares then fades to sparkles | case 252 "burst, light salmon" | |
| `effect.purple_swirl_aura` `[?]` | Effect12 s0 / 148 | 23 | add | aura | magenta pinwheel spiral | commented-out case | disabled in source |
| `effect.slate_fire_ring` | Effect12 s1 / 149 | 15 | add | burst | jagged orange fire ring | case 6 "Slate auras" | composite: 149+150+151 |
| `effect.slate_blue_burst` | Effect12 s2 / 150 | 15 | add | burst | blue radial eye-like starburst | case 6 "Slate auras" | composite element |
| `effect.slate_sparkle_field` | Effect12 s3 / 151 | 24 | add | ground | scattered cyan star sparkle field | case 6 "Slate auras" | composite element |
| `effect.heldenian_barricade_{small,large}` `[?]` | Effect13 s0-1 / 108-109 | 10 | blend | ground | iron spiked barricade grid (isometric), opaque | none | **NOT loaded by the 351 client**; structure art, not a glow |

### yseffect2 (ids 140-147) - Abaddon death (8 directional variants)

| effect.<name> | src (spr/id) | frames | blend | kind | visual | original use (case) | notes |
|---|---|---|---|---|---|---|---|
| `effect.abaddon_death` (8 facings) | s0-7 / 140-147 | 16 | blend | overhead | the demon burning / dissolving into a smoke swirl | cases 1-8 "Abbadon dying" | 8 directional sheets; opaque creature-death art |

### yseffect3 (ids 152-167) - Gate wisps / Blue-Glare / spark swirls

| effect.<name> | src (spr/id) | frames | blend | kind | visual | original use (case) | notes |
|---|---|---|---|---|---|---|---|
| `effect.gate_glow` | s0 / 152 | 27 | add | aura | soft round white light bloom pulsing | case 91 "Gate" | Gate composite (152 + 160-163) |
| `effect.red_starburst` | s1 / 153 | 27 | add | burst | red radial firework, spokes outward | case 1 | composite (153 + 164) |
| `effect.blue_glare` (6 variants) | s2-7 / 154-159 | 12 | add | overhead | pale-blue energy tendrils/wisps (weapon glare) | case 3 "Blue Glare" | 6 directional/variant sheets |
| `effect.gate_wisp` (4 variants) | s8-11 / 160-163 | 12 | add | aura | white energy veils/wisps rising | case 91 "Gate" | Gate composite elements |
| `effect.flame_spread` | s12 / 164 | 15 | add | burst | wide low fan of orange flames | case 1 | composite w/ s1 |
| `effect.spark_swirl` (3 variants) | s13-15 / 165-167 | 29 | add | burst | orange comet-arc spark swirls | no case `[?]` | huge sheets; no source case |

### yseffect4 (ids 133-139) - Abaddon map thunder: shotstar / apoc fire / rifts / steam

| effect.<name> | src (spr/id) | frames | blend | kind | visual | original use (case) | notes |
|---|---|---|---|---|---|---|---|
| `effect.shotstar_fall` (3 variants) | s0-2 / 133-135 | 15 | add | projectile | yellow meteor streaks raining to a ground impact | cases 200-202 "shotstar fall" | 3 scale/angle variants |
| `effect.apocalypse_fire_explosion` | s3 / 136 | 18 | add | burst | white-hot -> orange fireball -> smoke | case 203 "apocalypse fire explosion" | |
| `effect.rift_oblique` | s4 / 137 | 12 | blend | ground | molten lava crack tearing open diagonally | case 204 "oblique rift" | opaque lava art |
| `effect.rift_horizontal` | s5 / 138 | 12 | blend | ground | molten crack opening horizontally | case 205 "horizontal rift" | opaque lava art |
| `effect.steam` | s6 / 139 | 20 | add | ground | white steam plume rising + dispersing | case 206 "steams" | |

### Batch-2 composites, splits & special cases

- **Composites (one case layers several sprites):** Earth-Shock-Wave (91+92 rock+dust), Inhibition-Casting
  (94+95 green+cyan star), fire+smoke (89+93), Slate auras (149+150+151), Gate (152 + 160-163),
  case-1 red+flame (153+164), the Icegolem frost trio (76-78), the shotstar trio (133-135).
- **Split candidates (one sprite reused across cases / a generic sub-case indexing distinct effects):**
  effect9's `case 6` draws FIVE unrelated sprites (72,73,79,80,81 - swirl/pinwheel/spin-slash/fire-ring/
  poison-cloud); CruEffect1 `meteor_strike` (31) bundles additive comets + opaque debris on one sheet.
- **Special / non-spell:** effect9 `sleep_zzz` + `alert_mark_*` (overhead status tags), Effect13 barricade
  art (structures, not glows, and unused by the 351 client), yseffect2 Abaddon death (creature-death art).
- **Never drawn:** Effect11 `mass_mm_aura` (96) and Effect12 `purple_swirl_aura` (148) - commented-out cases.
- **Directional/variant sets** (one logical effect, several sheets): Abaddon death x8, Blue-Glare x6, spark
  colours x6, gate-wisp x4, spark-swirl x3, shotstar x3, Icegolem x3.

## CORRECTION 2026-09-06: three of these are AURAS, not one-shots

Found while researching the status/aura wave (`.claude/design/plans/partial/spells.md` 4.39). Three sheets catalogued
here by appearance are in fact the LOOPING status auras, and their real consumer is the original's
`CheckActiveAura` (`working/reference/original/Client/Game.cpp:42095`). The frame counts match its moduli
exactly, which is what identifies them:

| id | frames | catalogued as | actually |
|---|---|---|---|
| `fire_ring` | 17 | a ground burst | Defense Shield aura (`%17`) |
| `spin_slash` | 15 | a slash | Protection From Magic aura (`%15`) |
| `summon_swirl` | 30 | a summon swirl | Protection From Arrow aura (`%30`) |
| `frost_pinwheel` | 24 | - | Illusion aura (`%24`) |
| `poison_cloud_small` | 21 | - | Poison aura (`%21`, `CheckActiveAura2`) |

The "case 6 draws 5 UNRELATED sprites (72,73,79,80,81) -> SPLIT" note above should read **aura set**:
they are not unrelated, they are the five status auras drawn by one function.

**We did NOT end up using the first three.** Measured in the Workbench, `fire_ring`, `spin_slash` and
`summon_swirl` all carry ALL-ZERO pivots - unauthored - so they would draw top-left-on-anchor and
jitter as their frames widen. Our auras point at `shield_defense`, `shield_defense_great` and
`magic_protect` instead (world.db migration 0062), which are authored. `summon_swirl` was then
pivot-authored from its 1999 pak for Arrow Protection, which had no authored alternative.

**One more measurement worth keeping**: of those three "authored" sheets, `shield_defense` and
`shield_defense_great` match the 1999 pak verbatim on all 12 frames each, but **`magic_protect`
diverges on 7 of its 14 frames**, every one in pivotX and every one by exactly 1px - the signature of
someone re-deriving `round(-w/2)` rather than copying the pak. It is a 1px cosmetic wobble and not
worth a change set alone, but `magic_protect` should NOT be treated as the exemplar of the
convention, and the divergence should be corrected if it is ever touched for another reason.
