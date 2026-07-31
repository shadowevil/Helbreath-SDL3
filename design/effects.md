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
| `effect.stamina_recover` | s11 / 56 | 14 | add | overhead | green sparkle swirl | cases 123 "Staminar-Recovery" + 128 "Great-Staminar-Recovery" (one shared draw block, Game.cpp:7272) | twin of `stamina_drain` (green); both spell tiers drew this same effect |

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

---

## 10. Staged effects - an effect with a beginning, a middle that holds, and an end

§6 above is the ORIGINAL design sketch and has not been built as written - there is no `fx.<name>`
composition layer, and the `"loop": true` in its example was never implemented (nothing reads it). What
follows is the schema that IS implemented, added for the fire spells.

Most effects play their frames once and end. A fire has a life cycle instead: it catches, it burns for
as long as the spell lasts, then it dies down. That needs a middle section that repeats for a duration
nobody knows at authoring time.

**The effect publishes named stages** (`data/effects.json`). They are INERT - nothing plays them unless a
spell asks for them by name, so adding stages to an effect does not change how it behaves today:

```json
"stages": [
  { "id": "ignite", "frame_start": 0,  "frames": 4 },
  { "id": "burn",   "frame_start": 4,  "frames": 8, "repeat": true },
  { "id": "die",    "frame_start": 12, "frames": 4 }
]
```

`repeat` marks the span a spell may hold. Any number of stages is allowed; `frame_start`/`frames` mean
exactly what they mean everywhere else (absolute into the sheet, and a COUNT - not a range).

**The spell selects stages explicitly** (`data/spells.json`), in the order it wants them, and says how
long to hold the repeating one:

```json
"stages": ["ignite", { "id": "burn", "duration_ms": 30000 }, "die"]
```

A bare string takes a stage as-is; an object carries parameters. `duration_ms` applies ONLY to a
repeating stage (ignored, with a debug note, anywhere else). Selection is opt-in: a spell that names no
stages plays the effect exactly as an unstaged one, and warns if the effect had stages to offer.

**Why the duration lives on the spell, and only covers the loop.** The loop is the damage window - a fire
that burns 30 seconds does 30 seconds of damage, with the ignite and die-down as cosmetic bookends
outside it. Total life is `ignite + duration_ms + die`. Tying the number to the loop rather than the
total means re-timing the art never silently changes how long the spell lasts. The value will eventually
arrive from the server via the content cache; `spells.json` carries the interim default, and because it
is data the client did not author it is clamped, never trusted.

**Lifetime is always bounded.** There is no indefinite loop anywhere: if a release signal is ever lost,
the worst case is a fire that ends early, not one that burns forever. Duration counts from each
INSTANCE's own spawn, so a staggered wall dies in the order it lit.

**Validated once at load** (never per spawn): overlapping stage frames, a stage running outside the
effect's own window, a spell naming a stage that does not exist, a staged effect used without selecting
stages, and an effect that both emits light and casts a shadow. Gaps between stages are deliberately NOT
flagged - skipping a frame can be intentional. Nothing is fatal; a mis-authored effect degrades visibly
and says why.

**One playback description, four consumers.** Retirement, the sprite draw, the shadow draw and the light
pass each used to re-derive "how long does this run" and "which frame is it on" from their own
arithmetic. That only agreed while a window was one linear pass - a looping stage would have made them
disagree, drawing past the end or retiring mid-draw. They now all go through `layer_total_seconds`,
`layer_frame_at` and `layer_light_fade` in `spell_player`. Do not re-derive playback anywhere else.

Note the light envelope differs for a staged layer: an unstaged burst dims across its whole short life,
while a staged one holds full brightness until its CLOSING stage and fades across that. Fading over the
summed life would leave a 30-second fire at half light 15 seconds in, while its sprite is still drawing
the burn frames at full strength.

### 10a. One instance per tile

`"one_per_tile": true` on an EFFECT (not on a spell) means only one of it may occupy a tile. A cast
landing where one already plays hands that instance to the new layer instead of spawning a second:

- it adopts the NEW spell's duration, tint and light - the tile's fire belongs to whoever placed it
  last, and a 60-second fire landing on a 30-second one leaves the tile burning 60;
- it resumes at the same point in its loop, so re-igniting is invisible (rewinding to zero would
  replay the ignition, making a topped-up fire visibly shrink and re-grow);
- its light stops compounding, which matters as much as the sprite - two flames on a tile were also
  two light sources.

It belongs on the effect because instances are matched BY effect: two spells sharing one effect must
agree, or which spell cast second would decide whether they stack. Off by default - a momentary burst
SHOULD stack, since two explosions on a tile read as two hits.

### 10b. An impact with no projectile still waits

