# outcome vocabulary - what a spell or an item DOES when it resolves

> **Evidence document.** The PLAN is `.claude/design/plans/spells.md` - intent, the settled
> decisions, the phases and the blockers. Read that first; this file is the outcome vocabulary, status_effects and the shared-with-items argument.
> Where the plan disagrees with anything here, the plan wins: it carries the user's
> decisions and is later.


Status: **DESIGN REVIEW / PROPOSAL**, 2026-09-04. Nothing here is built. No code was written for it.

_KEPT WHOLE (documentation_standards sect. 6). This file is one continuous argument: the naming
decision in sect. 1 determines the schema in sect. 4, which determines the validation answer in
sect. 5, which determines the status_effects design in sect. 7. Splitting it would mean three files open
for every question. Re-assess if the vocabulary table (sect. 3) grows past the ~30 kinds the 1999
source actually had._

**Scope boundary.** This document answers *what happens when a spell or an item resolves*. It does
NOT cover how a cast is requested, validated, refused, timed, or broadcast, and it does not define
the `spells` table - that is [`.claude/design/plans/spell_system.md`](spell_system.md) (the CAST PIPELINE),
written in parallel. Where the two meet, this file names the seam and stops. It also does not touch
`effects.json` / `spells.json`, which are the VISUAL layer
([`.claude/design/effects.md`](../effects.md), [`.claude/design/effects/schema.md`](../effects/schema.md)).

**`.claude/design/plans/spell_decisions.md` outranks this file.** (That file is no longer in the repo; the
decisions it carried live in [`spells.md`](spells.md) sect. 4, which outranks this file in its place.) Those are the user's
own decisions, taken after this review was dispatched. This document has been reconciled with them
(the `internal_name` convention in sect. 4, the cache shape in sect. 10 q.10); the one place they
collide is the home of damage / hit count / area, called out in sect. 4 and open question 11.

---

> **SUPERSEDED IN PLACES - 2026-09-05.** The analysis holds; several CONCLUSIONS were overturned by
> `spells.md` sect. 4, which is canonical and later. In short: the tables are `spell_outcome_sets` /
> `spell_outcomes` and are **spell-scoped**, not shared with items - `item_effects` (migration 0026)
> is untouched, on the grounds of sect. 2's own strongest objection, that the item path is shipped.
> The enum VALUES stay identical across both vocabularies so a later merge is a rename. Magnitudes
> are `min`/`max`/`bonus`, not dice. A timed state is a `status_effect`. `satiate_hunger` is dropped
> from the spell enum - no spell feeds you - leaving eleven kinds.

## 0. The recommendations, up front

1. **Call it an OUTCOME, never an effect.** `outcome_kind` is the enum, `spell_outcomes` is the table, an
   `outcome_set` is the ordered list a source resolves. "Effect" stays reserved, permanently, for the
   visual layer. See sect. 1.
2. **One shared vocabulary for items AND spells, not a `spell_effects` silo.** Fold the existing
   `item_effect` enum into it rather than growing a second list beside it. The 1999 game ran the two
   lists in parallel and had to bridge them with a hack; we have the chance not to. See sect. 2.
3. **One `spell_outcomes` table with NAMED, TYPED, nullable columns** - not `value1..valueN`, and not a
   table per kind. Foreign keys are already enforced (`src/shared/db/database.cpp:422`), so a bad
   reference is caught by SQLite at seed time; a boot-time validator catches the rest. See sect. 5.
4. **Item creation is an outcome kind with a real `item_id` foreign key**, a quantity, a destination,
   and a weighted pick-one group for "Meat or Bread". Create Food becomes two data rows and no code.
   See sect. 6.
5. **Status effects (poison / frozen / burning / paralysis) need a new server-side system.** There is
   none today - confirmed. The state lives on the server session/npc, ticks in the world loop, is
   NOT persisted (matching the original), and reaches the client as an explicit list it only draws.
   See sect. 7.
6. **Extract a single `apply_health_delta` before any of this lands.** Damage is currently applied
   inline at three separate sites with no shared entry point. Poison must not get a fourth. See
   sect. 8.

---

## 1. The naming collision, settled

This project already has two things called "effect" and the user's request would make a third. Both
existing ones are real and verified:

| what | where | what the word means there |
|---|---|---|
| `effects.json`, `fx.*`, `effect_player` | `.claude/design/effects/schema.md`; `src/client/effect_player.h`, `src/client/spell_player.h` | **VISUAL ONLY.** A baked sprite sheet plus composed choreography: motion primitives (`travel`, `at_target`, `follow`), `projectile`/`burst`/`overhead`/`ground`/`aura`, blend modes, `frame_ms` matched to the 1999 client's `m_dwFrameTime`. Contains no gameplay outcome at all. |
| `item_effect` | `src/shared/game/item.h:115`; `item_effects` table, `stage/server/db/world/0026_item_effects.sql` | **GAMEPLAY OUTCOME.** Exactly three values: `none`, `heal`, `satiate_hunger`. This is the entire outcome vocabulary in the codebase today. |

Two different axes cannot share a word. A column called `effect_id` on a row that also has a
`display` reference is unreadable six months from now, and the failure is silent - the reader picks
the wrong meaning and writes correct-looking code against it.

### The proposal

| term | axis | means | never means |
|---|---|---|---|
| **effect** / `fx.*` | visual | how something LOOKS and MOVES: sheets, phases, blend, timing. Unchanged; `effects.json` and `.claude/design/effects.md` keep every existing name and section number. | anything that changes an entity's state |
| **outcome** | gameplay | what a resolved source DOES: damage, heal, apply a status effect, create an item, summon, teleport. `outcome_kind` enum, `spell_outcomes` rows, `outcome_set` lists. | anything about appearance |
| **status effect** | gameplay, entity state | a TIMED state on one entity that an outcome put there: poisoned, frozen, burning, paralyzed, hasted. `status_effect_kind` enum, `status_effects` catalog, `active_status` runtime. | a one-shot outcome (that is just an outcome) |

Three words, three jobs, no overlap. The test a reader applies: *does it change how something looks?*
-> effect. *Does it change what something is?* -> outcome. *Does it change what something is, for a
while?* -> status effect.

### Why not rename the visual layer instead

Renaming `effects.json` -> `visuals.json` was considered and rejected. `.claude/design/effects.md` is an
index whose section numbers are cited from source comments (`.claude/design/effects.md 10c`), the catalog
covers ~135 sprites across 17 paks all named `effect.*`, and `documentation_standards.md` sect. 5
warns explicitly that renaming breaks every existing citation. The visual layer is also the one that
is BUILT; the gameplay layer is three enum values deep. **Rename the cheap side.**

### The cost of the rename this proposes

`item_effect` -> `outcome_kind` is not free, but it is small and it will never be smaller:

- `src/shared/game/item.h:106-119` - `effect_trigger` and `item_effect`. The trigger stays (it is a
  property of the SOURCE, correctly - see `0026_item_effects.sql`); `item_effect` becomes
  `outcome_kind`.
- `stage/server/db/world/` - one new migration. `item_effects` (2 rows) becomes `spell_outcomes` /
  `outcome_kinds`; `items.effect_id/effect_value1/effect_value2` become an `outcome_set_id`.
  Migrations are append-only, so 0026 and 0035 stay on disk untouched.
- Localization keys `effect.heal.description` / `effect.satiate_hunger.description` (unified
  `localization` table) become `outcome.*` - two rows.
- Cache resources `item_effects` and `loc_effect` (`.claude/design/plans/partial/cache-system.md` sect. "what we
  send") get renamed, which forces one cache resync. That is a hash mismatch, which the cache
  handshake already handles by design.
- `src/server/item_service.h:63` `effect_definition`, `src/server/world_runtime.cpp:2184`
  `apply_item_effect`, `src/client/inventory_panel.h:33`.

Six touch points, two data rows. Do it now or pay for it against thirty rows later.

---

## 2. Shared vocabulary, or a spell-specific one? RECOMMENDATION: shared

**Recommendation: ONE outcome vocabulary, consumed by spells, items, and anything else that
resolves. Fold the existing `item_effect` into it. Do not build `spell_effects` beside it.**

### The case for shared

A potion that heals and a spell that heals are the same outcome from two sources. The only thing
that differs is what caused it, who paid for it, and what it looked like - and all three of those
already live on the SOURCE, not the outcome:

- The trigger lives on the item (`effect_trigger`, `items.effect_type`) - and
  `0026_item_effects.sql` states the reason in its own comment: *"the same effect can fire
  differently per item"*. The identical argument applies one level up: the same outcome resolves
  from a spell, a potion and a trap.
- The cooldown lives on the effect, not the item (`item_effects.cooldown_ms`), *"so the same effect
  shared by a potion and a ring shares one cooldown"* - already a cross-source concept in the
  shipped design.
- The visual lives in `fx.*` and is referenced by the source, not the outcome.

Every argument the project already made for one item-effect catalog is the argument for one outcome
catalog.

### The 1999 source is the evidence, and it argues the same way

The original built exactly the silo this review is being asked to avoid, and it cost:

- `working/reference/original/HGServer/Magic.h:14-47` - `DEF_MAGICTYPE_*`, 27 spell outcome types.
- `working/reference/original/HGServer/Item.h:46-79` - `DEF_ITEMEFFECTTYPE_*`, 30 item outcome types, a
  **completely separate** enum with its own dispatch switch.

The two lists overlap on the obvious things - HP restore is `DEF_MAGICTYPE_HPUP_SPOT` (2) on one side
and `DEF_ITEMEFFECTTYPE_HP` (4) on the other, with two separate implementations. And when the
designers wanted a scroll that cast a spell, they could not express it: they added
`DEF_ITEMEFFECTTYPE_MAGIC` (11), an item outcome whose whole job is to jump into the *other*
vocabulary (`working/reference/original/HGServer/Game.cpp:27868`). That is a bridge built because the two
lists were separate, and it is the exact shape a `spell_effects` silo would force us to build again.

Worse, the two vocabularies then drifted in ways that are pure duplication: poison cure exists as a
spell (`DEF_MAGICTYPE_POISON` with `value4 = 0`, `Game.cpp:19878`) AND as a potion side effect
(`Game.cpp:27817`) AND as `DEF_ITEMEFFECTTYPE_WARM` for the freeze equivalent - three code paths for
"remove a status effect".

### The case against shared, stated fairly

1. **Some spell_outcomes only make sense from one source.** `create_item` from a potion is odd; `equip` is
   meaningless from a spell. True - but this is a CONTENT question (nobody authors that row), not a
   schema question, and a silo does not prevent nonsense rows either.
2. **A shared table couples two release cadences.** A spell change could force an item-cache resync.
   Real, and the answer is that the cache is already per-resource hashed
   (`.claude/design/plans/partial/cache-system.md`) - `spell_outcomes` is one resource, resent only when it changes.
3. **The item path is BUILT and working.** Touching it risks a regression in a shipped feature.
   Real, and it is the strongest objection. Mitigation: the fold is a rename plus a table shape
   change with two data rows behind it, and the existing `heal` / `satiate_hunger` behaviour is
   preserved byte-for-byte in the new kinds.

None of these outweighs the duplication the original demonstrates. **Recommend shared.**

### What shared buys immediately

Create Food's "make an item" becomes available to a potion, a scroll, an NPC reward and a creature
drop for free - which is precisely the user's "dynamic, not one spell that does one hard-coded
thing", generalised one level further than asked.

---

## 3. (A) The outcome vocabulary the 1999 game actually had

Source of truth: `working/reference/original/HGServer/Magic.h` (the type list),
`working/reference/original/Files/GameConfigs/Magic.cfg` (the 60 authored spells and their parameters), and
the dispatch switch in `working/reference/original/HGServer/Game.cpp` (~17760-20050).

**The parameter convention, which every row below uses.** A spell row in `Magic.cfg` carries
`m_sValue1..m_sValue12` plus `m_dwLastTime` (`Magic.h:60-61`). The convention the code applies:

- `value2` / `value3` = area radius in X / Y tiles.
- `value4, value5, value6` = the PRIMARY magnitude triple, always rolled as `dice(v4, v5) + v6`
  (`Game.cpp:28165` for damage; `29592` heal; `29632` SP drain; `29671` SP restore - the same three
  lines four times).
- `value7, value8, value9` = the SECONDARY triple, used for the splash ring around an area spell's
  centre.
- `value10, value11, value12` = kind-specific extras (freeze duration, dynamic-object id, wall vs
  field shape, wall length).
- `m_dwLastTime` = duration in SECONDS for anything timed; `0` for instant.
- **`value4` doubles as a MODE SELECTOR for every non-damage kind** - and this is the design fault
  sect. 5 exists to avoid.

### The outcome kinds

| # | 1999 type | what it did | parameters | duration | how it ended |
|---|---|---|---|---|---|
| 1 | `DAMAGE_SPOT` | damage one target on a tile | `dice(v4,v5)+v6`, magic attribute | instant | - |
| 3 | `DAMAGE_AREA` | full damage at centre, secondary triple to everything in the `v2`x`v3` box | two triples + radius | instant | - |
| 19 | `DAMAGE_LINEAR` | damage along a line from the caster | as above | instant | - |
| 21 | `DAMAGE_AREA_NOSPOT` | area damage with NO centre bonus (Meteor Strike, Mass Magic Missile) | secondary triple only | instant | - |
| 25 | `..._NOSPOT_SPDOWN` | area damage + stamina drain (Earthworm Strike) | two triples | instant | - |
| 28 | `DAMAGE_AREA_ARMOR_BREAK` | area damage that also wears armor (Armor Break) | two triples | instant | - |
| 30 | `DAMAGE_LINEAR_SPDOWN` | line damage + stamina drain (Earth Shock Wave) | two triples | instant | - |
| 23 | `ICE` | area damage AND applies the frozen status effect (`Game.cpp:19997`) | triple + `v10` freeze seconds | status effect: `v10` s | delay event |
| 26 | `ICE_LINEAR` | the same along a line (Blizzard) | as above | as above | delay event |
| 2 | `HPUP_SPOT` | heal one target, `dice(v4,v5)+v6`, clamped to max, never below 1 | triple | instant | - |
| 6/7 | `SPUP_SPOT` / `SPUP_AREA` | restore stamina, same roll (`Game.cpp:29662`) | triple | instant | - |
| 4/5 | `SPDOWN_SPOT` / `SPDOWN_AREA` | drain stamina, same roll. **`SPDOWN_SPOT` is an empty case in this build** (`Game.cpp:17847`) | triple | instant | - |
| 17 | `POISON` | `v4=1` applies poisoned at level `v5`; `v4=0` CURES it | poison level | until resisted off | see below |
| 12 | `HOLDOBJECT` | Hold Person (`v4=1`) / Paralyze (`v4=2`). Blocks the victim's MOVEMENT (`Game.cpp:1344`); for an NPC it also blocks moving AND casting (`10282`, `10512`) | `v4` = variant | `lastTime` s | delay event |
| 13 | `INVISIBILITY` | Invisibility (`v4=1`) / Detect Invisibility (`v4=2`); drops the caster from every target list | `v4` | `lastTime` s | delay event, or broken by acting |
| 11 | `PROTECT` | one of five protections chosen by `v4`: 1 from-arrow, 2 from-magic, 3 defense shield, 4 great defense shield, 5 absolute magic protection | `v4` | `lastTime` s | delay event |
| 18 | `BERSERK` | sets the berserk flag + aura, and **DOUBLES physical attack power** (`Game.cpp:53947`, found 2026-09-08 - see sect. 10) | `v4=1` is an ON FLAG, not a magnitude | `lastTime` s | delay event |
| 45 | `HASTE` | sets the haste flag + aura (`Game.cpp:17779`) | `v4` | `lastTime` s | delay event |
| 16 | `CONFUSE` | four variants by `v4`: 1 scramble the victim's chat, 2 confusion, 3 illusion, 4 illusion-movement. Chat scrambling is read at `Game.cpp:9730` (2-in-3 chance per message) | `v4` + radius | `lastTime` s | delay event |
| 20 | `POLYMORPH` | swaps the victim's `m_sType` for `v4`; restore stores the original type | `v4` = target type | `lastTime` s | delay event restores `m_sOriginalType` |
| 31 | `INHIBITION` | blocks the victim from casting; refused if the target has protection 5 | - | `lastTime` s | delay event |
| 29 | `CANCELLATION` | strips EVERY timed status effect off one target in one call (`Game.cpp:17901`) - eight flag clears plus seven delay-event re-registrations | - | instant | - |
| 8 | `TELEPORT` | `v4=1` = Recall: send the caster to their home point. Only self is implemented | `v4` | instant | - |
| 9 | `SUMMON` | creates an NPC that follows the caster. The species is chosen by the caster's Magery: `dice(1, magery/10)` floored at `magery/20`, indexed into a hard-coded ten-name ladder (Slime..Cyclops). `v4 != 0` names a fixed species instead. Capped at `magery/20` concurrent followers; refused in a fight zone | `v4` | until killed | death |
| 10 | `CREATE` | **Create Food.** `v4=1` -> `dice(1,2)` picks "Meat" or "Baguette", the item is built by NAME and dropped on the GROUND at the target tile. Refused on a non-walkable tile | `v4` = which recipe | permanent item | picked up / despawn |
| 14 | `CREATE_DYNAMIC` | places a persistent tile hazard: Fire Wall, Fire Field, Poison Cloud, Spike Field, Ice Storm. `v10` = which dynamic object, `v11` = 1 wall / 2 field, `v12` = length or half-extent, `lastTime` = seconds it persists. Refused inside the two towns and two farms outside crusade mode | `v10/v11/v12` | `lastTime` s | the object list expires it |
| 15 | `POSSESSION` | telekinesis: pick up a ground item at range into the caster's bag | - | instant | - |
| 32 | `RESURRECTION` | raise a dead PLAYER to half of max HP. Personal 10-minute cooldown via `m_iSpecialAbilityTime`; never works on an NPC | - | instant | - |
| 33 | `SCAN` | prints the target's name / HP / MP to the caster's chat | - | instant | - |

Types 24 and 27 are absent from `Magic.h` - gaps in the original's numbering, not missing behaviour.

### Poison, in detail (it is the model for every damage-over-time)

- **Applied:** `Game.cpp:19851` - sets `m_bIsPoisoned = true`, `m_iPoisonLevel = value5`,
  `m_dwPoisonTime = now`, and raises the poison aura bit.
- **Resisted:** two independent gates - a magic-resistance roll, then a poison-resistance roll
  (`bCheckResistingPoisonSuccess`, keyed on skill 23 plus item PR).
- **Ticks:** every **12000 ms** (`DEF_POISONTIME`, `Game.h:67`), swept in the main loop at
  `Game.cpp:3882`.
- **Per tick:** `dice(1, poison_level)` damage, and **the victim is floored at 1 HP - poison never
  kills** (`Game.cpp:33121`). Our own `.claude/design/combat_design.md` sect. 6 already carries this rule
  forward for no-damage zones.
- **Ends:** each tick rolls a fresh escape chance (poison resistance minus 10, minimum 10%,
  `Game.cpp:33127`); a Cure spell (`POISON` with `v4=0`); a revitalizing potion
  (`Game.cpp:27817`); Cancellation; or logout.
- **Stacking:** it does not. A second poison overwrites `m_iPoisonLevel` and resets the clock. Every
  other status effect uses the opposite rule - `if (status != 0) goto MAGIC_NOEFFECT`, i.e. a second
  application while one is active is simply REFUSED (`Game.cpp:19327`, `19409`, `19456`, `19910`).
  Both rules are needed; sect. 7 makes it a per-status effect column.

### Where status effects LIVED, and how they were broadcast

- Server truth: `char m_cMagicEffectStatus[DEF_MAXMAGICEFFECTS]` on both `CClient`
  (`Client.h:185`) and `CNpc` (`Npc.h:111`) - a 100-byte array indexed by the magic TYPE, holding
  that status effect's variant value.
- Expiry: one shared `CDelayEvent` list (`DelayEvent.h`), type `DEF_DELAYEVENTTYPE_MAGICRELEASE`,
  handled at `Game.cpp:30228`. Registering a new one for the same (target, type) first removes any
  existing one - that is how refresh worked.
- To the client: **not the array**. The server maintained a separate `int m_iStatus` bitfield per
  object and broadcast it with the object. The bits, from the `Set*Flag` family at
  `Game.cpp:45185-45490`: `0x10` invisible, `0x20` berserk, `0x40` frozen, `0x80` poisoned,
  `0x00020000` hero, `0x00040000` haste, `0x00100000` inhibition, `0x00200000` illusion-movement,
  `0x01000000` illusion, `0x02000000` defense shield, `0x04000000` magic protection, `0x08000000`
  protection-from-arrow.
- The client keeps NO status effect state of its own. It reads the broadcast int and draws: frozen
  (`0x40`) is a blue recolour of the body sprite (`working/reference/original/Client/Game.cpp:9613`),
  berserk (`0x20`) a red-tinted overdraw (`9669`), the rest are aura sprites via
  `CheckActiveAura2`. **This is the "server composes, client renders" split, already proven in
  1999.**
- **Not persisted.** `CClient`'s constructor zeroes the array and the poison flags
  (`Client.cpp:137,146-147`) and the player datafile decoder never restores them. Log out poisoned,
  log in clean.

---

## 4. (B) The schema

### The shape

```
world.db

spell_outcome_sets           -- a named, ordered list of spell_outcomes; the unit a source points at
  id            INTEGER PRIMARY KEY
  internal_name TEXT NOT NULL UNIQUE   -- 'create_food', 'heal_potion'; localization 'outcome.<internal_name>.description'

spell_outcomes               -- one entry in a set
  id            INTEGER PRIMARY KEY
  set_id        INTEGER NOT NULL REFERENCES spell_outcome_sets(id) ON DELETE CASCADE
  ordinal       INTEGER NOT NULL       -- apply order within the set (damage before status effect)
  kind          INTEGER NOT NULL       -- outcome_kind enum  [CODE]
  target        INTEGER NOT NULL       -- outcome_target enum [CODE]
  radius        INTEGER NOT NULL DEFAULT 0   -- tiles; 0 = the single target
  chance_pct    INTEGER NOT NULL DEFAULT 100 -- 0..100 roll before applying this entry
  roll_group    INTEGER NOT NULL DEFAULT 0   -- 0 = always; >0 = weighted pick-one among the group
  roll_weight   INTEGER NOT NULL DEFAULT 1   -- weight inside roll_group
  -- magnitude, as the original's triple, but named
  magnitude_min    INTEGER NOT NULL DEFAULT 0   -- CORRECTED: a plain range, not dice
  magnitude_max    INTEGER NOT NULL DEFAULT 0
  magnitude_bonus  INTEGER NOT NULL DEFAULT 0   -- flat add, OUTSIDE the roll (spells.md 4.16)
  -- time
  duration_ms   INTEGER NOT NULL DEFAULT 0   -- 0 = instant
  tick_ms       INTEGER NOT NULL DEFAULT 0   -- 0 = not periodic
  -- typed references; exactly one is non-null for the kinds that need one
  item_id       INTEGER REFERENCES items(id)
  status_effect_id  INTEGER REFERENCES status_effects(id)
  creature_id   INTEGER REFERENCES creatures(id)
  quantity      INTEGER NOT NULL DEFAULT 1   -- create_item / summon count
```

Attachment - a source points at ONE set:

```
items          ADD COLUMN outcome_set_id INTEGER REFERENCES spell_outcome_sets(id)   -- replaces effect_id/value1/value2
spells         ADD COLUMN outcome_set_id INTEGER REFERENCES spell_outcome_sets(id)   -- owned by spell_system.md
```

The item's TRIGGER (`items.effect_type`, `effect_trigger` enum) stays on the item. That was the right
call in 0026 and it stays right: *when* is a property of the source, *what* is the outcome.

`max_usage` and `usage_count` also stay where they are - charges are a property of the physical item
instance, not of the outcome.

### `outcome_kind` - the enum of implemented behaviour

Grown as behaviours land. v1 candidates, in dependency order:

| value | kind | needs |
|---|---|---|
| 0 | `none` | - |
| 1 | `damage` | sect. 8's single health path |
| 2 | `heal` | same (this is today's `item_effect::heal`) |
| 3 | `restore_pool` | which pool via a small `pool` column or three kinds; covers SP/MP restore |
| 4 | `drain_pool` | same |
| 5 | `satiate_hunger` | today's `item_effect::satiate_hunger`, preserved exactly |
| 6 | `apply_status` | sect. 7 |
| 7 | `remove_status` | sect. 7 (Cure, the warm potion, Cancellation with a wildcard) |
| 8 | `create_item` | sect. 6 |
| 9 | `summon` | creature spawn from a template |
| 10 | `teleport` | the existing `recall_player` / warp path |
| 11 | `resurrect` | the existing `revive_player` path |

`create_dynamic` (fire wall / poison cloud) is deliberately NOT in v1: it needs a persistent tile-hazard
system that does not exist. It is an outcome kind when that system arrives, and the schema above holds
it without change.

### `outcome_target` - who an entry lands on

`caster`, `target_entity`, `target_tile`, `area_around_target`, `area_around_caster`,
`line_caster_to_target`. `radius` qualifies the two area values; the original's separate X and Y radii
(`value2`/`value3`) are collapsed to one - every authored spell in `Magic.cfg` sets them equal.

### Ordering

`ordinal` within a set, applied low to high, and the order MATTERS: Ice Strike must deal its damage
before it applies frozen, because a killed target should not be left with a status effect on a corpse.
Ordering is data; the loop that walks it is code.

### The seam with `spells` - one collision to arbitrate

`.claude/design/plans/spell_decisions.md` sect. 1 (no longer in the repo; settled since as `spells.md` 4.5) (the user's, and later than this review's brief, so it
wins where they disagree) lists the `world.db.spells` mechanics columns as *"INT requirement, mana,
cast speed, cooldown, range, damage, hit count, area"*. Three of those - **damage, hit count,
area** - are outcome properties, and they would then exist in two places.

*Recommendation, for the PM to arbitrate with the `spell_system.md` author:* `spells` keeps the
CAST-side mechanics (INT requirement, mana, cast speed, cooldown, range, `spell_display_id`,
`internal_name`), and damage / hit count / area move to the outcome set. The reason is not tidiness:

- a Heal has no damage and a Recall has no area, so those columns are NULL for most rows;
- **one `area` column cannot express Fire Ball**, whose centre hit is single-target and whose splash
  is an area with a DIFFERENT magnitude. The original needed two magnitude triples for exactly this
  (`value4/5/6` centre, `value7/8/9` splash, sect. 3), and an outcome list expresses it as two
  entries with different `target` values;
- "hit count" is Triple Energy Bolt - three entries, or one entry the runner repeats - and it is a
  property of what lands, not of what was cast.

If the user prefers those columns on `spells` after all, the outcome set still works: it simply
carries no damage entry for those spells, and the runner reads the magnitude off the spell row. That
is a smaller design but it re-creates the split-vocabulary problem sect. 2 argues against, one level
down. **Neither side should implement until this is settled.**

### CODE vs DATA - the honest floor on "dynamic"

| column | classification | meaning |
|---|---|---|
| `kind` | **ENUM OF IMPLEMENTED BEHAVIOUR** | a new value needs C++ and a new `case`. |
| `target` | **ENUM OF IMPLEMENTED BEHAVIOUR** | a new targeting shape needs C++. |
| `item_id`, `status_effect_id`, `creature_id` | **REFERENCE** | any existing row is free; a NEW status effect is data only if it composes existing gates (sect. 7). |
| `ordinal`, `radius`, `chance_pct`, `roll_group`, `roll_weight`, `magnitude_*`, `duration_ms`, `tick_ms`, `quantity` | **FREE VALUE** | pure data, validated for range only. |

So, stated plainly: **a new spell or item that combines existing kinds is DATA - a set row and some
outcome rows, no build.** Create Bread, Create Water, a poison dagger, a potion that also cures
freeze, a scroll that summons: all data. **A new KIND of thing that can happen is CODE.** That is the
floor, and it is the same floor the original had - it just hid it behind `value4`.

---

## 5. (C) The polymorphic-parameter problem

### The three designs

**(1) Generic row: `value1..valueN` plus an untyped `ref_id`.** This is exactly what the 1999 game
did, and the source is the argument against it. `m_sValue4` means: the damage dice count for a damage
spell, *which recipe to create* for Create Food, *apply or cure* for Poison, *which of five
protections* for Protect, *which of four confusions* for Confuse, *which species* for Summon, *which
teleport mode* for Teleport, and *the polymorph target type* for Polymorph
(`Magic.h`, and the dispatch switch throughout `Game.cpp:17760-20050`). Eight incompatible meanings
in one column. Nothing in the data says which applies; you must read the C++ switch to find out. A
mis-typed `value4` on a Create row silently makes an item nobody intended, and no layer of the system
can tell.

**(2) Table per kind** - `outcome_damage`, `outcome_status`, `outcome_create_item`, ... Every
column is meaningful, every FK is real, and a bad row cannot be expressed. The cost: a set is no
longer one ordered list but a union across N tables with a shared ordinal, which means N queries or
a view per load, N loader functions, and an N+1 problem the day someone adds a kind. Also, the
parameter space is *mostly shared* - look at sect. 3: nearly every kind uses the same
`dice/sides/bonus` triple, the same radius, the same duration. Table-per-kind duplicates those
columns N times to isolate the two or three that genuinely differ.

**(3) One table, NAMED and TYPED nullable columns** (sect. 4). Each column has exactly one meaning
forever. `magnitude_min` is always a lower bound. `item_id` is always an item. Unused columns are
NULL or 0 for kinds that do not need them.

### RECOMMENDATION: (3), and here is what makes it right HERE

- **The parameter space is small and largely shared.** The union of columns is about twelve, not
  sixty. Design (2) pays a structural cost to isolate three columns.
- **Foreign keys are already enforced.** `src/shared/db/database.cpp:422` runs
  `PRAGMA foreign_keys = ON` on every connection. So `item_id`, `status_effect_id` and `creature_id` are
  checked by SQLite itself the moment a migration runs. Design (1) cannot have this - an untyped
  `ref_id` cannot carry a foreign key at all. **That single fact is most of the argument.**
- **It reads correctly with no code open.** `SELECT * FROM spell_outcomes WHERE set_id = ...` tells you
  what a spell does. Under design (1) it tells you twelve integers.
- **It stays one ordered list.** Ordering across kinds is the thing the outcome system exists to
  express (damage, then status effect, then item drop), and design (2) makes that the hard case.

### How a bad row is caught - three gates, named

1. **Seed time (SQLite, automatic).** Foreign keys reject a reference to a nonexistent item,
   status effect or creature. `CHECK` constraints reject out-of-range scalars:
   `CHECK(chance_pct BETWEEN 0 AND 100)`, `CHECK(radius >= 0)`, `CHECK(kind BETWEEN 0 AND <max>)`,
   `CHECK(tick_ms = 0 OR duration_ms > 0)`. A migration with a bad row fails to apply. This catches
   shape.
2. **Boot time (a validator in the service that loads spell_outcomes).** A per-kind table of REQUIRED and
   FORBIDDEN columns, checked once at load: `create_item` requires `item_id` and forbids
   `status_effect_id`/`creature_id`; `apply_status` requires `status_effect_id` and a non-zero
   `duration_ms`; `damage` requires a non-zero magnitude and forbids all three references. A failing
   row is logged at `error` with its id and **dropped from the loaded catalog** - the source that
   referenced it then resolves nothing rather than resolving something wrong. This catches semantics.
   It is the same shape as the existing rule in `item_service` that forces `defense` to 0 for
   non-armor (`src/server/item_service.h:34-36`) - the pattern is already in the codebase.
3. **Runtime: nothing, deliberately.** By the time a spell resolves, the outcome must already be
   known good. A cast is not the place to discover a data fault.

**A row that survives gate 1 and gate 2 and is still wrong is a CONTENT bug** - Create Food that
makes a Dagger. No schema catches that; a reviewer does.

---

## 6. (D) Item creation, dynamically

### How Create Food names what it makes

Not by a special case. Two rows:

```
spell_outcome_sets:  (n, 'create_food')

spell_outcomes:
  set_id=n  ordinal=1  kind=create_item  target=target_tile
            item_id=13 (meat)   quantity=1  roll_group=1  roll_weight=1
  set_id=n  ordinal=1  kind=create_item  target=target_tile
            item_id=14 (bread)  quantity=1  roll_group=1  roll_weight=1
```

`meat` = item 13 and `bread` = item 14 already exist (`stage/server/db/world/0035_gold_food.sql`);
the original's coin flip between "Meat" and "Baguette" (`Game.cpp:19294`) becomes two equally
weighted rows in one `roll_group`. Create Bread-only, Create Water, Create Arrows, a 10%-rare
variant: all are edits to these two rows plus new ones. **No code, no new kind, no special case.**

`roll_group` semantics: rows with `roll_group = 0` always apply; rows sharing a non-zero group are a
single weighted pick-one, resolved once. This is the only construct beyond a flat list, and it earns
its place because both `create_item` and `summon` need it (and loot tables will want it next).

### Quantity

`spell_outcomes.quantity`. Stacking is already handled - `grant_item`
(`src/server/world_runtime.cpp:3975`, declared `world_runtime.h:554`) merges into existing stacks up
to `max_stack` and mints rows for the remainder, exactly like a pickup.

### Where the item goes

A `destination` column on the outcome row (small enum, CODE):

| value | behaviour | path that already exists |
|---|---|---|
| `ground_at_target` | drop on the target tile | the drop path, `world_runtime.cpp:2222` |
| `ground_at_caster` | drop at the caster's feet | same |
| `bag` | into the caster's inventory | `grant_item`, `world_runtime.cpp:3975` |
| `equipped` | **not v1** | needs slot validation, sex restriction, durability - defer |

**The authentic default for Create Food is `ground_at_target`** - that is exactly what the original
did (`Game.cpp:19309`, `bSetItem(dX, dY, pItem)` followed by a `DEF_COMMONTYPE_ITEMDROP` broadcast),
and it sidesteps the bag-cap question entirely. Recommend seeding it that way.

### When the bag is full

The bag cap is `bag_item_load(session) + n > ground_items.inventory_item_max`, checked by the
CALLERS of `grant_item`, not inside it (`world_runtime.cpp:2304` pickup, `3631` shop buy, `3764`
buyback). The outcome runner must make the same check. Policy, in order:

1. `destination = bag`, cap would be exceeded -> **fall back to `ground_at_caster`**.
2. The caster's tile stack is also full (`ground_items_per_tile_max`, notice code
   `ground_tile_full = 1`) -> try the eight neighbours.
3. All full -> the outcome **fails**, an `action_notice` goes to the caster
   (`notice_code::inventory_full = 2`, `src/shared/net/protocol.h:1578`), and the rest of the set
   still resolves.

**Never silently destroy the item.** The existing drop path already refuses rather than destroys
(`0003_ground_items.sql`: *"a drop onto a full tile is rejected, never silently destroyed"*) - same
rule.

### Can a created item carry spell_outcomes of its own?

Yes, and for free. The created thing is an ordinary `items` row and carries whatever
`outcome_set_id` its definition has. Meat (13) already runs `satiate_hunger`
(`0035_gold_food.sql`), so Create Food already produces food that feeds you, with nothing added.
This is the clearest single payoff of the shared vocabulary in sect. 2.

There is no recursion hazard: outcome sets attach to DEFINITIONS, and creating an item does not
resolve that item's set - only using it does.

---

## 7. (E) Status effects on entities

### Confirmed: there is no status-effect system in this codebase

I checked and found nothing:

- `src/shared/game/entity.h` - the shared simulation entity has id, display id, faction,
  invulnerable, direction, tile, slide/lunge state, and the action/animation machine. No status,
  status effect, buff, debuff or timer of any kind.
- `src/shared/net/protocol.h` - `entity_appeared` carries faction, engagement, invulnerable,
  criminal_count, dead, worn. No status effect field. There is no status effect message anywhere in the file.
- `grep -ri "poison|frozen|paralyz|status_effect|status effect" src/` returns only unrelated hits: a
  comment about a shape being "frozen" in `spell_player::bolt_style::locked_shape_salt`, a
  poison-recolour example in `effect_player::effect_def::tint`'s comment, and client render/dialog code.

**One correction to the brief:** `.claude/design/combat_design.md` sect. 8 SPECIFIES a message
`entity_status_effects {   // NOT entity_status_changed - that name is TAKEN by a live
                          // message (mutable identity), built in the PvP milestone.
                          // This document's claim that the name is unused is STALE.
entity_status_effects_body { faction, engagement, criminal, stance }` - but it was never built, and in
any case that "status" is identity, not status effect. The name is now taken by something that does not
exist, which is worth knowing before naming a new message.

### What it needs

**Where the truth lives: the SERVER, and only the server.**

```
// world.db - the catalog (a new status effect is a ROW when it only combines existing gates)
status_effects
  id                INTEGER PRIMARY KEY   -- status_effect_kind enum code; stable, never renumbered
  internal_name     TEXT NOT NULL UNIQUE  -- 'poisoned', 'frozen', ...; localization 'status effect.<internal_name>.name'
  exclusive_group   INTEGER NOT NULL DEFAULT 0  -- two status_effects in one non-zero group cannot coexist
  reapply_policy    INTEGER NOT NULL DEFAULT 0  -- 0 refuse (the 1999 default), 1 refresh, 2 overwrite, 3 stack, 4 strongest (Poison and Burn since world.db 0117, spells.md 4.81)
  max_stacks        INTEGER NOT NULL DEFAULT 1
  default_tick_ms   INTEGER NOT NULL DEFAULT 0
  -- the GATES it imposes, as columns. A new status effect that only combines these is DATA.
  blocks_move       INTEGER NOT NULL DEFAULT 0
  blocks_attack     INTEGER NOT NULL DEFAULT 0
  blocks_cast       INTEGER NOT NULL DEFAULT 0
  blocks_pickup     INTEGER NOT NULL DEFAULT 0
  speed_scale_pct   INTEGER NOT NULL DEFAULT 100  -- 150 = acts 50% slower (the 1999 freeze on NPCs)
  damage_floor_hp   INTEGER NOT NULL DEFAULT 0    -- 1 = its ticks never kill (poison)
```

The gate columns are the key design move. `blocks_move` + `blocks_cast` on one row IS Paralyze; a row
with only `speed_scale_pct = 150` IS the 1999 Frozen; a row with `tick_ms` + `damage_floor_hp = 1` IS
Poison. Three of the original's four status_effects are then pure data. A status effect needing a gate that
is not a column - "reflects damage", "cannot be healed" - is CODE, one new column and one check.

**Runtime state: server memory, on the session and the npc, NOT on the shared entity.**

```
struct active_status {
    int  kind;              // status_effects.id
    int  magnitude;         // e.g. the poison level -> dice(1, magnitude) per tick
    int  stacks;
    double expires_at;      // world-loop seconds; the same clock combat already uses
    double next_tick_at;
    std::uint32_t source_id; // who applied it (credit for a kill, and PvP attribution)
};
// client_session gains: std::vector<active_status> status_effects;
// npc            gains: std::vector<active_status> status_effects;
```

It must NOT go on `hb::shared::game::entity`. That type is the shared simulation core compiled into
the client, and putting status effect state there invites the client to own or extrapolate it. **The
client is the RENDERER; the server is the COMPOSER.** The original got this right by accident -
`m_cMagicEffectStatus` exists only on the server, and the client keeps no status effect state at all
(sect. 3).

Vectors, not a fixed array. The original's `char[100]` indexed by magic type wasted 100 bytes per
entity for a handful of live status_effects and hard-coupled the status effect id space to the spell type id
space - which is exactly the coupling this design is trying to remove.

**Ticking: in the existing world loop, one sweep.**

The loop already sweeps creatures, ground-item despawn and regen with `now` in seconds. A
`tick_status_effects(now)` pass walks entities with a non-empty vector: fire any `next_tick_at <= now`
(re-arming it by `tick_ms`), then drop any `expires_at <= now` and broadcast the change. This is the
same structure as the original's `DEF_DELAYEVENTTYPE_MAGICRELEASE` list (`Game.cpp:30228`) but
per-entity, which removes the original's need to scan a global 
event list to find one target's status_effects.

Cost note: the sweep touches only entities that HAVE status_effects, so it is free in the common case.

**Persistence: NO. Status effects are cleared on logout.**

The original did not persist them (verified in sect. 3: `Client.cpp:137,146-147` zeroes, and the
datafile decoder never restores). Recommend matching it, for three reasons: it is authentic; it
avoids a `player_status_effects` table plus login reconciliation for state whose longest 1999 duration is
120 seconds; and the exploit it enables is trivially small (relogging to shed a poison) compared with
the cost of getting expiry-across-a-server-restart right. Flagged as an open question in sect. 10 in
case the user wants otherwise.

**Reaching the client: an explicit list, not a bitfield.**

```
entity_status_effects {           // server -> client, broadcast to observers (protocol.h is the contract)
    object_id,
    status_effects: [ { status_effect_id: u16, remaining_ms: u64, stacks: u8, magnitude: i32, tick_ms: u32 } ]
}
```

Sent when an entity's status effect set CHANGES, and folded into `entity_appeared` so an observer
arriving after the fact still sees the poison aura. The 1999 game packed this into one `m_iStatus`
int of aura bits; `.claude/design/combat_design.md` sect. 8 already states this project's opposite
preference - *"explicit fields, not a bitfield"* - and the same reasoning applies: 32 bits runs out,
and a bit cannot carry stacks or a remaining time.

**What the client does with it, and only this:**

- picks an `fx.*` aura or a body tint per `status_effect_id`, from client data (`spells.json`'s sibling
  or a small `status_effects.json`), exactly as the original tinted a frozen body blue
  (`working/reference/original/Client/Game.cpp:9613`);
- shows a HUD icon row for the local player's own status_effects;
- uses `remaining_ms` for an icon countdown ring **only**. It is a display hint, not a timer that
  decides anything. The server's next `entity_status_changed` is the truth, and the client must not
  remove a status effect on its own when the countdown reaches zero - it should hold the last known state
  until told otherwise.
- The client NEVER blocks an action because it believes an entity is paralyzed. It may grey a button
  for feel, but the server refuses the request regardless, the same way the existing move/attack
  gates work.

---

## 8. (F) How an outcome reaches an entity - name the path

### What exists today

There is **no single damage entry point**. Damage is applied inline at three sites, sharing only the
mitigation helper:

| site | file:line | what it does |
|---|---|---|
| `mitigated_damage` | `src/server/world_runtime.cpp:2788` | percentage defense mitigation, floored at 1. The ONE shared piece. |
| `handle_attack` | `world_runtime.cpp:2522` | player -> creature: rolls, mitigates, subtracts, broadcasts, kills |
| `creature_attack` | `world_runtime.cpp:2742` | creature -> player: `target.current_hp -= damage`, flinch, `attack_event`, `entity_hp` push, `kill_player` |
| `creature_attack_creature` | `world_runtime.cpp:2804` | creature -> creature |

Healing has exactly one site: `apply_item_effect` (`world_runtime.cpp:2184`), which rolls
`[effect_value1, effect_value2]`, clamps to `max_hp`, and pushes `entity_hp` by hand.

Death is `kill_player` (`:3607`) / `kill_creature` (`:3417`). The broadcast is `attack_event`
(`protocol.h:1555`); the bar update is `entity_hp` (`:1579`).

### RECOMMENDATION: extract one function first, then build on it

```
// world_runtime
void apply_health_delta(<entity ref>, int delta, health_source source, std::uint32_t source_id);
```

It owns, in one place:

- clamping to `[0, max_hp]`;
- the `invulnerable` check (`combat_design.md` sect. 10: *"blocks ALL damage sources (melee, future
  AoE/DoT/knockback), checked before any damage type"*);
- ~~the `damage_allowed` zone rule~~ **CORRECTED 2026-09-05, user-directed - see `spells.md` 4.31.**
  The zone rule does NOT belong here. It gates a PLAYER'S ACTION, not the arrival of damage: a
  creature may damage a player and a player may damage a creature inside a no-damage zone, and
  keepers are expected to attack hostile wild creatures that stray into town. Putting the check in
  this function would suppress all of that. It belongs at the player-action gate - `handle_attack`,
  where it already lives, and the spell cast validation, where it is gate 7. The DoT carve-out
  (`combat_design.md` sect. 6: poison still ticks but floors the victim at 1 HP) is a property of
  the poison outcome, applied where poison is resolved;
- the `entity_hp` push;
- the death branch: `kill_player` / `kill_creature`, and the kill credit that decides experience and
  the criminal brand.

Then route all four existing sites AND every outcome through it. **This is a precondition, not a
nice-to-have.** If poison ticks get their own subtract-and-check, there are two death paths, and the
day one of them learns about a new rule the other will not.

### The broadcast for damage with no attacker

`attack_event` carries `attacker_id`, `attack_type`, `hit`, `killed`, `stance`, `damage` - it
describes an ACTION, and its `stance` field exists so observers can play the right swing and sound. A
poison tick has no attacker and no motion.

**Recommend a second message** rather than overloading it:

```
entity_damaged { object_id, amount, damage_kind, killed }
```

The client's floating damage-number path is shared between the two; only the animation branch
differs. The alternative - `attack_event` with `attacker_id = 0` and a sentinel `attack_type` -
saves a message id but teaches every existing consumer to handle a phantom attacker, and the swing/
sound logic already keyed on `stance` would need a guard. One new message is cheaper than that.

For an outcome that DOES have an actor (a Fire Ball), the ordinary `attack_event` still applies; the
outcome runner decides which to emit based on whether the source had a caster.

---

## 9. What the whole thing looks like end to end

Create Food, cast:

1. `spell_system.md` validates the cast, spends mana, broadcasts the visual (`fx.*` + facing), and
   hands the outcome runner: the spell's `outcome_set_id`, the caster, and the target tile.
2. The runner loads the set (already in memory from boot), walks it by `ordinal`.
3. Entry 1 is a `roll_group` - one weighted pick between meat and bread.
4. `kind = create_item`, `destination = ground_at_target`: mint a `ground_items` row via the existing
   drop path and broadcast `ground_item_appeared`.
5. Done. Nothing in steps 2-5 knows the word "food".

A poisoned dagger, on hit:

1. `handle_attack` resolves the swing and calls `apply_health_delta` for the weapon damage.
2. The weapon's `outcome_set_id` runs against the same target: one entry,
   `kind = apply_status`, `status_effect_id = poisoned`, `chance_pct = 25`, `magnitude = 10`,
   `duration_ms = 60000`, `tick_ms = 12000`.
3. `tick_status_effects` fires `dice(1,10)` through `apply_health_delta` every 12 s, floored at 1 HP by
   the status effect's `damage_floor_hp`.
4. Applying and expiring each broadcast `entity_status_changed`; the client tints and shows an icon.

Neither flow contains a special case for either content item.

---

## 10. (G) Open questions, each with a recommendation

1. **Do we rename `item_effect` now, or add `outcome_kind` beside it and converge later?**
   *Recommend renaming now.* Two data rows and six touch points today; thirty rows and a wire format
   later. The cache resync it forces is a designed-for event.
2. **Does poison survive a logout?**
   *Recommend no*, matching the original (verified, sect. 3). If the user wants it persisted, it is a
   `player_status_effects` table plus login reconciliation, and the hard part is deciding what a 90-second
   poison means after a 12-hour offline gap.
3. **Reapply policy per status effect - refuse, refresh, or overwrite?**
   The original used BOTH: poison overwrites level and resets the clock; every other status effect
   refuses while active. *Recommend the `reapply_policy` column* (sect. 7) seeded to match the
   original per status effect, rather than picking one global rule.
4. **Does a status effect stack?**
   The original never stacked anything. *Recommend `max_stacks = 1` for every v1 status effect*, with the
   column present so a later design can use it without a migration to the runtime struct.
5. **Summon's species ladder - the original scaled it by the caster's Magery skill**
   (`dice(1, magery/10)`, floored at `magery/20`, `Game.cpp:19232`). A weighted `roll_group` cannot
   express caster-scaling. *Recommend a `min_skill` column on the outcome row plus a `scale_by_skill`
   flag on the set: pick the highest-tier qualifying row.* Flagged as the one place where the flat
   list is not enough; it is also the least urgent kind in v1.
6. **Does `chance_pct` roll per target, or once for the whole area?**
   *Recommend per target.* The original's per-target resistance rolls (`bCheckResistingMagicSuccess`
   inside every area loop) behave this way, and it is what a player expects.
