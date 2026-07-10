# Game effects - catalog & pipeline (design)

Status: **Catalog COMPLETE** - every effect pak identified + labelled (§5 core line, §5b batch 1, §5c
batch 2). ~135 effect sprites across 17 paks; the two `MagicWand` paks are weapon item art (excluded).
Next phases: bake -> pack `effects.hba` (semantic labels, one-effect-per-sheet, splits applied) -> author
`effects.json` (base blocks + `fx` recipes) -> spell-book preview dialog -> engine. This is a living doc.

**Focus of this catalog:** *identify and label the effects* - for each, capture (1) **what it is**
(visual identity), (2) **what the original used it for** (a hint from the source, not an exact binding),
and (3) **how it blended into the world** (blend mode + any grow/fade behavior). We are NOT wiring
magic spells here; the point is that when we later build a magic effect we reach for a correctly-labelled
asset instead of guessing. Exact magic-number -> effect bindings are deferred to the magic system.

## 1. Goal

Stand up a **data-driven** visual effect system: spell/magic effects and combat effects (hits, criticals,
gold, footprints, weather) driven entirely from data. The *magic system* (which spell triggers which
effect, mana, targeting) comes later - this pass is about the **effects themselves**, named `effect.<name>`.

## 2. Pipeline: original `.pak` -> `effects.hba` + `effects.json`

1. The original effect sprites live in `reference/original/Helbreath/SPRITES/EFFECT*.PAK` (byte-frozen).
2. `working/pak_tool` bakes each pak to **straight (unassociated) alpha** PNGs (`alpha = max(R,G,B)`, black
   background removed) + a `manifest.json` of frame rects. Straight alpha blends losslessly in **either**
   `SDL_BLENDMODE_ADD` (the 1999 additive glow) **or** `SDL_BLENDMODE_BLEND` (alpha-over/occluding) - one
   asset, both looks, no black fringe. Extraction runs from a working copy so `reference/original/` stays frozen.
3. We repack the baked sheets into **`effects.hba`** with **semantic labels** (`sprites/effects/<name>`),
   **one logical effect per sheet**, and author **`effects.json`** so the engine drives frames/blend/anchor
   from data.

## 3. Naming & the "one effect per sheet" rule

- Every logical effect is `effect.<name>` (e.g. `effect.fireball_impact`, `effect.arrow_flight`).
- The original packs **multiple effects into one sprite sheet** and indexes them by **frame range** (see
  `effect[11]` below - one 51-frame sheet is Burst *and* footprints *and* red clouds *and* garnet sparks).
  Our rule: **split each logical effect onto its own sheet** so a sheet's frames are one animation. The
  catalog's "split" notes record where a source sprite must be cut into several `effect.<name>` sheets.
- Frames stay identifiable per effect (frame count + the source frame range it came from).

## 4. Blend modes (original draw call -> our intent)

The original's `PutXxx` draw call encodes the blend; we record the intended SDL mode per effect:

| Original call | Meaning | Our blend |
|---|---|---|
| `PutTransSprite`, `PutTransSprite_NoColorKey`, `PutTransSpriteRGB` | additive glow (RGB = fade tint) | `ADD` |
| `PutTransSprite25/50/70[_NoColorKey]` | additive at 25/50/70% intensity | `ADD` x scale |
| `PutSpriteFast`, `PutSprite` | opaque, color-keyed | `BLEND` |
| `PutRevTransSprite` | reverse/inverted trans (special - confirm case-by-case) | `ADD` (verify) |

Default assumption: **effects are additive** unless the source uses a keyed `PutSprite*`.

## 5. Phase-1 catalog - `EFFECT` / `EFFECT2` / `EFFECT3`

Source key: the original loads `MakeEffectSpr("effect",0,10)`, `("effect2",10,3)`, `("effect3",13,6)` -
so **effect id** = base + sprite index, and `m_pEffectSpr[id]` is drawn by a `switch(sType)` in `Game.cpp`
whose `case` comments name the usage. `[?]` = usage not yet confirmed from source (still appearance-named).

### EFFECT.PAK (effect ids 0-9)