`speed_tiles` is easy to forget on a spell that has no projectile, and the default (9 tiles/sec) is
not "instant": an impact's start delay is `volley delay + flight time`, and the flight is computed
from the cast distance whether or not anything visibly travels. That is deliberate - an empty
projectile block is how a spell authors a delay - but it means a ground-target spell that should land
NOW sits four tiles out for `128px / 288px per sec` = 0.44s first.

For a spell that does not travel, author a high `speed_tiles` (the fire spells use 500). The flight
then collapses under `min_flight_seconds` (50ms), so distance stops mattering at all.

### 10c. Tile patterns that rotate with the cast

A layer's `position.tiles` is an explicit ordered list of tile steps. It now reads in one of two spaces:

```json
"position": { "space": "facing", "tiles": [[0,-2],[0,-1],[0,0],[0,1],[0,2]], "jitter_ms": 35 }
```

- **`world`** (the default) - absolute steps. Right for a pattern that must NOT rotate: a 3x3 block turned
  45 degrees would become a diamond.
- **`facing`** - each `[a, b]` is `a` steps forward plus `b` steps right of the cast direction, so one
  authored pattern serves all eight facings. "Right" is the facing turned a quarter circle, which in the
  clockwise 8-way enum is simply two steps on - and that reproduces the 1999 wall table exactly.

This governs `tiles` only; the pixel `offsets` beside it stay world-locked, and mixing the two warns.

The facing used is the cardinal-biased `direction_to` - the same rule right-click turning uses, so a wall
lies square to the direction the player's own body snaps to under that cursor. The 1999 server used a
pure sign-octant rule instead (any off-axis target gives a diagonal), which we deliberately do NOT match:
consistency with our own facing beats fidelity here, since 1999 had no right-hold facing to be consistent
with. **The server must mirror `direction_to`, not `cGetNextMoveDir`, when it owns the damage** - the
`tiles` contract is that the drawn pattern and the damaged pattern are the same list.

Because jitter is indexed by instance, the tile ORDER drives the ignition ripple: listing a wall end to
end makes it catch from one end; listing a field centre-first makes it erupt outward from the aim point.

### 10d. Re-aiming whole shots vs patterning one impact

`position.tiles` and `spread.tiles` look alike and do different jobs. The distinction matters because
picking the wrong one silently produces the wrong spell:

| | `position.tiles` (a LAYER's emitter) | `spread.tiles` (the SPELL's volley) |
|---|---|---|
| what it moves | that layer's instances, around ONE aim point | the whole SHOT - projectile, impact and flight |
| the projectile | unaffected: one missile still flies to the aim point | one missile per tile, each flying its own path |
| indexed by | instance `k` within the layer | shot `i` of `count` |
| use it for | a burst that blooms over several tiles | a volley that fans out |

Fire Strike is the first: ONE fireball flies to the aimed tile and its impact blooms over five tiles
(`position.tiles`). Mass Fire-Strike is the second stacked on the first - THREE fireballs fly to three
tiles across the facing (`spread.tiles`), and each one blooms its own five (`position.tiles`).

Both read the same `space` vocabulary. `spread.tiles` defaults `count` to the pattern length, so a
pattern covers itself without restating its own size, and it takes priority over the random `radius` /
`width`+`height` shapes when both are authored.

One asymmetry to know: a beam layer takes the emitter offset on its TARGET end only. The caster end
is where the caster stands, which no emitter pattern should move.

### 10e. Re-authoring a stripped pivot

The asset bake strips per-frame pivots to `0,0`, which draws a frame's TOP-LEFT on the anchor - the
sprite lands down and to the right of the tile it belongs to. The fix is not to centre it: the 1999
`.pak` carries its own per-frame `(pivot_x, pivot_y)` and **those pivots ARE the animation**. Earth
spikes hold their base while the top climbs 42px; a poison cloud bobs; a burst drifts. Flattening that
to a constant is what makes an effect look like it is sliding.

So: read the original pivots out of the pak (`reference/original/Helbreath/SPRITES`, mapped to our ids
by the retired recipe at `reference/historical/projects/assetpack/recipes/effects.json`) and use them as
the base, choosing per effect how they meet our ground anchor:

- **verbatim** when the original already reads right against a feet/tile anchor
- **vertical motion kept, x snapped to `-w/2`** when the horizontal wobble is bake noise rather than art
- **shifted** so the effect's own ground line lands ON the anchor (spikes erupt FROM the tile, not 32px
  below it)
- **bottom-pinned** (`-w/2, -h`) when the effect must stay planted and grow upward
- **re-authored** in the rare case the original used a different convention - `cancellation`'s pak
  pivots place it ~100px left and ~80px above the anchor, so it gets centred on the tile instead

Verify by reloading the archive from disk and re-reading the frame table: a save that reports success
is not proof the bytes changed.

A SHIFT is a constant applied to every frame, never a per-frame recomputation - assert the min-to-max
pivot span is unchanged and the authored motion survives. Some sheets need one because the original
anchored against something other than our ground point: `earth_shock_rock` / `earth_shock_dust` sit a
tile low verbatim (their late frames even run to POSITIVE pivotY) and take a constant -20px, while the
ice sheets needed none. It is per-sheet - apply verbatim, look at it, shift only if it sits off.

