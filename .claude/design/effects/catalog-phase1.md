# effects catalog, phase 1: EFFECT / EFFECT2 / EFFECT3 (section 5)

_Split out of `.claude/design/effects.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like ".claude/design/effects.md 10c" still resolves - here. Index: `.claude/design/effects.md`._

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
