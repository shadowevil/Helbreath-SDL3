# leveling + experience system (PLAN, 2026-06-24, user-directed)

_A design plan, not yet implemented. When this lands or evolves, update it here and add a one-line
pointer from `docs/decisions.md`. Death/level-loss is deliberately out of scope for the first pass._

The plan for player leveling: the experience curve, how progress is stored, the world-server config
knobs that tune leveling speed, and how a kill grants experience from the dying creature's stats.

## summary

Port the spirit of the original's leveling but **replace its primitive curve with a smooth, tunable
one**, store progress **per level** (reset on level-up) instead of cumulatively, and grant kill
experience **computed from the dying creature's rolled stats** at the moment it dies. Two
independent `worldserver.json` multipliers - one on the requirement, one on the reward - plus the
level cap and the curve exponent, make the whole thing tunable without a rebuild. Numbers start as
documented placeholders and get calibrated against the real spawns we already have.

## what the original does (reference, not contract here)

The 1999 server defines experience-per-level by a recursive formula and materialises it into a table
at boot:

```
// HGServer/Game.cpp:23889 - the curve
iGetLevelExp(L) = iGetLevelExp(L-1) + L * (50 + L * (L/17) * (L/17));   // L/17 is INTEGER division

// HGServer/Game.cpp:786 - boot-time materialisation
for (i ...) m_iLevelExpTable[i] = iGetLevelExp(i);
// runtime lookups hit m_iLevelExpTable[...] (cumulative thresholds), never the recursion
```

It stores **cumulative** experience (`m_iExp`, a 32-bit `DWORD`) plus the level, and levels up when
the cumulative total crosses the next cumulative threshold.

Two problems make the curve "primitive": for levels 1-16 the `(L/17)` integer term is 0, so the
bracket is just `50 * L` (a flat linear ramp with no acceleration), and from 17 on it rises in
visible **steps** every 17 levels; the late game is roughly quartic (`~L^4`) on arbitrary constants
(50, 17). Per user direction, the curve is treated as **reference, not contract** - we replace it.
(The level-up loop behaviour and the "level is stored, not guessed" idea are kept.)

## decisions

### 1. curve: a smooth power curve

Per-level requirement (the experience to advance one level while at level `L`):

```
bracket(L) = round( base * pow(L, exp_exponent) * exp_curve_factor )
```

- A power curve is smooth (no steps, no flat early region) and its *relative* cost self-softens:
  early levels cost much more than the one before (a satisfying ramp when L is small), high levels
  only a hair more each (steady absolute growth, never an impossible exponential wall).