Do NOT correct a mis-anchored sheet with a pixel offset in `spells.json`. The pivot is the asset's own
anchor, so fixing it there fixes every spell that uses the sheet - and an emitter offset moves the
effect's LIGHT as well as its art, while a pivot moves only the art. That asymmetry is the tell: if
changing the pivot moves the sprite but leaves the glow behind, the fault was an authored offset.
Inhibition-Casting hit this exactly, from porting the original's `dY + 40` - a draw-call offset against
the 1999 anchor, not a real one.

### 10f. Falling out of the sky, and running down the cast

Four keys place an effect somewhere other than "at the aim point, on the ground". They were added for
the ice spells, the meteor and the two shock-waves.

**`spawn_point: "target"`** (PROJECTILE layer) - the projectile spawns over its OWN landing point
instead of at the caster, so it never crosses the ground from the caster's feet. Paired with
`spawn_height` that is ice appearing overhead; add an emitter offset and it slides in from that offset
as it descends, which is how the meteor comes down at a slant. Where it starts is all this changes -
the spread still decides where it lands.

**`fall_ms`** - the layer descends from `spawn_height` to the ground under CONSTANT ACCELERATION on
its own clock, rather than a projectile's default linear taper across the flight. Half the time
elapsed covers a quarter of the drop, so it hangs and then plummets. Timing the fall separately from
the flight means ice falls at the same rate whether it lands two tiles away or twelve, and a falling
projectile's ARRIVAL becomes the later of its flight and its fall - so the impact waits for it to
actually land. It belongs on the PROJECTILE and not the impact: falling is travel, the shatter is the
impact, and the server will bind damage to the impact.