| effect.<name> | src (spr / id) | frames | blend | visual read | original usage (Game.cpp case) | notes |
|---|---|---|---|---|---|---|
| `effect.glow_blue` `[?]` | s0 / 0 | 6 | ADD 25/50/70% | white flash -> soft oval -> blue crackle | drawn as a low-opacity underlay (cases 16, 223) | generic aura; confirm role |
| `effect.gold_pickup` | s1 / 1 | 4 | BLEND (keyed) | tiny yellow sparkles | case 4 "gold" (drawn above head, dY-40) | |
| `effect.orbs` `[?]` | s2 / 2 | 16 | ADD | 16 small colored orbs | no case found in draw switch | possibly unused/leftover - verify |
| `effect.fireball_impact` | s3 / 3 | 12 | ADD | big gold fireball burst -> embers | case 5 "FireBall Fire Explosion" | |
| `effect.confusion_stars` | s4 / 4 | 14 | ADD | radiating white star/cross sparkles | case 171 "Mass-Confusion" | shown over a confused target |
| `effect.flame_small` `[?]` | s5 / 5 | 32 | ADD | small orange flame loop | case 251 | generic small flame; confirm |
| `effect.bolt_impact` | s6 / 6 | 15 | ADD; grows f0-5 then RGB-fades f6-14 | blue energy ring that grows then fades out | the **impact burst** shared by Energy Bolt (case 6), Lightning Arrow (10), Magic Missile (7) - plays at the target where a bolt lands | resolved (was flagged Q1); the shared projectile-hit |
| `effect.arrow_flight` | s7 / 7 | 16 | BLEND (keyed) | arcing arrow/dart volley | case 2 "Arrow flying" | the flying projectile |
| `effect.hit` + `effect.hit_critical` | s8 / 8 | 3 | ADD | blue impact burst | case 1 "Normal hit" (frame 0), case 27 "Critical strike" (frame 1) | **split by frame**: one sheet, two effects |
| `effect.fire_column` `[?]` | s9 / 9 | 8 | ADD | tall orange fire column | no case found | confirm (on-fire / flame pillar?) |

### EFFECT2.PAK (effect ids 10-12)

| effect.<name> | src (spr / id) | frames | blend | visual read | original usage | notes |
|---|---|---|---|---|---|---|
| `effect.magic_missile` | s0 / 10 | 32 | ADD (looping) | blue small-flame loop | the flying **projectile** - the basic mage bolt; pairs with `effect.bolt_impact` on hit (Lightning Arrow reuses it, case 137, so it doubles as the generic bolt projectile) | user-identified as Magic Missile |
| *(multi - SPLIT)* | s1 / 11 | 51 | ADD/50% | streaks + fading orbs + purple star + small flames | cases 8/9/12 "Burst", 11 "garnet dot", 13, 14 "footprints (dry)", 15 "red clouds", 17, 32 "footprints (rain)" | **one sheet -> many effects by frame range** - split into `effect.burst`, `effect.footprint_dry` (f28+), `effect.footprint_rain`, `effect.red_cloud` (f33+), `effect.garnet_spark` |
| `effect.fire_column_red` `[?]` | s2 / 12 | 8 | ADD | red-hot fire column | no case found | confirm |

### EFFECT3.PAK (effect ids 13-18)

| effect.<name> | src (spr / id) | frames | blend | visual read | original usage | notes |
|---|---|---|---|---|---|---|
| `effect.tornado` `[?]` | s0 / 13 | 10 | ADD | white/blue swirling vortex | high case (429, map effect) | confirm spell/summon |
| `effect.mass_fire_strike` | s1 / 14 | 10 | ADD | large white-gold explosion | case 30 "Mass-Fire-Strike" | impact half |
| `effect.mass_fire_strike_nova` | s2 / 15 | 9 | ADD | spiky orange nova burst | case 31 "Mass-Fire-Strike" | radiating half (composite with above) |
| `effect.lightning_bolt` `[?]` | s3 / 16 | 17 | ADD | blue forked lightning | no case found | confirm |
| `effect.particles_blue` `[?]` | s4 / 17 | 13 | ADD | small blue particle stream | no case found | confirm |
| `effect.arcane_burst` `[?]` | s5 / 18 | 11 | ADD 70% | purple/cyan energy burst | case 18 (`PutTransSprite70`) | confirm spell |

**Composites seen so far:** Mass-Fire-Strike = `effect.mass_fire_strike` + `effect.mass_fire_strike_nova`
(ids 14+15 drawn together); the projectile spells = `effect.magic_missile` (id 10, flies) + `effect.bolt_impact`
(id 6, lands). `effects.json` needs to express an effect that layers / sequences >1 sheet.

**Motion role (`kind`) for the Phase-1 blocks** (how each lego naturally moves, for the composer - see 6):

- `burst` (impact / one-shot at a point): `fireball_impact`, `bolt_impact`, `hit` / `hit_critical`,
  `mass_fire_strike` (+`_nova`), `arcane_burst`, `lightning_bolt` `[?]`