7. **Magic resistance - is it a property of the outcome, of the status effect, or of the target?**
   The original made it the TARGET's (skill 23 + item PR + a magic-resist roll before nearly every
   hostile outcome). *Recommend keeping it on the target*, applied by the outcome runner before an
   entry lands, so no outcome row has to carry a resistance knob. This overlaps
   `spell_system.md`'s scope - it needs one agreement, not two designs.
8. ~~**Berserk's mechanical effect is missing from this 1999 build.**~~ **WRONG - CORRECTED
   2026-09-08.** It is present and it DOUBLES physical attack power. The search missed it because the
   status array is never read at the damage site: it is lifted into a local bool first
   (`Game.cpp:53591` for a player, `:53670` for an NPC) and spent 350 lines later as
   `if ((bIsAttackerBerserk) && (iAttackMode < 20)) { iAP_SM *= 2; iAP_L *= 2; }` (`:53947`). Grepping
   for `m_cMagicEffectStatus[DEF_MAGICTYPE_BERSERK]` finds every assignment and none of the two reads
   that matter. **The lesson is the search, not the spell:** a value laundered through a local is
   invisible to a search for the field, so "no reader found" is only ever evidence about the query.
9. **`create_dynamic` (Fire Wall, Poison Cloud, Ice Storm, Spike Field) is out of v1.** It needs a
   persistent tile-hazard entity with its own lifetime, per-tile enter/stay triggers, and streaming
   to observers. *Recommend a separate design when the outcome system is landed*; the schema in
   sect. 4 already holds it as a kind with `duration_ms` plus a reference.