**`spread.path_width`** (the SPELL's volley) - each shot aims at a random point anywhere on the
caster->target line, within a band this many tiles wide. Every other spread shape clusters around the
aim point; this one covers the whole way there. It stands off two tiles from the caster - waived if
the cast was aimed closer than three, which is the player choosing to stand in it - and always spans
at least its own width, so a point-blank cast still lays a patch.

**`position.along_path` + `position.start_tiles`** (a LAYER's emitter) - the layer lays its instances
in an EVEN, ORDERED run from caster to target, spanning whatever distance the cast actually covers.
`start_tiles` holds the first one clear of the caster, waived when the aim is inside it. Being ordered
and even (rather than random) is what lets two layers share one run and stay welded - an earth wave's
rock and its dust are one eruption, and only a matching even `jitter_ms` keeps them together.

Note the two path keys are NOT one key, for the reason 10d exists: `spread.path_width` is a WIDTH in
tiles on the volley, `position.along_path` is a bool on a layer's emitter. They compose - a spell may
scatter its shots down the line and have each shot lay its own run.

## 10c. EFFECT LIGHT, THE AGREED DESIGN (user, 2026-07-29) - one knob and a boolean

**The authoring surface is a BOOLEAN and a THRESHOLD. Nothing else.** No radius, no tint, no intensity, no
spill/hardness/bright_share/bleed - section 11's four hand-tuned keys are exactly what this replaces.

```json
"effect.cancellation": { "light": 0.85 }                              // lit, threshold 0.85, auto tint
"effect.ward_green":   { "light": { "threshold": 0.85, "tint": [90, 255, 120] } } // tint forced
"effect.arrow_flight": { "light": false }                             // or absent - lights nothing
```

The bare number is the common form. The object form exists for the one override worth having: **tint**.
Omitted, the light takes its colour from the counted pixels themselves, which is right almost always - a
green ward lights green with nothing said. Authored, it wins, for art whose bright pixels are the wrong
colour for the light it should throw (white-hot cores that should cast warm, a recoloured shared sheet).

**The object form's full key set**, since the parser has grown past what the paragraph above promised and
this file is the only place the schema is written down. All optional; all default to the derived answer:

| key | meaning |
|---|---|
| `threshold` | the brightness bar a pixel must clear to count (the knob above) |
| `gain` | what a derived level of 1.0 means against the world. `> 1` BLOOMS - the excess goes to the over-expose layer rather than being clamped away |
| `tint` | `[r,g,b]`, forced instead of derived |
| `height` | world px the source floats above its ground point (a fireball hangs) |
| `produces_shadows` | whether casters standing in this light drop shadows FROM it |

**`produces_shadows` was called `casts_shadow`**, and that is why it was renamed: `casts_shadow` already
meant something else one struct away - the SPRITE is opaque and drops a shadow of its own. One flag is
about light going out, the other about light being blocked. Readers still accept the old spelling so
existing data works; author the new one.

**An effect with a light block never casts a sprite shadow at all** - the light supersedes `casts_shadow`
(user, 2026-07-30). A thing that glows is not an obstruction, and a source casting a dark copy of itself
onto the ground it is lighting reads as a hole in its own pool. There is no key for this and there should
not be: every emitting effect has wanted it and none has wanted the opposite.

**The knob is a BRIGHTNESS THRESHOLD.** A source pixel counts toward the light when its brightness is at or
above it - 0.85 means "85% brightness and up". Everything the light needs is then derived from the pixels
that qualify:

- **How intense** - from how close the counted pixels get to 100% (white). A frame full of near-white
  pixels is a brighter light than one that only just clears the bar, so a burst's ignite / burn / die-down
  curve falls out of its own art with nothing authored. Section 11a measured this and it holds:
  `fireball_impact` runs 0.18 -> 1.00 -> 0.01 across its twelve frames.
- **What colour** - from the counted pixels' own colours, so a green ward lights green without being told.
- **What shape** - the counted pixels blurred repeatedly, each pass spreading the coverage wider and less
  dense, until the field is a soft lobe rather than a stencil of the art.

**Built at LOADING-SCREEN time**, per effect sheet, into a lightmap. That is a deliberate placement, not an
implementation detail: the scan is per pixel per frame and belongs where the game already expects to wait
(see section 10a of the lighting plan). Nothing is derived per frame at play time.

**THE LIGHTMAP IS THE DELIVERABLE, NOT AN ELLIPSE. This is not optional and never was** (user, 2026-07-29:
"we were not supposed to use a fixed ellipse in the game - it was supposed to be a runtime process of each
light sprite into something usable by the client"). A radial pool cannot express a light that runs up the
body of a fire column, and no threshold or gain setting will make it: the shape is the point.

**Recorded because it already went wrong once.** The first implementation (2026-07-29) derived the level
curve, tint, spread and height correctly, then COLLAPSED the blurred field to a single radius and drew the
pre-existing radial ellipse - the blur was computed and discarded. Symptoms, in the order they were
reported: pools far too small on tall art (RMS spread is dominated by the vertical axis, so a 300 px flame
yields a ~2 tile disc - 11a's warning that footprint WIDTH predicts the pool and height does not); and
"the light they emit is a radial light at their base", which is exactly what an ellipse under a column
looks like. The derivation was right; the thing it fed was wrong.

**What the pool tier is FOR.** 11a: a derived shape is upright where the art is, so on its own it leaves
the ground under an airborne effect black, and a dimmed pool underneath at ~0.35 fixes it. The pool that
shipped is that UNDERLAY, built before the layer it supports - which is why the result reads as a disc with
a dark flame standing in it. Demote it to a fraction of its current weight once the shape lands; do not
delete it.

**What this supersedes.** Section 11 below is the RETIRED implementation and its findings - the findings
stay valid and are the measurements this should start from, but its authoring surface does not. What
survives from the 2026-07-29 landing and is NOT wasted: the emitter path, the spell-level override, the
per-instance gather, and `derive_light` itself (level curve, pooled tint, height) - the shape tier reads
all of it. What must change is that the blurred field is KEPT, packed per effect at load, and drawn at the
sprite's own anchor and pivot.

**PROCEDURAL EFFECTS ARE A PARALLEL PATH, AND THE THREE PROPERTIES ARE NOT OPTIONAL** (user, 2026-07-29:
"anything that calls the Lightning (procedural geometry) function needs to produce light and be depth
sorted while not being culled by the night layer").

Lightning - the weather strike and the bolt-spell beams - is generated per frame from a seed. There are no
pixels to threshold, so NOTHING above applies: no level curve, no pooled tint, no lightmap, and threshold /
gain are meaningless for it. Do not try to make the derivation cover it. It reaches the same three
properties by a different route, and every caller of the geometry must get all three:

1. **Produce light** - push a `light_emitter` with AUTHORED radius / tint / intensity. `make_flat_glow` in
   `ui_effects.h` still exists for this and is the right shape: a plateau wash rather than a hot point,
   which is what a strike throws. This is what the retired "lightning wash" was; the emitter contract
   already carries it, so nothing new is needed.
2. **Not be dimmed by the night** - blit the geometry into the LIGHT BUFFER additively as well as into the
   world, so the buffer saturates where the bolt is and the multiply becomes an identity there. Same fix
   the authored effects got 2026-07-29; do NOT solve it by moving the draw past the composite, which trades
   away occlusion (user: "if I cast a spell behind a tree, I want the tree to cover it").
3. **Be depth sorted** - and this is the only one that is not free. Bolt-spell beams ALREADY have a depth
   slot (`spell_player` layers carry `layer_order` and ride `m_draw_items`), so they need 1 and 2 only. The
   WEATHER strike draws as its own pass outside the sorted list and has no slot at all; it needs a
   `draw_item` variant, the same way rain streaks got `streak_index`.

So "lightning" is two jobs, not one, and the weather half is the bigger of them.

**Still true from 11a, and this design does not escape them:**
- A derived shape is much SMALLER than an ellipse - `fireball_impact`'s widest frame is 81 px against a
  256 px ellipse. The light gets tighter and more local; that is the trade.
- A derived shape is UPRIGHT where the art is, so on its own it leaves the ground under an airborne effect
  black. A dimmed ground pool underneath is not optional.
- A spell may still override its use of an effect's light (`spells.json`), because the effect's own block
  is always the default (user). What a spell can override is the derived RESULT, not the derivation.

## 11. RETIRED - effect lights, and the findings that outlived them

**STATUS: THE IMPLEMENTATION IS GONE (removed 2026-07-28).** There is no `light` block in
`effects.json` any more, no `shape` / `spill` / `hardness` / `bright_share` / `bleed` /
`bleed_strength` keys, no per-effect light of any kind in the client, and no "Shaped effect light"
graphics setting. `effect_player` parses no light data and emits no light; `spell_player` gathers none;
the in-game screen's light pass draws placed lamps, the sky fills, the player focus light, the bolt
ribbon, the lightning wash and the firefly glows, and nothing from an effect. All 43 authored light
blocks were stripped from the catalogue first, so nothing lost a value that was being read.

**WHY IT WAS REMOVED, AND WHAT HAPPENS NEXT.** The world lighting system it sat on is mid-rework
(`design/plans/lighting-rework.md`). Authoring 43 effects against a light model that is about to change
underneath them means tuning every one of them twice, and the second pass would not be a touch-up: the
numbers below are about how a shape reads against a particular ambient, a particular blend and a
particular pool. Effect lights will be re-authored once the world lighting is finished.

**THIS SECTION IS KEPT ON PURPOSE.** Everything below was measured on the shipped art, and none of it
depends on the implementation that has gone - it is about what these sprites are, how a blurred field
behaves, and where an author's intuition is wrong. It is the starting point for the next attempt, not a
record of a dead feature. What has been dropped is the plumbing: draw tiers, quad counts, settings
wiring, log formats, the debug dump switch, and every code symbol.

### 11a. RETIRED FINDINGS - deriving a light from the art's own pixels

The retired design: each frame's own bright pixels, in their own colours, blurred into a spill, baked
once at load into a per-effect atlas and drawn at the sprite's own anchor and pivot. The alternative it
replaced was an authored ellipse - one radius pair and a radial falloff, the same shape a lamp post has.

#### The mass model - the art already carries the brightness curve

A frame's light is its **bright-pixel mass measured against the brightest frame of the same window**.
That single quantity IS the ignite / burn / die-down curve, with nothing authored: `fireball_impact`
measures 0.18 -> 1.00 -> 0.01 across its twelve frames.

The critical consequence, because it looks like a contradiction and is not: **a normalised blur conserves
the pre-blur weight**, so the baked texture's own pixels ALREADY are that curve. Measured on two effects
at spill 4, the total light a baked frame emits tracks its mass to within 0.02:

| | frame 0 | peak | last |
|---|---|---|---|
| `fireball_impact` emitted energy | 0.191 | 1.000 | 0.009 |
| `fireball_impact` mass | 0.178 | 1.000 | 0.011 |
| `energy_ball_2` emitted energy | 0.008 | 1.000 | 0.050 |
| `energy_ball_2` mass | 0.011 | 1.000 | 0.059 |

So **multiplying the draw by the mass as well squares the curve**: the fireball's ignition would land at
0.191 x 0.178 = 0.034 of its peak frame and its last ember at 0.0001, collapsing the whole effect into
one flash at its brightest frame with nothing either side. Whatever the next implementation is, it must
apply the authored intensity, the cast's fade and the flicker, and nothing else.

How that energy is SPENT varies, and the variation is the point rather than a defect: a fireball's
ignition keeps nearly full brightness over a third of its area (peak level 0.95, lit area 0.29) - which
is what an ignition is - while its last ember is the other way round (peak level 0.06), and a ring
closing is dimmer AND smaller early (peak level 0.11 at frame 0) because a thin broken arc spreads thin
under the blur.

Caveat for a hard-edged conversion: at maximum hardness the bake normalises every surviving pixel to
full, so the LEVEL half of the curve goes away and only extent carries it.

#### `spill` - the blur width that defines the shape, and why 9.0 was wrong

`spill` is the blur sigma in SPRITE pixels. It costs the same at any value (the blur is a moving sum),
but it drives the padded image size and therefore the memory.

**Too wide a blur erases the very shape a derived light exists to show.** Measured across the 43
currently-lit effects, **29 of them baked to a single featureless lobe at spill 9.0** - which is the oval
an ellipse gives for free. The useful band is **2.0-4.0**: `fireball_impact`'s frames are 46-83 px
across, and at spill 4 its own structure survives while the light still reaches about 8 px past the art.

For art of diameter D the author's first guess is about **D/15**. It reproduces both approved values to
within 2%. It was deliberately never put in code, because every conversion authors `spill` explicitly, so
a derived default would fire on nothing.

Cost scaled with the pad, i.e. with `spill`: at 9.0 an effect ran about 9 ms and 1 MB, so all 43 lit
effects would have been roughly 0.4 s and 38 MB and all 151 about 1.8 s and over 160 MB. At 2.0-4.0 the
eleven shipped conversions totalled about 6.1 MB.

#### `bright_share` - it can MIS-PLACE a light, not merely dim it, and no automated check catches it

The threshold is a fraction of each frame's OWN peak brightness. On art whose brightest pixels are a few
stray streaks rather than its body, the default 0.45 admits only those streaks and the mask lands where
they happen to be instead of on the shape.

Measured on `armor_break_burst`, a radially symmetric white starburst around a dark hub:

| `bright_share` | centroid error vs the frame's own brightness centroid | what it bakes | peak level |
|---|---|---|---|
| 0.45 (default) | **mean 8.5 px, worst 15.3 px** | a lopsided crescent hanging off one side, on all 13 frames | 241 |
| 0.15 (authored) | mean 2.0 px, worst 2.9 px | the bright hollow ring the art actually is, dark centre on the art's dark centre | 234 |

**The failure bakes BRIGHTER than the fix.** Any brightness read-out is therefore blind to it - only
looking at the baked image catches it. A non-default `bright_share` is load-bearing data, not a stray
tweak: "tidying" `armor_break_burst` back to 0.45 would silently move its light off its art.

Lower it for art that is dim all over or whose light is in its body rather than its highlights; raise it
when a dim body should not light at all.

#### Measure the placement TWO ways, or a deliberate omission reads as a fault

The centroid test above also fires on art whose dim half was never meant to emit. Compare the baked shape
against the centroid of the pixels the threshold actually ADMITTED as well:

- the two AGREE -> the bake put the light exactly where it was told to, and any gap to the whole-art
  centroid is a region the threshold dropped on purpose;
- the two DISAGREE -> a real mis-track.

Measured on `circle_berserk`, a disc with a tall column of light rising out of it: **19.7 px mean against
the whole art, 0.05 px against the admitted pixels**, on all 11 frames. The column is 56% of the art's
light and clears no threshold worth using (at 0.15 the gap only closes to 15.3 px), so the light is the
disc alone - a chosen loss. `armor_break_burst` at 0.45 fails BOTH tests, which is what makes it a real
mis-placement.

#### The `hardness` trap - the cut sits on an ABSOLUTE contour

The hard edge is cut at the blurred field's **absolute 50% contour**, so an effect whose bright pixels
are scattered rather than massed may never reach it at a wide spill, and those frames bake to nothing at
all:

- `confusion_stars` at spill 9 peaks at **0.37** of full - `hardness: 1.0` left it emitting **zero lit
  pixels**;
- `fireball_impact` peaks at 0.90 and cuts cleanly;
- at 1.0 the cut also erased 8 of 27 frames of `cancellation`, 8 of 16 of `energy_ball_2` and all 5 of
  `burst`.

**0.75 is the practical ceiling**, and a hard edge wants a SMALL spill: raise `hardness` and lower
`spill` together. Whatever reports on the next bake should print how many frames were wiped and what the
field actually peaked at - the trade is a number, not a hunt, and a wiped frame does not degrade
gracefully (it still counts as a mask, so it emits nothing at all rather than falling back).

#### `bleed` - the light has to reach PAST its own shape, and `spill` cannot do it

`spill` was doing two jobs that want opposite values: DEFINE the shape (tight) and CARRY light outward
(wide). Resolved toward shape - correctly - every conversion authored 2.0-4.0, and the light then stopped
just outside the art. Measured from the drawn silhouette: `cancellation` at spill 2.0 reached **1.0 px**
at an emitted level of 0.05, 2.0 px at 0.02, 3.0 px at the last quantised step; `bolt_impact` at spill
4.0 with hardness 0.5 reached 0.0 / 2.0 / 4.5 px. A tile is 32 px, so neither crossed a sixth of a tile -
which is exactly what "it punches a hole in the light layer instead of lighting its surroundings"
measures as.

The split: the tight field keeps the SHAPE, and a SECOND field baked from the same admitted pixels at a
wide sigma, dimmer, merged in underneath, carries the reach. The anchor for judging a value is the TILE,
not the art - to affect the things around it the light has to cross the 32 px boundary and fall on an
adjacent entity (a character silhouette is roughly 32-48 px). Aim for >= 0.05 out to about half a tile
and >= 0.02 out to about one tile, gone by a tile and a half. At 4 x `spill` (clamped 6-16 px)
`cancellation` went from 3.0 px of reach to **10.8 / 14.1 / 16.2 px** and `bolt_impact` from 4.5 px to
**19.1 / 24.2 / 27.7 px**; 6 x gives `cancellation` 17.1 / 21.5 / 24.1 px with the rune still crisp, 8 x
gives 22.5 / 28.6 / 32.4 px.

**Three storage findings that stay true:**

- **A quarter-resolution grid is free.** A wide gaussian holds essentially nothing above a quarter grid's
  Nyquist limit, so this is the same field sampled coarsely rather than a cheaper approximation. Against
  a full-resolution bake the quarter field is within **0.6% of peak** worst-case (a half costs 0.1%, an
  eighth 3.2%, a sixteenth 10.0% - a visible ripple in a smooth glow). Full resolution would have cost
  **13.61 MB** across the eleven conversions against **0.79 MB** - 2.2x the entire shape budget, for
  detail a blurred glow cannot carry. It must be drawn with smooth filtering, and packed with a gutter.
- **Normalising the atlas is essential.** Quantise the whole def window against its brightest bleed
  pixel - ONE divisor for the whole window, never per frame, or the per-frame mass curve is thrown away.
  Un-normalised the tail is simply lost: `cancellation`'s bleed peaks at 36/255 and **rounds to zero in 8
  bits by 32 px out**, which is exactly the reach being bought.
- **Screen being BOUNDED is why a bleed cannot wash out its own shape.** In a screen merge the wide field
  contributes exactly zero where the shape already reads full, so "underneath" is a description of the
  look rather than an ordering requirement - screen is commutative, and there is no draw-order bug
  available. On a max merge it shows only where it EXCEEDS the shape, i.e. outside it, so that branch is
  honest too. The same field added over an already-composited world is bounded by nothing and IS the
  featureless lobe the shaped light exists not to be. Same texture, opposite outcome - the difference is
  the blend, not the shape.

**Authoring notes, measured.** A wide bleed fills the shape's interior HOLES as well as reaching outward;
one isotropic blur cannot do one without the other. Suppressing it by the shape's own coverage was tried
and measured as nearly useless (`cancellation`'s contrast retention 42% -> 42%), because the holes are
exactly where the tight field is already zero - **do not re-propose it.** The art class this cannot serve
is the small SPARSE shape: `circle_illusion_mass`, a 71x69 speckled ring, dissolves into a blob at every
useful width and should disable the bleed outright. A solid or massed shape is safe - `cancellation`'s
rune stays crisp even at 6 x `spill`. Calibration for the contrast-retained measurement (median across
lit frames of how much of the shape's own interior contrast survives, over the frame's art silhouette):
`cancellation` reads about 65% at the default and looks perfect; a small sparse ring reads 33-57% and
looks wrong.

#### Three more findings worth keeping

**A derived light can INVENT a brightness dip the art does not have.** A frame with one bright highlight
over a dim body admits far fewer pixels than its neighbours and bakes dark, even though it emits as much
light as they do. Measured on `magic_protect`: its level runs 59, 141, 202, 89, 82, 74, **52**, 56, 74,
92, 126, 128, 107, 76 - a 5.6x collapse at frame 6 - while the art's own luminance across those frames is
flat to within 1.2x. A light that blinks against a steady sprite. **Before converting anything, plot the
per-frame level against the art's own per-frame luminance; they should track.** Compare the two CURVES,
not a single correlation number: a plain correlation over a whole sheet does not discriminate, because
every effect's tail frames fade on alpha while the level holds. Look for a LOCALISED collapse.

Related: the colour planes read the sheet's RAW rgb and fold alpha only into the brightness TEST, so art
that fades out by ALPHA keeps its level to the last frame - `circle_berserk` fades from alpha 218 to 47
over its last two frames while its level brightens 187 -> 218. A spell-side life fade covered this in
practice, which is why a raw level curve is not the curve a player sees.

**Rejected, so nobody re-proposes it:** normalising the bright-pixel threshold against a per-FRAME
contour instead of the frame's own peak. Measured, it flattens the emergent brightness curve
(`circle_berserk` 8x -> 4x) and moves the peak frame (`magic_protect` 11 -> 3) - it rescues only effects
that are on the keep-ellipse list for other reasons anyway.

**IS THE ART TALL? That is a second reason to convert, and a structure test cannot see it.** A derived
shape stands UPRIGHT where the art is; an ellipse lies FLAT on the ground. `fire_column_2` scored a clean
no on structure (a smooth featureless teardrop, IoU 0.84 at spill 2 rising to 0.98 at 9, no multi-lobe
frames) and was converted anyway. The decisive number is the light level ON THE ART'S OWN PIXELS, band by
band up its height - the light layer multiplies the world and the sprite is drawn into it, so a layer
that is bright at the base and black at the tip visibly amputates the top of the sprite. Measured on the
burn stage, art-luminance-weighted, in thirds of its 88 px height:

| | bottom third | middle | top third | top / bottom |
|---|---|---|---|---|
| the ellipse it authored | 0.697 | 0.509 | **0.016** | 0.02 |
| the derived shape | 0.534 | 0.519 | **0.202** | 0.38 |
| (the ART's own light, for scale) | 43.9% | 45.0% | 11.1% | - |

A tall conversion REDISTRIBUTES light rather than adding it, and the ground is where it comes from: along
the ground line at 0 / 16 / 32 / 48 px out, `0.799 0.513 0.286 0.147` on the ellipse against
`0.332 0.224 0.121 0.051` - 42% / 44% / 43% / 35% kept. A wider bleed buys some of it back without
costing any verticality, because it is anchored on the ART and stays upright.

### 11b. RETIRED - the per-effect settings that had been converted

Eleven effects had been converted when the implementation was removed. These are a **starting point for
re-authoring**, not a specification: they were tuned against a light pass that is being rebuilt, so
expect the intensities in particular to move.

| effect | spill | hardness | bright_share | bleed | intensity | note |
|---|---|---|---|---|---|---|
| `fireball_impact` | 4.0 | - | 0.45 | derived (16 capped) | - | the first conversion; 81 px widest frame against a 256 px ellipse |
| `energy_ball_2` | 2.0 | - | 0.45 | derived | - | re-tuned from 4.0; crisper, brighter, smaller atlas |
| `bolt_impact` | 4.0 | 0.5 | 0.45 | derived (16 capped) | 3.0 -> 2.0 | the widest art in the set; peak pins just over 1.1, so the surplus only broadened the skirt |
| `fire_aura_ring` | 3.0 | - | 0.45 | derived | 1.0 -> 2.0 | |
| `fire_explosion` | 4.0 | - | 0.45 | derived (16 capped) | 2.0 -> 2.2 | |
| `ripple_red` | 2.0 | 0.6 | 0.45 | derived | 1.35 -> 1.4 | |
| `armor_break_burst` | 2.0 | - | **0.15** | derived | 0.6 -> 1.2 | the 0.15 is load-bearing - see 11a |
| `circle_berserk` | 2.0 | - | 0.45 | derived | 1.83 -> 2.2 | its rising column is a deliberate unlit region |
| `circle_illusion_mass` | 2.0 | 0.6 | 0.45 | should be OFF | 0.55 -> 1.4 | a small sparse ring; the bleed dissolves it |
| `mass_illusion_movement` | 2.0 | - | 0.45 | derived | 0.55 -> 1.6 | plays only frames 0-11, a dimmer window than the def's median |
| `cancellation` | 2.0 | - | 0.45 | derived | 1.1 -> 1.8 | the calibration case for contrast-retained |

Between them they carried 24 spells: the fireball trio, the ten bolt/lightning spells, Meteor Strike
(both impact layers), Bloody Shock Wave, Armor Break, the two protection wards, Berserk, Illusion and
Mass Illusion, Illusion Movement and Mass Illusion-Movement, and Cancellation.

**`magic_protect` was measured and DECLINED AT ONE SETTING - the verdict is on the setting, not the
art.** Its shape is two clean donuts with a hole through the middle, which an ellipse cannot make. At
spill 3.0 / `bright_share` 0.45 it bakes at a median level of 85/255, shrinks 5.33x (a 320 px ellipse to
a 60 px shape - the largest in the catalogue, on a ward the player stands INSIDE), and carries the
invented dip described in 11a. But 0.45 is about the worst combination in the reasonable space for this
art: it admits only frame 6's sparse highlight, which is what MANUFACTURES the dip that then disqualifies
it. A lower `bright_share` that takes in the donut's body should be measured before this is treated as
settled. Note also that Absolute Magic Protection plays the sheet ONCE (frames 0-13, 70 ms each, no
stages, no repeat), so the dip is one blink per cast rather than a strobe.

**Two structural facts a re-implementation should not have to rediscover:**

- A derived shape is much SMALLER than the ellipse it replaces - `fireball_impact`'s widest frame is
  81 px against a 256 px ellipse, under a third of the lit width. The light gets tighter and more local;
  that is the trade.
- A derived shape is UPRIGHT where the art is, so on its own it leaves the ground under an airborne
  effect completely dark - `fireball_impact`'s peak frame sits 87 px up. Keeping a dimmed ground pool
  under it at 0.35 of the pool level fixed that, and measurement says it does NOT re-create
  bottom-heaviness on tall art (taking it away moved `fire_column_2`'s on-art bottom band by 0.035 and
  its top band by 0.000), because the shape already saturates the flame's base. What the pool owns is the
  GROUND: 55% of the light at the flame's foot and effectively all of it a tile out. If that share is
  ever derived rather than fixed, the quantity that predicts it is the shape's footprint against the
  authored ellipse's - a 40 px wide shape cannot light a 224 px wide floor at any height - and NOT the
  art's height, which is the axis that looks relevant and is not.
