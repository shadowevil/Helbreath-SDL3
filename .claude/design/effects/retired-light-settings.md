# RETIRED: the per-effect light settings that had been converted (section 11b)

_Split out of `.claude/design/effects.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like ".claude/design/effects.md 10c" still resolves - here. Index: `.claude/design/effects.md`._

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
