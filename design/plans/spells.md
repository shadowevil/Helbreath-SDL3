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

**4.11 The spell's NAME is drawn over the caster's head.** The user's, 2026-09-05. Every caster -
the local player and every other player in view - shows the spell name above them as they cast. It
arrives with 4.2: the server authors the name, so this cannot be built before the name is a server
string, and it is the first consumer that makes 4.2 visible to a player rather than only to a
tooltip.

**This is authentic, not an addition.** Verified in the original rather than assumed, and it is worth
knowing the original did it in BOTH directions, because a half-port would show only your own casts:

- Local caster: `Client/Game.cpp:32490-32506`, on issuing the cast command - a local prediction, not
  a server echo.
- Every remote caster: `Client/Game.cpp:40465-40479`, off the `DEF_OBJECTMAGIC` motion broadcast,
  taking the magic type from `sV1`.

Four details from those two sites that decide the design:

1. **The text is the name plus `!`** - `wsprintf(cTxt, "%s!", ...->m_cName)`, e.g. `Magic Missile!`.
   The `!` is presentation and belongs to the renderer, NOT to the stored name - the server's
   `internal_name` / `loc_spell` string stays clean, and the exclamation is added at draw. This is
   the composer/renderer split doing its job: the server states which spell, the client states how
   it looks.
2. **It renders through the overhead CHAT mechanism**, not a bespoke one - the original pushed it
   into `m_pChatMsgList` owned by the caster's object id, the same list a say line uses. Ours has
   that already: `src/client/say_bubbles.h`, built for chat phase 5, with a per-speaker queue, an
   `anchor_resolver` giving centre-x and foot-y per frame, ageing, and the world-pass draw order
   that clips under the HUD and every dialog. **Reuse it; do not write a second overhead-text
   system.**
3. **A cast CLEARS whatever that speaker is currently saying.** Both sites call
   `_RemoveChatMsgListByObjectID` before pushing. So the spell name replaces the speaker's live say
   lines rather than queueing behind them - which matters, because `say_bubbles` currently QUEUES up
   to `say_bubble_queue_limit` (6) and would otherwise show the spell name six lines late, exactly
   when it is most time-critical. Whether we keep that 1999 rudeness or soften it is question 8's,
   but the queue behaviour must be a deliberate choice, not an inherited default.
4. **It carried its own colour** - `new class CMsg(41, ...)`, a fixed font/colour index, where the
   neighbouring plain-chat case passes a variable `iFontType`. So a spell name was visually distinct
   from speech. Read the actual colour out of the original when this is authored rather than picking
   one.

**The SPELL name is the only thing a cast puts overhead - the caster's own name is not shown.** The
user's, 2026-09-05, stated twice and unambiguously: *"Player names do not show on cast period"*, and
the one exception, *"unless it's a hover over the entity/player and their nameplate shows"*. So:

- A cast never surfaces the caster's name. No `Bob: Magic Missile!` and no name plate pushed by the
  cast - the overhead line a cast produces reads `Magic Missile!` and nothing else. Who cast it is
  answered by which character is playing the animation.
- **The hover nameplate is untouched and keeps working during a cast.** It is already hover-only
  (`in_game_screen.cpp:3718`, off `creature_at_cursor`), so pointing at a casting player still reads
  their name. The two are independent: the nameplate answers "who is that", the spell line answers
  "what are they casting", and hovering a caster shows both at once.
- That coexistence is the layout constraint. Both anchor to the same character through the SAME
  mapping - `in_game_screen::entity_overlay_anchor`, which the header calls "THE ONE mapping every
  overlay anchored to a character goes through", today serving the hover nameplate and the say
  bubble. The spell name is its third consumer and must stack against the other two rather than draw
  over them.

Nothing new is needed on the wire: the cast broadcast of 4.9 already identifies the spell, and B.4 of
`spell_rendering.md` already requires the `spells` + `loc_spell` cache resources that carry the name.
Un-localized names show RAW, per the house rule - a spell whose name has not been delivered shows its
raw id over the caster, visibly, rather than silently showing nothing.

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
5. **Client** *(pair with 4)* - request, render from the beat schedule, draw statuses, show a refusal,
   and draw the caster's spell name overhead (4.11) through the existing `say_bubbles`, for the local
   caster and every remote one.
6. **Renderer gaps** - the six things `spell_rendering.md` proved need code: follow-a-moving-entity,
   entity sprite tint, silhouette-anchored sprite, a per-entity registry, an externally driven clock,
   and camera shake (optional).
7. **Verify** - a spell came out, something died, a status ticked and expired.

## 6. Blockers to clear BEFORE starting

- **Nobody can acquire a spell in dev.** `character_spells` starts empty and there is no wizard tower,
  so casting is untestable end to end whatever gets built. This is the spell equivalent of the faction
  gap that blocked chat testing, and it wants solving first, not at verification time.
- ~~**The agent bridge cannot drive a cast.**~~ **CLEARED 2026-09-05.** It always could; the wind-up
  was swallowing the click in silence, which read as a broken cast path. Measured: arm, wait out the
  1.28 s wind-up, then click, and the cast releases (`visual.effect / spell_start`). Both swallowed
  clicks now report themselves as `client.warnings / cast_click_ignored` - `reason: "charging"` for
  the left click's dropped cast, `reason: "cancel_too_early"` for the right click's dropped cancel -
  so "my click did nothing" is one journal drain from its answer. The whole 1.28 s window must sit
  inside ONE `hb_batch`, because a tool-call round trip is longer than the wind-up. Details:
  `claude_docs/agent_bridge_playbook.md` sect. 7. (The line citation this bullet carried,
  `in_game_screen.cpp:6107-6110`, had already rotted to `:6368` by the time it was cleared.)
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
- **The overhead spell name (4.11) has four unfixed details**, none of which block starting it:
  - **Does it replace or queue?** The original replaced - it cleared the speaker's live lines first.
    `say_bubbles` queues up to 6. Keeping the queue would show the name six lines late on a talkative
    caster; replacing throws away speech a player is mid-read of. Recommend replace, matching the
    original, but it is a judgement call and it is a change to shared chat behaviour, not a
    spell-local one.
  - **How long does it hang?** Speech uses `say_bubble_seconds = 6.0`. A cast is 1.28 s, so 6 s
    outlives its own animation by nearly 5. Recommend tying it to the cast rather than reusing the
    speech duration - but the original's own lifetime should be read first.
  - **Does a REFUSED cast still flash the name?** The original pushed it at command-issue time, as a
    local prediction, so in 1999 it did. That interacts with `spell_rendering.md` E.2/E.3 (the
    prediction and its one rule, and why a silent refusal is the bug) and should be decided there
    rather than twice.
  - **Do creatures get one?** The original's remote path keys off the object id and would cover any
    caster, but no 1999 creature casts by that route. Ours can choose. Not urgent - no creature casts
    until the server does.