- `projectile` (travels caster -> target): `arrow_flight`, `magic_missile`
- `overhead` (plays over an entity): `gold_pickup`, `confusion_stars`
- `aura` (loops on / near an entity): `glow_blue` `[?]`, `flame_small` `[?]`
- `ground` (flat on a tile): `fire_column` `[?]`, `fire_column_red` `[?]`, `tornado` `[?]`, plus the
  footprint / red-cloud parts of the split multi-sheet
- unclear yet: `orbs` `[?]`, `particles_blue` `[?]`

## 5b. Phase-2 catalog - batch 1 (`effect4`, `effect6`)

Same format, now with a `kind` (motion role) column. `frame_ms` per effect is pulled from the original's
`m_dwFrameTime` at pack time (marked TBD here). `[?]` = source `case` had no descriptive comment, so
named by look.

### effect4 (effect ids 19-23) - NOTE: sprite 0 is drawn on a CYAN colour key, extracted with `--colorkey auto`.

| effect.<name> | src (spr/id) | frames | blend | kind | visual | original use (case) | notes |
|---|---|---|---|---|---|---|---|
| `effect.ripple_red` `[?]` | s0 / 19 | 15 | add | burst | red energy ring, grows then fades | case 33 | non-black (cyan) key - fixed via colour-key removal |
| `effect.cloud_ice` `[?]` | s1 / 20 | 22 | add | burst | blue-white cloud forms a ring then dissipates | case 40 | frost/summon cloud? |
| `effect.burst_white` `[?]` | s2 / 21 | 49 | add | burst | small white strikes/bursts, many | cases 41-46 "Large / Small Type" | multi-burst indexed by frame range (split candidate) |
| `effect.sparkle_white` `[?]` | s3 / 22 | 7 | add | overhead | tiny scattered white sparkles | case 50 | |
| `effect.cloud_green` `[?]` | s4 / 23 | 24 | add/blend | ground | green pulsing gas cloud | case 429 (map effect) | poison/gas cloud on a tile |

### effect6 (effect ids 40-44) - the **worm-bite** monster attack (cases 68-70)

| effect.<name> | src (spr/id) | frames | blend | kind | visual | original use (case) | notes |
|---|---|---|---|---|---|---|---|
| `effect.spike_eruption` | s0 / 40 | 12 | add | burst | orange/red spiky eruption, grows | case 68 "worm-bite" | worm-bite layer |
| `effect.spark_ring` | s1 / 41 | 13 | add | burst | orange spark ring/spiral forming | case 68 "worm-bite" | worm-bite layer |
| `effect.spark_fountain` | s2 / 42 | 12 | add | burst | gold spark fountain, radiating up | case 69 | |
| `effect.spark_fountain_alt` | s3 / 43 | 12 | add | burst | gold spark fountain (variant) | case 70 ("identical to 69") | near-twin of s2 |
| `effect.slash_arc` | s4 / 44 | 13 | add | burst | white/gold crescent slash arc | case 68 "worm-bite" | worm-bite layer |

**Composite:** worm-bite (case 68) layers `spike_eruption` + `spark_ring` + `slash_arc` at the bite point.

### Effect7 (effect ids 45-56) - the buff/spell-effect pak (rich source names)

| effect.<name> | src (spr/id) | frames | blend | kind | visual | original use (case) | notes |
|---|---|---|---|---|---|---|---|
| `effect.gm_tag` | s0 / 45 | 1 | blend | overhead | "GM" green/red tag | hard-coded GM indicator (proves a GM) | non-black (blue) key; special, not a spell |
| `effect.ice_shard_a` `[?]` | s1 / 46 | 9 | add | ground | blue ice crystal | no case comment | likely a Blizzard/ice component |
| `effect.ice_shard_b` `[?]` | s2 / 47 | 9 | add | ground | blue ice crystal | no case comment | ice component |
| `effect.ice_shard_c` `[?]` | s3 / 48 | 9 | add | ground | blue ice crystal cluster | no case comment | ice component |
| `effect.stamina_drain` | s4 / 49 | 14 | add | overhead | green sparkle swirl | case 111 "Staminar Drain" | |
| `effect.heal_great` | s5 / 50 | 14 | add | overhead | gold sparkle burst | case 121 "Great-Heal" | |
| `effect.blizzard` | s6 / 51 | 8 | add | ground | blue ice burst / shatter | case 72 "Blizzard" | AoE ice; may pair with the ice shards |
| `effect.haste` | s7 / 52 | 13 | add | overhead | gold star sparkles | case 178 "Haste" | |
| `effect.magic_protect` | s8 / 53 | 14 | add | aura | blue ring + glow dome | case 165 "Absolute-Magic-Protect" | protective dome on the target |
| `effect.armor_break_streaks` | s9 / 54 | 13 | add | overhead | white downward streaks | case 166 "Armor-Break" | layers with s10 |
| `effect.armor_break_burst` | s10 / 55 | 13 | add | burst | white radial star burst | case 166 "Armor-Break" | layers with s9 |
| `effect.stamina_recover` | s11 / 56 | 14 | add | overhead | green sparkle swirl | case 128 "Great-Staminar-Recovery" | twin of `stamina_drain` (green) |