- `exp_exponent` is the single shape/steepness knob. Starting value **2.5** (between quadratic and
  cubic; gentler than the original's ~quartic endgame, steepen later if we want more grind).
- `base` is a code-side design constant; `exp_curve_factor = 1.0` means "the designed curve".
- This is a **deliberate deviation** from the original curve (and from the integer-division quirk) -
  record it in the quirks/deviations ledger with a pointer to this plan.

### 2. storage: per-level (reset), not cumulative

Persist **`(level, exp_into_level)`**: the level is authoritative, `exp_into_level` is the absolute
experience earned *into the current level* (0 .. bracket(level)-1). On level-up, subtract the
bracket and advance; the remainder carries.

- Why: changing `exp_curve_factor` can never retroactively re-level the whole population - at worst
  it nudges the current progress bar. At `1.0` the leveling feel is identical to cumulative storage
  (you cross at the same thresholds); only what is stored changes.
- Nuance: lowering `exp_curve_factor` can *bump* a character up a level if their `exp_into_level`
  now exceeds the smaller bracket (just re-run the level-up check). It never de-levels and never
  mass-relevels. Raising it only slows the current bar.

### 3. the two tuning factors (and the other config)

All in `worldserver.json`; both factors default to `1.0` = the designed curve / original reward.

| key | type | default | what it scales |
|---|---|---|---|
| `max_level` | int | 140 | the cap; the curve table is built `[0 .. max_level+1]` |
| `exp_exponent` | float | 2.5 | curve shape/steepness |
| `exp_curve_factor` | float | 1.0 | the **requirement** (the limit) - baked into the table |
| `exp_gained_factor` | float | 1.0 | the **reward** (the speed) - applied to exp granted per kill |

- `exp_curve_factor` multiplies the limit: higher = bigger requirement = slower. Baked into the
  table at boot, so everything derived from it (next-level threshold, any future death-loss computed
  as a fraction of a bracket, special thresholds) stays consistent.
- `exp_gained_factor` multiplies the reward: higher = more per kill = faster. Applied at the grant
  site; never touches the table.
- Net leveling speed is proportional to `exp_gained_factor / exp_curve_factor`. They can **compound**
  (curve 0.5 + gained 2.0 = ~4x faster) or **cancel** (curve 2.0 + gained 2.0 = original grind,
  every number on screen doubled) - cancellation is a feature: it scales the *economy* independently
  of the *grind*, giving the reward factor more resolution.
- Safety to change on a **live** server: `exp_gained_factor` is fully safe (future awards only).
  `exp_curve_factor` is largely safe thanks to per-level storage (only shifts the current bar; can
  bump near-level characters up; never de-levels) - but treat it as a world-setup knob by default.

### 4. kill reward: experience from the dying creature's stats

Reuse the existing `creatures` columns `experience_min` / `experience_max` (the roll range = the
creature's stat-roll extremes). Compute the award **at kill time, from that instance's actual rolled
stats** (not at spawn - no reason to compute/store a value for thousands of creatures when almost
none of them die):

```
avg_dps      = damage * (1 + base_crit_chance * (base_crit_damage - 1))   // crits folded into DPS
combat_value = effective_hp(hp, defense) * avg_dps                        // toughness x threat
award        = round( map(combat_value -> [experience_min, experience_max]) * exp_gained_factor )
award        = max(award, 1)                                              // never round a kill to 0
```

A tougher-rolled instance genuinely pays more (its `combat_value` lands higher in its own
`[min, max]` band). `gold_min` / `gold_max` stay in the schema but are granted as **0** for now - no
item/economy system yet.

### 5. modernisation

- Build the curve table **iteratively** at world-server boot (not recursively), to `max_level + 1`.
- Use **64-bit** table values: the original's 32-bit `DWORD` overflows somewhere past ~level 130
  once a factor is applied; per-level brackets at 140 are already in the millions.
- The pure curve function lives in `shared/` so the client can reuse it for the experience bar; the
  table precompute, config, level-up loop and reward live server-side.

## pacing + calibration

- Reference: the original took ~48h of non-stop play to max (with quests and gear, which we do not
  have yet); an average player far longer. This is a north star, not a number we can hit precisely
  yet - time = `total_exp / (mob_exp * kill_rate)`, and `mob_exp` (from stats) plus the kill rate are
  only knowable by measuring.
- Target feel (user): levels 1-20 total ~100-200 kills (~5-10/level, a brisk on-ramp - early mobs
  die in seconds), climbing to ~1k kills per level by mid-game, steep from there. Grind-forward by
  design (Korean-MMO lineage); the mass-kill loop is the spine of progression, not a rough edge.
- Tension to resolve empirically: ~1k/level at mid plus a steep climb overshoots the 48h vibe if it
  keeps accelerating. The power curve avoids a true exponential wall; the call is to **lock the
  early/mid feel** (where players live) and let `exp_exponent` decide how brutal the endgame gets.
- We already have real, killable spawns that reflect their stats. **Plan:** ship with placeholder
  `base` + mob coefficient, grind real spawns at a few levels, then tune `base` / `exp_exponent` /
  the factors so 1-20 ~= 100-200 total and mid ~= ~1k/level, and sanity-check the endgame total.
- When quests/gear (accelerators) arrive and shorten the grind, pull `exp_curve_factor` down to hold
  the line - no re-architecting.

## scope

**This pass:**
- (a) the power curve + boot-time 64-bit table + the four `worldserver.json` settings + the
  `(level, exp_into_level)` persistence + the level-up loop (advance one or more levels, clamp at
  `max_level`).
- (b) the kill-reward path: compute experience from the dying instance's stats, apply
  `exp_gained_factor`, clamp >= 1; gold granted as 0.

**Deferred (later, for rebalancing):**
- Death de-level + protections. Mechanism (with per-level storage): subtract the loss; while
  negative and above the floor, `level--` and add back the lower level's bracket. Define the loss as
  a **fraction of the current bracket** (so it scales with `exp_curve_factor`), a level floor, and
  the original's low-level / zone protections.

**Open - confirm scope before building (a):**
- Level-up **rewards**. The loop advances the level number; what the player *gains* per level (stat
  points to allocate, automatic HP/MP pool increases) is an adjacent system. The original granted
  stat points + vital gains on level-up. Decide whether that rides along in pass (a) or is its own
  step. (Vitals are already derived from stats via `combat_config`, so granting stat points feeds
  them indirectly.)

## to calibrate (placeholders until measured)

- `base` (curve scale) and the `combat_value -> experience` coefficient - set together against the
  first representative spawns to hit the kills-per-level target.
- final `exp_exponent` (start 2.5).
- the endgame total vs the 48h reference.

## implementation steps (suggested order)

1. `shared/`: the pure `level_bracket(L, base, exponent, curve_factor)` (or the cumulative form the
   bar needs) + a small `level_table` that precomputes brackets/cumulative to `max_level + 1` in
   64-bit.
2. world server: load `max_level`, `exp_exponent`, `exp_curve_factor`, `exp_gained_factor` from
   `worldserver.json`; build the table at boot; log the curve at a few milestone levels for review.
3. persistence: `(level, exp_into_level)` columns on the character record; load/save with position.
4. level-up loop + the protocol/notify so the client shows the level and the bar.
5. kill reward: at creature death, compute `combat_value` from the instance stats, map to its
   `[experience_min, experience_max]`, apply `exp_gained_factor`, clamp >= 1, grant + run the
   level-up loop; gold granted as 0.
6. calibration pass against real spawns; tune the placeholders.