10. **Where does the outcome catalog live in the cache?** Items and item_effects are already cached
    resources (`.claude/design/plans/partial/cache-system.md`). The client needs `status_effects` (to draw them) but
    arguably not `spell_outcomes` (the server resolves them) - except for the tooltip line "Heals 5-35 HP",
    which needs the magnitude. *Recommend caching `spell_outcomes` and `status_effects` as structure resources,
    plus a `loc_status` string resource keyed `status_effect.<internal_name>.name`* - the same
    three-part shape `spell_decisions.md` sect. 2 (now `spells.md` 4.2) sets out for `loc_spell`. It also lets the tooltip
    stop shipping `effect_value1/2` on the wire, per that plan's stated goal.
11. **Do damage / hit count / area live on `spells` or on the outcome set?** See sect. 4's seam
    note. *Recommend the outcome set*, because one `area` column cannot express a spell whose centre
    and splash differ. This is a contract question between this document and `spell_system.md`, so
    per `CLAUDE.md` it goes to the PM and neither side implements first.
12. **`equipped` as a create_item destination** - deferred. *Recommend leaving the enum value
    unallocated* rather than reserving it, since slot/sex/durability validation is a real slice.

---

## 11. Discrepancies found while reviewing (reported per CLAUDE.md)

1. **`entity_status_changed` is specified but does not exist.** `.claude/design/combat_design.md` sect. 8
   lists it as a wire addition (`{ faction, engagement, criminal, stance }`); there is no such struct
   in `src/shared/net/protocol.h`. Identity changes evidently ride `entity_appeared` instead. The
   doc should be corrected, and the name should be considered taken-but-unused before a status effect
   message is named near it.