**Composite:** Armor-Break (case 166) = `armor_break_streaks` + `armor_break_burst`.

### Effect8 (effect ids 57-65) - buff circles / illusions / shields + event banners

| effect.<name> | src (spr/id) | frames | blend | kind | visual | original use (case) | notes |
|---|---|---|---|---|---|---|---|
| `effect.chevrons_down` `[?]` | s0 / 57 | 12 | add | overhead | small blue down-chevrons | no case comment | direction / debuff marker? |
| `effect.circle_berserk` | s1 / 58 | 11 | add | ground | orange runic magic circle + light beams | case 150 "Berserk (Circle-6 magic)" | cast circle under the caster |
| `effect.circle_illusion_mass` | s2 / 59 | 11 | add | ground | blue runic magic circle | case 190 "Mass Illusion" | |
| `effect.glyphs_illusion` | s3 / 60 | 11 | add | overhead | green runic glyphs scattered | case 180 "Illusion" | |
| `effect.glyphs_illusion_mass` | s4 / 61 | 11 | add | overhead | blue runic glyphs scattered | case 195 "Mass-Illusion-Movement" | |
| `effect.shield_defense` | s5 / 62 | 12 | add | aura | white light pillars + burst | case 113 "Defense Shield" | on the caster |
| `effect.shield_defense_great` | s6 / 63 | 12 | add | aura | cyan starburst + pillars | case 144 "Great-Defense-Shield" | on the caster |
| `effect.goal_banner_blue` `[?]` | s7 / 64 | 3 | blend | screen | "GOAL!" blue text | no case (event banner) | UI/event graphic like the GM tag, not a spell |
| `effect.goal_banner_red` `[?]` | s8 / 65 | 3 | blend | screen | "GOAL!" red text | no case (event banner) | event graphic (red team?) |

Note: `screen` kind (the GOAL banners) is a UI/event overlay, not world-anchored - flagged as a special
case distinct from the spell effects, same as `gm_tag`.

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

## 6. `effects.json` schema - two layers: base sheets + composed choreography

Goal: describe an effect's **motion/mechanics as DATA** so we can build "spawn at the caster, travel to the
target tile, then explode" without coding movement per spell. The movement is a small set of engine
**motion primitives** (coded once); every usable effect is a data **recipe** that references base effects.
Two layers:

**Layer 1 - base effect sheets** (`effect.<name>`): one baked sheet + how it plays. `kind` records its
intrinsic motion role (how the piece naturally wants to move), which the composer uses.

```json
"effect.bolt_impact":   { "sheet": "sprites/effects/bolt_impact",   "frames": 15, "frame_ms": 55, "blend": "add", "kind": "burst" },
"effect.magic_missile": { "sheet": "sprites/effects/magic_missile", "frames": 32, "frame_ms": 40, "blend": "add", "loop": true, "kind": "projectile" }
```

- `kind`: `projectile` (meant to travel) | `burst` (impact / one-shot at a point) | `overhead` (over an
  entity) | `ground` (flat on a tile) | `aura` (loops on/follows an entity).
- `blend`: `add` | `blend`.
- `frame_ms`: the per-frame delay, authored to **match the original's `m_dwFrameTime`** for that effect
  (the 1999 client uses ONE uniform delay per effect, observed ~10-90 ms) - normally a single value; a
  per-frame array is allowed if an effect ever needs non-uniform timing.
- Optional: `loop`, `source` (pak/sprite provenance, for auditing).

**Layer 2 - composed effects** (`fx.<name>`): a **sequence of phases**, each = a base effect + a **motion
primitive** + timing. This is what gameplay triggers; the engine runs the phases, so a new spell effect is
authored, not coded. Your example, verbatim:

```json
"fx.magic_missile": {
  "phases": [
    { "effect": "effect.magic_missile", "motion": "travel",    "from": "caster", "to": "target", "speed_px_ms": 0.6 },
    { "effect": "effect.bolt_impact",   "motion": "at_target" }
  ]
}
```

