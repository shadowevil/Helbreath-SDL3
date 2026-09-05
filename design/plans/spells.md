# the spell system - plan

**Status: designed, not started.** Paused 2026-09-04 to finish the chat system. Nothing has been
built; no code, no schema, no wire message. Pick this file up first - it carries the intent and every
decision already taken, so the three review documents beside it are evidence rather than reading you
must repeat.

Index of this effort:

| file | what it holds |
|---|---|
| **this file** | intent, the settled decisions, the vocabulary, the phases, the blockers |
| `spell_system.md` | the cast pipeline, the `spells` table, and the 1999 mechanics read out of `reference/original/` |
| `spell_effects.md` | the outcome vocabulary, conditions, and the argument for sharing it with items |
| `spell_rendering.md` | what the renderer can already do, the render contract, the multi-hit beat schedule, and the mockup states |

## 1. Intent

Spells today are **100% client-side visual and do nothing.** Verified: the only match for "spell"
anywhere in `src/server/` or `src/shared/net/protocol.h` is the word "spelled" in an unrelated
comment. `data/spells.json` carries 66 spells whose keys are `id, name, speed_tiles, count, jitter_ms,
cast_ms, spread, projectile, impact` - no mana, INT, damage, range, cooldown or target kind anywhere.

The intent is to build **the mechanical half, server-side**, so that a cast is requested, judged,
resolved and broadcast by the server, and the client only asks and renders.

Closely tied to the legacy game, but **improving on it where the original was limited** - the user's
framing: *"closely tied to the legacy version, but we want to also improve the design, bringing as
much realism as we can."* 1999 behaviour is the SEED, not the ceiling.

## 2. The principle that decides every question here

**"The client is the renderer, the server is the composer."** The user's binding architectural rule.
The server states what a spell is, what it costs, what it does, what to play and for how long; the
client turns that into pixels and decides nothing about outcome.

Its corollary, learned from the chat channel table: **the seed writes the defaults, the renderer does
not hold them.** Any client constant that is still the source of truth for a gameplay number is a bug
to fix, not a shortcut to keep. Two exist today and must move:
`spell_charge_seconds = 1.28` (`in_game_screen.cpp:200`), and `spells.json`'s `count` / `path_width` /
`jitter_ms`, which are currently holding hit counts, an area shape and a hit interval in the client.

## 3. The vocabulary - three words, three axes

The collision to avoid: "effect" is already taken by the visuals, and a "status effect" reintroduces
it.

| word | axis | scope |
|---|---|---|
| **effect** (`fx.*`) | VISUAL | `effects.json`, the baked sheets, the composition engine. **Unchanged - do not rename.** |
| **outcome** | what a cast or a use DOES when it resolves | one-shot: damage, heal, create item, apply a status |
| **status** | a TIMED state an outcome put on an entity | poisoned, frozen, hasted, protected |

- **`status`, not "status effect"** - dropping the word is the point. Legacy precedent: the 1999
  client read a broadcast `m_iStatus` bitfield.
- **Do not rename the visual effects.** ~135 baked asset names plus every `design/effects.md 10c`
  citation; `documentation_standards.md` warns against exactly that.
- `aura` is NOT available as a synonym - it is already a visual motion kind.
- Positive or negative is a **column on `statuses`**, not two vocabularies. No `buffs` / `debuffs`.
- The cheap rename that comes with this: `item_effect` -> `outcome_kind`, 3 enum values and 2 DB rows
  across six touch points.

## 4. Decisions taken

Every one of these is the user's, taken during the review. Where a review document disagrees, these
win - they are later.

**4.1 Spells are addressed by a display id.** The visuals already exist and are composed.
`world.db.spells` holds the mechanics plus a `display_id`; `spells.json` stays exactly what it is, a
client display catalog now keyed by that id. The broadcast carries the display id plus the parameters
the visual needs - origin, direction, target tile, spread - and nothing about outcome. This is the
third instance of an established pattern: items and creatures already carry a `display_id`.

**4.2 The server owns the spell's NAME.** An `internal_name` column makes the server authoritative,
delivered through the cache like every other server-authored string - a `loc_spell` resource keyed
`spell.<internal_name>.name`, raw fallback until delivered, **never `lang.json`**. Use the EXISTING
vocabulary: `internal_name` and `display_id` are established column names across `world.db`; only the
`loc_spell` cache-resource entry is new. Put the localization key in the column comment, as the
dialogue tables do. Decide `COLLATE NOCASE` deliberately - see bug 0008.

