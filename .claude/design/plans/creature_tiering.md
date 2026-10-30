# Creature tiering by threat (HB-0778)

How wild creatures get their hit ratio, dodge and experience: one formula over their HP and damage, so a change to a
creature's stats is re-tiered by re-running a script rather than by hand. User rulings, 2026-10-29.

The generator is `src/tools/scripts/gen_creature_tier_migration.py`. Every number below is a named setting at its top.

## Contents
1. The rulings
2. The formula
3. Which creatures, which targets
4. Tweak and re-run
5. What it does not cover yet

## 1. The rulings

- Hit ratio and dodge are relative to HP and damage; experience is judged against that same threat ("I would score by
  threat score based on hp, damage, then score by how much exp it offers relative to the health and damage").
- At 0%-10% mastery a slime is hit 50%-75%. That fixes the player's base hit ratio at 20 and the slime's dodge at 20.
- Demon, tigerworm, liche and creatures around them are end-game. Abaddon is the end-game boss: a team fight, but
  hittable ("reduce his dodge down some how closer to 212 ... we want to stick with formula's").
- The liche and the creatures above it get more dodge ("increase liche and up dodge if possible"), and the liche more
  health.
- A creature's spells stay explicit in its entity script, never the 1999 per-magic-level fallback lists ("being
  explicit on actions an entity can take, is the better approach"). Creature spell damage never scales; a stronger
  spell is an override in the creature's script, or a creature_spell table that references a real spell.
- A spell's damage is counted as additional damage in the threat; it is not added to the creature's melee damage.
- Experience is fair at 1.0; higher mid-game pays 1.125, bosses 1.25 ("We want everything as close to 1.0 as
  possible"). The starter area drops to 1.0 too, for "more of an effort feel".

## 2. The formula

```
average melee = (damage_min + damage_max) / 2
average spell = average of the strongest damaging spell its script lists (the spell's base range; 0 if none)
threat        = sqrt( hp_max x (average melee + average spell) )

dodge  = log curve through the anchors   slime -> 20,  liche -> 110,  abaddon -> 212
         between two anchors (T0 -> V0, T1 -> V1):  dodge = V0 x (V1 / V0) ^ ( ln(threat / T0) / ln(T1 / T0) )
hit    = the same curve with the anchors   slime -> 30,  abaddon -> 1600

reward = (experience_min / threat) / EXP_PER_THREAT          EXP_PER_THREAT = 1.009 (the 2026-10-29 median)
experience_min and experience_max are scaled together so reward lands on the creature's target.
```

The anchors are creatures, so a change to the slime, the liche or Abaddon moves the whole curve. `EXP_PER_THREAT` is
fixed, not re-measured, so a re-run after the migration proposes the same experience.

The player side, already live:

```
player hit ratio = combat.hit.base_hit_ratio (20) + weapon mastery % + max(0, DEX - 50) + gear hit-ratio bonus
hit chance       = hit ratio / dodge x 50%, held to 15%-99%
```

## 3. Which creatures, which targets

- Tiered: wild creatures. Left alone: NPCs (interactable or invulnerable), faction structures and guards (`_aresden`,
  `_elvine`, guard_neutral), dummies, crops and the mana stone.
- Boss, reward 1.25: a script with `boss_mode = true` (demon, fire wyvern, hellclaw, liche, tigerworm, wyvern), plus
  Abaddon (`EXTRA_BOSSES`, no script yet).
- Higher mid-game, reward 1.125: threat at or above the top fifth of the slime -> liche curve (threat 171 today, from
  the cyclops and ogre up), bosses excepted. End-game creatures that are not bosses fall here too.
- Everything else: reward 1.0.
- Authored stat changes: liche hp_max 2250 (hp_min scaled with it).

## 4. Tweak and re-run

1. Change a setting at the top of the script (an anchor, a reward target, an override).
2. `python src/tools/scripts/gen_creature_tier_migration.py` prints every creature: threat, HP, dodge, hit ratio,
   reward and experience, old -> new. Read-only.
3. `--out stage/server/db/world/data/NNNN_creature_tiers.sql` writes the next data migration (the next unused NNNN;
   it refuses an existing file). Migrations are append-only, so a tweak is always a new file.
4. Review, boot DEV (the migration applies), hand-test.

## 4a. The levelling curve (fitted to target hours)

User, 2026-10-29: about 60 hours in all, 1-20 about 2 hours, "focusing more on slightly shorter mid-game" (an earlier
pass asked 120-160 "closer to 36 hours" with quests and boosts to come). A plain power curve cannot shorten the
mid-game alone, so the curve gained `experience.growth`: need(L) = base x L^exponent x curve_factor x e^(growth x L).
`base` 27.695, `exponent` 1.15, `growth` 0.009 (worldserver.json) fit 2 / 12 / 14 / 32 h to 2.0 / 11.1 / 15.0 / 30.9 h
(59 h in all, 1,963,882 experience from 1 to 160), grinding alone with no quests or boosts. Experience resets each
level (the overflow carries). Fitted with `.claude/scratch/pm/level_sim.py` and `fit_curve.py`. The simulation's assumptions: a melee build (2 STR + 1 DEX a level), mastery 100%
near level 90, the best full-swing weapon, 6 s between kills, 90 s to rest a full HP bar, no potions, and only targets
that cost at most half the HP per kill. Its finding: experience per second is best on weak creatures (the orc mage
from about level 28 on), because experience follows threat while kill time follows HP. If experience moves to kill
effort, refit the curve.

## 5. What it does not cover yet

- Creature spell damage overrides. End-game spells are weaker than the creatures' melee (a fire wyvern casts 16-33
  against a 20-360 bite). The override goes in the creature's script beside the spell it lists; the end-game
  creatures' threat rises once it lands, so re-run then.
- A spell counts as ONE hit of its strongest damage outcome's base range: strike count (ice strike has 21, energy
  strike 8), chance and bonus are not counted yet.
- Abaddon's script and spells (1999: Earth Shock Wave, Meteor Strike).
- Creature attack and movement speed are not tiered.