**Motion primitives** (engine-provided, referenced by data - coded ONCE):
- `at_caster` - play at the caster.
- `at_target` - play at the target tile (impact / burst).
- `travel` - spawn at `from`, move to `to` over `speed`/`duration`, then end (hands off to the next phase).
- `overhead` - play above an entity (gold, confusion).
- `on_ground` - play flat on a tile (aura, footprints).
- `follow` - track an entity for the duration (buff aura).

Phases can also **overlap** (a `layers` form) for composites drawn together, e.g. Mass-Fire-Strike =
`effect.mass_fire_strike` + `effect.mass_fire_strike_nova` at the same point and time.

So: **base sheets = the art**, **composed `fx.<name>` = the choreography**. Gameplay triggers `fx.*`; the
catalog's `kind` per base effect tells the composer how each piece naturally moves. (This is also why the
catalog records each effect's likely motion role - see the `kind`/notes per row.)

**Layer 3 - spell overrides.** An `fx.<name>` recipe is a reusable DEFAULT. A magic spell definition (later,
in the magic system) references an `fx` and may **override / tweak** any parameter without redefining it -
`speed`, `scale`, `tint`/color, `frame_ms`, `blend`, phase timing, or even swap a phase's base effect. So
one `fx.fireball` serves a small Fire Bolt and a giant Great Fireball through per-spell tweaks.

```json
"spell.great_fireball": {
  "fx": "fx.fireball",
  "override": { "speed": 0.8, "scale": 1.6, "phases": { "impact": { "tint": [255, 170, 110] } } }
}
```

Design implication: every effect/phase parameter is data and **overridable at invocation** - the engine
plays an `fx` with a merged parameter set (recipe defaults <- spell overrides). Base effects and `fx`
stay generic and reusable; the spell definition is where the per-spell tweaks live.

## 7. Spell-book dialog (dev preview harness)

A first, dev-facing consumer so we can eyeball effects in-engine AND exercise the composition/motion system:
- Opened from the **action bar, frame 16** (`general.hba > sprites > ui_widgets > 01 > 16`).
- Lists both base `effect.<name>` sheets and composed `fx.<name>` recipes from `effects.json`.
- Click an entry -> **spell-casting cursor** state; the next world click **plays it at the clicked tile**:
  a base effect plays in place; a composed `fx.*` runs its full **choreography** - e.g. spawn at the
  player, travel to the clicked tile, then impact - then returns to normal (~5s cap).
- This is the natural test bed for the motion primitives, not the real spell UI (which arrives with magic).

## 8. Open questions

- **Q1 - RESOLVED.** `effect[6]` (blue ring) = `effect.bolt_impact`, the shared grow-then-fade **impact**
  for Energy Bolt / Lightning Arrow / Magic Missile; `effect[10]` (blue flame) = `effect.magic_missile`,
  the flying **projectile**. Source frame logic confirms the ring grows (f0-5) then RGB-fades (f6-14).
- **Q2 (naming of `[?]` rows).** Effects with no source `case` (orbs, fire columns, lightning, particles,
  arcane burst, tornado) are named by appearance for now. That's fine per the catalog's focus - identity +
  likely use + blend - and the exact magic binding is deferred. Kept as `[?]` = "labelled by look, source
  use unconfirmed."
- **Q3 (`effects.json` shape).** Does the draft schema (single-sheet vs `layers`/sequence for composites,
  `blend`, `anchor`, `frame_ms`, `source` provenance) look right before I commit to it across all effects?

## 9. Next build phases (catalog done)

The identification catalog (§5 / §5b / §5c) is complete. Remaining work, in order:

1. **Bake** each effect pak with the pak_tool (`--colorkey auto` only for effect4 + the Effect7 GM tag; the
   rest are clean black-bg).
2. **Pack `effects.hba`** with semantic `effect.<name>` labels, ONE logical effect per sheet - applying the
   splits flagged above (effect9's `case 6` set, EFFECT2's multi-sheet, CruEffect1 `meteor_strike`, ...) and
   pulling `frame_ms` per effect from the original `m_dwFrameTime`.
3. **Author `effects.json`** - base blocks (§6 layer 1) + `fx` recipes (layer 2) for the composites.
4. **Spell-book preview dialog** (§7) to eyeball each block / `fx` in-engine.
5. **Engine**: motion primitives + blend modes + the spell-override merge (§6 layer 3).

Note: `effect5` (Energy-Ball) is loaded specially in the original (not via `MakeEffectSpr`) - bake/catalog it
at the pack step. The `MagicWand` paks belong to the item-art pipeline, not effects.