**4.3 Multi-hit is server-authored and fully configurable.** 1999 resolved every damage spell in ONE
tick (Blizzard and Earth Shock Wave walk a Bresenham line damaging every step instantly; the storm
arriving over time is purely the client's 8-frame controller). That is the oracle for the seed, not
the ceiling. The knobs, all server-side:

    tick_count                    -- 1 reproduces 1999 exactly
    tick_interval_ms
    hits_per_tick
    max_hits_per_target_per_tick  -- stops a wide splash stacking on someone at the centre
    max_hits_per_target_total

**4.4 A tick is an instant resolution, and re-checks its targets.** The target set is resolved fresh
AT each tick, never captured at cast and replayed - walking into a blizzard hurts, walking out saves
you. Keep it a column so a spell that should lock targets at cast can say so, but the default is
re-check.

**4.5 Where the numbers live.** `spells` carries what it takes to CAST and how the cast sequences -
`internal_name`, `display_id`, circle, mana, cast time, cooldown, range, target kind, the multi-hit
knobs. `outcomes` carries what HAPPENS, one row each with its own magnitude, splash radius and target
selector. Fire Ball is two outcome rows, because its centre hit and its splash carry different
magnitudes and one `area` column cannot express that.

**4.6 INT gates LEARNING, not casting.** There is no INT test in the 1999 cast handler. INT is the
hard gate on acquiring a spell; casting ability is then derived from INT per CIRCLE, so `spells` needs
a circle/tier column. **Extract the per-circle formula from `reference/original/` verbatim** - it is
exactly where a plausible invention would slip in. INT contributes `(INT-50)/2` to the cast-success
roll; **MAG** is the damage and resist stat. Reading "require INT" as "INT scales damage" would
silently redefine the game.

**4.7 The 1999 values are DEFAULTS the server may override.** Every magnitude, mana cost, range, the
12000 ms poison tick, the 1.28 s charge - seeded as the starting value, tunable thereafter. Nothing
reads a 1999 constant at runtime.

**4.8 The outcome vocabulary is SHARED with items, not a spell silo.** 1999 built the silo -
`DEF_MAGICTYPE_*` (27) and `DEF_ITEMEFFECTTYPE_*` (30) as two enums with two dispatch switches - and
it duplicated HP restore, duplicated poison-cure three ways, and needed
`DEF_ITEMEFFECTTYPE_MAGIC`, an item outcome whose only job is to jump into the other vocabulary. That
bridge is the artifact a silo would make us rebuild.

**4.9 Multi-hit renders from a server-authored beat schedule.** One `spell_cast_resolved` carrying
`beats[]` of `(tile, offset_ms, variant)`. The client sequences locally, but every number it counts
down arrived on the wire, and no outcome is ever attached to a beat by the client - damage and status
ride their own messages carrying a `cast_id`. Local timing is fine when the schedule is server data;
it is wrong when the schedule is client content. Precedent already in the tree: `pending_impact`
(`in_game_screen.h:1079-1087`) already delays a server-sent number to a locally timed animation point.

**4.10 The effects schema document was fiction and has been rewritten.** `design/effects/schema.md`
described `fx.<name>` recipes, `phases`, six motion primitives and per-spell `override` blocks - zero
grep matches for any of it. Rewritten 2026-09-04 to describe the two-layer system that actually
shipped. The spec lives in the document; `spells.json` keeps a pointer comment.

## 5. What must be built, in order

Phases marked **pair** are coordinated and land in one change set.

1. **Prerequisite - extract `apply_health_delta`.** Damage is applied inline at three sites in
   `world_runtime.cpp` (`:2522`, `:2742`, `:2804`) sharing only `mitigated_damage`. Poison must not
   become a fourth, or there are two death paths. Do this before anything else.
2. **SQL** - `spells`, `outcomes`, `statuses`, and the seed carrying the 1999 values as defaults.
3. **Contract (PM)** - the wire messages: cast request, allow/refuse, resolved-with-beats, and the
   status broadcast. Frozen before either side is written.
4. **Server** *(pair with 5)* - validate, judge the cast-success roll, resolve outcomes, apply
   statuses, tick them, broadcast.
5. **Client** *(pair with 4)* - request, render from the beat schedule, draw statuses, show a refusal.
6. **Renderer gaps** - the six things `spell_rendering.md` proved need code: follow-a-moving-entity,
   entity sprite tint, silhouette-anchored sprite, a per-entity registry, an externally driven clock,
   and camera shake (optional).
7. **Verify** - a spell came out, something died, a status ticked and expired.

## 6. Blockers to clear BEFORE starting

- **Nobody can acquire a spell in dev.** `character_spells` starts empty and there is no wizard tower,
  so casting is untestable end to end whatever gets built. This is the spell equivalent of the faction
  gap that blocked chat testing, and it wants solving first, not at verification time.
- **The agent bridge cannot drive a cast.** Diagnosed: selecting a spell starts a 1.28 s charge and
  `in_game_screen.cpp:6107-6110` swallows every left click while charging. Recipe: arm, wait >= 1400
  ms, then click. Caveat: the original report predates the charge (added `9ec8c67`), so if
  wait-then-click still fails, that is a separate undiagnosed bug.
- **`entity_status_changed` is specified in `combat_design.md` sect. 8 but was never built** - the
  name is taken by something that does not exist.

## 7. Traps found in the original - do not port these as features

- **Berserk has no mechanical effect** in the 1999 source: a flag and an aura, nothing reads it.
- **Frozen does nothing to a player** (+50% action time for NPCs only). Ours needs a designed value
  the original does not supply.
- **`DEF_MAGICTYPE_SPDOWN_SPOT` is an empty case.** Porting it for symmetry with SPUP ports a bug.
- **Magic damage is not reduced by armour** in the original - element absorb plus a binary
  all-or-nothing resist roll instead.
- **A fizzled cast costs no mana.**
- **Poison never kills**: it floors at 1 HP, ticks every 12000 ms, rolls `dice(1, level)`, and rolls a
  fresh escape chance each tick.
- **Conditions were never persisted** - the constructor zeroes them and the save file never restores
  them.
- The two 1999 config files have already drifted from each other (Illusion-Movement mana 130 server /
  150 client) - which is itself the argument for one table.

## 8. Still open

- Splash radius and damage VALUES - flagged by the user as still to discuss. Nothing has fixed them.
- Whether a status persists across logout. Recommend no, matching the original.
- The status reapply policy. The original used overwrite for poison and refuse for everything else, so
  it wants to be a per-status column rather than one global rule.
- Cast time has no 1999 per-spell value. Recommend a `cast_ms` column seeded 1280 for all 66 rows.
- The cast-success roll depends on a magic-skill system we do not have. Recommend implementing the
  roll with a config default of mastery 100 rather than deleting the mechanic.