2. **`item_effect` and `effects.json` collide today, before any new work.** The word already carries
   two meanings in the shipped codebase (`src/shared/game/item.h:115` vs
   `.claude/design/effects/schema.md`). This review did not introduce the collision; it found it.
3. ~~**1999 Berserk has no mechanical effect in this source.**~~ **WRONG - CORRECTED 2026-09-08**, and
   the hedge ("either it was dropped from this build or it lives in a version not in
   `working/reference/original/`") has an answer: it is here, behind a local bool. `Game.cpp:53947` doubles
   `iAP_SM` and `iAP_L` for a berserk attacker on any attack mode below 20 - i.e. every ordinary
   attack, but never a super attack, which is a real 1999 exclusion we do not yet have a term for.
   Authored as `damage_modifier_factor 2.0` in world.db 0099.

   The red tint at `Client/Game.cpp:9669` was reported correctly but understated: it is a SELF-COMPOSITE
   second pass, not a wash, and its `-5` channel offsets are on 16-bit channels (green -8%, blue -16%).
   See spells.md 4.61.
4. **1999 Frozen does nothing to a PLAYER in this build.** `DEF_MAGICTYPE_ICE` adds 50% to an NPC's
   action time (`Game.cpp:8985`), but for a player the only reads are the client's blue recolour and
   the "warm" potion that clears it (`Game.cpp:27668`). No player movement or attack penalty. Ours
   will need a designed value; the original does not supply one.
5. **`DEF_MAGICTYPE_SPDOWN_SPOT` is an empty `case`** in the original (`Game.cpp:17847`) - the
   single-target stamina drain was never implemented, only the area version. Any port that assumes
   symmetry with SPUP will be porting a bug.
6. **`usage_count` does not survive drop/pickup** - noted in the existing code's own comment
   (`world_runtime.cpp` `consume_item_usage`): `ground_items` defaults it to 0, so a part-used
   multi-charge unit dropped and re-taken resets to full charges. Harmless while every consumable is
   `max_usage = 1`, but a created multi-charge item (a Create Water flask, say) would expose it.
