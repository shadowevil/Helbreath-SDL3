# effects catalog, phase 2 batch 1: effect4, effect6, Effect7, Effect8 (section 5b)

_Split out of `.claude/design/effects.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like ".claude/design/effects.md 10c" still resolves - here. Index: `.claude/design/effects.md`._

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
