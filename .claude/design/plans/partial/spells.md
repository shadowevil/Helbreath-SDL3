# the spell system - plan

**Status: the CATALOGUE IS COMPLETE AT 64 SPELLS and live** (world.db schema 105+, 18 statuses,
first shipped 2026-09-06, catalogue closed 2026-09-08; shipped 2026-09-09: the aspect forest 4.63 and
status presentation 12/18 -> 16/18, sect. 8 phases 2-3). As written 2026-09-08, what was NOT finished was the presentation layer
and one system: six statuses have no bound icon, ten of eighteen change nothing about how a body looks,
and the aspect forest (4.63) is designed and unbuilt, which is why 25 of 64 spells still read as
elementless. Pick this file up first: it carries the intent and every decision taken, so the three
review documents beside it are evidence rather than reading you must repeat.

**THE STATUS LINE ABOVE IS THE ONE THING IN THIS FILE THAT ROTS.** It read "designed, not started -
nothing is built, no code, no schema, no wire message" for two days after the first spell shipped and
three days after schema 96. Sort this effort by the CODE, not by this line
(`.claude/docs/documentation_standards.md` sect. 7).

**THIS FILE IS CANONICAL.** A long design session on 2026-09-05 settled ~19 further decisions
(sect. 4.12 - 4.30) and overturned several conclusions in the evidence documents. Where any of them
disagrees with sect. 4, **sect. 4 wins** - they are marked where they were corrected, but the marks
are a courtesy and this file is the authority. The first milestone is ONE spell: see sect. 5.

Index of this effort:

| file | what it holds |
|---|---|
| **this file** | intent, the settled decisions, the vocabulary, the phases, the blockers |
| `spell_system.md` | the cast pipeline, the `spells` table, and the 1999 mechanics read out of `working/reference/original/` |
| `spell_effects.md` | the outcome vocabulary, status_effects, and the argument for sharing it with items |
| `spell_rendering.md` | what the renderer can already do, the render contract, the multi-hit beat schedule, and the mockup states |

## 4.0 Decisions index (added 2026-10-29, HB-0773)

Numbers are cited from `decisions/` and `src/` and never change. Physical order: 4.1-4.49 in sect. 4, 4.39 after 4.49, 4.50-4.82 AFTER sect. 8 (search for the number; 4.35 is a `###` heading inside sect. 4).

- 4.1 - Spells are addressed by a display id
- 4.2 - The server owns the spell's NAME and its DESCRIPTION
- 4.3 - Multi-hit is server-authored and fully configurable
- 4.4 - A tick is an instant resolution, and re-checks its targets
- 4.4a - A BEAT resolves at its own offset, not with the tick
- 4.4b - A beat GRAZES a target that is mid-step
- 4.5 - Where the numbers live
- 4.6 - INT gates LEARNING, not casting
- 4.7 - The 1999 values are DEFAULTS the server may override
- 4.8 - The outcome vocabulary is SHARED with items, not a spell silo
- 4.9 - Multi-hit renders from a server-authored beat schedule
- 4.10 - The effects schema document was fiction and has been rewritten
- 4.11 - The spell's NAME is drawn over the caster's head
- 4.12 - The status catalog is `status_effects`, and it is SHARED with items
- 4.13 - `player.db.character_spells` is addressed by internal NAME
- 4.14 - Rows are validated at world entry and on every map change
- 4.15 - Names are matched with a BINARY compare plus a lowercase `CHECK`
- 4.16 - Magnitudes are a RANGE, not dice
- 4.17 - Learning is PERMANENT; losing the INT disables, never unlearns
- 4.18 - The resolve broadcast is ONE `spell_cast_resolved`
- 4.19 - `circle` is 0-9 and banded by QUANTILE
- 4.20 - `display_id` is TEXT, and stays a separate column from `spell_name`
- 4.21 - `category` replaces the `offensive` boolean
- 4.22 - Two acquisition gates, `learnable` and `buyable`,
- 4.23 - The rune circle is drawn for EVERY caster
- 4.24 - Beats are culled at the client's TILE RENDER radius, not at the visible edge
- 4.25 - The spell book is rebuilt; the current one goes dormant behind debug
- 4.26 - Two faces, and the split is measured
- 4.27 - Element colours are a new palette in `ui_colors.h`
- 4.28 - The tooltip is the ITEM tooltip's design, not a lookalike
- 4.29 - Mana, element and required INT stay LISTED; effect values are WOVEN into the description
- 4.30 - Blizzard is the whole first milestone, and the ONLY spell that exists
- 4.31 - The no-damage zone gates PLAYER ACTIONS, not damage arrival
- 4.32 - THE FROZEN WIRE CONTRACT
- 4.33 - The VISUAL footprint is DERIVED from the damage data, never authored separately
- 4.33a - CORRECTION, 2026-09-06: 4.33 went too far, and it is the root of most of this effort's visual
- 4.34 - PENDING SEED VALUES - live rows only, not yet in any migration
- 4.35 - an armed cast ends when the player ends it, and only then
- 4.36 - The force-attack modifier works the same for casting as for melee
- 4.37 - An arm made MID-STEP queues until the tile lands, and the queue holds exactly one
- 4.38 - The second wave of spells, and the two gaps it opens
- 4.39 - The THIRD wave: auras and timed statuses
- 4.40 - A spell's `id` is an arbitrary primary key. It does NOT track the 1999 magic number
- 4.41 - `remaining_ms` widens, and invented numbers are legitimate
- 4.42 - An outcome says whether it is DRAWN. Splash damage need not be visible
- 4.43 - The aura art assignment, corrected - and Defense Shield is a TINT of its greater form
- 4.44 - A beat's `offset_ms` is when the effect LANDS, not when the client starts drawing
- 4.45 - `beat_step_ms` becomes per-spell, and Blizzard's is 44
- 4.46 - One protection at a time, REFUSED at the gate, and no early removal
- 4.47 - The FOURTH wave: elemental status visuals, as a tint on the entity itself
- 4.48 - MULTI-STRIKE outcomes: N strikes scattered in an area, each with its own splash
- 4.49 - The four F2 spells' intended shapes
- 4.50 - THE REMAINING 31 SPELLS, specified by the user
- 4.51 - A SPELL PAYS FLIGHT TIME ONLY IF SOMETHING FLIES FROM THE CASTER
- 4.52 - CACHE FIRST: a new wire field needs a REASON, not merely a need
- 4.53 - EVERY STATUS HAS A BODY VISUAL. The icon bar is SELF-ONLY
- 4.54 - SPEED IS A CUMULATIVE FACTOR WITH A FLOOR AT 0.25
- 4.55 - THE STATUS PIPELINE: cache-driven, server-authoritative, client-drawn and interpolated
- 4.56 - TARGET RESOLUTION: ENTITY -> TILE, with a one-tile tolerance
- 4.57 - THE NO-DAMAGE ZONE GATES DAMAGE, NOT "OFFENSIVE"
- 4.57a - THE FLAG 4.57 ADDED WAS NEVER READ - THE RULING SHIPPED AS A NO-OP
- 4.58 - SAFE ATTACK MODE REPLACES PER-SPELL ALLY PROTECTION
- 4.59 - A PLACED FIELD IS SERVER-TIED AND ITS KILLS ARE NOBODY'S CRIME
- 4.60 - SCAN IS A STATUS QUESTION, NOT A DETECTION SWEEP
- 4.61 - THE 1999 BODY TINT IS A SELF-COMPOSITE, NOT A COLOUR WASH
- 4.62 - INVISIBILITY IS INDEFINITE AND IS SPENT BY ACTING
- 4.63 - ELEMENTS GAIN SUB-ELEMENTS, AND ENERGY IS THE NEUTRAL ELEMENT
- 4.64 - A RIDER'S FOOTPRINT IS ITS OWN DESIGN LEVER, NOT A COPY OF THE DAMAGE FOOTPRINT
- 4.65 - CONFUSION HIDES ALLEGIANCE; ILLUSION MAKES EVERYONE WEAR YOUR FACE
- 4.66 - A DURATION BELONGS TO THE STATUS; A SPELL VARIANT DIFFERS ONLY IN FOOTPRINT
- 4.67 - INVISIBILITY BREAKS AN EXISTING CHASE. IT IS A COMBAT ESCAPE, AND THAT IS THE POINT
- 4.68 - ABSOLUTE MAGIC PROTECTION MEANS ABSOLUTE, INCLUDING DAMAGE ALREADY INSIDE YOU
- 4.69 - THE WARD LOCKOUT IS A COST, BUT NOT THE ONE I CLAIMED - AND I NEARLY SHIPPED THE LIE
- 4.70 - SEVEN MORE SPELLS SIT ON THE SAME ACCIDENT 4.63 NAMED, AND 4.63 DOES NOT RULE ON THEM
- 4.71 - TWO SPELLS TESTED FOR THE FIRST TIME, AND NEITHER CAN BE USED AS SPECIFIED
- 4.72 - RESURRECTION WORKS, AND THE THREE BUGS BEHIND IT WERE ALL THE SAME OMISSION
- 4.73 - THE ELEMENT MODEL IS REWORKED: THREE DAMAGE SOURCES, FIVE FLAT ELEMENTS, NO SUB-ELEMENTS
- 4.73a - THE TREE HAS TWO ROOTS: PHYSICAL AND SPELL
- 4.73b - ELEMENTS ARE BASE TYPES; SPELL IS NOT A CONTAINER. THIS IS THE MODEL TO BUILD
- 4.74 - A FIELD IS THE APPLICATOR, THE STATUS IS THE DAMAGE, AND THE CHAIN OF COMMAND RUNS BACK TO THE
- 4.75 - "RESISTED" AND "IMMUNE" STAY NEUTRAL, WHATEVER THE ELEMENT
- 4.76 - AN INVISIBLE CHARACTER STILL SHOWS ITS STATUSES TO ITS OWN SIDE, AND ITS SHIMMER MUST ACTUALLY
- 4.77 - A HARMFUL STATUS IS AN ATTACK, AND A STATUS TICK'S KILL IS JUDGED
- 4.78 - A TICKING STATUS'S TOOLTIP STATES WHAT IT TICKS FOR
- 4.79 - DEATH CLEARS EVERY STATUS, AND AN INVISIBLE BODY'S RINGS AND SPARKS FADE WITH IT
- 4.80 - INVISIBILITY SHIMMERS THE WAY THE TREES SWAY, AND IT HAS ITS OWN TOGGLE
- 4.81 - A RE-CAST KEEPS THE STRONGEST AND THE LONGEST
- 4.82 - SPELL SOUNDS MATCH 1999, BOUND PER SPELL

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
- **Do not rename the visual effects.** ~135 baked asset names plus every `.claude/design/effects.md 10c`
  citation; `documentation_standards.md` warns against exactly that.
- `aura` is NOT available as a synonym - it is already a visual motion kind.
- Positive or negative is a **column on `status_effects`**, not two vocabularies. No `buffs` / `debuffs`.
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

**4.2 The server owns the spell's NAME and its DESCRIPTION.** Both are server-authored content, so
both live in the unified `localization` table (migration 0029) and reach the client through the
`loc_spell` cache resource - raw fallback until delivered, **never `lang.json`**. They follow the
ITEM convention exactly, which that table already documents as
`'<identifier>.<entity>.<field>'`:

    spell.blizzard.name          -- 'Blizzard'
    spell.blizzard.description   -- the tooltip prose, with the named placeholders of 4.29

That is the same shape as `item.dagger.name` / `item.dagger.description`, so no new mechanism is
introduced - only two new key prefixes and one new cache resource. Use the EXISTING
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

**4.4a A BEAT resolves at its own offset, not with the tick.** User, 2026-09-06 - and it corrects
4.3's premise rather than 4.4's intent.

4.3 justified one instant resolution by saying "the storm arriving over time is purely the client's
8-frame controller". **That expired when 4.32 gave the server the beat schedule.** The server now
authors the arrival itself - each beat carries an `offset_ms` of `chebyshev * 80`, measured at up to
**1120 ms** on a 13-tile cast - while still resolving the whole target set at t=0. So inside ONE tick
there is now a second of daylight between the truth and the picture, which is exactly the situation
4.3 asserted could not arise.

Two measured consequences, both reported by the user from play before anyone looked for them:

- A creature that walks into the storm's tail during that second is drawn under ice with **zero**
  chance of having been in the target set.
- A creature that WAS hit walks out before the visual reaches it, so a kill appears not to happen.

Compounding it, `entity.h:88-90`: during a move the server's tile is already the DESTINATION, so a
walking creature is drawn up to a full tile behind where the server has it.

**So a beat resolves whoever is standing on its tile when that beat lands.** This does not replace
`retarget_each_tick` - that still governs the TICK - it says a beat is the finer unit within one. It
is also the only reading under which 4.4's own sentence, "walking into a blizzard hurts, walking out
saves you", is true of the spell a player actually sees.

**4.4b A beat GRAZES a target that is mid-step.** User, 2026-09-06, refining 4.4a:

> "If the beat arrives as you are leaving the tile, it should still count, but maybe at a reduced
> value. If the beat arrives after you leave, no damage. If the beat arrives when you are just
> entering, reduced damage. If we arrive before the beat hits, full damage."

**The four cases are one rule.** A moving entity OCCUPIES BOTH TILES in proportion to how far through
the step it is, and a beat pays out `magnitude x occupancy` of the tile it lands on. With `p` = the
step's progress in [0,1]:

    occupancy(destination) = p
    occupancy(origin)      = 1 - p
    occupancy(stationary)  = 1

- leaving, beat on the origin -> `1 - p`, reduced
- already left (`p = 1`), beat on the origin -> 0, nothing
- just entering, beat on the destination -> `p`, reduced
- arrived before the beat -> 1, full

**The two occupancies sum to exactly 1**, which is the property that makes this safe: straddling two
tiles is neither an exploit nor a double punishment, and a player cannot dodge a corridor by timing
their steps to sit on the boundary.

**Do not reach for `entity::move_progress()` on the server without checking it.** `entity.h:88` says
the logical tile snaps on the step and **the slide is render-only**, so that fraction may be
permanently 1.0 server-side. The server's own primitives are `client_session::last_move_seconds`
(`world_runtime.h:108`) and the entity's move cadence; progress is `(now - last_move_seconds) /
step_seconds`, clamped. The origin tile is the destination minus one step in the entity's facing.

**Open, and flagged rather than decided**: a straddling target struck on both tiles takes two partial
hits that total one full hit, but consumes TWO of its `max_hits_per_target_*` budget. Charging the cap
fractionally would be fairer and fiddlier. Counting each partial as one hit is the recommendation
until it plays badly.

There is deliberately NO minimum: a beat catching 5% of you deals 5%. A floor would reintroduce, in
miniature, the all-or-nothing edge this decision exists to remove.

**4.5 Where the numbers live.** `spells` carries what it takes to CAST and how the cast sequences -
`internal_name`, `display_id`, circle, mana, cast time, cooldown, range, target kind, the multi-hit
knobs. `spell_outcomes` carries what HAPPENS, one row each with its own magnitude, splash radius and target
selector. Fire Ball is two outcome rows, because its centre hit and its splash carry different
magnitudes and one `area` column cannot express that.

**4.6 INT gates LEARNING, not casting.** There is no INT test in the 1999 cast handler. INT is the
hard gate on acquiring a spell; casting ability is then derived from INT per CIRCLE, so `spells` needs
a circle/tier column. **Extract the per-circle formula from `working/reference/original/` verbatim** - it is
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

**4.10 The effects schema document was fiction and has been rewritten.** `.claude/design/effects/schema.md`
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

**It sits too low, and it needs its OWN offset** (user, 2026-09-06): *"the spell text should sit
higher above the player. I would say at least 15px more minimum"*. It currently shares the say
bubble's `say_bubble_foot_offset = 65` (`say_bubbles.h:35`), which is the original's `sY - 65` for
CHAT. A cast announcement is not chat and should not be moved by changing that constant - raising the
say bubble too is a change the user did not ask for. It wants a separate cast-announcement offset,
and 15px is the stated FLOOR rather than the target.

One trap when setting it: world text is now scaled by `world_text_scale` (`1 / camera_zoom`, so 0.8
at the default 1.25), and the user made this observation against a client that predates that change.
So the number is a SCREEN measurement to satisfy at the default zoom - at least 15px above where the
text sits today - and the world-space constant is derived from it, not the other way round. Measure
it rather than computing it blind.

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

**4.12 The status catalog is `status_effects`, and it is SHARED with items.** A poison is a poison
whoever applied it, so the catalog is not spell-scoped even though the OUTCOME tables are. The
reference column is `status_effect_id`, never a bare `effect_id`. This overrides sect. 3's
"`status`, not status effect" wording: the compound reads unambiguously and does not collide with the
visual layer.

**4.13 `player.db.character_spells` is addressed by internal NAME.** Columns: `id` (autoincrement),
`account_id`, `character_id`, `internal_spell_name`. **Unique on `(character_id,
internal_spell_name)`** - `account_id` is a checked convenience for account-wide queries and for
catching a mismatch, never part of identity. It is the SINGLE SOURCE OF TRUTH for a character's book;
nothing else is consulted and nothing is cached ahead of it. The 1999 `m_cMagicMastery[100]` byte
array is deliberately not reproduced: a fixed-width array indexed by magic number is primitive and
ties the store to the numbering.

**4.14 Rows are validated at world entry and on every map change** - a row naming a spell that no
longer exists is logged and deleted. **The sweep deletes only for NON-EXISTENCE.** It must never
delete because a requirement is unmet: losing the INT disables a spell, it does not unlearn it.
Conflating the two would destroy a purchase the moment a player swapped a stat item.

**4.15 Names are matched with a BINARY compare plus a lowercase `CHECK`** on both
`spells.spell_name` and `character_spells.internal_spell_name`. A drift becomes impossible to author
rather than tolerated at read time - which matters because the sweep in 4.14 would otherwise delete a
legitimately learned spell over capitalization. See bug 0008.

**4.16 Magnitudes are a RANGE, not dice.** `magnitude_min` / `magnitude_max` / `magnitude_bonus`
replace the `dice/sides/bonus` triple everywhere. Dice notation encodes a DISTRIBUTION in the
content, so an author picking `3d6` over `1d16+2` is silently choosing a probability curve while
appearing to choose a damage range. **Data declares the range; code owns the curve** - and there is
deliberately no distribution column until a second curve actually exists. The 1999 seed converts
mechanically, and the bonus is EXCLUDED from the range because it is its own column:
`min = dice x 1`, `max = dice x faces`, `bonus = bonus`. (An earlier draft of this line folded the
bonus into min and max, which contradicted the very next sentence and would have double-counted it -
corrected 2026-09-05 after the SQL agent caught it.) Bounds survive exactly; the
shape between them does not (`3d6` clusters, a flat 3-18 does not), so damage reads swingier at
identical numbers. `magnitude_bonus` stays a separate column because `scale_percent_per` scales the
ROLL - the bonus is a guaranteed floor MAG does not multiply. Blizzard's `5d1+20` is the proof the
notation was hiding something: five ONE-sided dice, i.e. a flat 25.

**4.17 Learning is PERMANENT; losing the INT disables, never unlearns.** Amended 2026-10-23 (HB-0732, user):
the one revocation is the GM `/forgetspell`, sent as `spell_forgotten` (0x0235, u16 spell_id, owner only); no
gameplay path unlearns. No `disabled` column - castability is DERIVED as `learned AND character.int >= spell.required_int`. A
stored flag is wrong the instant INT moves through equipment or allocation. The client greys the row
itself (it holds `required_int` and its own INT, so no round trip); the server still enforces it at
cast gate 4; the refusal is the existing `int_too_low` notice.

**4.18 The resolve broadcast is ONE `spell_cast_resolved`** carrying `cast_id` plus `beats[]` of
`(tile, offset_ms, variant, target_id)`. This settles the conflict with `spell_system.md` 6.3, which
described one message per resolution: that shape has no `cast_id`, so an outcome cannot reference the
cast that caused it, and per-observer beat culling is not expressible in it.

**4.19 `circle` is 0-9 and banded by QUANTILE.** Stored as displayed, so no read site does a
plus-or-minus one: `circle INTEGER CHECK (circle BETWEEN 0 AND 9)`. **Measured, and this is the
load-bearing half:** the 65 authored spells have `ReqInt` 0-200 and are heavily bottom-loaded, so
equal-WIDTH bands put 23 spells on one circle and two on three others - which needs a scrollbar and
empties its neighbours. Ten equal-COUNT groups give 6 or 7 a page, which is the figure the book's
design rests on. Even so it is a first pass for review: quantile banding makes a circle a relative
rank rather than an absolute difficulty. `cast_range_tiles` has no 1999 analogue and is hand-assigned.

**4.20 `display_id` is TEXT, and stays a separate column from `spell_name`.** Verified against the
real `data/spells.json`: the catalog is string-keyed (`"id": "blizzard"`) and contains no integer ids
at all. The wire is unaffected and still carries no strings - gameplay messages carry the integer
`spell_id` and the client resolves the display id from its own cache row. Separate from `spell_name`
because two spells may share one authored look (`heal` and `great_heal` ship byte-identical entries).

**4.21 `category` replaces the `offensive` boolean.** A three-value `spell_category` enum -
`support`, `offensive`, `defensive`. Verified in `Magic.cfg`: all three are authored and in use
(0 = 10 spells, heals and utility; 1 = 50, attacks; 2 = 5, protections). A boolean collapses 0 and 2
together, losing the distinction between a heal and a shield. The gameplay rule is unchanged: the
no-magic-tile refusal becomes `category == offensive`, which is what the 1999 check meant.

**4.22 Two acquisition gates, `learnable` and `buyable`,** replacing `is_learnable` plus the
`learn_cost = -1` sentinel. One column doing two jobs made "free to learn" and "not for sale"
indistinguishable. `learnable 0, buyable 1` is incoherent and the seed validator rejects it.
**Admin bypass is not a column** - it is a permission check at the grant site, because the gates
describe the content and who may ignore them is a property of the actor.

**4.23 The rune circle is drawn for EVERY caster**, off `spell_cast_begin`, which carries `caster_id`
and the authoritative `cast_ms`. `cast_ms` rides the wire even while cast speed is static, because
the observer must pace the circle to a number the SERVER chose; deriving it from the client's
`spell_charge_seconds = 1.28` is exactly the constant sect. 2 says must move. The caster is rooted
for the wind-up, so the effect spawns at a fixed point and needs none of the six renderer gaps. **It
does need a stoppable one-shot (IS-0011):** `spawn_once` returns no handle, so a remote cast that is
cancelled, dies or leaves view mid-wind-up leaves a circle burning on empty ground. The wind-up voice
plays for remote casters too.

**4.24 Beats are culled at the client's TILE RENDER radius, not at the visible edge.** Culling at
what is on screen causes pop-in; the render radius already reaches past every corner of the view
(14 tiles at zoom 1, where the farthest corner is ~12.7). The server streams a few tiles past it,
exactly as `object_aoi_radius_tiles` (30) already does against the client's 27-tile object radius.
**Derive the radius from the render radius, never duplicate it as a constant** - the two failure
modes are silent opposites, too tight is pop-in and too loose is a leak. It inherits the existing
zoom assumption: the client radius scales with zoom and the server's does not, so pin to the maximum
supported zoom as the object AOI already does.

**4.25 The spell book is rebuilt; the current one goes dormant behind debug.** Today's book is two
tabs (Effects / Magic) and its own header calls it "the dev spell book... a verification harness" -
it was never player-facing. The replacement pages by CIRCLE, as a bottom strip of plain text 0-9 in
`avqest.ttf`, equally spaced across the full width, never wrapping (the panel widens instead), with
four font colours for normal / hover / pressed / current. The wheel is REGION-AWARE (2026-09-07, when circle 5 first filled up): over a list that overflows the page it scrolls that list, and over the circle strip or a list that fits it changes circle. Neither wraps. The page shows EIGHT rows, not seven - eight is the deepest any circle reaches across the full 64-spell catalogue, so in practice no circle scrolls and the scroll is the safety net for spell 65 rather than the mechanism.
Rows carry the spell name in `black_chancery.ttf` with its element beneath in the element's colour,
indented and smaller, and the mana cost on the right; there is no MP pool in the dialog. A spell that
cannot be cast still shows, greyed, with its reason. **Right-click in the WORLD clears the arm** -
there is no Clear button. The old Effects tab survives wrapped in `DEF_CLAUDE_TESTING`.

  *Measured, as built (moved from `spell_book_dialog.cpp` by the 2026-09-28 short-comments sweep).* The
  name column (`name_column_width` = 207) is the constraint the design measured: the longest 1999 spell name
  sets at 133 logical px in black_chancery, so 207 leaves it a third of the column spare and the row is
  bounded VERTICALLY - the circle strip, not the name, is what can widen the panel. The eighth row could not
  be bought by condensing the row: a row is row_pad_top 3 + name 19 + element 11 + row_pad_bottom 5 = 38
  logical px, the two text lines sit flush, so the only slack is the 8 px of padding. Eight rows in the old
  266 px list need a 33 px row, leaving 3 px between one row's element line and the next row's name - the
  two faces' ink boxes touching - so the panel grew by one row (38 px) instead.

**4.26 Two faces, and the split is measured.** Spell names and the overhead cast name take
`black_chancery.ttf`; **the panel TITLE stays on the kit face** (`font_title`) - an earlier draft of
this decision put the title on Black Chancery too, and `coding_standards/ui-kit.md` says dialog
titles come from the kit. The kit wins: one dialog with a different title face is exactly the drift
that rule exists to stop, and the user's request was for the spell book's TEXT, which is the rows.
One line to reverse if that reads wrong in place. the circle numerals take `avqest.ttf`. Neither is a new dependency -
both ship in `general.hba` and Black Chancery is already `font_cache::damage`. The reason for the
split is that **Black Chancery has old-style figures**: across a 1000-unit em its digit baselines
vary by 254 units (3 4 5 7 9 descend, 6 8 ascend) against Avqest's 13. It also has NO `GSUB` table,
so there are no lining alternates to switch to. Damage numbers keep Black Chancery - a floating
number is not aligned against anything, so there the bounce reads as intentional.

**4.27 Element colours are a new palette in `ui_colors.h`.** None exist today. They have two
consumers, not one: the book row and the floating damage number, which `spell_hit` already carries
`element` for. Proposed: earth `#8fa05a`, air `#a9c9dc`, fire `#e0703a`, water `#4fa8e8` - water
deliberately more saturated than the mana figure beside it.

**4.28 The tooltip is the ITEM tooltip's design, not a lookalike.** Same primitives at the same
numbers - `tooltip_fill_color` `rgba(18,16,15,230)`, `tooltip_border_color` `rgba(150,138,116,245)`
at 1px, radius 4, padding 10x8, `tooltip_divider_color` for the rule. Stat rows are inline
`Label: value`, left aligned; the item's split type row is dropped, since the book already says it is
a spell and which circle it is on. One binding changes: the name pins to `damage` rather than
`body_bold`. **The name/body size ratio does NOT follow the item scales** (1.025 vs 0.925): a
calligraphic face has no bold and a small x-height, so the body sits at roughly 0.62 of the name and
the hierarchy comes from size rather than a weight the face does not have. Shown after a **1 s** hover. **There is no existing dwell precedent for this and an earlier draft
of this line wrongly claimed one** (the client agent checked rather than believing it): item
tooltips appear INSTANTLY, and the only dwell in the tree is `hint_dwell_seconds = 0.45` for
settings hints. 1 s is a deliberate choice, longer than the hint dwell because a spell row is
scanned in passing and a tooltip that fires while paging would fight the reader. `tooltip_restriction_color` - already documented as "a
restriction the current player VIOLATES" - carries the unmet INT requirement.

**4.29 Mana, element and required INT stay LISTED; effect values are WOVEN into the description.**
The description is server-authored content - `spell.<name>.description` in the unified
`localization` table, exactly as items do (4.2) - carrying **named** placeholders (`{damage_min}`,
`{status_duration}`), never positional - a translator reordering the sentence must move each value
independently. **The constraint this creates:** a description can only reference values the client
holds, and splash magnitudes, scaling, status magnitudes and permissions are deliberately withheld
from the cache row. A placeholder for a withheld value cannot resolve - so either the tooltip does
not say it, or that value earns a place on the cache row deliberately.

**4.30 Blizzard is the whole first milestone, and the ONLY spell that exists.** Migration 0055 seeds
Blizzard alone plus the freeze status it needs - not the other 64, and **no seeded rows for any
other spell exist anywhere.** It is the right subject precisely because it is awkward: a line, an
area and an aimed tile, three damage entries plus a status rider, per-target hit capping, and an
existing 24-shot choreography. A pipeline that carries Blizzard carries Magic Missile trivially; the
reverse is not true. **The spell book's rendering is exercised with hand-written fixture rows held
CLIENT-SIDE under `DEF_CLAUDE_TESTING`** - spanning circles, long names, all four elements and the
disabled state - so paging, spacing and the circle strip can be checked without any database, server
or migration involvement. Those rows are never persisted and never reach a release build.

**4.31 The no-damage zone gates PLAYER ACTIONS, not damage arrival.** The user's, 2026-09-05, and it
settles what the phase-0 refactor exposed as a suspected bug.

- **An offensive SPELL is refused in a no-damage zone**, exactly as a player's melee swing already
  is. That is cast gate 7 (`maps.damage_allowed` plus the per-tile flag, for a spell whose
  `category` is offensive), and it is the half that still has to be built.

  **MEASURED 2026-09-06: no no-damage zone exists in the data today.** All 79 rows in
  `world.db.maps` carry `damage_allowed = 1`, and a byte scan of all 79 compiled maps in
  `bin/server/maps` found ZERO tiles with the `nodamage` (0x08) attribute bit - `map_file.h` even
  says the flag is "authored by the map compiler later". So gate 7 must still be written, but it
  is **unreachable content**: nothing can exercise it until a map authors the flag. Build the gate,
  and do not expect a test to prove it fires.
- **Creatures are NOT gated, in either direction.** A monster may damage a player and a player may
  damage a monster inside a no-damage zone. This is deliberate, not an oversight: keepers are
  expected to attack hostile wild creatures that come too close, which is creature-versus-creature
  damage happening inside a town.

So `creature_attack` and `creature_attack_creature` never consulting `damage_allowed` is **correct
behaviour and must stay**. The server agent flagged it as a suspected bug during phase 0 and left it
untouched, which was the right call; it is now settled as intended.

The consequence for the refactor: **the zone check must NOT move inside `apply_health_delta`.**
`spell_effects.md` sect. 8 recommends exactly that, and it is wrong for this reason - that function
sees damage ARRIVING and cannot tell whose action caused it. The rule lives at the action gate,
where the actor is known: `handle_attack` today, and the cast validation for spells.

**4.32 THE FROZEN WIRE CONTRACT.** Frozen 2026-09-06, phase 2, **and corrected the same day before
any code was written.** The ids this section originally assigned - `0x00B6`-`0x00BB` - were WRONG:
four of the six were already live shipping messages (`entity_status_changed` 0x00B6,
`stance_change_request` 0x00B7, `facing_change_request` 0x00B8, `entity_facing_changed` 0x00B9), so
building it literally would have silently redefined stance, facing and identity. The server agent
checked the enum before writing a line, sent the client agent a `stop`, and shifted the block into
the first free contiguous run. **Every field layout below is exactly as frozen; only the ids moved.**
`entity_status_changed` was also already a NAME in use, meaning "this entity's mutable identity
changed", so the status message is `entity_status_effects`. Both sides build to exactly this and
neither deviates without it changing here first. **`src/shared/net/protocol.h` is written by the
SERVER agent only** - it is shared code and two agents editing it collide; the client agent consumes
the structs and does not add them.

Variable-length follows the `inventory_update` precedent (`protocol.h:1748`): a `std::vector<T>`
member with hand-written `serialize()` / `deserialize()`, count as a `u16`.

    spell_cast_request  = 0x00BA   // client -> server
        uint16 spell_id            // world.db spells(id), from the client's cache
        uint32 target_id           // entity target; 0 when ground-aimed
        uint16 tile_x, tile_y      // the aimed tile; 0 when entity-targeted
        uint8  direction           // caster facing at request time (0-7)

    spell_cast_begin    = 0x00BB   // server -> everyone who can see the caster
        uint32 caster_id
        uint16 spell_id
        uint32 target_id
        uint16 tile_x, tile_y
        uint8  direction
        uint16 cast_ms             // AUTHORITATIVE wind-up. The client paces the rune circle and
                                   // the charge animation to THIS, never to its own constant.

    spell_cast_resolved = 0x00BC   // server -> everyone who can see either end
        uint32 cast_id             // ties every later outcome to this cast
        uint32 caster_id
        uint16 spell_id
        uint16 origin_x, origin_y  // where the visuals launch from
        uint8  direction
        vector<beat> beats         // u16 count, then each beat:
            uint16 tile_x, tile_y
            uint16 offset_ms       // from the RESOLVE, not from the begin
            uint8  variant         // which of several authored looks; 0 = default
            uint32 target_id       // 0 = a ground beat. An id the viewer does not know is
                                   // drawn at its tile with the id ignored - it is an anchor,
                                   // never a hit list.

    spell_hit           = 0x00BD   // server -> everyone who can see the target
        uint32 cast_id             // the cast that caused it
        uint32 caster_id
        uint32 target_id
        uint16 spell_id
        uint8  element
        uint8  result              // 0 resisted, 1 landed, 2 immune / no-damage zone
        uint8  killed
        int32  amount              // damage, or healing as a negative

    spell_learned       = 0x00BE   // server -> the owning client
        uint16 spell_id
        uint8  result              // 0 learned, 1 refused AT LEARN TIME. Never revokes (4.17).

    entity_status_effects = 0x00BF // server -> everyone who can see the entity
                                   // NOT 'entity_status_changed' - that name is TAKEN by a live
                                   // message meaning "mutable identity changed" (PvP milestone).
        uint32 object_id
        vector<active> statuses    // u16 count, then each:
            uint16 status_effect_id
            uint16 remaining_ms
            uint8  stacks
                                   // An EXPLICIT LIST, not a bitfield, and always the COMPLETE
                                   // current set - the client replaces its view wholesale and
                                   // never accumulates. An empty list means "nothing on them".

**AMENDED 2026-09-06 - the cast is TWO messages, because the wind-up starts before the aim exists.**
The user's spec, and it is the original's own flow: *click the spell -> the wind-up begins; click the
target tile -> the wound-up spell fires.* `Game.cpp:32491` sends the motion command at SELECT time
(starting the wind-up and pushing the spell name overhead), then sets `m_bIsGetPointingMode = true`;
the aim arrives on a later click. A single request carrying the aim cannot express that - it can only
be sent once the aim exists, which is after the wind-up should already be running.

    spell_arm_request     = 0x00C3   // client -> server, on selecting the spell in the book
        uint16 spell_id
        uint8  direction               // the caster's facing at arm time

    spell_release_request = 0x00C4   // client -> server, on clicking the target
        uint16 spell_id                // must match what is armed; a mismatch is dropped
        uint32 target_id               // entity target; 0 when ground-aimed
        uint16 tile_x, tile_y
        uint8  direction

**The ids above are the SECOND assignment.** This amendment first said `0x00C0`/`0x00C1`, which are
already `cache_sync_request` / `cache_sync_response` - an arm request would have been indistinguishable
from a cache sync and silently broken the content-cache handshake. The server agent checked the enum
before writing, exactly as it had for the first freeze's collision at `0x00B6-0x00BB`. **That is twice
the PM has assigned ids without reading `message_id` first; read it before proposing any id.**
`spell_cast_request` (0x00BA) is removed and its id left PERMANENTLY DEAD, so a stale client's cast is
dropped rather than misparsed as an arm.

**`spell_cast_resolved` gains `uint16 aim_x, aim_y`** (after `direction`, before the beat list). The
split took the aim off the wire: it used to ride `spell_cast_begin`, which is now sent at arm time
when no aim exists. It is **not recoverable from `beats[]`** - those are the union of every outcome's
tiles with no marker of origin, so the farthest beat is an area CORNER that moves with the cast angle.
This restores information the split destroyed rather than adding anything new.

`spell_arm_request` runs the gates that need no aim - known, mana, cooldown, INT, alive, not already
casting - and on success the server starts the wind-up and broadcasts `spell_cast_begin` exactly as
it does today. `spell_release_request` runs the aim-dependent gates (range, in-bounds, zone,
permission) and resolves. **`spell_cast_request` (0x00BA) is retired**; every other message and every
field layout is unchanged.

Two consequences to build for, both of which the original had:

- ~~**An armed cast that is never released expires** after `spell_arm_aim_window_ms` = 2000.~~
  **SUPERSEDED 2026-09-06 by 4.35 - there is no expiry.** An arm now lasts until it is cast or
  cancelled, and the constant is deleted rather than raised. The reasoning that survives from this
  bullet is only that an absolute bound would have had to exceed the longest `cast_ms` in the
  catalogue; the reason it existed at all - "the only escape from a mis-click, since the contract
  carries no cancel message" - is exactly what 4.35 removes, because the contract now carries one.
  Read 4.35, not this bullet.
- **A refusal arrives at either step, and they differ.** A refused ARM leaves the caster unarmed and
  unrooted with no `spell_cast_begin` sent. An AIM refusal (out of range, no valid target, forbidden)
  leaves the cast **still armed**, so the player re-clicks without burning another wind-up. Only the
  fizzle roll and the expiry disarm.

**The aim tile is NOT walkability-checked** (user, 2026-09-06). Casting is unrestricted by terrain;
only MOVEMENT is restricted. A player standing at the edge of unwalkable ground aims PAST a target so
a line spell's corridor passes through it - the standard use of such a spell - and refusing an
unwalkable aim makes every terrain edge unplayable for a caster. It also conflates two unrelated
rules: where a body may stand, and where a spell may land. Aim at water, a wall or a cliff freely.

The same applies to resolution: the corridor and area tile collections must NOT filter on
passability either, or ice would fall in a corridor with holes wherever it crossed water. Nothing
changes mechanically - damage lands on entities, which cannot stand on unwalkable ground anyway -
but the beats should cover the full footprint so the visual is continuous.

### 4.35 - an armed cast ends when the player ends it, and only then

Reported by the user 2026-09-06 as two faults in one flow. The contract as frozen had **no cancel of
any kind**, so an armed cast could be abandoned only by outliving it:

- **The wind-up roots the caster**, and `handle_move` refuses the step (`move_reject` reason 5). A
  player who changes their mind is stuck.
- **A right-click abandons the arm on the CLIENT only.** The client tears down its pose, circle and
  voice; the server still holds the caster armed and rooted, and - measured by the client agent -
  silently DROPS the next `spell_arm_request` at gate 1, so the player clicks a spell and nothing
  happens at all.
- **The 2000 ms aim window is wrong.** An armed spell waits for its aim; it does not decay.

**Three rules replace it.**

**(a) An arm lasts until it is cast or cancelled.** `spell_arm_aim_window_ms` is deleted, not raised.
There is no expiry, because with (b) and (c) there is always an exit under the player's hand. A
CHANNELED spell would instead last exactly as long as the channel does - **no spell is channeled
today**, so nothing implements that; it is recorded so the window is not reintroduced as the place to
hang it.

**(a2) The exhaustive list of what ends an armed cast** (user, 2026-09-06): it is **cast**, or the
player **cancels**, **moves**, **is hit**, **dies**, or **logs out**. Nothing else, and above all not
a timer.

**TAKING DAMAGE CANCELS THE CAST.** Any negative HP delta arriving at the caster ends an armed or
winding cast; a heal does not, and neither does a delta of zero. This has one natural home - the
single `apply_health_delta` entry point every HP change already routes through - so it is one check
in one place rather than a hook at each damage site. It is also the reason that extraction was worth
doing.

**(b) Moving cancels the cast.** A move request arriving while a cast is armed or winding cancels it
and then proceeds as a normal move. No mana is lost (mana is spent at resolution). This is the 1999
convention - you move, you lose the cast - and it needs no new client message.

**(c) Right-click cancels on the SERVER, not just on screen.** A new client message says so:

    spell_cancel_request  = 0x00C5   // client: drop my armed cast (right-click, or any local abandon)

Observers need telling either way, since `spell_cast_begin` started their rune circle and nothing
would ever end it:

    spell_cast_cancelled  = 0x00C6   // server -> everyone who got the matching spell_cast_begin
        uint32 caster_id

**No `action_notice` accompanies a cancel.** All three routes are things the player just did, and
their own client already knows which one it was; `spell_cast_cancelled` is the whole story, and the
client decides whether to say anything. Sending `cast_interrupted` here would print an interruption
message on every deliberate right-click.

**And a re-arm while armed REPLACES the arm** rather than being dropped. Selecting a second spell is
the player saying "that one instead"; the old arm is cancelled (broadcast included) and the new
wind-up starts. Silently dropping it is the failure the client agent measured.

**Four points the contract did not pin down, settled with the server half (2026-09-06) and binding
on the client half:**

1. **A move cancels on request ARRIVAL, before the move is validated.** A step then refused for
   terrain, a lost tile race or paralyze still ends the cast. The client abandons the cast on move
   INTENT, so a server that kept the cast on a refused step would hold a rooted caster the client
   had already let go of - the exact fault 4.35 exists to fix.
2. **A re-arm cancels before its own gates**, so a re-arm refused for cooldown / mana / INT still
   loses the old cast. Same reasoning: the player's selection has already moved, so the server may
   only end up holding the new cast or nothing.
3. **A fizzle broadcasts `spell_cast_cancelled` too.** It is a cancel route, and previously its rune
   circle burned the full `cast_ms` on every observer. Its `action_notice cast_failed` is unchanged.
4. **A RELEASED but unresolved cast is still cancellable.** Aiming during the wind-up leaves the
   caster rooted for up to `cast_ms` more; without this there is an uncancellable window in the most
   common fast-play case, which is the original complaint. "Until it is cast" means until
   `spell_cast_resolved`, not until the aim is sent. **This makes the client's `cast_click_ignored`
   `reason: "cancel_too_early"` obsolete** - a right click is never too early now, and the client
   must send `spell_cancel_request` for it rather than swallowing it.

**A LOST PACKET MUST NEVER STRAND A PLAYER** (user, 2026-09-06, reported from live play: *"the spell
gets canceled but doesn't clear on the client, which makes the player unable to move attack or right
click to clear, requiring a switch character or logout"*). Handling `spell_cast_cancelled` is
necessary and NOT sufficient, so the contract carries both halves:

- The broadcast clears everything for the named caster - arm state, released flag, charge pose, rune
  circle, cast voice, overhead name, and for our own caster the book highlight and the cursor.
- **A local abandon is never gated on a server reply.** A right click tears the local state down
  UNCONDITIONALLY *and* sends `spell_cancel_request`; it never sends and then waits for permission to
  stop. The server is authoritative about whether the CAST happens - it must not be the only thing
  that can release the CLIENT'S input.

The failure this prevents is not a cosmetic desync: it strands the character until logout, and it
appeared the moment the server learned to cancel on damage while the client still could not hear it.

`cast_interrupted` (15) consequently means strictly **the world took your cast** - death or warp -
and never a player's own cancel.

**0x00C5 and 0x00C6 were verified free against `message_id` before being written here** - the
assigned run stops at `0x00C4` and resumes at `0x00D0`. The two previous id assignments in this
document both collided with live shipping messages, and both were caught by an agent rather than by
the PM: read the enum before proposing an id.

**Rejections reuse `action_notice`**, extending the existing `notice_code` enum
(`protocol.h:1574-1586`) rather than inventing a second channel: `spell_not_known = 10`,
`not_enough_mana = 11`, `spell_on_cooldown = 12`, `out_of_range = 13`, `no_valid_target = 14`,
`cast_interrupted = 15`, `cast_failed = 16`, `magic_forbidden = 17`, `int_too_low = 18`. An
anti-cheat rejection (a forged spell id, a cast of an unlearned spell) is dropped SILENTLY and
logged, exactly as `handle_attack` does.

**This section originally contradicted itself** by assigning `spell_not_known = 10` and also saying
an unlearned cast is dropped silently. The explicit rule wins: **silent and logged.** The code stays
defined because the ACQUISITION path needs it - refusing to teach a spell is a legitimate visible
answer; casting one you were never taught is a forged request and gets no reply.

**The cache carries three TOOLTIP numbers, resolved server-side from the outcome set at cache-build
time**, so the client gets what it must display without ever seeing an outcome row:

    tooltip_damage_min   // first `damage` outcome: magnitude_min + magnitude_bonus  (Blizzard: 23)
    tooltip_damage_max   // first `damage` outcome: magnitude_max + magnitude_bonus  (Blizzard: 72)
    tooltip_status_ms    // first `apply_status` outcome's duration_ms               (Blizzard: 2000)

This settles the `{status_duration}` gap the SQL agent flagged: the placeholder resolves from
`tooltip_status_ms`, and the client still never learns splash magnitudes, scaling, permissions or
`retarget_each_tick`. They are TOTALS a player sees, not the bare roll, because that is what a
tooltip means.

**Two columns both carry an area and they are NOT interchangeable** - also flagged by SQL, and a
real trap:

- `spells.area_x_tiles` / `area_y_tiles` are the CLIENT'S ground-preview footprint, shipped on the
  cache row. Half-extents, so Blizzard's 3/3 previews as 7x7.
- `spell_outcomes.radius` is what the RESOLVER reads to find targets.

**The server must never read the spell columns to resolve, and the client must never be sent the
outcome radius.** They agree today by authoring and could legitimately diverge tomorrow.

**The character's spell book reaches the client as a `spell_learned` burst at world entry** - one
per known spell, `result = 0`. This section originally had no way to tell a client WHICH spells its
character knows: the cache says what spells EXIST, and `character_spells` never crossed the wire, so
the book could not gate a row and the client could not arm a cast. Found by the server agent while
building, and closed without changing a layout. It does not violate 4.17: it still never revokes, and
a spell whose INT requirement is unmet is still SENT, with the client greying it.

**Cast gate 7 (the no-damage zone) is built but unreachable.** Write it - `maps.damage_allowed` plus
the per-tile flag, for a spell whose `category` is offensive - and expect no test to prove it fires
(4.31). Creatures are never gated, in either direction.

**4.33a CORRECTION, 2026-09-06: 4.33 went too far, and it is the root of most of this effort's visual
bugs.** User, after a day of them: *"we need to make all spells match the speed and general
visualizations of each of the already locally authored spells"* - and *"that was the whole goal to
begin with"*.

4.33 is right that the server owns WHERE damage lands, and that the client must not invent a second
footprint. But it was read as the server owning THE LOOK, and the authored art - the choreography in
`data/spells.json`, playable today on the dev Magic tab - quietly stopped being the specification.
`spell_player::cast_beat` ignores the entry's `count` and `spread` entirely; the flight speed came
from the server's ramp rather than the authored `speed_tiles`. Every one of these has the same root:

- Blizzard's corridor width could not be tuned, because `path_width` is read only on the LOCAL path.
- Energy Bolt drew nine projectiles - one per splash tile.
- Chill Wind drew twenty-five gusts; Mass Magic Missile drew 392 missiles.
- Ice Strike then drew ONE, because collapsing to a single beat also discarded its authored `count 21`.
- Bolts flew at 12.5 tiles/sec against an authored 24, and waited out their offset before starting.

**The corrected rule: the ART is the specification for the LOOK; the server is the authority for the
FOOTPRINT and the TIMING.** A wire cast should reproduce what the Magic tab plays - same shot count,
same spread, same speed - while the damage lands where and when the server says. Where the two must
agree on one number, **the server's is DERIVED from the art**, not the reverse: `beat_step_ms` comes
from `1000 / speed_tiles`, so a spell arrives exactly as its own animation carries it.

The test is now concrete rather than a matter of taste: **play a spell on the Magic tab, cast it for
real, and compare.** If they differ, the client is wrong - and if the Magic tab itself looks wrong,
the ART is wrong, which is a cheaper fix than either.

**4.33 The VISUAL footprint is DERIVED from the damage data, never authored separately.** The user's,
2026-09-06: *"if we change something about the spell's damage, i.e. its radius or something, I would
want the visual to change too, not just the damage tiles. This gives it a more real feel."*

So `spells.json` is a **template of defaults**: it says WHICH ART and HOW IT MOVES - the falling
shards, `spawn_height 220`, `fall_ms 269`, the layer picks, the jitter feel - and the server row says
HOW BIG. A spell with no server row falls back to the authored numbers; a spell with one takes its
footprint from the database. Retuning `radius` moves the ice as well as the damage, in one edit.

The point is not tidiness. **A visual that is authored independently of the damage will drift from it,
and a player then learns to distrust what they see.** The 1999 game had exactly that: its client drew
eight bursts scattered +-60px around the aim (about 4 tiles) while the server damaged a 7x7 - ice
landing on people standing outside the visible burst. Deriving one from the other makes that
impossible by construction rather than by discipline.

**The consequence, and it is not optional: this settles the footprint sizes to ODD numbers.** Every
footprint column in `world.db` is a HALF-extent:

    line_width_tiles 1 -> corridor 3 wide      radius 1 -> impact 3x3
    line_width_tiles 2 -> corridor 5 wide      radius 2 -> impact 5x5

There is no value that produces an even width, so a 2-wide corridor or a 4x4 impact cannot be
expressed while the visual is derived from these columns. The choice is between accepting odd sizes
and changing the schema to full widths - which would be a migration plus a re-reading of every
existing column's meaning. **SUPERSEDED 2026-09-07: Blizzard's live `radius` is now 1, not 2** - the
user dropped it deliberately ("I still think the radius at the end is too much"). Three statements in
this file and one comment inside `data/spells.json` still assert 2; the ROW is the truth and the
end-burst block already derives from it, so the behaviour is right and only the prose is stale.
Blizzard's live row carries `line_width_tiles 1` and `radius 1`,
i.e. a 3-wide corridor into a 5x5 impact.

**STALE, corrected 2026-09-07:** this paragraph said the cache row did not yet carry the line
fields. It does - `protocol.h:1286` and `protocol.cpp:1836` ship them. A spell audit also found that
`area_x_tiles`/`area_y_tiles` are described in both `protocol.h` and `cache_service.cpp` as feeding
"the CLIENT'S ground preview", and **no ground preview exists** - the client's only consumer of those
fields is the end-burst block size, and it reads none of the `line_*` fields at all.

**4.34 PENDING SEED VALUES - live rows only, not yet in any migration.** Blizzard is being tuned by
editing `world.db` directly rather than by writing a migration per change (`.claude/docs/team_workflow/6-migration-authoring.md`,
migration authoring). **These values exist only as live rows.** Migration 0055 still seeds the
originals, so any rebuild, wipe or fresh clone reverts every one of them. When the numbers are
settled they land in ONE follow-up migration - append-only, so a new file, never an edit to 0055.

| column | 0055 seeds | live value | why it changed |
|---|---|---|---|
| `spells.mana_cost` | 170 | **1** | user, for testing - "until further notice" |
| `spells.cast_range_tiles` | 9 | *reverted to 9* | the server-side floor (`spell_view_range_tiles` = 13) now does the work, so the column needs no seed change at all |
| `spell_outcomes.radius` (ordinal 3) | 3 | **2** | a 5x5 impact, matching the visual (4.33) |

`mana_cost` is explicitly a TEST value and **must not be seeded as 1**. `radius` is intended and
should be seeded once confirmed in play. `cast_range_tiles` needs no migration at all - the floor
landed as a rule, so the column is back at its seeded 9 and `spell_view_range_tiles` raises it.
**The eventual migration is therefore one line, not three.**

**4.36 The force-attack modifier works the same for casting as for melee.** The user's, 2026-09-06:
*"The force-attack is the same for casting and melee."*

**The hole it closes.** `relationship.cpp:126-131` returns `needs_force` for any creature that is not
hostile to you, and the resolver skips such a victim **silently** unless the spell's own
`can_target_friendly` is set (`world_runtime.cpp:4833-4845`). Melee lets the player answer that with
a held Ctrl; casting had no equivalent, because `can_target_friendly` is a static column on the spell
rather than a choice the player makes at the moment of the swing. So a neutral creature could be
meleed with Ctrl held and never hit by any spell, by anyone.

**It is a WIRE change, not just a gate change.** Melee carries the modifier per swing -
`std::uint8_t ctrl_attack` (`protocol.h:1642`, *"1 = Ctrl held: force-friendly swing"*). Casting must
carry it the same way, so `spell_release_request` (0x00C4) gains the same field. Client and server
land together, as always for the packet contract.

**Sampled at the RELEASE, not at the arm.** Melee samples the modifier per swing, and the release
click is the cast's swing - the moment the player commits to a target. Sampling it at the arm would
freeze a decision the player has not made yet and would diverge from melee for no reason.

The gate then reads: skip a `needs_force` victim unless `can_target_friendly` OR the request carried
`ctrl_attack`. `forbidden` is unaffected - it is forbidden whatever is held.

**One consequence that differs from melee and is worth knowing before it surprises someone.** A melee
swing with Ctrl held hits ONE target; an area spell with Ctrl held hits *everything in the footprint*
that would otherwise have been skipped - including same-faction players caught in the splash. That
follows from the user's rule rather than contradicting it, and it is what makes force-casting a real
decision rather than a free upgrade, but it is a bigger blast radius than the melee gesture it
mirrors.

**Related and NOT part of this**: the skip is silent today - no notice, no log line. A player whose
cast passes through a neutral sees ice land and nothing happen, with nothing to explain it. That is
the subject of the resolution diagnostics, and it wants fixing whether or not force-casting ships.

**4.37 An arm made MID-STEP queues until the tile lands, and the queue holds exactly one.** User,
2026-09-06, from play: *"When moving, mid tiles we can begin casting a spell. Spells should be a 1
queue to cast on next tile land. (not multiple queues)."*

Today a `spell_arm_request` starts the wind-up the instant it arrives, including halfway through a
step. That is inconsistent with the rest of the cast rules rather than merely untidy: a move REQUEST
cancels a cast (4.35b), so a cast begun mid-step is a cast begun during the very thing that would
have cancelled it.

- An arm arriving while a step is in flight is **held**, not refused and not started.
- It begins its wind-up when the step completes.
- **The queue holds ONE.** A second arm while one is queued REPLACES it - the same rule as re-arming
  while armed (4.35d), for the same reason: the player's latest selection is the one they mean.
- Once the queued cast starts, it is an ordinary armed cast: a further move cancels it as usual.

**This is SERVER-ONLY - no wire change and no client change.** The server already knows whether a
step is in flight (`client_session::last_move_seconds` plus the move cadence, `world_runtime.h:108`),
and the client shows a wind-up only when `spell_cast_begin` arrives. So delaying that broadcast until
the step lands makes the client do the right thing without knowing the rule exists. Do not add a
client-side queue: two queues would be a desync waiting to happen, and the server's is the one that
can be authoritative.

**4.38 The second wave of spells, and the two gaps it opens.** User, 2026-09-06: *"I want to
transition into adding a few more spells. Magic Missile, Energy Bolt, Create Food, Heal, Great Heal,
Stamina Recover, Great Stamina Recovery - all of these do not change a player's state but change
their stats such as HP, Stamina etc. These should give us the ability to continue working on
everything else."*

They are chosen as the LOW-RISK shapes: no status effects, no new geometry, nothing that needs a
resolver we have already proven. Their values come straight from
`working/reference/original/Files/GameConfigs/Magic.cfg`:

| 1999 # | name | type | mana | effect triples | req INT | cost |
|---|---|---|---|---|---|---|
| 0 | Magic-Missile | 1 | 8 | 1 8 0 | 18 | 100 |
| 1 | Heal | 2 | 15 | 2 6 10 | 20 | 100 |
| 2 | Create-Food | 10 | 18 | 1 0 0 | 18 | 100 |
| 10 | Energy-Bolt | 3 | 15 | 2 4 1, 2 4 1 | 24 | 200 |
| 21 | Great-Heal | 2 | 28 | 4 10 20 | 28 | 500 |
| 23 | Staminar-Recovery | 7 | 20 | 4 8 8, 2 6 5 | 20 | 300 |
| 28 | Great-Staminar-Recov. | 7 | 45 | 4 16 16, 2 12 10 | 30 | 800 |

A triple is the 1999 `(dice, faces, bonus)` and converts per 4.16: `min = dice`, `max = dice * faces`,
bonus held SEPARATE.

**GAP 1 - there is no way to say WHICH POOL.** `outcome_kind` has `restore_pool = 3` and
`drain_pool = 4`, but `spell_outcomes` carries no pool selector and `spell.h` has no enum for one, so
"restore stamina" and "restore mana" are the same row. Both stamina spells need it.

**The contract, fixed by the PM so the two agents do not negotiate it:**

    spell_outcomes.pool INTEGER NOT NULL DEFAULT 0    -- stat_pool: 0 none, 1 hp, 2 mp, 3 sp

`heal` (kind 2) stays HP-only and untouched - it is implemented, working, and used by Blizzard's
neighbours. `restore_pool` / `drain_pool` read the new column and are for MP and SP. That leaves one
redundancy (a `restore_pool` with `pool = hp` would duplicate `heal`); it is deliberate, because the
alternative is rewriting a working resolver to gain nothing.

**GAP 2 - two outcome kinds have no resolver at all.** The switch in `resolve_spell_cast` handles
`damage`, `heal`, `apply_status` and `remove_status`, and everything else falls to `default`, where
the diagnostics record logs "skip kind ... has no resolver". So **`restore_pool` and `create_item`
must be BUILT**; they cannot be seeded into working spells. Create-Food additionally needs a real
food row in `items` and a decision about a full bag.

So this milestone is a server + sql pair, not a seeding exercise. The client should need nothing: new
spells reach the book through the existing cache, and their choreography is already authored in
`data/spells.json` - though the seeded `display_id` values must match keys that actually exist there,
and an id that does not will show RAW rather than fail, per the localization rule.

**4.40 A spell's `id` is an arbitrary primary key. It does NOT track the 1999 magic number.**
User, 2026-09-06: *"Spells do not have to match the original ID - the ID is literally just a primary
key to iterate over the spells now and easily reference when a list is presented."*

This closes a question that cost real thought in the second wave. Migration 0059 seeded Magic Missile
at **1000** rather than its 1999 number of 0, because the CLIENT reserves `spell_id 0` to mean "no
server spell" (`spell_book_dialog.h:63`) and silently drops both the arm and the release for it - a
spell at id 0 would appear in the book, pass every server gate, and do nothing. The agent framed 1000
as the start of a reserved block for spells whose 1999 number is unusable, and proposed the
alternative of moving the client's sentinel to `0xFFFF` so id 0 could be used.

**Both framings are now moot.** With ids arbitrary there is no value in Magic Missile holding 0, so:

- **The only rule is: never seed id 0.** It is the client's sentinel and stays that way. No client
  change, no re-seed, no reserved block to maintain.
- Do not spend effort aligning a spell's id to its `Magic.cfg` number, and do not treat a clash as a
  problem to solve - pick a free integer.
- 0059's "ids >= 1000 reserved" comment is therefore narrower than it reads. It is append-only and
  already applied (schema 59), so it stays as written; this decision is the correction.

The 1999 number remains useful as PROVENANCE - it is how a seeded row is traced back to `Magic.cfg`
for review - but it is not an identifier and nothing should join on it.

**And the table is reseeded onto AUTO-INCREMENT.** User, 2026-09-06: *"We should also reseed the
spells table to rely on auto-increment of the ID."* Hand-assigned ids were only ever there to mirror
`Magic.cfg`; with that dropped they are a liability - two seeding agents can collide, and every new
wave has to hunt for a free integer.

**This also retires the id-0 problem permanently rather than working around it**: SQLite's rowid
allocation starts at 1, so an auto-assigned id can never be 0 and the client's sentinel can never be
shadowed. The "never seed 0" rule above stops being something anyone has to remember.

The reseed is safe on the one join that matters: `character_spells` keys on `internal_spell_name`,
not on `spells.id` (4.13), so a learned spell survives renumbering. Whatever else reads `spells.id`
must be enumerated before the migration is written rather than assumed - the client's cache is keyed
by it, and the wire's `spell_arm_request` / `spell_release_request` carry it.

**4.41 `remaining_ms` widens, and invented numbers are legitimate.** User, 2026-09-06, twice:

> "remaining_ms should be moved to a uint64 value so we can avoid issues like these."
> "Right now, we can make up numbers as needed if no equal is represented in the legacy version."

**(a) `entity_status_effects.remaining_ms` becomes 64-bit.** It is `std::uint16_t` today, so it
saturates at 65535 ms and any status longer than ~65 s silently reports a wrong countdown - a class
of bug that fails quietly, which is the user's stated reason. This is a WIRE CHANGE and therefore a
client/server pair landing in one change set.

*Recorded concern, since it is cheaper to raise once than to redo a wire change:* `uint32` already
carries 49.7 days of milliseconds, which no status will ever approach, and this field repeats per
status per entity on a broadcast. `uint64` is eight bytes where two were, for headroom past any
reachable duration. **The user asked for 64-bit and it is being built that way**; if they would
rather have 32, it is a one-line change while the client half is still unwritten.

**(b) Numbers with no legacy equivalent may be invented.** 1999's protection values are unportable -
`+40`/`+100` are to-hit ratio points feeding a miss chance we have no equivalent for, and its Magic
and Arrow protections are binary immunities rather than mitigation (4.39). The user's clearance
settles it: pick values that work against OUR curve, and record them as chosen rather than derived.

**The numbers, chosen against `mitigated_damage` = `min(0.80, def / (def + 60))`:**

| spell | value | what it means |
|---|---|---|
| Defense Shield | `defense_bonus = +15` | unarmoured 0 -> 20% mitigation; at 50 defence 45% -> 52% |
| Greater Defense Shield | `defense_bonus = +30` | **exactly double**, per the user, against 1999's 2.5x |
| Magic Protection | `magic_damage_pct = 70` | takes 70% of incoming spell damage, a 30% cut |
| Arrow Protection | none | deliberately inert (4.39) |
| all four | `duration_ms = 60000` | 1999's 60 s; its Great Defense Shield was 40 s, deliberately NOT copied |

Two deviations from the original, both deliberate and both the user's call: **Greater is exactly
double rather than 2.5x**, and **Greater is NOT shorter** - 1999 made its greater version
stronger-but-briefer, which the Heal/Great Heal pair in 4.38 does not do either. Consistency within
our own catalogue beats consistency with a formula we cannot run.

`+15` is deliberately modest because the curve is steep at the low end: a bare character gains a
fifth of all incoming damage from a single 19-mana buff, which is already generous for "slightly".

**4.42 An outcome says whether it is DRAWN. Splash damage need not be visible.** User, 2026-09-06,
seeing Energy Bolt in play: *"Energy bolt is a single visual spell cast. Currently it does 9
projectiles instead of an implied splash damage area."*

This is the hole predicted when the user asked about Earth Shock Wave (a 1-tile-wide animation with
splash damage either side). **4.33 said the visual is DERIVED from the damage data**, and the
resolver emits one beat per damaged tile - so Energy Bolt's `radius 1` splash is 9 tiles and draws 9
projectiles for a spell that should look like one bolt.

    spell_outcomes.emits_beats INTEGER NOT NULL DEFAULT 1 CHECK (emits_beats >= 0)
        -- 0 = draw nothing        (damage only - a splash a sibling outcome already pictures)
        -- 1 = one beat per tile   (a FIELD of impacts, like Blizzard's storm)
        -- 2 = ONE beat at the aim (a single gust, one meteor, one quake)

**AMENDED 2026-09-06: it is a three-value MODE, not a boolean.** The user, on Chill Wind: *"they
authored chill wind, which is spawning a bunch of mini-chill winds instead of a single one."* Its two
radius-2 outcomes put **25 gusts** on the wire, and `emits_beats 0` could not fix it - Chill Wind is
AREA-ONLY, so switching its beats off draws nothing at all. Energy Bolt could take 0 only because its
aimed outcome still drew the bolt.

The catalogue walk found the fault far wider than the one report: **most of this art already
multiplies itself.** An entry with `count`, `spread` or `along_path` paints a whole field from a
single beat, so every extra beat duplicates the whole picture - Mass Magic Missile was drawing 49
volleys of 8, or 392 missiles, for one cast. Eight outcomes moved to mode 2 and nine more to 0.

The CHECK is a FLOOR rather than an enum list, matching the convention 0058 set for `pool` - a ceiling
would demand another column rewrite the day a fourth mode appears, and one is easy to name (a nova
drawing once at the CASTER). The server repairs an unknown value to mode 1 with a named warning, which
that floor makes load-bearing rather than defensive.

Default 1, so every existing spell is unchanged: Blizzard's corridor, its area and its aim tile all
keep drawing. Energy Bolt sets **0 on its splash outcome only** - the aimed hit still draws its bolt,
and the surrounding damage lands unseen.

**This is the amendment to 4.33, not a contradiction of it.** The visual is still derived from the
damage data; what changes is that an outcome may now declare itself invisible. Without that, the only
way to have unseen splash is to have no splash, and the shape the user described for Earth Shock Wave
- narrow animation, wider damage - is unbuildable.

**Server-side only beyond the column.** The client draws exactly the beats it is given, so it needs no
change at all: the server simply stops emitting beats for an outcome that declares `emits_beats 0`.
That is the composer/renderer split doing its job.

**4.43 The aura art assignment, corrected - and Defense Shield is a TINT of its greater form.**
User, 2026-09-06, seeing all four auras wearing the same sheet:

| status | aura sheet | note |
|---|---|---|
| Magic Protection | `spin_slash` (15 frames) | |
| Protection From Arrow | `summon_swirl` (30 frames) | already correct |
| **Great** Defense Shield | `fire_ring` (17 frames) | default colouring |
| Defense Shield | `fire_ring` (17 frames) | **blue tint** |

> "These effects will most likely need a spell counterpart for specific tinting and their pivots
> fixed against the legacy version."

**This reverses migration 0062, and 0062 was the wrong call.** The research had identified these three
sheets correctly - their frame counts match the original's `CheckActiveAura` moduli exactly. They were
repointed to `shield_defense` / `shield_defense_great` / `magic_protect` only because the correct
sheets carry ALL-ZERO pivots, which would have drawn them top-left-on-anchor. **Authoring the pivots
is the right fix and swapping the art was a workaround.** `summon_swirl` and `magic_protect` have both
already been recovered verbatim from their 1999 paks; `fire_ring` and `spin_slash` need the same
treatment, by the same method (`assets.md` sect. 3 - verbatim, no smoothing, no origin shift, and the
baked rects must match the pak 1:1 or the pivots do not transfer at all).

**On the tint, the user's guess needs testing rather than following.** They suggest "a spell
counterpart", but a client agent established today that the aura is NOT a `spells.json` concept - it
is an `effects.json` id carried in `status_effects.display_id`, and `spells.json` is one-shot
projectile/impact choreography. The cheapest correct answer is very likely a **tinted variant entry
in the client's own effect catalogue** - `spells.json` already proves tint is expressible there
(`protection_from_arrows` is authored as `energy_ball_2` with `tint: [190,255,190]`) - so one data
entry pointing at the same sprite with a blue tint costs no schema change, no wire change and no
server change. If the catalogue cannot express that, the fallback is a tint column on
`status_effects` riding the cache row, which is a coordinated pair. **Confirm which before building.**

Two sheets now do double duty: `fire_ring` for both shields, distinguished only by colour. That is
the original's own economy - 1999 held both shields on the SAME status bit and drew the same aura
(4.39) - so the tint is our addition on top, and a deliberate improvement rather than a restoration.

**4.44 A beat's `offset_ms` is when the effect LANDS, not when the client starts drawing.**
User, 2026-09-06, laying out the sequence exactly:

> "1280ms windup, (click), 1s delay (tile 9+ tiles away), (projectile spawns), takes 80ms*tile"

**Distance is paid twice.** The server schedules a beat at `chebyshev * 80 ms` - correct, and the user
has confirmed the ramp itself is wanted. But the client spawns the WHOLE shot at that delay, so the
projectile does not exist during the offset, then spawns and flies its own travel time on top. For a
9-tile cast that is ~720 ms of empty screen followed by the flight.

**The offset is an ARRIVAL time.** A projectile must launch early enough to arrive on its beat -
`launch_at = offset_ms - flight_time` - so the flight FILLS the delay instead of following it.

**But not every beat is a projectile, and this is the trap.** Blizzard's corridor beats are ice
falling at a tile (`spawn_point: target`) with no travel from the caster; those are correct spawning
AT the offset, and back-dating them would make the storm start before the cast. The discriminator is
the effect's own authoring - whether it has a travelling projectile phase at all - which the client
already holds in `spells.json` (`speed_tiles`, `spawn_point`). So:

- an effect that TRAVELS from caster to target: launch at `offset - flight`, arrive at `offset`;
- an effect that appears AT its tile: spawn at `offset`, unchanged.

**Client-side only.** The server's schedule is right; the flight time is client data and the server
has no business knowing it. No wire change.

**CONFIRMED 2026-09-06 by a server investigation, with three consequences nobody had spotted:**

- `offset_ms` is unambiguously the ARRIVAL: `advance_pending_casts` applies the damage at it, and the
  wire beat is stamped from the same number so "the damage arrives with the picture".
- **The damage currently lands a full flight BEFORE the picture.** `spawn_shot` uses the beat delay as
  the projectile's START, then puts the impact at `delay + flight`. So 4.4a's guarantee is broken in
  the opposite direction from the one it was written to prevent.
- **A launch time must NOT go on the wire.** The client already holds the launch tile
  (`spell_cast_resolved.origin_x/y`), the landing tile and its own `speed_tiles`, so
  `launch = arrival - flight` is a local subtraction. Sending it would make the server compute from
  art data it does not have and must not have - the composer/renderer split inverted.

**THE TWO NUMBERS DISAGREE BY 40%, and this is the real difficulty.** The server's ramp is 80 ms/tile
= **12.5 tiles/sec**; the authored `speed_tiles` default is **9.0**. So a bolt's flight is LONGER than
its offset at every range, and `arrival - flight` is negative. A clamp at 0 is honest but means the
impact drifts later than the damage. **The better answer is that a wire-driven beat derives its
projectile speed from `distance / offset_ms`** - the server's deadline is the one the damage is
computed from, so the picture should be fitted to it rather than the other way round. `speed_tiles`
then remains the authority only for local, display-only casts that have no beat.

**`spell_beat_step_ms` should eventually be a per-spell column**, because it is currently doing two
unrelated jobs with one number: a SWEEP CADENCE for `ice_linear` and a PROJECTILE SPEED for `direct`.
Not yet - it is inert until the client honours arrival, and when it lands the ownership question above
must be settled first, or `speed_tiles` and the column become two authorities on one physical fact.

**Also found, and not caused by any of this:** `spell_player::beat_delays` rescales the server's whole
schedule when the wire span exceeds the authored one, and adds a random dither. For a single beat the
scale is 1 but the dither can still push a bolt LATER than the arrival the server committed to; for
Blizzard the compression can make the picture arrive BEFORE the damage. That wants examining on its
own terms.

**4.45 `beat_step_ms` becomes per-spell, and Blizzard's is 44.** User's call, 2026-09-06, choosing
between three ways to fix the compression 4.44 uncovered.

**The fault, measured - and my first numbers here were WRONG, corrected 2026-09-06 by the SQL agent
simulating the resolver's real geometry.** Blizzard's authored storm spans **483 ms** (`count 24`,
`jitter_ms 21` -> 21 x 23). I claimed the server schedules its damage over 880 ms across corridor
tiles 2..13, giving a flat 54.9% compression and a ~470 ms lie.

**`line_length_tiles = 13` is a ceiling no legal cast can reach.** `collect_line_tiles` breaks as soon
as the walk is within one tile of the aim - faithful to the original - and the aim is refused beyond
`cast_range_tiles`, which is **9**. So the span is set by where the player clicked, not by the column:

| aim reach | 1 | 2 | 5 | 7 | 9 |
|---|---|---|---|---|---|
| span at 80 ms | 240 | 160 | 400 | 560 | **720** |
| span at 40 ms | 120 | 80 | 200 | 280 | **360** |

The nearest beat is at reach 1 (the four-arm plus around corridor step 2), the furthest at reach 10
(the radius-1 area around a full-range aim). So the widest span was **720 ms, not 880**; compression
**did not fire at all below aim reach 7**; and at full range it was 67%, not 54.9%. The real mismatch
was **~237 ms at maximum**, not ~470.

**And my 44 was arithmetic on a wrong divisor**: nine steps, not eleven, so it would have been
`483 / 9 = 53.7`. 40 is comfortably under either and compresses at no legal aim, so the user's number
lands with MORE margin than this section originally claimed, not less.

**A consequence this decision did not contemplate.** For a wire-driven cast `cast_beat` lays exactly
one shot per beat (`def.count` is unused), so the storm's on-screen duration IS the beat span.
Dropping 80 -> 40 therefore halves EVERY Blizzard cast, not just the long ones that were compressed -
a mid-range aim at reach 5 goes from 400 ms to 200 ms, and that cast was never mistimed to begin with.
The user asked for it ("I would even say blizzard too"), but it is a wider change than "remove the
compression".

The three options were: leave it; remove the compression (aligns them, but stretches the storm 483 ->
880 ms, a near-2x retime of a spell the user has signed off); or **make the server's cadence match the
authored choreography**. The user chose the third.

    spells.beat_step_ms INTEGER NOT NULL DEFAULT 80   -- ms per tile of beat ramp

Blizzard's corridor spans tiles 2..13 - eleven steps - so `483 / 11 = 44`. At `beat_step_ms = 44` the
wire span is 484 ms against an authored 483, compression falls to 0.2% (nothing), and the damage
arrives with the picture without the storm changing pace at all.

**This is the column a server agent recommended earlier and I deferred**, on the grounds that it was
inert until the client honoured arrival and that `speed_tiles` and the column would become two
authorities on one fact. Both objections are now answered: the client honours arrival (4.44), and the
ownership question is settled - **the server column is the truth**, because it is the number the
damage deadline is computed from; `speed_tiles` remains the authority only for local display-only
casts that have no beat.

Note the constant was doing two unrelated jobs with one number - a SWEEP CADENCE for a corridor spell
and, for a single-tile direct spell, the entire arrival time. Making it per-spell separates them
without either having to compromise.

**4.46 One protection at a time, REFUSED at the gate, and no early removal.** User, 2026-09-06:
*"the previous game only allowed one protection spell at a time"* and *"it did not allow early removal
unless we used the spell cancellation"*.

Exclusivity is already built - all four protections share `exclusive_group 1`, so only one can be
live. What was open was what a SECOND cast does, and the two halves of the user's answer settle it
together:

- **A second protection is REFUSED while one is live.** That is 1999's rule (`Game.cpp:19327`: a
  second reaches `MAGIC_NOEFFECT`).
- **BUT refused at the GATE, before the mana is spent.** The original deducted the mana first, so a
  player paid 35, watched the animation, and got nothing with no message. That is a bug we decline to
  port. Ours answers a notice the player can act on.
- **No early removal.** A ward runs its full minute; nothing the player does drops it. The only escape
  is a **Cancellation** spell, which does not exist yet.

**Refuse and no-removal only make sense TOGETHER.** Refusal alone, with removal, would be a formality
- drop the ward, cast the other. Removal alone, with replace, is the downgrade trap: re-cast the cheap
shield out of habit and silently go from +30 to +15 while an aura still says you are warded. Together
they make the choice of ward a real commitment for its duration, which is the design.

**This is CODE, not data.** `reapply_policy` governs re-applying the SAME status; the cross-status
rule - "refuse because something else in this exclusive group is live" - is not expressible in the
schema and the research said so. It wants a cast gate reading the target's live statuses against the
spell's status's `exclusive_group`, plus a new `notice_code`.

**Cancellation is cheap when it comes.** `outcome_kind::remove_status` already has a resolver, so the
spell is largely a seeded row - and this decision is the reason to author it rather than a nice-to-have.

**4.47 The FOURTH wave: elemental status visuals, as a tint on the entity itself.** User,
2026-09-06:

> "When a chilled, poisoned, burning or electrocuted status is applied, we should actually show that
> on the entity as a color overlay over the entity and it's equipment."

| status | treatment |
|---|---|
| chilled | blue-ish tint, emitting chilled smoke - the particle system, finally used or created |
| poisoned | green tint, with green drops dripping off the entity |
| burning | the `fire_flames_smoke` effect - **its pivots still need authoring from the legacy game** |
| electrocuted | static sparking around them, using the existing lightning system scaled down to entity size and interacting with the entity |

**This is a different mechanism from the aura wave (4.39), not an extension of it.** An aura is a
separate sprite drawn UNDER the entity at tie 0. This tints the entity's own pixels - body AND worn
equipment together - which nothing in the renderer does today. The two will coexist: a warded,
poisoned player carries a ring at their feet and a green cast over their armour.

**What already exists**, checked before scoping: a particle system (`src/client/particle_system.*`),
procedural lightning as a per-layer `beam` in the effect schema, and `fire_flames_smoke` is present in
`effects.hba`. So most of the raw material is there and the work is wiring rather than invention.

**What does NOT exist**: three of the four statuses. `status_effects` holds only `freeze` and the four
protections. `freeze` is almost certainly the "chilled" the user means - Blizzard applies it, so the
chilled overlay is the one that can be seen the day it is built. `poisoned`, `burning` and
`electrocuted` need authoring, and nothing applies them yet, so this is visual machinery landing ahead
of its content - deliberately.

**RESEARCHED 2026-09-06. The load-bearing findings:**

- **The tint is nearly free, and the call already exists.** `player_renderer::draw_silhouette` draws
  the body AND every worn piece in ONE call in one flat colour, from a white coverage-alpha bake that
  preserves the source pivots - which is exactly a colour overlay, not a multiply. It is already
  invoked every frame for the depth stamp, so the bakes are warm and a status overlay is a second
  call into a hot cache. Insertion point: right after `draw_player_equipment`. A per-layer MULTIPLY
  would instead need six-plus signature changes across both renderers.
- **1999 tinted the BODY ONLY.** `Game.cpp:8630-8632` recolours the body sprite on the ICE bit and
  leaves mantle, hair, boots and hands untouched. So "the entity and its equipment" is a deliberate
  improvement, the same shape of divergence 4.43 recorded for the aura.
- **The particle system is the rune-circle trap again.** Its `bounds` is copied at construction with
  no setter, particles WRAP rather than living and dying, and there is no lifetime, gravity or
  age-fade. Its three consumers are all front-end chrome; nothing in the world uses it. Chilled smoke
  nearly fits; **poison drips do not** and need a real spawn/lifetime/gravity emitter.
- **The lightning beam: the SHAPE is expressible, the ATTACHMENT is not.** Both ends already take an
  anchor plus offset, so caster-to-caster with scattered emitter offsets IS "sparks arcing around an
  entity", and scale is just smaller authored numbers. But endpoints are captured at spawn and the arc
  is one-shot - so it must copy the AURA's stateless shape, not the spell's.
- **`fire_flames_smoke`: 12 frames, all-zero pivots, and its rects match `Effect11.pak` sprite 4
  exactly.** A pure pivot transfer, no re-extract and no re-bake - the same recovery already done four
  times this session.

**THE TINT LIVES CLIENT-SIDE.** A new `data/statuses.json` keyed by `status_effects.internal_name` -
no column, no wire field, no server change. **This question was already settled once**: migration 0065
says outright that a tinted alias needs no schema, wire or server change, and declined the tint column
4.43 had contemplated. `display_id` cannot be reused because it already names the aura sheet, and a
status may want both an aura and an overlay. The trade-off, stated so nobody is surprised: a reader of
`status_effects` sees no hint that a status has an overlay.

**CHILLED REUSES `freeze`.** 1999's ICE status bit IS the blue body recolour, so chilled-is-freeze is
the original's own mapping. It is also the only one of the four visible the day it is built, because
Blizzard already applies it - to players and creatures alike, broadcast to every observer.

**PHASE 0 IS THE CHILLED TINT ALONE, and it is client-only** - no sql, no server. Ship it and stop:
if a flat silhouette overlay does not READ well on screen, that must be discovered on one status, not
after four are built on it. The named fallback is the per-layer multiply, which preserves internal
detail and costs those six-plus signatures.

Then, in order: chilled's smoke (needs the emitter decision), burning (cheapest after phase 0 - the
existing aura path draws it for free once the pivots land), poisoned, and electrocuted last.

**One cost sitting on phases 2-4**: there is exactly ONE debug wire message in the whole protocol, so
poisoned, burning and electrocuted each need a real applier spell before they can be seen at all. That
is the main reason chilled goes first.

**4.48 MULTI-STRIKE outcomes: N strikes scattered in an area, each with its own splash.** (PARTLY
SUPERSEDED 2026-09-07: the stagger is now an authored `strike_step_ms` column, and two strikes on one tile
draw twice - see `decisions/server-tuning.md` and `decisions/spell-resolution-mechanics.md`.) User,
2026-09-06, specifying four spells that the schema cannot currently express:

| spell | asked for |
|---|---|
| Mass Lightning Arrow | a STAGGERED volley of strikes, splash damage |
| Lightning Strike | a volley in a random radius 2, splash damage |
| Mass Fire Strike | 3 strikes at once in 3 tiles of the 9x9, splash for each |
| Triple Energy Bolt | 3 strikes at once of Energy Bolt, with its splash |

**Why it does not fit today.** `spell_outcomes` gives an outcome ONE `radius`, applied around ONE
point. "Three strikes somewhere in a 9x9, each splashing" needs two radii and a count: where the
strikes land, and how far each one splashes.

**APPROVED and BUILDING.** User, 2026-09-07: *"Yes build it"*. The contract below is the one being
built, amended by the clipping rule and the settled stagger recorded underneath it.

**THE CONTRACT:**

    spell_outcomes.strike_count    INTEGER NOT NULL DEFAULT 1 CHECK (strike_count >= 1)
    spell_outcomes.scatter_radius  INTEGER NOT NULL DEFAULT 0 CHECK (scatter_radius >= 0)

`radius` STOPS being the outcome's footprint and becomes **each strike's own splash**.
`scatter_radius` is the area the strikes are scattered WITHIN, and `strike_count` is how many. A
`strike_count` of 1 with `scatter_radius` 0 is exactly today's behaviour, so every seeded row is
unchanged by construction - that identity is the acceptance test for the whole change.

**AMENDED 2026-09-07, and the amended form is the rule: the damaged area is a square of half-extent
`max(scatter_radius, radius)`, and each strike's splash is clipped into THAT box.** The user
specified Mass Lightning Arrow as *"multiple hits on a single tile but spread damage as well"* -
`scatter_radius 0`. Under the original rule the box is then one tile and the splash is clipped out of
existence, so the sentence is unsatisfiable. `scatter_radius` had been carrying two jobs, where the
strikes land and how big the damaged area is, and those coincide only while the scatter is the wider
of the pair. Taking the `max()` separates them while keeping ONE number the user can name. For every
row seeded before this amendment `scatter >= radius`, so it changes no existing behaviour - it was
verified as a no-op across all eight multi-strike outcomes rather than assumed to be one. A special
case at `scatter_radius == 0` was rejected: it would have left the general rule wrong.

**THE SCATTER BOX IS THE DAMAGED AREA, AND EACH STRIKE'S SPLASH IS CLIPPED TO IT.** PM, 2026-09-07,
resolving a contradiction in the specs rather than a preference. The user asked Energy Strike for *"a
3x3 damage area with splash damage per strike"*; scatter 1 plus splash 1 is a 5x5, so without
clipping the sentence cannot be satisfied at all. With clipping it is exactly what was asked: the
strikes land anywhere in the named box, their splashes overlap INSIDE it, and nothing leaves it. The
map bound still applies on top. This also gives `scatter_radius` a single unambiguous job - it is the
size the user names when they say "a 5x5" - and keeps `spells.area_x/area_y_tiles`, the client's
ground preview, describing one number rather than a sum.

    Energy Strike      strike_count 5, scatter_radius 1 (a 3x3), radius 1 (each splash)
    Lightning Strike   strike_count 6, scatter_radius 2 (a 5x5), radius 1
    Mass Fire Strike   strike_count 3, scatter_radius 4 (a 9x9), radius 1
    Triple Energy Bolt strike_count 3, scatter_radius 1, radius 1
    Mass Lightning Arrow  strike_count N, scatter_radius = its live footprint, radius 1, STAGGERED

**Each strike is one BEAT**, so the picture falls out for free: N strikes means N beats means N
sprites, which is the "sprites equal beats" rule (4.42) working with the grain instead of against it.
It also makes `emits_beats 2` unnecessary for these four - the count is authored rather than
collapsed.

**"Staggered" is the beat offset, and it is DERIVED.** A beat already carries `offset_ms`, so
scattering the strikes in TIME is spreading their offsets rather than a new field. Settled in favour
of derived: each strike takes its own tile's distance ramp, so a strike further out lands later for
free and Mass Lightning Arrow's "staggered volley" costs nothing. There is no per-strike delay column.

**The scatter must be rolled ONCE** and the same tiles fed to both the beats and the scheduled
applications, or the picture and the damage land in different places - the identity 4.4a exists to
protect.

**Overlapping splashes are the POINT and must not be deduplicated.** Two strikes covering one target
is what "splash per strike" means; the only thing that may trim it is
`max_hits_per_target_per_tick` / `_total`, whose accounting already lives on the pending cast. Beat
de-duplication stays per TILE - two strikes on one tile draw one picture, because there is one tile.

**The damage budget is the hazard.** N strikes each splashing is not one splash: a target at the
centre can sit inside several splashes at once, so the same MAG can deal three rolls where it dealt
one. Magnitudes are divided the way 0071 divided Meteor's by dice count, and the before/after
expected damage on a centre target is stated per spell rather than assumed.

**4.49 The four F2 spells' intended shapes.** User, 2026-09-07, answering the audit's finding that
the drawn area is far smaller than the damaged one:

| spell | asked for | expressible today? |
|---|---|---|
| Meteor Strike | a POINT with splash damage | **BUILT** - world 0071 |
| Ice Strike | a **4x4** area, NO splash, applying chilled | **already correct at 5x5**; its fault is the art |
| Energy Strike | a **3x3** damage area with splash PER STRIKE | multi-strike, 4.48 |
| Lightning Strike | a **4x4** damage area with splash PER STRIKE | multi-strike at 5x5, 4.48 |

**BLOCKER 1 is CLOSED: the user took 5x5.** Asked to choose between accepting an odd square and
adding an even-size capability, the user answered *"5x5 is fine"* (2026-09-07). So no diameter column
and no half-tile extents - the half-extent meaning is preserved everywhere, and both 4x4 spells are
`radius 2`. The original statement of the blocker is kept below because it is the reason the question
had to be asked at all.

**BLOCKER 1: an even-sided area is not expressible.** `spell_outcomes.radius` and
`spells.area_x/area_y_tiles` are HALF-EXTENTS, so they can only produce odd squares - radius 1 is 3x3,
radius 2 is 5x5. There is no 4x4. The choices are to accept 3x3 or 5x5, or to add an even-size
capability (a diameter column, or a half-extent expressed in half-tiles), which is a schema plus
resolver change touching every existing row's meaning.

**BLOCKER 2 is CLOSED: the user approved multi-strike** (*"Yes build it"*, 2026-09-07) and it is
being built as a `sql` + `server` pair. See 4.48 for the settled contract, including the clipping
rule that makes "a 3x3 damage area with splash per strike" mean something.

**BLOCKER 2: "splash per strike" is the multi-strike shape from 4.48**, which was proposed and not
built. An outcome has ONE radius applied around ONE point; "three strikes, each splashing" needs a
strike count, a scatter area, and a per-strike splash. 4.48's proposal (`strike_count` +
`scatter_radius`, with `radius` becoming each strike's own splash) is the shape that fits.

**Meteor Strike needs neither** and can be corrected immediately: today it damages a 5x5 while drawing
a single point, which is the worst of the eight F2 mismatches. A point plus a splash radius is
ordinary data.

**Ice Strike's "no splash" is a simplification, not an addition** - it is one damage area plus its
existing chilled rider, which is what it already has apart from the size.

**4.39 The THIRD wave: auras and timed statuses.** User, 2026-09-06, offered as the next venture
after the stat-only spells:

- **Magic Protection** - protects against magic.
- **Arrow Protection** - protects against arrows. Archery is NOT BUILT, so this is deliberately an
  empty status with a visual for now: it exists to prove the shape, not to do anything.
- **Defense Shield** - increases defence against physical damage, slightly.
- **Greater Defense Shield** - increases it greatly, but explicitly **double** Defense Shield, not an
  arbitrary larger number.

> "All of these have a cast spell, then an aura that sit under the player for the entire duration of
> the status effect."

This is the first wave that needs a status to **modify a number** rather than gate an action, and the
first that needs the client to DRAW a status - `entity_status_effects` (0x00BF) has been received and
deliberately not drawn since it shipped ("renderer gaps 2/3/4 stay shut"). Both are open questions
rather than decided design, and are under research before anything is dispatched.

The Greater/lesser pair is the same device as Heal/Great Heal and Stamina/Great Stamina in 4.38: a
deliberate test that the magnitude is data, not code.

**RESEARCHED 2026-09-06. The findings that change the shape of the work:**

- **None of the four are expressible today.** `status_effects` carries four gate booleans,
  `speed_scale_pct` and `damage_floor_hp` - no magnitude, no defence, no resistance, no element. Its
  own header says the gates ARE the design. Three additive columns are proposed:
  `defense_bonus INTEGER` (flat, same unit as `items.defense`, SUMS across statuses),
  `magic_damage_pct INTEGER DEFAULT 100` (MULTIPLIES), and `display_id TEXT` (the aura art key).
- **Nothing reads a status to change a number.** `gates_of` yields four booleans and a cadence
  multiplier and that is the entire surface a status reaches gameplay through. So this milestone is
  "build the first read".
- **Spell damage has NO mitigation step at all** - not even for armour. `resolve_spell_cast` goes
  roll -> paid -> `apply_health_delta`. So Magic Protection has nothing to attach to; the reduction
  has to be invented, and it will change every damage spell the day any status sets the column.
- **The rune circle is NOT a usable aura.** Its position is fixed at spawn (it only appears to follow
  a caster because the caster is rooted), and there are exactly two lifetimes - play-once and a
  5-second loop. There is no "loop until stopped". An aura is a different mechanism, not a variation.
- **The aura idiom already exists to copy**: 1999's successor `CheckActiveAura` is STATELESS - no
  instance, no lifetime, no registry - blitting at the entity's current position from a GLOBAL frame
  counter. `spell_rendering.md:491-495` already demands exactly that shape.
- **The aura is a 2004 community addition, not 1999.** The function is headed "initially Cleroth
  fixed by Snoopy" with 2004 timestamps. Honest framing: we are following the private-server era, not
  restoring the original and not inventing it.
- **The client cannot turn a status id into anything.** There is no `status_effects` cache resource,
  so `entity_status_effects` carries an integer the client has no way to resolve. That is the hard
  blocker and a three-way contract.
- **`entity_appeared` carries no status**, so an observer walking into range mid-buff sees nothing
  until it expires. Fixed with zero wire change by queueing `entity_status_effects` after
  `entity_appeared`, the way `entity_status_changed` already is.
- **The art is all present** in `effects.hba`, and three sheets are MIS-CATALOGUED: `fire_ring` (17
  frames), `spin_slash` (15) and `summon_swirl` (30) are the looping AURAS for Defense Shield, Magic
  Protection and Arrow Protection, matching `CheckActiveAura`'s moduli exactly.
- **`remaining_ms` is u16**, so a duration above ~65 s silently reports a wrong countdown. 60 s fits.

**1999's numbers do NOT port, and its design disagrees with the user's:**

- `+40` / `+100` are **to-hit ratio** points feeding a miss chance. **We have no to-hit roll** - a
  swing always lands - so there is nothing to transcribe them into.
- **100 is 2.5x 40, not double.** The user asked for Greater to be exactly double; the original
  disagrees. The user's word wins and the divergence is recorded here.
- 1999's Great Defense Shield lasts **40 s against the lesser's 60** - stronger but SHORTER. The
  Heal/Great Heal pair does not do that.
- Protection From Magic is a **binary auto-resist**, effectively total magic immunity for 60 s at 35
  mana. Not shippable as-is; ours must be a percentage.
- Protection From Arrow makes the shot **miss outright** - 100% immunity, not mitigation.

**PHASING, and why Arrow Protection goes first.** It needs no new damage or defence maths at all -
one status row, one spell, one `apply_status`, plus the cache resource and the aura draw. So it
proves the entire aura pipeline end to end on a status that is HONESTLY inert, before anything
touches a combat number. Then Magic Protection (which invents spell mitigation) and the Defense
Shield pair (which touches three melee sites and the character sheet) are independent of each other.

**Arrow Protection must NOT get an `arrow_damage_pct` column.** Archery does not exist - no bow, no
ammo, no ranged path. A column reading 0 or 100 is exactly the failure `.claude/design/bugs/0018-creature-columns-that-are-loaded-and-never-applied.md` documents
twice over: authored content that looks wired and is silently dead. The ABSENCE of the column is the
documentation, and its localized description must promise an aura rather than protection.

## 5. What must be built, in order (SHIPPED: Blizzard 2026-09-06, the catalogue 2026-09-08)

Collapsed 2026-10-29 (HB-0773); the full build order and the blockers list were history once Blizzard shipped. What outlives them:

- **The first milestone was Blizzard, end to end** (4.30) - one spell, cast by a real player, resolved by the server, drawn on every observer's screen, reviewed and tuned on ONE spell before 64 more inherited whatever was wrong with it. The order was: extract a single `apply_health_delta` death path first (a spell must not become a fourth damage site); migration 0055 (`spells`, `spell_outcome_sets`, `spell_outcomes`, `status_effects`, `character_spells`) seeded with Blizzard alone; freeze the wire (4.32); a `character_spells` row written directly for the test character (not a debug command, not a migration seed row); the server pair (nine cast gates, success roll, line + area + tile resolution, hit caps) and the client pair (render from `beats[]`, rune circle for REMOTE casters off `spell_cast_begin`, refusals, names from the cache); the rebuilt spell book (4.25; the old two-tab book went dormant behind `DEF_CLAUDE_TESTING`); a stoppable one-shot (IS-0011); two-client verification; then the rest of the catalogue seeded.
- **Deliberately NOT in that milestone:** the six renderer gaps, `create_dynamic`, and the other 64 spells.

## 6. Blockers to clear BEFORE starting (ALL CLEARED)

- *Nobody could acquire a spell in dev* - RESOLVED 2026-09-05 by writing the `character_spells` row directly.
- *The agent bridge could not drive a cast* - CLEARED 2026-09-05 and superseded 2026-09-06 by the two-step cast (4.35, 4.32): the spell-row click arms and starts the wind-up, the target click aims DURING it; `cast_click_ignored` carries a three-value `reason` (`charging` / `cancel_too_early` / `aim_sent`). Current mechanics: `.claude/docs/agent_bridge_playbook/3c-finding-and-reaching-things.md`.
- *`entity_status_changed` was specified in `combat_design.md` sect. 8 but never built* - it was on the critical path (Blizzard applies a freeze), and shipped with the status pipeline (4.55).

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

## 8. What is left, in phases

**Rewritten 2026-09-08 after a completeness evaluation.** The list this section used to carry was
STALE - it named the status reapply policy, `cast_ms` and the splash/damage values as open when all
three had shipped. A "what is left" list that is wrong about what is left is worse than none, so the
retired items are recorded at the bottom rather than silently dropped.

**THE HEADLINE: the CATALOGUE is done, the SYSTEM around it is not.** 64 spells, 18 statuses, 116
outcome rows, and **all 15 outcome kinds are used by a real spell** - no declared-but-unreachable
resolver, which on this project is the strongest completeness signal there is. Localization is
complete: zero spells and zero statuses lack a description. Every status now carries an icon.

What remains is one structural system, the visual layer for half the statuses, and a short tail.

---

### PHASE 1 - Spell descriptions: shorter, and stop baking balance values into prose

User, 2026-09-08: *"Some of them are longer than necessary, and I suspect that some of them are
carrying hard coded interpreted values. The shorter the better because most players are not going to
want to read more than 3 sentences."*

**Measured, and the shape is not what the complaint sounds like.** Only **2 of 64** exceed three
sentences. The problem is sentence LENGTH: 190 chars median, 505 worst (`invisibility`, four
sentences). So the fix is compression, not splitting.

**The hard-coded values are real, and the mechanism to fix them ALREADY EXISTS.** 43 of 64
descriptions use placeholders - `{damage_min}`, `{damage_max}`, `{status_duration}`,
`{required_int}`, `{required_spirit}` - and **9 bake a literal number instead**:

    fire_wall, fire_field, poison_cloud, cloud_kill    field size + duration + damage
    spike_field, ice_storm                             same
    stamina_drain                                      drain magnitude
    confusion, mass_confusion                          the Intelligence-above-50 clause

`fire_wall` alone restates THREE columns in prose - "five paces long" (`field_width`), "burns for
thirty seconds" (`duration_ms`), "takes 1 to 6" (`magnitude_min`/`max`). **Every one of those went
stale silently when 0092 rewrote the damage curve.**

**Two of the nine do BOTH** - `confusion` and `mass_confusion` use `{status_duration}` AND bake `50`.
That is exactly how the "hundred points off any cast, less half a point per point of Intelligence
above 50" clause survived migration 0106, which deleted the mechanic it describes.

So this is not a design gap, it is an inconsistency: nine rows bypassing a mechanism their neighbours
already use. The work:

1. **Fix the five rows 0106 made false** - `status_effect.confused.description`,
   `spell.confusion.description`, `spell.mass_confusion.description` (all three describe the deleted
   cast penalty verbatim) and the two Illusion descriptions (they describe the faction lie and never
   the appearance swap or the blanked names).
2. **Extend the placeholder set** where the nine need one that does not exist - field width, field
   height and field duration have no placeholder today.
3. **Convert all nine** to placeholders, so a balance change reaches the text.
4. **Compress all 64.** The governing rule, in the user's own words (2026-09-08): *"we want to convey
   as much information in as little wording as possible. If we over complicate or elongate
   descriptions and output, players will not want to read it properly."*

   **THE TARGET IS DENSITY, NOT BREVITY, and the difference decides every rewrite.** Cutting words
   until a description is short is easy and produces text that says nothing; the bar is that every
   surviving word earns its place. Three short sentences is the CEILING, not the goal - a spell whose
   whole truth fits in one sentence gets one.

   **THE TEST, AND IT REPLACES EVERY WORD-COUNT RULE: the description carries what the NAME does
   not.** The user, 2026-09-08, rewriting a 505-character Invisibility down to five words -
   *"Invisibility, except your footprints"* - and stating the principle: *"We don't really need to
   over explain things, some things can be interpreted like the foot prints, the possible
   cancellations, the timing."*

   That corrects an earlier draft of this rule, which said to cut any restatement of the spell's own
   name. **Wrong: where the name carries the meaning, leaning on it is the most efficient sentence
   available.** Detect Invisibility countering invisibility, Cancellation stripping a buff, a status
   having a duration - a player infers all of it. Spending words on the inferable is what makes a
   description go unread.

   Three cases, and which one a spell is in decides its length:

   - **The name says it all** -> the description carries only the EXCEPTION, or the number.
     `invisibility` -> *"Invisibility, except your footprints."*
   - **The name says half** -> carry the other half. `armor_break` -> the durability strip, not the
     damage the name already implies.
   - **The name MISLEADS** -> correct it, and here length is earned. `possession` sounds like mind
     control and is actually a remote pickup; that sentence is doing real work.

   **`great_heal` PROVES THE TARGET IS DENSITY AND NOT LENGTH.** At 88 characters it is the SHORTEST
   description in the catalogue and among the least useful: *"A far deeper mending than the lesser
   art allows, closing wounds that Heal can only ease"* is two clauses saying one thing, and it never
   states how much it heals. `Restores {damage_min}-{damage_max} health.` is shorter AND strictly
   more informative. Do not measure this phase in characters saved.

   **The naming convention already carries targeting**, so do not restate it: a `Mass ` prefix means
   area, its absence means single target, and `Great ` means a stronger version of a named spell.

   **FLARE IS ALLOWED, AND ITS BUDGET IS INVERSE TO WHAT THE DESCRIPTION HAS TO CARRY.** User,
   2026-09-08: *"It's okay to add flare to the description, but it needs to be minimal flare. UNLESS
   it's a description that doesn't need to be read because it's lore or generalized."*

   The reasoning behind that is the whole phase in one line: **the cost of an unread description is
   proportional to the gameplay information it holds.** A description carrying numbers a player needs
   in a fight must be read, so every ornament in it is a risk. A description carrying nothing
   actionable cannot be misread, so ornament in it costs nothing.

   So the budget runs opposite to instinct:

   - **Carries numbers or a mechanic a player acts on** -> minimal flare. One image at most, and only
     where it does not sit between the reader and a value.
   - **Carries nothing actionable - lore, or a spell whose name already says everything** -> flare is
     the content. Let it read well.

   **THIS CORRECTS A REWRITE PROPOSED EARLIER IN THIS SECTION'S DRAFTING.** `celebrating_light` was
   cut to "Coloured sparks over a chosen spot. Purely decorative." That was wrong. It is the one
   spell in the catalogue whose every outcome is `kind 0` - it harms nothing, wards nothing, mends
   nothing - so there is no gameplay information a skimming player can lose, and its 236 characters
   of sparks cost nobody anything. **It KEEPS its flavour.** The same reasoning protects the other
   spells with nothing to state: `recall`, `create_food`, `detect_invisibility`.

   The test to apply per spell: **could a player lose a fight by skimming this?** If yes, strip it to
   the facts. If no, let it be a pleasure to read.

   **AND A FOURTH REASON TO CUT, WHICH IS NOT THE SAME AS THE OTHERS: leave some things to be
   DISCOVERED.** User, 2026-09-08, on Possession - *"Takes the top item off any tile in range." let
   them discover the thiefability.*

   Every earlier cut removed what a player ALREADY KNOWS. This one removes what a player is BETTER
   OFF FINDING OUT. The moment someone realises they can lift an item out from under another
   player's feet is a moment; a description that pre-empts it turns a discovery into a bullet point.
   Withholding it costs the player nothing and gains them something.

   **THE BOUNDARY, or this becomes a licence to hide things that get people killed: WITHHOLD UPSIDE,
   NEVER WITHHOLD A COST.**

   - **Upside may be left to discovery** - that Possession reaches an occupied tile, that a spell has
     a use its name does not suggest. Learning it late costs nothing but a missed opportunity.
   - **A COST MUST BE STATED.** That a ground field burns its own caster, that Scan is often
     resisted, that attacking ends Invisibility, that a mass form costs far more mana. Learning
     those by discovery means learning them by dying, or by wasting money on a spell that does not
     do what was implied - and a player who is caught out that way is right to feel cheated.

   The asymmetry is the point: a hidden upside is a gift, a hidden cost is a trap.

   **THE FAILURE MODE THIS EXISTS TO PREVENT is not a long description - it is an unread one.** A
   player who skims past the text learns nothing, so a 500-character description conveys strictly
   less than a 120-character one they actually read. Judge a rewrite by what a player would retain
   after two seconds, not by what it contains.

   **DURATION: the description describes the SPELL, not its clock.** User, 2026-09-08: *"the
   description needs to describe the spell only, no timer reference unless it's a value that could
   change."* That splits three ways and the middle case is the one that gets written wrongly:

   - **A literal duration - "burns for thirty seconds" - NEVER.** It is a column restated in prose
     and it goes stale silently. This is the fault Phase 1 exists to remove.
   - **A placeholder duration - `for {field_duration}` - ALLOWED where the length genuinely shapes
     how the spell is used.** A ground hazard's lifetime is tactical; most durations are not.
   - **An editorial claim ABOUT the duration - "with no timer", "nothing counts down" - OUT.** It
     reads as prose rather than a number, which is exactly what makes it dangerous: it is an
     INTERPRETATION of `duration_ms = 0` that no future edit to that column will ever correct.

   **The information is not lost by cutting it.** The status icon already carries a countdown ring,
   and an indefinite status simply shows no ring - so the UI conveys duration better than a sentence
   can, and continuously rather than once at purchase. A description restating it is duplication with
   a decay rate.

**DEPLOY HAZARD, FOUND 2026-09-09 AND NOT YET CLEARED: 0109 ALONE STRIPS ELEVEN TOOLTIPS OF THEIR
NUMBERS.** Migration 0109 removes the baked literals from the six field spells and the five magnitude
spells - correctly, that is the point of the phase - but the placeholders that replace them were
authored by a DIFFERENT change. The server added `{field_duration}`, `{field_damage_min}`,
`{field_damage_max}` and widened `{damage_min}`/`{damage_max}` to four outcome kinds; the client bound
all five. **Neither of those wrote the tokens INTO the eleven description rows.** So applying 0109 on
its own leaves Fire Wall, Fire Field, Poison Cloud, Spike Field, Ice Storm, Cloud Kill, Heal, Great
Heal, Stamina Recovery, Great Stamina Recovery and Stamina Drain with prose and no figures at all.

**A follow-up migration must author those tokens into those eleven rows, and it must land in the SAME
DEPLOY as 0109.** Until it exists `world.db` stays at 108 - which is why the live database is
deliberately one migration behind its staged files, and that gap is a decision, not an oversight.


**SHIPS AS A REVIEWABLE DRAFT, NOT STRAIGHT INTO A MIGRATION.** The standard above was corrected by
the user four times in one sitting - density over brevity, the name test, duration as data, the
inverse flare budget, and discovery with its withhold-upside-never-a-cost boundary. A standard that
moved that much deserves a look at its output before 64 rows are written. So: all 64 rewrites land in
a review file first, the user reads them, and only then does a migration carry the approved text.

---

### PHASE 2 - The aspect forest (4.63): SHIPPED 2026-09-09 (world.db 0111 + the server half)

**Done.** `aspects` + `spell_aspects`, 15 nodes, all 64 spells declaring one; the server computes each
closure once at boot and stamps it on all five damage sites. World self-test 455 -> 496 checks.

**The acceptance test was that NOTHING a player sees moves, and it was proven rather than asserted:**
every spell's closure contains `magic` and none contains `physical` or `arrow`, so the four seeded
modifier rows match exactly the passes they matched before. Berserk still cannot reach a cast; Arrow
Protection's live 50% still reaches nothing. Both negatives are pinned BY NAME in the self-test,
because widening a key is precisely the change that breaks such things silently.

Two design calls worth keeping: the set is a fixed-capacity inline set and **deliberately not a
bitmask**, because a mask would cap the aspect code space that 0055's CHECK left open; and a
`spell_aspects` row naming an aspect the forest lacks is **dropped rather than carried**, since a
parentless code in a set would make a protection work for five spells and silently not the sixth.

The original scoping notes follow, for the record.

**25 of 64 spells still carry no element**, so a quarter of the book reads as blank - every ward,
heal, buff, illusion and utility spell. They are not elementless, they are NEUTRAL, and there is no
value that says so.

Scoped by the user to the four status-bearing sub-elements: `earth -> poison`, `air -> electric`,
`fire -> burn`, `water -> ice`, plus `energy` under `magic`. `poison` and `electric` exist as aspects;
`burn` and `ice` do not.

**Why this is the one that matters:** everything elemental built later inherits from it. Lightning
Protection is one seed row instead of a spell list. An elemental weapon's second pass inherits the
`electrocuted` rider for free. And **0105's electrocuted riders are seeded BY SPELL NAME rather than
derived from data** - its own header says so - which is a proxy that is wrong the day someone authors
a spell to the letter of the rule rather than its intent.

Carries a live decision: whether `spells.element` widens or spells gain an aspect SET. Recommended: a
set, because no single column can ever hold `{magic, air, electric}`.

**FOLD INTO THE SERVER HALF, since that agent is in `damage.h` anyway to add `burn` and `ice`:** the
file's "WHAT IS ACTUALLY WIRED TODAY" note still says *"The three melee sites do not name an aspect at
all yet, so `physical` is declared and unreachable."* **Both halves are false** -
`world_runtime.cpp:4109`, `:4298` and `:4327` pass `damage_type::physical`, and that is precisely what
makes Berserk's doubling real. Same stale-comment cluster as the three `damage_modifier_factor` claims
corrected on 2026-09-08; that sweep fixed its neighbours and missed this one.

---

### PHASE 3 - Status presentation: half the statuses are invisible on a body

**SHIPPED 2026-09-09. Coverage 12/18 -> 16/18. Two remain, both deliberate.**

**MY FRAMING OF THIS PHASE WAS WRONG TWICE, and both corrections are worth more than the entry was.**

**1. "8 records, so 10 are invisible" was bad arithmetic.** A `statuses.json` record is not the only
way a status becomes visible: five of the ten un-recorded statuses carry a SERVER-side aura through
`status_effects.display_id` and were always visible. **Genuinely invisible: six** - `burn`,
`electrocuted`, `babbling`, `confused`, `illusion`, `illusion_movement`. Four are now authored.

**2. "Reuse the weather lightning" would have shipped an effect that vanishes at noon.** I proposed the
spark be built from the weather strike, as "the smallest path to the largest missing piece". **The
weather strike draws no channel at all** - it declares two `light_shape::path` emitters and lets the
light layer do the work, and that layer composites MULTIPLICATIVELY (`renderer.h:270-282`). Light
added to a daylit frame clamps, so the spark would have been invisible in daylight, which is precisely
the case 4.53 exists for. **Do not repeat this suggestion.**

What was built instead needed no new draw code: `spark_ring` already carries real 1999 pivots whose Y
walks -40 to -81 across 13 frames, so the sheet's own animation IS a ring of sparks climbing a body.

**`burn`'s pivots were RECOVERED, not authored** - the `Effect11.pak` sprite-4 transfer 4.47 asked for,
with all 12 frame rects verified byte-identical first, which is what makes the pivots usable rather
than merely plausible. `aura_art_of`'s existing floor then placed it, so nothing was hand-tuned.

**CUT HONESTLY, and the reason is structural rather than effort:** 4.47's poison "green drops
dripping" and chilled "chilled smoke" both need an EMITTER - spawn, lifetime, gravity - and
`particle_system` has none of the three: its bounds are copied at construction with no setter,
particles WRAP rather than live and die, and there is no age-fade. That is a system to build, not a
number to author.

**OPEN, AND IT NEEDS THE USER: `illusion` and `illusion_movement` deliberately author nothing, which
contradicts 4.53 as written.** The argument for the exception is strong: a distinctive tint on a
disguised player would not merely weaken the spell, it would make them EASIER to pick out of a crowd
than an undisguised one. Invisibility is the comparison that proves the rule rather than breaking it -
it authors a treatment because its treatment CONCEALS. Nothing regresses while the question is open;
they draw what they drew before.

---

### PHASE 4 - The tail: small, independent, each a yes/no

- ~~**Periodic status ticks are not reduced by magic protection.**~~ **DECIDED and moved into wave 1
  (see 4.68).** I had framed this as an open design question - does a ward stop damage already inside
  you, or only damage arriving? The user answered that the name had already settled it: *"Absolute
  magic protection means absolute. It allows the player to ignore magic all together."* The tick is
  scaled by `status_protection_scale(..., magic)` exactly as a spell's damage outcome is, so
  absoluteness falls out of the general rule at 100% rather than being a special case, and Magic
  Protection's 50% halves a poison tick. It nullifies, it does not dispel.
- **"Immune" now draws twice per cloud tick** - once for the damage ordinal, once for the refused
  rider. A consequence of deliberately using one word for one reason; wants a client-side coalesce.
- **Ice Strike / Mass Ice Strike chill a 5x5 while damaging one tile** (4.64). Blizzard's shape
  inverted, and unlike Blizzard's it reads as an accident. **STILL THE USER'S CALL - and I reversed
  myself on this overnight rather than acting.** Told to continue all phases while they slept, I said
  I would narrow the chill to match the damage, reasoning from *"Chill should happen only in the
  center."* On re-reading, that ruling was given about BLIZZARD's corridor, and 4.64 - which I wrote -
  records this case as *"Flagged, not changed: it is seeded data and a balance question, so it is the
  user's call."* Acting on it would have contradicted my own record and extrapolated one spell's
  ruling onto another, and radius 2 to 0 takes the chill from 25 tiles to 1, which is a change of feel
  rather than a correction. **Left alone. One migration whenever the user rules.**
- ~~**Illusion on a criminal**~~ **ALREADY CLOSED, 2026-09-09, and not by anyone setting out to.**
  This entry claimed rule 0 made Illusion a no-op on a flagged player and that a suppression hook sat
  commented and unbuilt. **Both halves are stale.** No such hook exists, and the no-op was a property
  of the OLD faction-COLOUR lie: `compute_relationship`'s first line is
  `if (viewer.criminal_count > 0) return enemy`, consulted before the target is looked at, so a
  criminal viewer's plates already read enemy-red and nothing done to the target could change them.
  The 2026-09-08 rewrite replaced that with 1999's fixed `"(Unknown)"` string, which **never asks
  `compute_relationship` at all** - so there is nothing left for rule 0 to short-circuit.
  `viewed_identity_of` also sets `criminal_count = 0`, because a plate reading "(Unknown)" over a name
  burning red is not a partial disguise but a broken one. Verified in
  `in_game_screen.cpp:6484-6516`, which records the closure at the site.

  **Worth noting as a pattern, not just an entry.** Section 8 was rewritten hours earlier precisely
  because four of its items had shipped without the list being updated. This is the fifth, inside a
  day. An open-items list decays every time work lands near it, so **check the code before acting on
  any entry here** - the same rule the folder convention states for plans.
- **Confuse Language ran 120 s in 1999 and runs 15 s here.** Explicitly NOT covered by 4.66, which
  settles only the single-vs-mass axis. Unexamined.

---

### PHASE 5 - The magic-skill system: NOT A MAGIC PHASE, and it is already designed elsewhere

**Do not write a design for this. One exists**, it is bigger than magic, and duplicating it here is
exactly the two-homes-for-one-fact fault the rest of this file exists to remove.

`.claude/design/plans/partial/skills.md` (reviewed 2026-09-04, not started) already carries the roster, the schema,
the gain path and a ten-phase build order. **Magic is two of its phases:**

- its **phase 7, Resistances** - `magic_resistance` and `poison_resistance` read by the spell slice's
  resist rolls, explicitly sequenced to land *with or after* spells, never before.
- its **phase 8, Magic mastery** - the cast-success roll reads the caster's `magic` mastery, and a
  successful cast gains 1.

Both depend on its **phase 1** (`world.db.skills` + `player.db.character_skills`) and **phase 2**
(load, persist, and the single `raise_skill`). So the honest statement of magic's Phase 5 is: **it is
blocked on the first two phases of a different plan**, and nothing in magic can start it.

**THE ONE THING MAGIC OWNS HERE, and it is a rename with a meaning attached.** `skills.md` section 4.2
recommends `magic_mastery_default` become **`magic_mastery_fallback`**: a value used ONLY when the
caster has no skill row - which is every NPC - while a player reads their real mastery. That is a
one-line change at the call site, and it is what lets the spell resolver stop pretending every caster
is equally skilled. The number matters: at mastery 0 the 1999 formula substitutes 1.0 and a
first-circle spell lands at **3%**, which is why the fallback is 100 and not 0.

**And it is what `cast_success_modifier_pct` was kept for.** That column has a reader, a self-test and
no producer, deliberately (cleanup backlog section 4). A skill system is the producer. Until then it
is an authored dial with nothing authoring it - which is a documented hole, not a bug.

**BLOCKED BEFORE IT STARTS, and `skills.md` says so itself:** nothing in dev can grant a skill, and
mastery 0 blocks all gain, so the whole system is inert until acquisition exists. Its recommended fix
is to seed new characters with a small starting set. **That is a skills decision, not a magic one** -
it belongs to whoever picks that plan up.

---

### Retired from this list, because they shipped

Recorded so the correction is visible rather than the entries just vanishing:

- Splash radius and damage VALUES - the INT/mana damage curve landed in 0092; splash is 50% of a
  direct hit and draws as its own smaller number.
- The status reapply policy wants a per-status column - `status_effects.reapply_policy` exists and is
  authored per status.
- Cast time has no 1999 per-spell value; recommend a `cast_ms` column - `spells.cast_ms` exists,
  seeded per spell.
- The overhead spell name's four unfixed details - the name ships over the caster; the four details
  were settled during the cast-flow work.

Still genuinely open from the old list: **whether a status persists across logout** (recommendation
unchanged - no, matching the original).

---

**4.50 THE REMAINING 31 SPELLS, specified by the user.** 2026-09-07. The catalogue is 34 of
`Magic.cfg`'s 65. Asked what was holding the rest up, the user answered every one of them in a single
pass. This is the authoritative spec for all 31 - the numbering is the user's own reference list and
must not be renumbered.

Their words are quoted where the wording carries the requirement. Everything not quoted is the
engine work each one implies, which is ours to state.

### Ready - data only, no engine work

**1. Earth Shock Wave** (1999 #96, INT 200, 180 mana). *"similar to blizzard, except it comes from
the ground animation wise and deals damage and splash damage along the way."* Its `Magic.cfg` triples
`5 1 20 / 7 8 16` are **identical to Blizzard's**; it is Blizzard's numbers with earth attributes,
rising from the ground instead of falling.

  **AND IT CHANGES BLIZZARD.** *"Which blizzard should also be doing."* Both spells want damage plus a
  radius-1 splash per step. That is a change to a shipped spell, not new content, and must not be
  smuggled in as part of authoring Earth Shock Wave.

  **CORRECTION 2026-09-07, measured against the live rows.** This entry originally said "Blizzard's
  corridor deals no splash along its path today - each step damages its own tile only." **That was
  wrong.** All three corridor spells carry `spells.line_width_tiles 1`, which already paints a
  FIVE-TILE PLUS at every Bresenham step. So the corridor was never splash-less, and seeding
  `radius 1` adds only the four DIAGONAL CORNERS - 5 tiles per step becoming 9. The asked-for shape
  is still delivered by seeding 1; only the premise about today was false.

  Separately and genuinely broken: **`spell_outcomes.radius` did nothing at all on a
  `line_caster_to_target` outcome.** `collect_line_tiles` took the spell and never the outcome, so it
  read `line_start_tiles` / `line_length_tiles` / `line_width_tiles` and nothing else. The column was
  authored-but-unreachable - the "bug 0018 pattern" again. It is now honoured as a per-step splash
  square, unioned with the 1999 plus rather than added to it, since a corridor's duplicate tiles are
  APPLIED rather than de-duplicated and a naive addition would have doubled the damage on the spine.

  **A new ambiguity this creates, to be settled later:** `line_width_tiles` and `radius` now both
  widen one corridor. On Blizzard (width 1) seeding radius 1 makes `line_width_tiles` INERT. Nothing
  is broken, but two knobs describing one footprint is exactly the confusion that produced this task;
  retiring one is a decision plus a migration, not a side effect of this change.

**2. Earthworm Strike** (#64, INT 97). *"Single target damage with splash damage"* - Energy Bolt's
shape exactly, at Earthworm Strike's numbers.

**3. Absolute Magic Protection** (#65, INT 112, 60 s). *"what it says. Complete magic protection
except for cancellation, which removes any protective magic."* Total immunity, which the mitigation path
already reports as `immune` and already has no floor of 1 precisely so a total immunity cannot leak.

  **CORRECTION (2026-09-08, caught by SQL while seeding it in 0095).** This item originally said
  "`magic_damage_pct` **0**". Both halves of that were wrong and seeding it literally would have INVERTED
  the spell into no protection at all. `magic_damage_pct` was retired by 0078: it survives on
  `status_effects` with every row set to 100 and nothing reads it. The live mechanism is a child table,
  `status_effect_damage_modifiers`, whose `protection_pct` runs the OTHER WAY - the seeded value is
  **100**, and the live wards read `magic_protection -> (damage_type 6, 50)`. `world_runtime.cpp:8289`
  documents the no-floor rule in terms of this exact case: *"A floor of 1 here would let damage through a
  magic_protection_pct of 100, and TOTAL IMMUNITY IS THE ONE THING THAT VALUE EXISTS TO EXPRESS."*
  `magic_protection_pct` is the C++/wire name, not a database column - a distinction this item collapsed. This ANSWERS the open "needs a number" question: the
number is zero, and it was never an interpolation between Magic Protection's 2 and the shield pair's
3/4. It joins the same exclusive group as the other four wards and is stripped by Cancellation, which
already removes the four protections.

**4. Celebrating Light** (#14, INT 25). *"just that, a firework spell. It must match the original, no
damage just visual and sound."* An outcome set with NO damaging outcome - the first spell in the
catalogue that does nothing mechanical. Confirm the resolver tolerates an empty outcome set rather
than treating it as a malformed row.

### One unimplemented resolver each

**5. Stamina Drain** (#11, INT 22). *"literally opposite of Stamina Recovery"* - `drain_pool` (kind
4) on `pool` sp. `apply_pool_delta` was deliberately written SIGNED so this reuses it; the cheapest
of the four.

**6. Recall** (#12, INT 20). *"similar to what escape on the client does right now, except it's an
explicit spell."* `teleport` (kind 10). **AND: "Once this is implemented Escape should now do nothing
except cancel things."** That is a second, separate change to a shipped client behaviour and must be
tracked as one - Escape loses its teleport and keeps only its cancel.

**7. Summon Creature** (#31, INT 38). *"allows users to summon from a select list of creatures based
on a skill value that is not yet implemented, so at this time it would be one list and a list of
creatures with weights and eventually a column specifying the skill level requirement. The allowed
list would be selected based on their skill list and the entries at or below their level."*
`summon` (kind 9) plus a weighted creature list - `roll_group` / `roll_weight` already implement
weighted pick-one and should be reused rather than duplicated. The skill-requirement column is
authored NOW as a forward slot and read when skills exist; one list until then.

**8. Resurrection** (#94). *"a resurrection spell which can revive players when they are dead. It is
a request revive not a forced revive. They revive at their death location not their recall point."*
`resurrect` (kind 11). Two hard requirements beyond the resolver: a **consent prompt** to the dead
player (a request, not an application - so a wire message and a client dialog), and revival at the
**death location**, which means the death location must be persisted.

  **Requirements, user 2026-09-07: INT 100 and SPIRIT 200.** `Magic.cfg` says INT 0, a 1999 artefact
  this deliberately overrides. **`spells` carries `required_int` and `required_level` and NO
  `required_spirit`** - so this needs a new column. `spirit` is a real stat: a `characters` column and
  `scale_stat` value 6 (`src/shared/game/spell.h:178`).

### Field spells - one mechanic unlocks all six (9-14)

**9. Fire Wall** (#40, INT 45) - **10. Fire Field** (#41, 48) - **11. Poison Cloud** (#46, 49) -
**12. Spike Field** (#54, 56) - **13. Ice Storm** (#55, 59) - **14. Cloud Kill** (#73, 120). All
type 14, all lasting 30 s. A hazard that persists on the map and ticks on whoever enters it; nothing
in the engine holds a lingering area today.

  **The user's one addition: *"these are square specific field spells, so we might need to add the
  ability to specify width and height columns, used by only the field type spells."*** This is the
  even-sided-area problem (4.49 BLOCKER 1) returning in the one place it genuinely matters. Radius is
  a HALF-EXTENT and can only make odd squares; a field wants a literal width and height. Adding
  `field_width` / `field_height` used ONLY by field spells keeps the half-extent meaning intact
  everywhere else, which is why it is acceptable here and was not for the strike spells.

### Missing status capability

**15. Hold Person** (#25, INT 26). *"Similar to Paralyze, it immobilizes the player or entity. Hold
person released by damage and should last 30s."* Needs `breaks_on_damage` on the status plus a
movement gate.

**16. Paralyze** (#35, INT 36). *"should last only 15s because this is the one that does not release
on damage. This is an indefinite hold on the person until the time is up or the spell is cancelled
with the Cancellation spell."* **15 s, overriding `Magic.cfg`'s 50.** The pair is deliberate: Hold
Person is longer but breakable, Paralyze is shorter and absolute. Cancellation must strip it.

**17. Haste** (#78). **SKIPPED at the user's instruction** - *"This previously was something added, I
chose not to add it right now. So this can be skipped."*

  **Its mechanism now exists anyway.** User, 2026-09-07, on the speed column: *"This would also be part
  of haste, if I ever decide to add it."* `status_effects.speed_modifier_factor` (REAL, 1.0 = normal,
  < 1 slower, > 1 faster) replaces the old action-time percentage, and Haste is simply a value ABOVE
  1.0 - the direction nothing uses today. So when the user decides to add it, the column is already
  there and the spell is a seed rather than a schema change.

  What is still open is the COMBINATION rule, which is what the `gates_of` max() split was about: the
  server currently takes the worst scale, on the stated ground that *"two slows do not compound into a
  stop, and a haste never cancels a freeze"*. Under a factor that rule means a chilled target stays
  chilled while hasted. Whether that is still wanted is a decision for whenever Haste is authored -
  not a blocker now, and not something to settle in advance of the spell.

**18. Berserk** (#50, INT 59). *"a power up support spell for melee players. This increases physical
damage output and is shown by an additive orange glow and tint on the player (armor included) and
should last 60s."* **60 s, overriding `Magic.cfg`'s 40.** The tint is the elemental-overlay mechanism
from 4.47 in a new colour, so the status-overlay work already shipped covers it - but ADDITIVE, which
chilled and poisoned are not.

**19. Inhibition Casting** (#83, INT 180). *"disables the targetted player or entity from using any
spells for 15s."* A casting lockout - a gate column on the status, refused at the cast gate the way
the protections already refuse.

### Whole systems not started

**20. Invisibility** (#32, INT 30). *"additively blends the player character with a
white/yellow hue, making them slightly transparent and hides them from enemy players or entities.
Footstep particles and sounds are not muted or hidden."* Two halves: a render treatment and a real
visibility rule on the server. The footstep exception is the counterplay and is explicit.

  **SUPERSEDED IN TWO WAYS BY LIVE PLAY, 2026-09-08.** Both corrections came from the user testing it.

  **THE HUE WAS NEVER AUTHORED - it is the ground showing through.** 1999's invisibility is plain
  `PutTransSprite` (`Client/Game.cpp:8627`) with no RGB arguments at all: no tint, no hue, no offset. The
  pale white/yellow the user remembered, and that their own reference screenshot shows, is a translucent
  body over green grass - over stone it would read grey. So the record is the `translucent` model with NO
  colour, and our first additive white/gold was wrong twice over: it added a colour the original never had,
  and it made the effect look the SAME on every background where 1999's changed with the ground under it.
  An invisible body also casts **no shadow** (`:8615` guards the shadow draw on `!bInv`), which we match.

  **A SHIMMER WAS ADDED, and it is ours, not a restoration.** The user: *"I would also like to add a
  shimmering effect to it."* Authored as an alpha modulation on the translucent model - two waves at
  1500 ms and a 1.37 beat, centred on `body_alpha` so the MEAN visibility is exactly the value the user
  signed off after rejecting 96 as "super hard to see the player". Centring is the load-bearing choice: a
  ceiling-clamped shimmer only ever dims below a value that was already the floor.

  **60 s IS GONE - Invisibility is INDEFINITE** (4.62). It ends on casting, attacking, taking damage, or
  Detect Invisibility, and on Cancellation as a fifth. The duration in this item's header is struck for
  that reason.

**21. Detect Invisibility** (#34, INT 30). *"to reveal players nearby (5x5 area from target tile)
that are invisible."* Radius 2 from the AIM, not from the caster.

**22. Confuse Language** (#42, INT 42). *"jumbles the players incoming and outgoing chat messages. It
makes it impossible to see what other players are saying anywhere for 15s."* **15 s, overriding
`Magic.cfg`'s 120.** Both directions of chat, and it is total.

**23. Confusion** (#62, INT 75). *"makes spells harder to cast for 30s. Mostly just reducing their
probability of casting."* The cast-success roll already exists (mastery, defaulting to 100 pending
skills) - this is a modifier on it, so the hook is built.

**24. Mass Confusion** (#71, INT 130). *"same as Confusion, except it's an AoE spell, in a 5x5 area
from the target tile."*

**25. Illusion** (#80, INT 150). *"targets a single entity and makes the entities they see, nameplate
wise, show as friendly. So an enemy player would appear as a friendly player."* A PER-VIEWER
nameplate lie - the faction shown to one player differs from the truth. Nothing in the client models
per-viewer state today.

**26. Mass Illusion** (#90, INT 180). *"same as Illusion just an AoE spell in a 5x5 area from the
target tile."*

**27. Illusion Movement** (#77, INT 160). *"a single target which inverts the players movements."*

**28. Mass Illusion Movement** (#95, INT 200). *"an AoE spell like Illusion Movement, but in a 5x5
area."*

**29. Possession** (#26, INT 26). *"takes any top ground item and pulls it into their inventory as if
they were standing on the tile and using pickup. This includes when another player is standing on
said item. It's like a thief spell."* Not mind control - a remote pickup, and the pickup path exists.

**30. Scan** (#67, INT 70). *"I am not 100% sure what this one does persay. I would assume it scans
the area for enemy players and indicates players nearby - but a dive into what it is legacy wise is
needed."* **The only one not specified.** Research the 1999 handler before authoring anything.

**31. Armor Break** (#66, INT 97). *"an attack on players equipped items. This deals a small amount
of damage but deals 25% total per item durability on 3 random items. So 4 strikes of this can
potentially strip an item off of the player. This would be a side effect because when an Item breaks
it is supposed to auto-unequip."* Damage plus a durability outcome. The auto-unequip on break is
stated as an EXISTING rule the spell leans on - verify it actually exists before relying on it.

### The build order, set by the user 2026-09-07

1. **The six field spells (9-14)** - chosen first over everything else because one mechanic unlocks
   all six and they are the whole INT 45-120 band, which is why the catalogue currently jumps from
   Fire Ball to the mass spells with little between.
2. **The four data-only spells (1-4)** - no engine work at all.
3. **The four resolvers (5-8)** - PM's placement. The user said *"Field spells first, then the
   resolvers"*, then later listed fields, data-only, statuses, system without naming them. Slotted
   here to honour both; correct it if they meant later.
4. **The five status spells (15-19)**, Haste excepted.
5. **The twelve system spells (20-31)** - the user: *"which will be the harder of the bunch"*.

**No release bump until the catalogue is complete.** User, 2026-09-07: *"we still need the remainder
of the spells we talked about before any bump of versions."* That overrides every agent's standing
proposal - `client_release` 0.1.3-alpha and any `server_release` move are held, not declined.

### THE BOOK HAS NO SLACK LEFT - a constraint on every remaining seed

Measured 2026-09-08, after 0095. The spell book page holds **8 rows** (raised from 7 when circle 5 filled
up), and the finished 64-spell catalogue projects to:

    c0 3 | c1 6 | c2 8 | c3 8 | c4 7 | c5 8 | c6 8 | c7 7 | c8 6 | c9 3

**Four circles land on exactly 8.** There is no headroom anywhere in c2, c3, c5 or c6, and one
misplacement makes a spell unreachable rather than merely crowded.

The one live choice: **Armor Break (INT 97) and Resurrection (INT 100) must go to c6, not c7.** Putting
them on c7 takes it to NINE. c6 is completed by Scan, Confusion, Armor Break and Resurrection; c7 finishes
at 7 without them. That choice is free only until they are seeded, so it is recorded here rather than
left to the migration that happens to reach them first.

### What this list changes about work already shipped

Three of these reach backwards, and each is a separate change from the spell that revealed it:

- **Blizzard gains splash along its corridor** (from 1).
- **Escape loses its teleport** and keeps only cancel (from 6).
- **`spells` gains `required_spirit`** (from 8), the first requirement that is neither INT nor level.

---

**4.51 A SPELL PAYS FLIGHT TIME ONLY IF SOMETHING FLIES FROM THE CASTER.** User, 2026-09-07, after
the server measured the post-click path and found no removable latency:

> "Yes beat_step_ms 0 should make non-projectile spells land instantly. But like ice strike, it
> spawns items above the targeted tile area, it should do that instantly, the projectiles those
> spawn should travel as they do now"

**The distinction the schema was blurring.** `spells.beat_step_ms` is the CASTER-TO-TILE ramp: a
beat's arrival is `chebyshev(caster, tile) * beat_step_ms`. It was applied unconditionally, because
the server has no idea whether anything actually crosses that distance - travel is client display
data. So a spell whose ice falls out of the sky over the aim was still charged for a seven-tile
journey it never makes, which is what the user was feeling as "spells should be fairly instant".

**THERE ARE TWO KINDS OF TRAVEL AND ONLY ONE OF THEM IS THE SERVER'S:**

- **Caster-to-tile flight** - a bolt leaves the caster's hand and crosses the ground. This is real
  distance, it is the delay the user explicitly accepts, and it is `beat_step_ms`.
- **The fall onto the tile** - a shard spawns above its destination and drops. This costs the same
  time wherever the caster is standing, it is authored in the ART (`spawn_point: target` plus
  `fall_ms`), and the server must not charge for it a second time.

**THE RULE:** `beat_step_ms` is 0 for any spell whose projectiles do not travel from the caster. The
footprint then lands the instant the aim is clicked, and the client's own fall plays on top exactly
as it does today. **Nothing about the fall changes** - no `fall_ms` is touched and no art is retimed.

**The discriminator is the ART, per 4.33a**: the client's `travels_from_caster` / `spawn_point`
already says which kind a spell is, and it is the only place that knows. The server's number is
DERIVED from it - the same relationship the beat schedule already has with the authored volley.
`beat_step_ms` on a falling spell is therefore not "tuned to 0", it is 0 because there is no distance
to cross.

**This is not the same lever as the +50% speed-up.** That moved `beat_step_ms` DOWN for four spells
that genuinely fly (Fire Strike 50 -> 33, Energy Bolt / Magic Missile / Mass Magic Missile 42 -> 28).
Those keep a ramp because something really does cross the ground. Setting a faller to 0 is a
correction of kind, not a tuning of degree, and the two must not be conflated in a changelog.

**Consequence worth stating plainly:** a falling spell's damage lands at t=0 while its shards are
still visibly in the air. That is correct and it is what 4.44 already settled - `offset_ms` is an
ARRIVAL time, the client launches early and stretches the flight to meet it. At 0 there is nothing to
stretch, so the client draws the fall from the moment it hears about it.

---

**4.52 CACHE FIRST: a new wire field needs a REASON, not merely a need.** User, 2026-09-07, when the
status pie timer turned out to want a number the client does not have:

> "If we rely on cache more, we can mitigate sending a lot of information over the wire during
> gameplay, so that needs to be taken into account instead of just expanding the wire, unless there is
> a good reason for it"

**The asymmetry that makes this a rule rather than a preference.** A wire field is paid per message,
per entity, per update, for the life of the game. A cache row is fetched once, versioned, and
invalidated only when the content changes. `entity_status_effects` is sent to EVERY observer of an
entity whenever ITS WHOLE SET changes, so eight bytes added to `active_status_entry` is eight bytes
multiplied by observers, by statuses, by every change, forever. The same eight bytes in
`cache_resource::status_effects` is eight bytes once.

**The order to try:**

1. **Is it static content?** Then it belongs in the cache - the client already receives the status,
   item, map and localization catalogues that way, and un-cached server content is the exception.
2. **Is it derivable from something already sent?** Then derive it, and comment WHY rather than leaving
   the derivation to look like a guess.
3. **Only then the wire** - and say what makes it per-instance rather than per-definition. That IS the
   good reason the rule asks for; a value that genuinely differs per application cannot be cached.

**Where this already bites, and it is why the rule is recorded here rather than in a chat log:**

- **The status pie timer** needs a duration to draw a fraction against, and `active_status_entry`
  carries only `remaining_ms`. `status_effects` has no duration column at all - duration is authored
  per-OUTCOME. So the question is whether any status is ever applied at two different durations. If
  not, a cached `default_duration_ms` is exactly right and the wire stays untouched.
- **The ground-field design (`plans/completed/ground_fields.md` sect. 8)** puts `age_ms` AND `remaining_ms` on
  every `ground_field_appeared`, per cell. A 5x5 Cloud Kill is 25 messages carrying two u32 timers
  each. `age_ms` is genuinely per-instance and cannot be cached - it is the whole point of a stream-in
  arriving mid-burn. `remaining_ms` may be derivable from a cached duration minus `age_ms`, which
  would halve the timing payload. **Revisit before that packet is frozen.**

**This does not retroactively condemn the existing wire.** The messages already shipped were designed
before the rule was stated, and churning them to satisfy it is not worth the risk. It governs what is
added from 2026-09-07 onward.

---

**4.53 EVERY STATUS HAS A BODY VISUAL. The icon bar is SELF-ONLY.** User, 2026-09-07, settling how a
status is seen:

> "You would never see someone elses icon, so that example is mute"
> "Users can see other peoples statuses based on the visual indication of the players body. Every
> status should have a visual indication"

**Two surfaces, two audiences, and they are not interchangeable:**

- **The status icon bar is YOURS ALONE.** It shows only your own statuses, with the pie timer and the
  hover tooltip. Nobody ever sees another player's icon row.
- **The BODY carries the status to everyone else** - a tint, an aura, or both. That is the only channel
  through which one player reads another's state, so **a status with no body visual is invisible in
  PvP**, and that is a bug rather than an omission.

**The rule: every status must author a body visual.** Two mechanisms already exist and either satisfies
it - an AURA (`status_effects.display_id`, drawn at the feet or overhead) and a TINT (a record in
`data/statuses.json`, the colour overlay from 4.47 that covers the entity and its equipment). A status
may carry both.

**Coverage as of 2026-09-07 - all six are covered:**

    chilled (freeze)          tint only    blue [110,170,235] a110
    poison                    tint + aura  green [100,220,70] a110 + poison_cloud_small overhead
    defense_shield            aura only    fire_ring_blue
    greater_defense_shield    aura only    fire_ring
    magic_protection          aura only    spin_slash
    arrow_protection          aura only    summon_swirl

**The five that will need one**, whose ICONS the user has already authored (so the icon existing is not
evidence the body visual does): `berserk` - the user has specified it, *"an additive orange glow and
tint on the player (armor included)"*; `immobile` (Hold Person, 4.50 item 15);
`absolute_magic_protection` (item 3); `burning` and `electrocuted` (4.47's fire and lightning overlays,
specified and not yet reachable because no spell applies them).

  **UPDATED 2026-09-08, when 0096/0097 seeded them.** This list was written before the holds were built and
  is wrong in two ways. `immobile` is **two** statuses, not one: 0096 split Hold Person and Paralyze on
  `breaks_on_damage`, so `paralyzed` owes a visual of its own. And `inhibited` (Inhibition Casting, item 19)
  is missing from the list entirely. So it is **seven** that need one, not five.

  As seeded, `immobile`, `paralyzed` and `inhibited` all carry `display_id ''`. SQL deliberately did not
  pick one: nothing in the catalogue means "cannot move" or "cannot cast", and borrowing a ward's aura
  would read as PROTECTION - the opposite of what is happening to the victim. **So being held or silenced
  is currently invisible to everyone but the victim**, which is the exact failure this decision exists to
  prevent, in the exact situation it matters: a hold's whole counterplay is your opponent seeing it land.
  Whether anything authored can serve is a client question; if nothing can, it is new art and therefore
  the user's call, because there is no supported way to re-bake.

  On the ICON side the same shortfall is smaller: `paralyzed` should bind to the existing `immobile` symbol
  under the two-keys-one-symbol pattern the `freeze` -> `chilled` rename already set, since the pair differs
  only in duration and breakability. `inhibited` has no symbol at all.

**This wants a CHECK, not a convention.** A status shipping with no visual is silent in exactly the
situation it matters - someone else looking at you - so it should be caught at boot the way an outcome
whose kind lacks its required reference already is. The aura half is server-side
(`status_effects.display_id`) and the tint half is client data, so neither side can validate it alone:
the honest form is a client-side check once the status cache has arrived, warning by name. Not built.

**MULTIPLE STATUSES ON ONE BODY: accepted as a trade-off, not a problem to solve.** User, 2026-09-07:
*"The only time that becomes difficult is when a user holds more than one status but that becomes more
of a trade off instead of a real issue."* The mechanisms already answer it and no work is owed:

- **Tints do not blend - the highest PRIORITY wins** (`data/statuses.json`, chilled 20, poisoned 30).
  Blending two overlays would produce a colour that means neither, so one reads clearly and the other
  is carried by its aura or by the loser's own effects. This is why priority exists.
- **Auras stack**, and rarely have to: the four wards share one `exclusive_group`, so a body carries at
  most one ward aura plus whatever an elemental status adds.

So a chilled, poisoned, warded player reads as one tint (poisoned, priority 30), one ward aura, and the
poison cloud overhead. Legible, and lossy by design. **Do not build a blending or cycling scheme** - the
user has explicitly accepted the loss.

**A consequence for the elemental overlays (4.47):** they were framed as ELEMENTAL - chilled, poisoned,
burning, electrocuted. This rule generalises them. A tint is now the default answer for any status
without an aura, elemental or not, and `berserk` is the first non-elemental one the user has specified.

---

**4.54 SPEED IS A CUMULATIVE FACTOR WITH A FLOOR AT 0.25.** User, 2026-09-07, settling a composition
rule that had been rewritten three times. Recorded because the reasoning is not recoverable from the
code and the intermediate rules were each defensible.

**The column.** `status_effects.speed_modifier_factor`, REAL, `NOT NULL DEFAULT 1.0 CHECK (> 0)`,
replacing `speed_scale_pct`. It is a SPEED factor, not an action-time percentage, so the direction
inverts as well as the units:

    1.0 = normal      < 1.0 = slower      > 1.0 = faster

The conversion from the old column is `100.0 / speed_scale_pct` - an inversion, not a rescale.
`chilled` was 150 (the 1999 "+50% action time") and becomes **0.6667**, which is a 33% speed loss, not
50%. The user confirmed 0.667 over 0.5: *"0.667 is fine for chilled."*

**THE RULE, and it is the whole rule:**

    factor = max(0.25, product of every live status's speed_modifier_factor)

> "All multiplications should be cumulative. i.e. speed at 1.0, and we get a reduction of 50%, then
> speed is now 0.5 - if we get another 50% reduction it's 0.25 and so on. The multiplication happens
> on the actual current value not the base value"
>
> "Also, a minimum of 0.25 speed would avoid the full stop"

**What this REPLACES, so nobody restores it.** The old rule was *"the WORST scale wins: two slows do
not compound into a stop, and a haste never cancels a freeze"* - a selection, not a product. Under it a
factor above 1.0 could never take effect at all, so **Haste would have been dead on arrival**. The user
retired it knowingly, having been shown the compounding in their own example.

**The user's earlier "increase first, then reduction" is satisfied automatically** and is not a
separate rule - multiplication is commutative, so a cumulative product orders itself.

**The floor is a GAME RULE, not a division guard.** Each factor is `CHECK (> 0)` so a product can never
reach zero, and 0.25 sits comfortably away from it - there is no pathological divisor to defend
against, and a defensive epsilon beside the floor would be two clamps with one reason. Immobility is
the exclusive job of `blocks_move` (Hold Person, Paralyze, 4.50 items 15-16); it must never be
reachable by stacking slows.

**AUTHORING GUIDANCE, user 2026-09-07:** *"Most slowdowns should be less than 35% on actual average.
Almost nothing should apply 50% reduction for speed."* So a slow is authored around **0.65-0.75**, and
anything at or below 0.5 needs a reason. Chilled's 0.667 is the reference point, and it lands there by
faithful conversion rather than by tuning - a good sign the 1999 numbers and the user's instinct agree.

That guidance and the floor are coherent by arithmetic rather than by coincidence: at 0.667 apiece,
two slows give 0.444 and three give 0.296, so **the floor is not reached until four stack**. It is a
backstop against an unforeseen combination, not a number the game is expected to sit on.

**Nothing authors above 1.0 today**, so the increase direction is unreachable until Haste (4.50 item
17) exists, and no maximum was specified. These are facts about the DATA, not about the rule - the rule
has no exceptions and no special case for movement.

**STACKING IS UNREACHABLE BY CONSTRUCTION, NOT MERELY UNBUILT.** User, 2026-09-07: *"Chilled is
actually one of the only statuses that slows users down in legacy and here."* Measured against the
live rows and the remaining catalogue:

- **`chilled` is the only status with any speed effect at all** - 1 of 6, verified by query; the other
  five sit at exactly 1.0.
- **It cannot stack with itself.** `max_stacks 1`, so a second chill from a different spell resolves
  through `reapply_policy` (refresh or refuse) into the SAME entry rather than a second one. Four
  spells apply it - Blizzard, Chill Wind, Ice Strike and the coming Ice Storm - and none of them can
  produce two live chills on one target.
- **None of the 31 remaining spells (4.50) is a slow.** Hold Person and Paralyze IMMOBILISE, which is
  `blocks_move`; Haste is an increase; Berserk is damage; Confusion is cast chance. Checked one by one
  against the user's own specs.

So the cumulative product can only ever have one term below 1.0, and the 0.25 floor cannot be reached
by any authored combination in the planned catalogue. **That is a reason to keep the rule simple, not a
reason to doubt it** - it is one line, it is correct for the case that exists, and it stays correct if
a second slow is ever authored. Do not spend anything defending a combination the data cannot produce.

---

**4.55 THE STATUS PIPELINE: cache-driven, server-authoritative, client-drawn and interpolated.** User,
2026-09-07, stating it in one line after working through the countdown drift and the client-hang case:

> "the client is cache driven, server authority, client drawn and interpolated regarding statuses"

Four responsibilities, and every future status question is answered by asking which one it belongs to:

- **CACHE-DRIVEN** - what a status IS comes from the content cache: its name, description, tint, aura,
  polarity, numbers. Fetched once, versioned, never per-update (4.52).
- **SERVER AUTHORITY** - what a status DOES and when it ends is the server's alone. It decides
  application, refresh, expiry and removal, and `remaining_ms` is *"a hint, still recomputed
  server-side on every broadcast, still never a timer"* (`protocol.h`). **The client must never expire
  a status on its own.**
- **CLIENT-DRAWN** - the icon, the pie, the tint, the aura and the tooltip are presentation, and the
  client owns them entirely. Nothing about how a status looks travels the wire.
- **INTERPOLATED** - between the server's snapshots the client ages its own copy. It does not poll and
  the server does not stream.

**Why this makes the periodic resync unnecessary**, which is what the discussion was really about. The
client ages from an ABSOLUTE DEADLINE (`deadline = now + remaining_ms` seeded once at receipt, then
`remaining = deadline - now`), not by subtracting frame deltas. That is immune to a client hang, a
frame-rate change, alt-tab, a debugger breakpoint and a clamped delta - the wall clock ran while the
client did not. The only residual error is clock-RATE difference between two machines, which is
microseconds over a minute.

And the case a deadline cannot cover - a status the server changed while the client was hung - is a
MISSED EVENT rather than drift, which the transport already solves: this is TCP, so the message is not
lost, it is delivered late, and `entity_status_effects` always carries the COMPLETE set so a late one
is self-healing by construction.

**So no resync cadence, no `total_ms` on the wire, no polling.** The user's proposed
"divide the duration by N and resync" was the right instinct for a countdown that accumulates deltas;
it is unnecessary for one that reads a deadline. Recorded so the idea is not re-proposed - it was
declined for a reason, not overlooked.

---

**4.56 TARGET RESOLUTION: ENTITY -> TILE, with a one-tile tolerance.** User, 2026-09-07, reporting that
tile-aimed spells *"miss when they should not"* and then specifying the fix precisely.

**The fault, and it was NOT what it first looked like.** The four wards are tile-aimed (migration 0064),
and the obvious theory was that a target steps off the tile during the 1280 ms wind-up. The real cause
is more basic:

> "For spells, usually the targeted entity rules over tile targetting, but entities are pixel perfect
> selections not tile selections"

**Entity picking is a pixel-perfect hitmask test, so the entity under the cursor and the TILE under the
cursor are routinely different tiles** - a character sprite stands well above its own tile in an
isometric projection, so clicking a chest resolves to the tile behind them. The ward was landing on a
tile the target had never stood on. A systematic error, not a timing race, which is why the user said
it misses when it should not rather than misses sometimes.

**The conceptual model, which removes the confusion that produced two wrong designs:**

> "The entity is a target by product of tile. Because all entities hold a tile, so if we target said
> entity, that tile is the direct correlation. If no entity, then tile"

**There is no such thing as entity targeting.** The aim is always and only a TILE; an entity is a way of
CHOOSING which tile. A ward therefore stays a ground ward, footprints, scatter, corridors, the clip box
and occupancy all keep operating on tiles unchanged, and 0064's purpose survives. A PM proposal to
"apply to the entity directly, ignoring tiles" was rejected for exactly this reason.

**THE ALGORITHM.** The aim carries both an entity id and a tile; at resolution:

    no entity id           -> use the tile
    else find THAT entity at the named tile
        found              -> use that tile
        not found          -> search the ADJACENT tiles for THAT SAME entity
            found          -> use the entity's NEW tile
            not found      -> fall back to the named tile

**It is a ONE-TILE TOLERANCE, not a chase**, and the user gave the reason: *"That avoids having to lead
your targets too much."* One tile is enough that a nameplate click is reliable against a walking target;
two would make spells homing. Walk two tiles and the spell lands on the ground you aimed at.

**Identity, not occupancy** - it is that specific entity by id, and another entity standing on the tile
does not satisfy it. **"Mid-flight" is the same rule at arrival**, so a travelling spell re-checks when
it lands rather than when it launched.

**The capture happens at CAST, not at wind-up start**: *"The windup is the times that the casting player
can change it's target. We capture the target (entity/tile) on cast not windup."* Our two-step cast arms
first and aims on release, so this may already be correct - to be verified, not assumed.

**It is GENERAL.** *"All spells that are tile based"* - Blizzard, Fire Ball, the strike spells and the
wards all take the same resolution. Not a ward fix.

**This requires the entity id on the aim message.** An earlier PM message claiming no id was needed was
wrong: the tile-and-adjacent search cannot be done client-side, because only the server knows where the
entity is at resolution time. So it is a client <-> server packet contract, agreed before either side
writes.

**IT IS A DELIBERATE, BOUNDED TRUST OF THE CLIENT - and that is the point, not a compromise.** User,
2026-09-07:

> "This is a fix a lot of helbreath private servers use to avoid leading/predicting the players
> movement. If they said they clicked the enemy player or entity. And within reasonable doubt the
> player did actually click, we give it to them. Giving that to everyone makes it fair instead of only
> some people which would be a cheat"

The server normally trusts the client for nothing. Here it accepts the client's CLAIM about what was
clicked, and grants it if the claim is plausible - the entity is where the client said, or one tile
away. **Do not "harden" this into a stricter check.** Without it, hitting a moving target is a skill of
LEADING - and leading rewards low latency and prediction, which is a hardware and connection advantage
rather than a player one. A player on a good connection lands their spells and a player on a bad one
does not, for identical play. Handing the tolerance to everyone equally is what makes it fair; the
alternative is that only some players effectively have it, which the user correctly calls a cheat.

**The one-tile bound is what keeps it honest.** The client cannot claim an arbitrary target: the entity
must genuinely be at or adjacent to the named tile at resolution, checked server-side by id. So the
trust is bounded by the server's own view of the world, and the worst a lying client can buy itself is
one tile - which is exactly the tolerance being granted on purpose.

This is prior art from the Helbreath private-server community, not an invention, which is worth knowing
if the behaviour is ever questioned as non-authentic: it is what players of this game expect.

---

**4.57 THE NO-DAMAGE ZONE GATES DAMAGE, NOT "OFFENSIVE".** User, 2026-09-07, ruling on a finding from
migration 0079:

> "This should be an exception. The damage gate should mitigate damage and damaging spells such as
> poisons. But spells that are offensive but cause no damage are valid."

**The finding that prompted it.** Cancellation is `spells.category 1` (offensive) - it has to be, so
that the permission gates run and stripping an enemy's wards is judged like an attack. But the
no-damage-zone gate (`world_runtime.cpp:4840`) also tests `category`, so **once a town is flagged a
player could not strip their own wards in town**: a cleanse refused as though it were an attack.

It is not fixable in data. Moving Cancellation to `category 0` clears the zone gate but also deletes
BOTH permission gates, so a player could strip an enemy's wards with no permission check and no
criminal brand - the opposite of what the user confirmed as correct. **The spell is genuinely
offensive and harmless at once, and `category` is a single value.**

**THE RULE: the gate asks whether the spell DEALS DAMAGE, not whether it is offensive.** Those are
different questions and only the first is what a no-damage zone exists to prevent.

**"Damaging" must include damage over time**, per the user naming poisons explicitly. So a spell is
gated if any of its outcomes is `outcome_kind::damage`, OR applies a status that deals periodic damage
(`poison`'s tick, and `burning` when it exists). A spell whose every outcome is `remove_status`,
`apply_status` of a non-damaging status, `heal`, `restore_pool` or `create_item` is not gated.

**AMENDED SAME DAY - the user chose an AUTHORED flag over a derived one:**

> "We could mitigate all of this with a column flag, 'Castable in no damage zone' but that makes it
> explicit instead of implicit."

    spells.castable_in_no_damage_zone  INTEGER NOT NULL DEFAULT 0
        CHECK (castable_in_no_damage_zone IN (0, 1))

**DEFAULT 0 = not castable**, so a new spell is refused in a safe zone until someone deliberately says
otherwise. That is the safe direction: a forgotten flag on a harmless spell is a missing convenience,
while a forgotten flag on a damaging one would let it be cast in town.

The PM had proposed DERIVING it - walk the outcomes, gate anything with a `damage` outcome or a
damaging status rider, computed once at catalogue load. The user's explicit column is better and the
reason generalises: a derived rule answers *"does this spell deal damage"*, but the actual question is
*"is this spell allowed here"*, and those come apart the moment a design wants a damaging spell
permitted or a harmless one refused. Deriving would force that intent to be smuggled in by adding or
removing an outcome. Explicit also means the value is READABLE in the table rather than reconstructed
by reasoning about a resolver.

The cost is real and accepted: an authored flag can disagree with the outcomes it summarises, where a
derived one cannot. That is what hard rule 9 exists for - the loader should warn when a spell with a
`damage` outcome is flagged castable, and disable nothing, because the author may well have meant it.

**THE CONSEQUENCE, named because the user is choosing it:** every offensive-but-harmless spell becomes
castable inside a no-damage zone. That is Cancellation today, and from 4.50 it will be **Hold Person,
Paralyze, Inhibition Casting, Confusion and Mass Confusion** - so a player could be immobilised,
silenced or confused in a supposed safe area without a blow being struck. That may be exactly right
(they cannot be killed there) or it may want a second gate later; the user has ruled on damage and this
records what the ruling admits.

**Unreachable today.** All 79 rows in `maps` carry `damage_allowed = 1` and a byte scan of all 79
compiled maps found zero `nodamage` (0x08) tiles, so nothing changes in play until a town is flagged.
That is why it is recorded rather than rushed.

---

**4.57a THE FLAG 4.57 ADDED WAS NEVER READ - THE RULING SHIPPED AS A NO-OP.** Found 2026-09-08 by the
server agent while building the status wave, and it is worse than the Bug 0018 pattern it resembles.

0081 added `spells.castable_in_no_damage_zone`, seeded eleven rows, and the migration applied cleanly. The
column was then **never loaded into `spell_definition` at all** - the entire source tree contained exactly
one mention of it, and that mention was a comment. Bug 0018's columns were at least read into memory and
then ignored; this one never reached memory.

**So Cancellation - the spell 4.57 exists for - was refused inside a no-damage zone exactly as if 0081 had
never been applied.** The decision was made, recorded, migrated and seeded, and changed nothing for a
month. Nobody could have noticed from the data: the rows are all correct.

The flag is now loaded and read. Measured blast radius: it changes behaviour for exactly **one** live row,
`cancellation` (id 34). 4.57's own hard-rule-9 boot warning came with it - a spell flagged castable in a
no-damage zone that also carries a damaging outcome warns at boot and disables nothing - and it is silent
on the live catalogue.

**The lesson is narrower than "test your columns" and worth stating exactly:** a migration proves the DATA
landed and says nothing about whether anything READS it. An authored column with no reader is invisible to
every check we run - the migration passes, the acceptance diff passes, the boot validator passes, and the
seeded value is correct. The only thing that catches it is someone asking "who reads this?", which is what
hard rule 9 asks about invalid data and does not yet ask about ignored data.

---

**4.58 SAFE ATTACK MODE REPLACES PER-SPELL ALLY PROTECTION.** User, 2026-09-07, on being told Blizzard
aimed at an ally would need a per-victim permission decision:

> "I think the original game did not protect allies from spells, it relied on the user to use safe
> attack mode, which then did skip allies. So, instead of our gated CTRL I would like to go back to
> that. This also includes damaging yourself"

**The model this replaces.** Today an ally is protected by DATA - `spells.can_target_friendly`, with
`relationship.cpp` returning `needs_force` and the resolver skipping that victim silently unless the
player holds Ctrl (4.36). So protection is a property of the SPELL, and the player's only say is a
modifier held at the moment of release.

**The model the user wants, which is the original's.** Protection is a property of the PLAYER: a
persistent **safe attack mode**. With it ON, a cast skips allies. With it OFF, everything standing in
the area takes the hit - **including the caster.** The spell stops deciding; the player does, and they
decide it once rather than per swing.

**Self-damage is explicitly part of it** - *"This also includes damaging yourself."* So safe mode OFF
means your own Blizzard hurts you if you stand in it, which is 1999 behaviour and is the honest
consequence of an area spell that does not know who cast it.

**What is NOT deleted - AMENDED, and the amendment reverses this paragraph's original argument.** This
entry first argued that the columns should keep expressing what a spell is FOR - that Heal should keep
`can_target_enemy 0` because healing a foe is not a thing the spell does. **The user then ruled
otherwise**, in two steps:

> "The column and functionality can stay, but the gameplay should change"
> "All spells become flag 1 on those columns"

So the columns and every line of code that reads them SURVIVE - nothing is deleted - but the data goes
uniform (`world.db` 0082, all 34 rows at 1/1/1) and they stop constraining anything. **Protection is
the player's mode, and only the player's mode.** The original paragraph is kept above so the reversal
is visible rather than looking like the entry always said this.

**A measurement that made the change cheaper than it looked:** `can_target_enemy` is **loaded and never
read** - the whole tree contains exactly two mentions, the load in `spell_service::load` and the struct
member. So "a player can now heal an enemy" was ALREADY true in the running game; 0082 does not enable
it, it stops the data claiming otherwise. Its two siblings have three read sites between them.

**THE ORDERING IS A HARD CONSTRAINT, not a preference.** Setting `can_target_self 1` on 23 offensive
spells makes the caster a valid victim of their own spell, and the self-skip in `apply_spell_beat` is
the only thing that has ever kept them out of their own blast. Safe mode defaults ON - but until the
server's half exists there is no ON to default to. **A world.db at v82 under a pre-safe-mode server has
unavoidable self-damage on every offensive spell, with no toggle to turn it off.** 0082 and the
safe-mode code land in the same change set, or 0082 waits.

**The toggle already half exists.** `in_game_screen.cpp:7792` toggles `m_force_attack` and
`force_attack_armed()` ORs it with `m_context.ctrl_down`; the state rides as `ctrl_attack` on both the
melee swing and `spell_release_request`. So this is an INVERSION and a rename rather than new
machinery - and the field's meaning changes without its size changing, which is still a packet
contract both sides land together.

**Default ON**, matching the original: a new player is protected until they choose otherwise.

---

**4.59 A PLACED FIELD IS SERVER-TIED AND ITS KILLS ARE NOBODY'S CRIME.** User, 2026-09-07, closing the
one hole the ground-field build left open. The server agent had found that a field whose caster logs out
still kills, but cannot brand: `judge_player_kill` needs a live session. It was flagged as a griefing
route - place a wall, disconnect, murder for free - and escalated as a schema question, because branding
an absent player means writing to their stored character record.

**The user's answer makes it not a hole at all:**

> "If a user logs out, the spell stays because it's then server tied and dies on it's own."

**This is the direct consequence of 4.58's sibling rule**, stated the same evening: *"Those spells become
field spells and not tied to the player."* Once placed, a field is not the caster's action - it is a
thing on the map with its own lifetime, which is exactly why safe attack mode cannot exempt the caster
from their own fire and why the caster keeps burning in it after a relog. The same reasoning runs the
other way: if the field is not the player's action, a death inside it is not the player's murder.

**So there is nothing to build, and that is the finding.** No branding of absent casters, no death-location
schema, no per-placement brand (which is what 1999 did and which we deliberately do not do). A field is
scenery that happens to be dangerous, and scenery does not commit crimes. The exploit framing was wrong
because it assumed the caster stays responsible for the field; the user's model is that they do not.

**What this does NOT license:** self-damage branding was a real bug and its guard stays - dying in your
own field must never mark you a murderer, which it would have done the moment `mutual_combat_window_seconds`
was set to 0. That fix is unrelated to this ruling and is not reverted by it.

---

**4.60 SCAN IS A STATUS QUESTION, NOT A DETECTION SWEEP.** User, 2026-09-07. Scan (#67, INT 70) was the
ONLY one of the 31 remaining spells left unspecified in 4.50 - the user wrote *"I am not 100% sure what
this one does persay. I would assume it scans the area for enemy players and indicates players nearby -
but a dive into what it is legacy wise is needed."* Their own guess was an area detection sweep, which
would have made it a sibling of Detect Invisibility.

They settled it themselves rather than waiting for the legacy dive:

> "Scan is actually just something to ask the server what the entity's HP and MP values are. Simple
> status question with magic."

**So it is single-target, informational, and has no area component at all.** Cast it on an entity and the
server answers with that entity's HP and MP. No damage, no status, no footprint - the second spell in the
catalogue after Celebrating Light whose outcome set does nothing mechanical, and the FIRST whose whole
purpose is to return data to the caster.

**THE LEGACY DIVE, done 2026-09-08 (`Game.cpp:19379-19398`), confirms the user's sentence and settles
the delivery.** The original is fifteen lines and every one of them agrees with them:

- **Single target at the aim tile** - `GetOwner(&sOwnerH, &cOwnerType, dX, dY)`. No area component at
  all, exactly as the user said and unlike their own earlier guess.
- **It can be RESISTED** - `bCheckResistingMagicSuccess` gates it, so a scan is not guaranteed. Worth
  keeping: it is the only counterplay the spell has.
- **Players AND NPCs both answer**, with the NPC branch reading `m_iMana` where the player branch reads
  `m_iMP`.
- **The result goes to the CASTER ALONE** - `ShowClientMsg(iClientH, ...)`, the caster's own handle -
  while `SendEventToNearClient_TypeB` separately shows nearby players the cast happened. So observers
  see the magic and never the numbers, which is the split we want and did not have to invent.

**IT DOES NEED A NEW PACKET AFTER ALL - this paragraph was wrong twice, and the second time was mine.**

The first draft said Scan needed a new message. I then "corrected" that to "it needs no new packet", on the
grounds that 1999 delivered the answer down the ordinary client-message channel and we have both an
`action_notice` path and a chat overlay. The server agent checked both channels against the actual code
while building it, and neither can carry it:

- **`action_notice` is a bare `std::uint16_t` code with no payload.** It can say "that was refused"; it
  cannot carry four integers and a name.
- **`chat_message` carries free text**, which means composing `"Player X HP:120 MP:80"` on the SERVER -
  precisely the pre-resolved, server-formatted string the localization-splits-by-origin rule forbids, and
  the thing this decision's own next paragraph tells you not to copy from 1999.

So the 1999 REASONING holds completely - caster-only, never broadcast, a snapshot - and it is the CHANNEL
that does not exist in our client. 1999 could reuse its chat channel precisely because it had no
localization rule to violate. We do.

**What must NOT be copied is the formatting.** The original builds the literal string
`" Player: %s HP:%d MP:%d."` server-side. Our localization rule splits by ORIGIN and forbids pre-resolved
text on the wire, so the server sends the VALUES (and the entity id) and the client composes them into a
`lang.json` template. A scan result is also the first case of a message whose subject is another entity's
name - server-authored content, which by rule shows RAW rather than being pre-translated.

The values are a snapshot read at cast time, not a subscription.

---

**4.61 THE 1999 BODY TINT IS A SELF-COMPOSITE, NOT A COLOUR WASH.** User, 2026-09-08, on being shown that
the original's Berserk tint contradicted their own 4.50 spec:

> "The Berserk on the original did not tint the armor, however I want it to. But what it did do is made
> the tinting slightly more holographic looking on the player. Not sure how it did it. But yes I want the
> original coloring not just a blanket orange tint"

**They were right that something specific was happening, and it is findable.** `Client/Game.cpp:9669`
draws Berserk as `PutTransSpriteRGB(x, y, frame, 0, -5, -5)` - one EXTRA pass of the body sprite over the
already-drawn body. `Client/Sprite.cpp:2425`'s inner loop is three stages per channel:

    pDst = G_iAddTransTable[ G_lTransBlend[dst][src] + offset ][ dst ]

1. blend the sprite translucently against what is on screen,
2. apply the per-channel bias,
3. **ADD THE DESTINATION BACK IN.**

**Stage 3 is the whole answer.** What gets added is the SPRITE'S OWN TEXELS, not a constant colour - so
bright pixels bloom, dark pixels stay dark, and the art's internal contrast is AMPLIFIED rather than
painted over. That self-modulation is what the user perceives as "holographic", and a flat additive colour
provably cannot reproduce it, because a flat colour ignores what is underneath it.

**THE OFFSETS ARE FAR LARGER THAN THEY READ.** This is 16-bit colour: in the 565 branch red is 5 bits
(0-31), green 6 (0-63), blue 5 (0-31). So `0, -5, -5` is **green -8%, blue -16%, red unchanged** - a warm
red-shift weighted twice as hard against blue as against green. Nothing is added TO red; red simply
survives while the other two are pulled down, which is why 1999's berserk reads as a dark flush and not a
glow. Reading those offsets as `-5/255` understates them by a factor of eight.

**THE MEASURABLE TEST, which distinguishes this from every other overlay we ship:** a colour wash FLATTENS
the body's own luminance spread - measured at 58-65% of the art's contrast remaining for the holds, 71% for
chilled. A self-composite must come out at or above **100%**. That single number is the difference between
a sheen and a paint layer, and it is what any future re-authoring of this effect must be checked against.

**One deliberate divergence, the user's own:** 1999 tinted `iBodyIndex` ONLY - the bare body, no armour and
no held weapon. We tint every worn layer, because a plate-armoured warrior whose plate does not change is
not visibly berserk. That was already their 4.50 spec and they restated it here; it is the coloured MODEL
we are adopting from 1999, not its coverage.

**This supersedes the flat additive orange** `(255, 110, 30)` that 4.50's wording ("an additive orange glow
and tint") produced on first reading. The user's words were a description of a remembered look, not a
specification of a blend mode - a distinction worth remembering the next time art is specified in prose.

---

**4.62 INVISIBILITY IS INDEFINITE AND IS SPENT BY ACTING.** User, 2026-09-08, testing it live:

> "invisibility doesn't expire. It is indefinite. It does go away on spell cast, attacking, taking damage
> or detect invisibility."

This replaces 4.50 item 20's 60-second duration and turns the spell from a timer into a resource you spend
by doing something. Cancellation is a true fifth end (outcome 212 removes the status), so the descriptions
name five rather than the user's four - naming only four would reproduce the exact fault 0089 recorded
against Cancellation's own description: a true statement that has become an incomplete enumeration.

**AN UNBOUNDED STATUS DID NOT WORK, AND FAILED SILENTLY IN THREE PLACES.** This is the part worth keeping:

1. `apply_status` returned `false` on `duration_ms <= 0` - the application was dropped with no error.
2. The expiry sweep compared `expires_at <= now` inline, and `0.0` is the sentinel - so an indefinite
   status would have been applied, broadcast, and **erased within one 2 ms poll**. To a player that is not
   "it expired early", it is "the spell does nothing".
3. The boot validator rejected `apply_status` with `duration_ms 0` as *"apply_status without a duration"* -
   so the seed would have been dropped at boot **with a warning blaming the author for correct data**.

All three now agree: **0 means indefinite, and only a negative is an error.** The sentinel is never
compared inline again - `status_expired` and `expiry_outlasts` are pure and pinned. `expiry_outlasts` is
the subtle one: `0.0` sorts BELOW every real deadline while MEANING later than all of them, so a bare `>`
would have let a 60-second reapply quietly put a clock back on an indefinite Invisibility.

**WHERE THE BREAKS SIT.** The cast break was first placed at the SPEND, on a boundary that already existed
in `handle_spell_release`. **The user moved it to the WIND-UP the same day** - *"invis should be removed on
windup not cast"* - and their reasoning beats the original: 4.35 puts a rune circle at the caster's feet and
the spell's name over their head **for every observer** the moment a cast is armed. A concealed caster
standing in a glowing circle is a lie the client is telling, and it would read as a bug rather than a
mechanic.

So **arming a spell breaks it, and an armed-then-cancelled cast breaks it too** - you gave yourself away by
starting the incantation and stopping does not put the light back. A cast refused by an aim gate breaks it
as well; only a refused ARM (silenced, unknown spell, INT too low, no mana) breaks nothing, because no
incantation started.

**The column keeps the name `breaks_on_cast`, and that was argued rather than defaulted:** all three break
columns fire when the world can SEE the act, not when it completes - `breaks_on_attack` fires at the swing
commit, so a peace-stance punch that lands nothing still breaks concealment. Only `breaks_on_damage` names a
completed event, because being hit has no earlier visible moment. Under that reading the wind-up is the
family's rule, and renaming would make it the odd one out. Attacking breaks at the swing commit, so **a peace-stance punch still costs concealment** -
deliberately the opposite of `breaks_on_damage`, which reads a zero delta as nothing happening. The two
columns are MEANT to disagree about the same swing: one asks what was taken, the other what was done.

**Ordering is load-bearing on BOTH action paths, and it was wrong before the move.** `broadcast_attack`
only reaches observers who KNOW the attacker, so breaking after the swing would leave a victim taking damage
from nobody. The arm broadcast has the identical shape: placing the break after `spell_cast_begin` would put
a rune circle on the floor for observers who had never been told the caster exists. The break now runs
first, so the caster is re-streamed to their enemies and only then handed the circle.

**A self-test that looked like it pinned this did not.** The three-cause grid is a pure column-to-cause map
with no opinion about WHEN a cause is raised - it passed untouched when the moment moved a whole `cast_ms`
earlier. It still earns its place for the wiring, and it now says in as many words what it does not pin.
There is no honest way to assert the placement in a pure static test; that gap is recorded rather than
papered over.

---

**4.63 ELEMENTS GAIN SUB-ELEMENTS, AND ENERGY IS THE NEUTRAL ELEMENT.** User, 2026-09-08, after
"all electric spells should apply it" turned out to have no exact answer:

> "We might need to expand into sub-elements not just elements"
> "Default element category, Energy. This allows us to have a default always as an element that covers
> everything."
> "We can then break down earth, air, fire and water into sub elements. Air: Electric ... Water: Ice"
> "**Each one can have multiple sub-elements, if we ever get that far. So leave it open**"

**THE PROBLEM THIS SOLVES, AND IT WAS FOUND BY HITTING IT.** Asked to hang the `electrocuted` rider on
"all electric spells", there was no query that answers it. `spells.element` is ONE value from the five-code
`damage_element` set, so Lightning Bolt, Energy Strike and Bloody Shock Wave all flatten to `air` before
anything can tell them apart - and Resurrection and the two Illusion Movements are `air` as well, purely
because that is where they landed. The seeding rule had to be my judgement ("element 2 AND carrying a
damage outcome"), which is exactly the kind of proxy that is wrong the day someone authors a spell to the
letter of the rule rather than its intent.

**THE MECHANISM ALREADY EXISTS AND WAS NOT WIRED TO SPELLS.** `damage.h` (the user's own 2026-09-07
design) already says an aspect is *"something a pass CARRIES, not a category it belongs to"*, that one pass
carries a SET, and that a modifier row *"keys on ONE aspect and applies if the pass carries it"*. `electric`
(8) and `blood` (9) are already distinct aspects from `air` (2). What was missing is that a SPELL carries
one coarse element instead of an aspect set.

**THE SHAPE:**

- **`energy` is the neutral ELEMENT** - the floor of the elemental axis, so nothing is ever elementless.
  Today 25 spells sit at `none`, which means "no element" rather than "the neutral one", and a future
  Energy Protection would have nothing to key on for any of them.
- **`magic` is a ROOT ASPECT WITH ITS OWN CHILDREN, not a second axis.** An earlier draft of this decision
  split aspects into a "pass kind" axis and an "element" axis. **That distinction was invented and is
  wrong**, and the user's own follow-up dissolved it: asked where shadow and light belong, they answered
  *"Or sub-elements of magic"* - and `damage.h` already contains that exact relation, in the line that says
  a bow shot is `{physical, arrow}` *"because arrow IS a kind of physical"*.

  So there is ONE FOREST of aspects. Some are roots, some are kinds-of, and the elemental hierarchy is that
  same relation applied to the elements rather than a new mechanism:

      magic     -> energy, shadow, light, blood, force?   (the user, 2026-09-08)
      physical  -> arrow                                  (already in damage.h, 2026-09-07)
      earth     -> poison, stone?
      air       -> electric
      fire      -> burn
      water     -> ice

  **`physical` STAYS A ROOT AND `arrow` STAYS UNDER IT.** The user, closing the question: *"arrow would not
  be under element or magic"* - a bow shot is neither cast nor elemental, so the mundane weapon root is
  exactly where it belongs, unchanged from `damage.h`.

  **AND `arrow` IS A LEAF FOREVER.** The user: *"An arrow is that. An arrow. It can inherit a weapon's
  element/sub-element. But it cannot itself have an element."* So `arrow` is a DELIVERY KIND, never a
  carrier of flavour: it can parent no element and no element parents it.

  A flaming arrow is therefore NOT one pass tagged `{physical, arrow, fire}`. It is **two passes** -
  `{physical, arrow}` from the shot, then `{fire}` from the weapon's pairing, the second with its own
  magnitude, its own chance roll and its own status rider. That is `damage.h`'s pairing rule verbatim
  (*"A PAIRING IS A SECOND PASS, NOT AN EXTRA ASPECT"*), applied to a bow rather than a sword - so archery
  needs no new mechanism when it lands, only a second pass it already knows how to build.

  **"PHYSICAL MAGIC" IS A CHILD OF `magic` AND CANNOT BE CALLED `physical`.** The user: *"Physical magic
  doesn't exist yet, but it would fall under magic as well."* A magically-thrown blow is a kind of casting,
  so it hangs off `magic` - but the name `physical` is already the mundane root, and one name in two places
  with different parents is precisely the collision this forest exists to prevent. **`force` is the reserved
  name**; the slot is recorded and deliberately NOT seeded, since nothing carries it yet.

  **ENERGY AND BLOOD ARE KINDS OF MAGIC, NOT ROOTS** - the user corrected both in turn, and the rule that
  emerges is the useful part: **a root exists in the world without a caster; a child of `magic` does not.**
  Fire, water, earth and air are torches, rivers, stone and weather - a flaming sword's second pass is
  `{fire}` with no `magic` at all. Energy, shadow, light and blood have no such existence; they are what
  raw casting is made of. So `energy` is not a sixth element beside fire and water, it is the flavour of
  undifferentiated magic - which is exactly what makes it the sensible default.

  `magic` keeps doing exactly what it does: everything CAST carries it, which is why Magic Protection
  reduces all spellcasting. Shadow and light REFINE it without displacing it - a shadow bolt is
  `{magic, shadow}` precisely as a bow shot is `{physical, arrow}`, and Magic Protection still catches it
  through the parent. A shock sword's second pass is `{electric}` with no `magic` at all, because it was
  not cast.

  **Base elements would have been the weaker answer**, which is worth recording since the user raised it
  first: shadow and light would sit as siblings of earth and fire while being conceptually a kind of
  casting, and Magic Protection would stop covering them unless every shadow spell ALSO carried `magic` -
  at which point they are sub-elements anyway, merely undeclared.
- **Sub-elements hang off an element, and an element may have MANY.** The user's explicit instruction, so
  the relation is data and not a fixed pair: an aspect may name a parent element, several aspects may name
  the same parent, and a parent may be added to later without touching code. **Do not seed a one-to-one
  table and call it open.**

**THE PATTERN THAT FILLS THE GAPS, and it is already in the data rather than borrowed from convention:
each element's first sub-element is the one that carries its lingering status.**

    Earth -> poison     status poisoned       aspect 7 EXISTS
    Air   -> electric   status electrocuted   aspect 8 EXISTS
    Fire  -> burn       status burn           aspect NEEDED
    Water -> ice        status chilled        aspect NEEDED

Three of the four corners were already built and nobody had connected them - `burn` and `chilled` are
seeded statuses, `poison` and `electric` are seeded aspects. Fire and Water complete a square rather than
adding two arbitrary names.

**LEFT DELIBERATELY OPEN, per the user's instruction:**

- **Earth almost certainly wants a second sub-element** for its impact half - Tremor, Spike Field, Earth
  Shock Wave, Earthworm Strike and Armor Break are not poison. `stone` is the obvious name and is NOT
  seeded here.
- **`shadow` (10), `light` (11), `blood` (9) and `energy` are all kinds of `magic`** - all four settled by
  the user. Nothing under `magic` is left open.
- **Earth's second child is the one real gap.** Tremor, Spike Field, Earth Shock Wave, Earthworm Strike and
  Armor Break are not poison; `stone` is the obvious name and is deliberately NOT seeded.
- Nothing forces a sub-element to have a status, and nothing forces an element to have a sub-element.

**WHAT IT BUYS, beyond answering the question that raised it.** A modifier row keying on one aspect applies
to every pass carrying it, so **Lightning Protection is one seed row** and correctly reduces every spell
carrying `electric` without having been written knowing which spells those are. And the elemental weapon
pairing the user specified on 2026-09-07 - *"a single elemental damage type... a secondary damage pass"* -
becomes exact: a shock sword's second pass is `{electric}` and **inherits the electrocuted rider for free**,
because the rider keys on the aspect rather than on the spell. That is the first real user of the aspect
design.

**THE FOREST RE-CLASSIFIES FIVE SPELLS, AND THAT IS THE PROOF IT IS RIGHT.** `energy_bolt`,
`magic_missile`, `triple_energy_bolt`, `energy_strike` and `mass_magic_missile` are all `element 2` (air)
today - which is precisely why "all electric spells" had no exact answer. Under the forest they are
`{magic, energy}` and carry no `air` at all, because nothing about Magic Missile is weather. Only the true
lightning family keeps `{magic, air, electric}`. And `bloody_shock_wave` becomes `{magic, blood}`.

So **both problem cases in my proxy rule answer themselves**: the energy spells drop out because they were
never air, and Bloody Shock Wave drops out because it carries blood rather than electric. A taxonomy that
resolves the exact ambiguity that motivated it, without being tuned to do so, is a taxonomy that is
describing something real.

**INTERIM STATE:** migration 0105 seeds the `electrocuted` rider by the proxy rule above. It is a stand-in.
When the aspect set lands, the rider list is re-derived from `electric` exactly, and `bloody_shock_wave` -
flagged in 0105 as the questionable one - answers itself by carrying `blood` and not `electric`.

**4.64 A RIDER'S FOOTPRINT IS ITS OWN DESIGN LEVER, NOT A COPY OF THE DAMAGE FOOTPRINT.** User,
2026-09-08, ruling on a finding I had reported as a probable defect:

> "Chill should happen only in the center. Offers variety."

**WHAT WAS REPORTED, AND WHY IT LOOKED WRONG.** Migration 0105's audit found that Blizzard damages a
wider area than it chills. Its outcome set (set 1) is:

    ord 1  damage       target 5 (corridor)  radius 1     37-59
    ord 2  apply chill  target 5 (corridor)  radius 0     2000 ms
    ord 3  damage       target 3 (aim)       radius 1     37-59
    ord 4  damage       target 2 (self)      radius 0     37-59

A corridor at `radius 1` paints a three-tile-wide band; the chill rider at `radius 0` paints the centre
line alone. So the diagonal shoulders of every step take damage and never take the chill. Two outcomes
in one set disagreeing on their footprint is the exact shape of the fault class this project keeps
hitting - a seeded value nobody checked - so it was reported as one.

**IT IS NOT A DEFECT. THE ASYMMETRY IS THE POINT.** A blizzard's killing cold falls in a band and its
freezing core runs down the middle; standing at the edge of the storm should hurt without locking you
in place. **Do not "correct" a rider radius to match its damage radius on the assumption that they
ought to agree.** They are two independent questions - *what does this hurt* and *what does this
leave behind* - and a spell whose answers differ is a spell with a shape.

**THE GENERAL RULE:** a status rider states its own `target` and `radius`, and those numbers are a
BALANCE DECISION under rule 10 of `.claude/design/decisions/hard-rules.md`, not a derived consequence of the
damage pass beside it. A narrower rider is the standard lever for "wide threat, narrow control", and
the user's word for why it exists is **variety** - spells in one element are meant to differ in this,
not converge on a house shape.

**WHAT THIS DOES NOT SAY.** It does not make centre-only the default. Chill Wind and Mass Chill Wind
damage `radius 2` and chill `radius 2`, and a named wind that chills everything it touches is coherent
- the ruling makes Blizzard's narrow core deliberate, it does not flatten every water spell onto one
footprint. The test is whether the two numbers were CHOSEN, not whether they match.

**THE ADJACENT CASE THE AUDIT ALSO TURNED UP, AND IT IS THE OPPOSITE FAULT.** Ice Strike (set 28) and
Mass Ice Strike (set 30) both read:

    ord 1  damage       target 3 (aim)  radius 0    21 / 33 strikes
    ord 2  apply chill  target 3 (aim)  radius 2    2000 ms

The damage lands on ONE tile and the chill covers a 5x5 disc - twenty-four tiles are frozen that were
never hit at all. That is Blizzard's shape inverted, and unlike Blizzard's it reads as an accident:
neither spell is named for an area, both carry `area_shape 1` with a `2` that the damage pass does not
use, and a rider reaching two tiles past a single-target hit is control with no threat attached to it.
**Flagged, not changed** - it is seeded data and a balance question, so it is the user's call.

Related: 4.63 (the aspect forest, which is what will eventually let a rider be derived from an element
rather than seeded per spell), and hard-rules rule 10.

**4.65 CONFUSION HIDES ALLEGIANCE; ILLUSION MAKES EVERYONE WEAR YOUR FACE.** User, 2026-09-08,
correcting a design fault they spotted in my own summary of the catalogue:

> "So I misunderstood what Illusion and confusion is.
> Confusion/Mass Confusion - Lies about who's friendly
> Illusion/Mass Illusion - Makes other players look like the affected user. This is a local side only
> change."

**THE ORIGINAL SAYS IT IN ALMOST THOSE WORDS**, which is why this is a correction rather than a design
change. All four spells are one 1999 magic type - `DEF_MAGICTYPE_CONFUSE = 16`, whose own header comment
names the family - discriminated by `Magic.cfg`'s `Value4`: **1 Confuse Language, 2 Confusion,
3 Illusion**. The client's notify strings (`Client/Game.cpp:39302-39318`) are the specification:

    case 2: // Confusion "Confusion magic casted, impossible to determine player allegience."
            m_bIsConfusion = true;
    case 3: // Illusion  "Illusion magic casted, impossible to tell who is who!"
            _SetIlusionEffect(sOwnerH);

**THE FAMILY UNDER TYPE 16 IS THREE MEMBERS, NOT FOUR - MY OWN BRIEF HAD THIS WRONG.** I told the SQL
agent the discriminator ran `1..4` with `4 = Illusion Movement`, and it checked rather than took it.
`Magic.cfg` lines 68 and 79 give Illusion-Movement (#77) and Mass-Illusion-Movement (#95) **type 21**
(`DAMAGE_AREA_NOSPOT`) with `Value4` 0 - they are not type 16 at all. The client's `case 4`
(`Game.cpp:39317`) is a later community addition and is UNREACHABLE on shipped data, and `Magic.h:29`'s
comment listing all four members is itself wrong about its own type. Nothing here changed as a result -
`illusion_movement` (17) was already correct and is untouched - but a porter trusting that comment would
seed a fourth member that never existed.

**AND THE STRONGEST EVIDENCE CAME FROM THE SERVER, NOT THE CLIENT.** Across the whole 1999 server,
`m_cMagicEffectStatus[DEF_MAGICTYPE_CONFUSE]` gates behaviour in EXACTLY ONE PLACE - `HGServer/
Game.cpp:9730`, testing `== 1`, the Confuse Language chat scrambler. Values 2 and 3 reach no server
logic whatsoever. **Confusion could not have touched casting, because nothing on the casting path ever
read the flag.** That is a stronger proof than the notify string: the string says what the spell claims,
this says what the code can possibly do.

**AND ALL THREE ARE CLIENT FLAGS** - `m_bIsConfusion`, `m_iIlusionOwnerH`, `m_bIllusionMVT`. The 1999
server sends the status and nothing else, so the user's "local side only" is not a simplification of the
original, it IS the original. That confirms the mechanism already recorded at `protocol.h:1377-1390`: the
status rides the VIEWER and the deception is applied at display, costing no wire at all.

**WHAT WE HAD SEEDED, AND WHERE IT CAME FROM.** `confused` (15) carried `cast_success_modifier_pct
-100` - a casting penalty that **1999 never had and that nobody asked for**. It was invented while
seeding 0102 from the spell's NAME rather than from its behaviour, and it survived because it was
plausible: a "confused" caster fumbling spells reads as sensible design. That is precisely what makes
this fault class dangerous - the wrong answer was never implausible, only unsourced.

**THREE THINGS THE ORIGINAL DOES THAT THE USER'S DESCRIPTION DID NOT COVER**, each surfaced before
building and each approved ("Yes to all three, match the original"):

1. **ILLUSION IS A SUPERSET OF CONFUSION, NOT A SIBLING.** `Game.cpp:29124` tests
   `m_bIsConfusion || (m_iIlusionOwnerH != 0)` and draws `"(Unknown)"`. So `disguises_factions` is
   ADDED to `confused` and STAYS on `illusion`.
2. **ILLUSION REPLACES EVERY PLAYER NAME WITH `"?????"`.** `Game.cpp:29232`'s guard is
   `if (m_iIlusionOwnerH == 0) { ...normal name... } else strcpy(cTxt, "?????");`. This is the half that
   actually delivers "impossible to tell who is who" - identical bodies with names floating over them
   stay perfectly readable, so the appearance swap alone would have shipped a spell that does not do
   what its own text says.
3. **EVERY OTHER PLAYER, AND NPCs ARE EXCLUDED.** The substitution runs where
   `strcmp(_tmp_cName, m_cPlayerName) != 0 && _tmp_sOwnerType < 10` (`Game.cpp:2097-2106`). You still
   see yourself as yourself. `_SetIlusionEffect` (`:22499`) snapshots owner type, status, all four
   appearance values, appearance colour AND name, once, when the status lands.

**POINTS 2 AND 3 ARE CORRECTIONS TO WHAT THIS SECTION FIRST SAID, and the client agent found them by
checking a brief rather than building it.** I wrote "blanks every name" and "NPCs too". Both were wrong:

- `_tmp_sOwnerType < 10` **IS the player test.** `GetNpcName` (`Game.cpp:30008`) begins at
  `case 10: SLIME`, and every name call site dispatches `(_tmp_sOwnerType >= 1 && <= 6) ?
  DrawObjectName : DrawNpcName`. So `< 10` means "is a player", and creatures are excluded - which
  agrees with the user's own words, *"makes other PLAYERS look like the affected user"*.
- The name is REPLACED, not removed, and only on the player path. `DrawNpcName` goes on printing the
  creature's kind.

**AND `"(Unknown)"` IS ON THE CREATURE PATH ALONE.** `Game.cpp:29124` lives in `DrawNpcName`
(`:29115`); `DrawObjectName` (`:29216`) has no such line. In 1999 a PLAYER's plate got its faction lie
from the SWAPPED STATUS WORD instead - so under Illusion a player read as the viewer's own faction, and
**under Confusion alone a player's plate read UNCHANGED.** 1999's Confusion therefore did not do what
its own notify string claimed for the case that string is about.

**WE DIVERGE THERE DELIBERATELY.** `disguises_factions` prints `"(Unknown)"` for every entity, players
included. It is the only reading under which Confusion - which has no appearance swap and no name mask -
does anything at all. Matching 1999 literally would have shipped Confusion as a near-no-op on players,
which is the exact failure this session spent the day removing.

**THE SHAPE BUILT:** one new column, `status_effects.masks_identity`, seeded 1 on `illusion` alone. ONE
column covers both the appearance swap and the name blanking because 1999 gates both on the same
`m_iIlusionOwnerH`, and because splitting them would invite exactly the half-built spell point 2
describes. `illusion_movement` (17, `inverts_movement`) was already correct and is untouched.

**THE COST, RECORDED BECAUSE IT IS THE INVERSE OF THIS PROJECT'S RECURRING FAULT.** Removing the
invented penalty leaves `cast_success_modifier_pct` with **zero producers**. The reader is real: summed
at `world_runtime.cpp:5565`, consumed at `:6909`, pinned by a self-test at -40. Every earlier instance of
this fault class was a seeded column nothing READ; this is a working reader with nothing to WRITE it.
The user's call was to KEEP it as an unowned, documented dial rather than delete it - Inhibition Casting
blocks casting outright via `blocks_cast`, so a partial penalty has no owner today but is an obvious
future one. **It must not be read as dead code and removed.**

Related: 4.50 items 25-28 (the four illusion spells), 4.53, and the `protocol.h` comment that already
explains why these flags never touch the wire.

**4.66 A DURATION BELONGS TO THE STATUS; A SPELL VARIANT DIFFERS ONLY IN FOOTPRINT.** User,
2026-09-08, answering whether "match the original" reached the durations, after 0106 found ours diverge
from 1999 on four of five spells in the confusion family:

> "The durations are status specific. The specific spells are based on AoE and single target effect.
> Mass prefix indicates an AoE, the base is just a single tile target. It is a divergence away from the
> legacy version. But it is a design choice"

**WHAT THIS SETTLES, AND IT IS A GENERAL RULE, NOT A RULING ON TWO SPELLS.** 1999 gave every `Mass-`
form THREE TIMES its single-target form's duration - Confusion 20 s against Mass Confusion 60 s,
Illusion 20 s against Mass Illusion 60 s. **We deliberately do not.** The `Mass-` prefix buys AREA and
nothing else; how long the affliction lasts is a property of the AFFLICTION, and the same affliction
lasts the same time however it was delivered.

**WHY IT IS THE BETTER RULE**, recorded because the divergence will otherwise be "corrected" by the next
person to open `Magic.cfg`: a mass form already costs more mana, more INT and a higher circle, and it
already hits more targets. Paying three times the persistence ON TOP of that makes the single-target
form strictly dominated - there is no situation in which you would rather cast Confusion than Mass
Confusion except to save mana. Separating the two axes leaves the single-target form a real choice.

**THE INVARIANT HOLDS TODAY, MEASURED ACROSS THE WHOLE CATALOGUE.** Eighteen statuses, seven of them
applied by more than one spell, and **every one of the seven agrees with itself**:

    burn                8000   mass_fire_strike, meteor_strike
    chilled             2000   blizzard, chill_wind, ice_strike, mass_chill_wind, mass_ice_strike
    confused           30000   confusion, mass_confusion
    electrocuted        2000   lightning, lightning_arrow, lightning_bolt, lightning_strike,
                               mass_lightning_arrow
    illusion           20000   illusion, mass_illusion
    illusion_movement  20000   illusion_movement, mass_illusion_movement
    poison              8000   mass_poison, poison

**BUT NOTHING ENFORCES IT.** `duration_ms` lives on `spell_outcomes`, not on `status_effects`, so the
agreement above is discipline rather than a constraint - a future migration can seed Mass Confusion at
60000 and no check anywhere will object. **This is now a stated rule, so a violation is a bug**; state
that in any migration that adds an applier to an existing status, and check the sibling rows before
seeding a duration.

**DELIBERATELY NOT MOVED TO `status_effects`.** The column could be relocated to make the invariant
structural, and that was considered and rejected here: it would forbid ever varying a duration on
purpose (a longer poison from a stronger source is a reasonable future spell), and it would trade a
real capability for a rule that has held unbroken across seven statuses without it. If it is ever
violated twice, revisit.

**NOT A LICENCE TO DRIFT GENERALLY.** Durations still come from 1999 unless a decision says otherwise -
the four protections sit at 60 s for exactly that reason, with Great Defense Shield's 40 s recorded as
deliberately not copied (sect. 4, the protections table). This decision covers the SINGLE-vs-MASS axis
and nothing else. Confuse Language's 120 s in 1999 against our 15 s is NOT covered by it and remains
unexamined.

**4.67 INVISIBILITY BREAKS AN EXISTING CHASE. IT IS A COMBAT ESCAPE, AND THAT IS THE POINT.** User,
2026-09-08, after testing it live and reporting twice that the spell did nothing:

> "invisible loses it's meaning if you can be seen and directly targetted"
> "Also invis should break the chase"

**THIS OVERTURNS A DECISION WRITTEN INTO THE CODE**, and the superseded reasoning is preserved here
because it was not stupid - it was simply the wrong call, made without the user. `world_runtime.cpp`'s
acquisition gate carried:

    AN ALREADY-ENGAGED CREATURE KEEPS ITS TARGET ... Casting invisibility in the middle of a fight
    therefore does not shake off what is already hitting you; it stops the next thing from starting.
    That is a DECISION rather than an omission - breaking aggro on application would make the spell a
    combat escape, which is a different spell from the one that was specified.

The user has now specified exactly that spell. **Invisibility IS a combat escape.**

**WHAT WAS ACTUALLY MEASURED, because the report was investigated rather than taken at face value.**
Two concealed windows in the live log, and the acquisition gate is CORRECT in both: the only two
`npc ... acquired target 1` lines in the entire log land 100 ms AFTER concealment ended. Nothing ever
acquired a hidden player. The failure was entirely in the chase branch, which drops a target for
exactly four reasons - target gone, off map, target past the leash, creature strayed - and
**concealment is not one of them.** So two slimes tracked a concealed player across three tiles with
perfect live positioning and ran them down.

**THE SHAPE AS BUILT:** concealment became the fifth condition in a named pure rule, `resolve_chase_drop`,
returning one of `keep / target_lost / concealed / leashed / strayed` and routed through the EXISTING exit
(a creature goes `returning`, a summon `follow`). **Precedence is load-bearing and pinned by a self-test:
gone > concealed > leashed > strayed.** `target_lost` outranks `concealed` so a player who dies or logs
out while hidden is never reported as lost to concealment - that log line is the only evidence this rule
can be verified by, so it must never be printed about a corpse. `concealed` outranks both leashes because
it is the only one of the three the target CHOSE. Evidence line: `npc {} lost target {} to concealment`.

**THE BALANCE CONSEQUENCE, STATED RATHER THAN DISCOVERED LATER.** Invisibility is INDEFINITE (4.62) and
now breaks pursuit, so it is an unconditional escape from any losing fight for 31 mana. What keeps that
honest is the cost already built: `breaks_on_attack` and `breaks_on_cast` mean **you cannot fight from
inside it** - the moment you swing or wind up, you are visible and re-acquirable. So the spell buys
disengagement, never advantage. If that proves too strong, the dial to turn is the mana or a re-cast
cooldown, NOT re-attaching the chase - the user has ruled on the chase twice.

**AND A REAL BUG FOUND WHILE DIAGNOSING THIS, WORTH MORE THAN THE FIX.** Invisibility ends three ways -
attacking, winding up a cast, taking damage. The first two log (`world_runtime.cpp:4135`, `:6261` as of the fix; they move).
**The third is completely silent**: `break_statuses_on_damage` is called from two sites and neither says
anything. That is why a concealed window ending in the log had no visible cause and cost real time to
chase down. It is this project's silent-failure class again, and the fix ships with this one.

Related: 4.62 (invisibility is indefinite and spent by acting).


**4.68 ABSOLUTE MAGIC PROTECTION MEANS ABSOLUTE, INCLUDING DAMAGE ALREADY INSIDE YOU.** User,
2026-09-08, ruling on the half of the immunity problem left open earlier the same day:

> "Absolute magic protection means absolute. It allows the player to ignore magic all together"

**WHAT WAS ALREADY FIXED, AND WHAT THIS ADDS.** Earlier on 2026-09-08 the rider gate was closed: a
spell that does zero damage to an immune target no longer hands it a status either (both
`apply_status` branches now consult protection). **But PERIODIC damage was never consulted at all** -
`tick_status_effects` appears in none of the four `status_protection_scale` call sites. So poison
already burning in a player kept ticking at full strength the moment they raised the ward, and the
measured case that started this was a player losing 102 hp while every damage line read `IMMUNE`.

**THE RULING SETTLES A QUESTION I HAD FRAMED AS GENUINELY OPEN**, and it is worth recording that the
framing was wrong rather than quietly dropping it. I asked whether a ward stops damage already inside
you or only damage arriving, and offered both as defensible. **The name had already answered it.**
`absolute_magic_protection` is not a description of a magnitude, it is a promise, and a promise that
holds only against damage which has not landed yet is not absolute.

**THE SHAPE, and it is deliberately NOT a special case for immunity.** A periodic tick is scaled by
`status_protection_scale(..., damage_type::magic)` **exactly as a spell's damage outcome is**. At 100%
that is zero, so absoluteness falls out of the general rule rather than being bolted on beside it -
and the same line gives Magic Protection's 50% a halved poison tick, which is what it already does to
every other magic number.

**IT NULLIFIES, IT DOES NOT DISPEL.** The status stays on the player and keeps counting down; only its
damage is scaled away. Removing it would make the ward a cleanse, and cleansing is Cancellation's job
(4.50). So a poison that outlives the ward resumes hurting when the ward drops, which is the honest
reading of "ignore" - the magic is still happening, it just cannot reach them.

**AND IT GETS BETTER WHEN THE ASPECT FOREST LANDS (4.63).** The gate keys on `magic`, so once a tick
carries an aspect SET rather than inheriting its caster's, a poison from a non-magical source -
`{earth, poison}` with no `magic` - correctly slips past a magic ward. Nothing here needs revisiting
for that; it falls out.

Related: the rider gate (same day), 4.63, and Phase 4 of section 8, from which this item is now
removed.


**4.69 THE WARD LOCKOUT IS A COST, BUT NOT THE ONE I CLAIMED - AND I NEARLY SHIPPED THE LIE.**
2026-09-09, during Phase 1's follow-up migration.

**WHAT I ASSERTED, WRONGLY.** Having verified that five wards share `exclusive_group` 1 and that only
`absolute_magic_protection` mentions it, I told the SQL agent that casting Arrow Protection - 300 gold
- *"silently strips an Absolute Magic Protection the player paid far more for"*, called it a trap under
the user's withhold-upside-never-a-cost rule, and instructed that all five rows say so.

**IT IS FALSE, and decision 4.46 was already built to make it false.** Both halves live in
`world_runtime.cpp`:

- `:6953` `exclusive_ward_blocked()` refuses the cast **at the aim gate**, before mana, with
  `notice_code::already_protected` - its comment: refusing there *"costs nothing, says why, and leaves
  the arm held so the next click re-aims for free."*
- `:11755` inside `apply_status`, **"EXCLUSIVE GROUPS FIRST, AND THE ARRIVAL LOSES"** - changed from
  replace-the-incumbent precisely because re-casting cheap Defense Shield over Greater *"silently took
  a player from +30 defence to +15."*

**The incumbent wins. Nothing is stripped, no gold is spent, no downgrade happens.** The agent checked
the code instead of taking my word, and said so plainly. Had it complied, a fresh falsehood would have
entered the catalogue in the same migration pair that removed six.

**THE REAL COST, which IS worth stating and now is.** Every one of the five wards is `duration_ms`
60000 - a flat minute, identical on all five - and nothing shortens a ward. So a reflexive Defense
Shield at the opening of a fight **denies you Absolute Magic Protection for that whole minute.** The
lockout is real; the theft was not. The actionable fact is therefore WHICH ward wins, and all five
rows now say the same thing: *"Only one such ward holds at a time, and the one already worn wins."*

**THE LESSON, and it is about how I verified rather than what I found.** I confirmed the SCHEMA
(`exclusive_group` 1 on five rows, four silent) and inferred the BEHAVIOUR from it. The schema was
exactly as I read it; the inference was wrong, because the behaviour lives in two `world_runtime`
sites that no column records. **A shared exclusive group says these cannot coexist. It does not say
which one loses** - and the whole cost hangs on that. Verifying a column is not verifying a rule.

Related: 4.46 (the exclusive ward gate), and section 8 Phase 1's withhold-upside-never-a-cost rule,
which is correctly applied here - only to the true cost.


**4.70 SEVEN MORE SPELLS SIT ON THE SAME ACCIDENT 4.63 NAMED, AND 4.63 DOES NOT RULE ON THEM.**
Raised by the SQL agent while seeding the aspect forest, 2026-09-09. **This is a question for the
user, not a decision taken.**

4.63 says of `spells.element` that Resurrection and the two Illusion Movements are `air` *"purely
because that is where they landed"* - an accident of the five-code vocabulary, not a claim about the
spell. It then enumerates a re-classification: the five energy spells to `energy`, `bloody_shock_wave`
to `blood`. **That list covers element 2 and stops.**

**Seven spells sit on the same accident and are not on it.** All verified against
`working/reference/original/Files/GameConfigs/Magic.cfg` rather than inferred:

    resurrection            air     Attr 2, line 78
    illusion_movement       air     line 68
    mass_illusion_movement  air     line 79
    heal                    water   Attr 4, line 6   (while GREAT Heal is 0 - the pair disagree)
    cure                    earth   line 30
    scan                    earth   line 60
    summon_creature         earth   line 25

Nothing about a resurrection is weather, nothing about Scan is soil, and `heal` being water while
`great_heal` is neutral is the clearest tell that these codes were never a taxonomy.

**THE SEED TOOK THEM AS THEIR COLUMN READS, DELIBERATELY.** Under 4.63's own generating rule - *a root
exists in the world without a caster* - all seven would be `energy`. But applying a rule written for
BUILDING the forest to CLASSIFYING seven spells the user never mentioned is a design decision, and the
agent did not have it. Improvising it would have been the same overreach as inventing Confusion's cast
penalty, which took a migration to undo.

**The correction, if the user wants it, is seven rows in a later migration** - no schema change, no
code change, and nothing downstream depends on which way it goes.

Related: 4.63, and migration 0111's header, which records the same seven.


**4.71 TWO SPELLS TESTED FOR THE FIRST TIME, AND NEITHER CAN BE USED AS SPECIFIED.** 2026-09-09,
after the user asked which spells had actually been exercised - of 64, the logs showed about nineteen
ever cast, and Resurrection and Cure had no recorded cast at all.

**CORRECTED 2026-09-09: RESURRECTION IS CASTABLE, AND THE USER CAST IT.** What follows was true of the
characters the TEST AGENT had, and I recorded it as a fact about the spell. It is not. The user has a
character with the Spirit for it, cast it successfully, and the whole handshake worked - offer
delivered, prompt rendered, accept returned, and the server logged *"stood up at 'default' (109,82)
with 36/72 hp"*, which is `resurrect_hp_fraction` 0.5 exactly and the revive-in-place rule honoured.

**The real defect was on the other side of the accept**, and no amount of casting would have found it
from the caster's chair: the revived player's own client kept the "You Have Died" window over a live
HP bar, because `apply_warp` was the ONLY place it cleared `m_player_dead` - and revive-in-place
deliberately performs no warp. The message it needed was already arriving and being ignored. Fixed the
same night; local death state now follows `entity_status_changed` rather than a side effect of
teleporting.

**THE LESSON IS ABOUT THE CLAIM, NOT THE SPELL.** "No character can cast this" was measured across
`player.db` and was true of every character the test could reach. It was not true of the user's. **A
survey of the fixtures is not a survey of the world** - and the sentence should have been "no fixture
character can cast this", which is a statement about the test harness and would have prompted the
right next question.

The original finding, still true of the fixtures:

**RESURRECTION IS UNCASTABLE BY EVERY *FIXTURE* CHARACTER.** `spells.required_spirit = 200` - the
only non-zero value in the whole catalogue, the other 63 are 0 - and **the highest Spirit in
`player.db` is 11**. The spell book row renders `[DISABLED]`, the client refuses the click, and
`world_runtime.cpp:6262` enforces it server-side, so it is not a grey-out that a raw packet could
walk past. `spell_outcomes` holds exactly one `kind 11` row and it belongs to this spell alone, so
there is no second route in - no wand, no item.

**It is DELIBERATE, not a slip:** migration 0102 records `required_spirit 200   USER.` So this is the
user's own number, and the finding is not that it is wrong but that **nothing in the world can meet
it.** 200 is the per-stat cap, so a character built for it could exist; Botfighter cannot become one
(SPI 10 with 97 unspent against a `stat_caps.total` of 560, already at 470, so its reachable maximum
is SPI 100). **The catalogue therefore contains one spell that has never been cast and cannot be.**

**A POISONED CASTER CAN NEVER CURE THEMSELVES, and the arithmetic is airtight.** Poison ticks every
**1000 ms**; Cure's wind-up is **1280 ms**; damage cancels an in-flight cast
(`world_runtime.cpp:3624`). The wind-up is longer than the gap between ticks, so the cast is
interrupted every single time, forever. Measured twice - the release is accepted and simply never
resolves. **This is emergent, not a bug in Cure**: three correct rules meeting. Whether it is 1999
fidelity (you need an ally) or an accident is the user's call, but **nothing states it anywhere** and
the player is told only `cast_interrupted`.

**CURE ON AN UNPOISONED TARGET IS COMPLETELY SILENT** - no notice, no chat line, nothing on screen -
and the 32 mana is still spent, because mana is paid at resolution before any outcome runs.

**THE USER RULED THIS FINE (2026-09-09), AND IT BOUNDS A RULE I HAD BEEN OVER-APPLYING.** I filed it
as the same silent-failure class as the invisible poison damage and the resisted spells that said
nothing. **It is not, and the difference is worth stating because I will otherwise keep making it:**

- **Invisible poison damage** - the game DID something to you and did not say. A bug.
- **A resisted spell saying nothing** - the game REFUSED your action and did not say. A bug (4.60).
- **Cure on a healthy target** - the game did EXACTLY what was asked. There was no poison; removing
  none is the honest outcome. **Not a bug.**

The test is whether the player is missing information they could not otherwise have. A caster can see
their target is unpoisoned - the status row is right there - so the mana is spent on a choice they
made with the facts in front of them. Silence about a REFUSAL or a HIDDEN EFFECT is a fault; silence
about a NO-OP is not.

**AND `int_too_low` NOW LIES.** `world_runtime.cpp:6256-6260` carries a comment saying the shared
notice for the INT / level / Spirit gate *"is unreachable today (nothing authors a spirit
requirement)"*. **0102 authored one.** A character short on Spirit alone is now told *"your
intelligence is too low"* - which is exactly the wrong thing to tell someone whose INT is 200.

**ONE MORE THING THE TEST COULD NOT DO, worth recording:** no player can poison another player.
`attack_permission_of` applies SYMMETRIC traveler immunity, and every character in `player.db` is
faction 0, so `poison` between players is refused outright. Cure had to be tested against a training
dummy.

Related: 4.60 (a resisted spell must say so - the same lesson, unlearned in a third place).


**4.72 RESURRECTION WORKS, AND THE THREE BUGS BEHIND IT WERE ALL THE SAME OMISSION.** User confirmed
live, 2026-09-09: *"It is working now nicely."*

**Revive-in-place performs no warp - that is the user's own rule - and THREE separate things were
quietly relying on a warp happening.** None of them was wrong when written; each was correct until a
revival stopped moving people:

1. **The death dialog cleared only on `world_warp`.** `apply_warp` was the sole place the client
   dropped `m_player_dead`, and its comment said so plainly: *"a warp is the resurrection for a dead
   player (the revive server-warps us home)."* True while the Revive button was the only way up. The
   message the client needed - `entity_status_changed` with `dead = 0` - was already arriving and
   being ignored. Local death state now follows the authoritative status.
2. **The observers' dead flag was only re-read on a fresh stream**, so a revived player stayed a
   corpse on every screen that had been watching the body. Caught earlier and fixed by adding the
   second broadcast.
3. **The server had no animation clock at all**, so the session entity stayed locked in `dying`
   forever and streamed `running = 0` on every step while tiles advanced at run cadence.

**THE THIRD ONE HID A GAMEPLAY BUG BEHIND A COSMETIC ONE.** `settled_at_seconds` is stamped with
`action_duration(action())`, so a pinned `dying` read **640 ms instead of the run's 304**. Creatures
gate their strikes on that value and spell beats read it for tile occupancy - a resurrected player was
**harder to hit and straddled tiles for twice as long to every spell in the game.** Nobody would have
found that by watching an animation; it came out of chasing the wrong-looking walk.

**THE METHOD LESSON, because I got the diagnosis wrong and an agent corrected it.** I blamed a
`!is_moving()` guard in the client's settle pass. `is_moving()` is ACTION-derived, so while the action
is `dying` it returns false however fast the entity slides - the guard was satisfied and the branch
fired every time. The client agent disproved it by compiling a probe against the real `shared/game`
and replaying both call sequences side by side, rather than by arguing. **A plausible reading of a
guard is not a measurement of it.**

**AND THE COMMENT THAT COST THE MOST WAS NOT WRONG CODE.** `entity.h` asserted *"both walk the same
milliseconds, so an action finishes at the same moment on each side"* - written as a guarantee before
the server made a single `advance()` call. It is the sentence that would have prevented the bug had it
been true, and it is why the hunt started client-side.

**STILL UNEXERCISED: the ordinary Revive button** (`world_runtime.cpp:2108`) sat on the identical lock
and has never been tested. It is fixed by the same clock, and nobody has looked at it.


**4.73 THE ELEMENT MODEL IS REWORKED: THREE DAMAGE SOURCES, FIVE FLAT ELEMENTS, NO SUB-ELEMENTS.**
User, 2026-09-10. **Supersedes the structure of 4.63**; the reasoning below says what survives.

> "Magic, Fire, Ice, Earth, Lightning - these are technically the only classifications we really need.
> Magic being the default for utility spells"
> "the only damage sources we have are melee, magic and arrow. Melee and arrow can inherit magic. But
> magic cannot inherit melee or arrow."
> "Key it on the element ... Melee, Arrow and Spell sound great for damage sources."

**THE MODEL.**

| Source | Can carry an element |
|---|---|
| Melee | yes - any element |
| Arrow | yes - any element |
| Spell | always carries one; never becomes Melee or Arrow |

**Elements:** Magic, Fire, Ice, Earth, Lightning. Magic is the default, and **every spell carries Magic in
addition to its own element** - so a Fireball is Magic + Fire.

**Inheritance is one-directional**, and that is the rule doing the work: a weapon can be imbued with an
element, a spell can never be made physical. It is 4.63's pairing rule (*"a pairing is a second pass,
not an extra aspect"*) with its direction stated.

**THE PROTECTIONS, and the one decision the model needed.**

| Status | Keys on |
|---|---|
| Magic Protection, Absolute Magic Protection | EVERY element - all spells and all elemental damage; never physical |
| Arrow Protection | the Arrow SOURCE |
| Berserk | the Melee and Arrow SOURCES |

**CORRECTED THE SAME DAY. Magic Protection covers every element, not only the Magic element.** User:
*"Magic Protection blocks spells and elemental damage. But not physical damage. So the distinction
matters."* An earlier draft of this entry keyed it on the Magic element alone and concluded that *"a
Fire sword answers to a future Fire Protection, not to Magic Protection."* **That was wrong.** The
dividing line is physical versus not-physical:

| Attack | Carries | Magic Protection |
|---|---|---|
| Fireball | Spell + Magic + Fire | blocked |
| Magic sword's magic hit | Melee + Magic | blocked |
| Fire sword's fire hit | Melee + Fire | **blocked** |
| Plain sword hit | Melee | not blocked |
| Arrow | Arrow | not blocked |

So Magic Protection is **everything except the bare physical hit.** Since every spell carries Magic, and
every enchanted weapon pass carries some element, the rule reduces to one test: *does this pass carry
any element?*

**THE IMPLEMENTATION TRAP THIS CREATES - read before seeding it.** A modifier row keys on ONE aspect,
and a pass's modifiers MULTIPLY. Seeding Magic Protection as five rows, one per element, would make a
Fireball - which carries Magic AND Fire - match TWO 50% rows and keep **25%**, not 50%. Every spell
would double-dip; Absolute Magic Protection at 100% would be unaffected only because 0 x 0 is still 0.
**The correct shape is ONE parent node over the five elements**, with Magic Protection keyed on that
parent: the closure places the parent in a pass's set exactly once, so it matches exactly once
(`aspect_set` is a set, and the server's fold was proved equal to asking once per aspect). This is the
one place the flat model still wants a single level of hierarchy - not sub-elements, just a common
parent for "elemental".

**AN ENCHANTED WEAPON HIT IS TWO HITS.** User, the same day: *"When a melee or arrow hits. It should be
like being hit twice, once with the physical and once with the element damage."* This is 4.63's pairing
rule (*"A PAIRING IS A SECOND PASS, NOT AN EXTRA ASPECT"*) carried into the new model, and **it is what
makes the physical / not-physical line drawable at all** - one combined pass could not be half-blocked.
Each pass is judged on its own:

| Fire sword hit | Carries | Berserk | Magic Protection |
|---|---|---|---|
| Pass 1 - physical | Melee | doubled | not blocked |
| Pass 2 - fire | Fire | not doubled | blocked |

**Berserk doubles the physical pass only.** The elemental pass carries an element and no Melee or Arrow
source, so Berserk does not reach it - consistent with Berserk's own text, *"doubles your physical
damage"*. So a Berserk fighter swinging a fire sword at a Magic-Protected target lands double physical
and half fire.

**"SPELL", NOT "MAGIC", FOR THE THIRD SOURCE.** The user's own phrasing used "magic" for both the source
and the element. One name for two things is the collision this rework exists to remove, so the source
is Spell and Magic means only the element.

**WHY 4.63'S FOREST NO LONGER EARNS ITS PLACE.** 4.63 merged "kinds of damage" and "elements" into ONE
forest because shadow and light were kinds of magic and arrow was a kind of physical, so a single
parent relation expressed both. Flattening the elements removes that reason entirely - with no
sub-elements left, the only hierarchy remaining was physical -> arrow, which is not an element. **4.63
even considered this exact two-list split and rejected it; the rejection was correct for the forest it
was designing and is simply no longer load-bearing.**

**MEASURED BEFORE DECIDING: nothing is lost.** Zero `status_effect_damage_modifiers` rows key on any
sub-element - only magic, physical and arrow were ever read. And each status already maps to exactly
one of the five: burn to Fire, chilled to Ice, electrocuted to Lightning, poison to Earth.

**THE FIVE ARE THE 1999 VOCABULARY, RENAMED.** Every spell genuinely filed under `air` is lightning,
every one genuinely under `water` is ice:

| 1999 code | becomes |
|---|---|
| none | Magic |
| earth | Earth |
| air | Lightning |
| fire | Fire |
| water | Ice |

So the codes already on the wire had the right shape; only their names were wrong for how this game uses
them. **The substantive work is 13 spells filed under an element by accident**, all of which become
Magic - the nine `air` spells that are not lightning (the five energy spells, Bloody Shock Wave,
Resurrection, both Illusion Movements), the three `earth` spells that are not earth (Cure, Scan, Summon
Creature) and `water`'s Heal. **This closes 4.70.**

**Result:** Magic 38, Earth 9, Fire 6, Ice 6, Lightning 5.

**ONE THING FLAT MERGES, recorded rather than hidden:** Earth now holds both the poison spells and the
impact spells (Tremor, Spike Field, Earth Shock Wave). It only matters if a Poison Protection distinct
from an Earth one is ever wanted; Cure keys on the poison STATUS, not an element, so nothing breaks.

**NOT YET BUILT.** The review table is `working/.claude-working/spell_elements_proposed.md`. The
`aspects`/`spell_aspects` tables and the server's closure code handle a flat set unchanged, so this is a
re-seed; the source axis is the part that needs design, because `arrow` is currently a CHILD of
`physical` and Berserk relies on that link to cover both.


**4.73a THE TREE HAS TWO ROOTS: PHYSICAL AND SPELL.** **[SUPERSEDED THE SAME DAY BY 4.73b - elements
are base types, not children of Spell. Kept for the reasoning; do not build from it.]** User, 2026-09-10, refining 4.73 the same day:

> "So the damage sources should be Physical and Spell - Physical has sub items such as Melee and Arrow.
> Spell has sub-types such as elements"

| Root | Sub-types |
|---|---|
| Physical | Melee, Arrow |
| Spell | Magic, Fire, Ice, Earth, Lightning |

**THIS SUPERSEDES THE THREE FLAT SOURCES in 4.73** (Melee, Arrow, Spell) and settles BOTH questions 4.73
left open, with the same move:

- **Berserk keys on Physical**, so ONE row covers Melee and Arrow. 4.73 had flagged that `arrow` was a
  child of `physical` and that Berserk relied on the link; the tree keeps the link and names it.
- **Magic Protection keys on Spell**, so ONE row covers every element, every spell, and the elemental
  hit of an enchanted weapon, while never touching Physical. That is exactly the user's rule from
  4.73: *"Magic Protection blocks spells and elemental damage. But not physical damage."*

**THE DOUBLE-DIP TRAP IS SOLVED BY CONSTRUCTION.** 4.73 warned that seeding Magic Protection as five rows,
one per element, would make a Fireball carrying Magic AND Fire keep 25% instead of 50%, and that the fix
was one shared parent over the elements. **Spell is that parent.** A pass's closure holds Spell once, so it
matches once.

**AND IT RETIRES "EVERY SPELL ALSO CARRIES MAGIC".** 4.73 needed that rule so Magic Protection, keyed on
the Magic element, would still catch a Fireball. Keyed on Spell, it no longer needs it. **Magic is now
simply the sub-type of a spell with no other element** - Heal is Spell > Magic, Fireball is Spell > Fire,
and a Fireball does not additionally carry Magic. Worth noting for the build: the server currently adds
`{magic}` to every cast as a floor; under this tree that floor should become Spell, or a Fireball would
still carry Magic and match any future row keyed on the Magic sub-type specifically.

**THE ONE-DIRECTION RULE SURVIVES UNCHANGED:** a Physical hit may carry a Spell sub-type (an enchanted
weapon's second hit), and a Spell hit may never carry Physical.

**ONE READING TO BE AWARE OF:** under this tree a fire sword's fire hit is Spell damage. That is correct by
the user's rule - the enchantment is magic, and Magic Protection is meant to block it - but a reader who
takes "Spell" to mean "cast" will find it surprising, so it is stated here rather than discovered.

**NOT YET BUILT.** `physical` (5) and `arrow` (12) exist with the right parent link. A `spell` root and a
`melee` child are new, and the five element codes keep their numbers - earth 1, air 2, fire 3, water 4,
magic 6 - with only their parent and, for 2 and 4, their NAMES changing (Lightning, Ice). The codes
already on the wire therefore do not move.


**4.73b ELEMENTS ARE BASE TYPES; SPELL IS NOT A CONTAINER. THIS IS THE MODEL TO BUILD.** User,
2026-09-10, correcting 4.73a within minutes:

> "But elements can be their own base type as well"
> "Or at least displayed and effected as a base type"
> "yes, update the doc and ledger - then lets implement this"

**WHY 4.73a WAS WALKED BACK.** Putting the elements under Spell made a fire sword's fire hit "Spell"
damage - the surprising reading 4.73a itself flagged. The user wants Fire to be Fire: displayed as
Fire, and targetable as Fire by a rule of its own.

**THE MODEL.**

| Base type | Sub-types |
|---|---|
| Physical | Melee, Arrow |
| Magic | - |
| Fire | - |
| Ice | - |
| Earth | - |
| Lightning | - |

- **Spell is not a node.** It is what a hit IS when it carries an element and no Physical. A Fireball is
  Fire, Heal is Magic, and a fire sword's second hit is Fire.
- **One direction only:** a Physical hit may carry an element as a SECOND hit; a spell never carries
  Physical.
- **The five elements share ONE HIDDEN GROUP.** It exists solely so a rule meaning "any element" is a
  single modifier row, which is what prevents the double-dip 4.73 found (five 50% rows would let a hit
  carrying two elements keep 25%). **It is never displayed, never named in a tooltip, and never a type a
  player or designer reasons about.** That is the whole difference from 4.73a: the grouping is mechanical,
  not conceptual.

| Rule | Keys on |
|---|---|
| Magic Protection, Absolute Magic Protection | the hidden element group |
| a future Fire Protection | Fire |
| Arrow Protection | Arrow |
| Berserk | Physical |

**WHAT THE TWO-HIT RULE THEN GIVES, unchanged from 4.73:** a Berserk fighter swinging a fire sword at a
Magic-Protected target lands double physical and half fire.

**RETIRES "EVERY SPELL ALSO CARRIES MAGIC" (4.73) AND THE SERVER'S `{magic}` CAST FLOOR.** A Fireball is
Fire; Magic Protection catches it through the hidden group, so it no longer needs to carry Magic as well.
Leaving the floor in place would not double-dip - Magic and Fire share the one group - but it would make
every spell match any future rule keyed on Magic specifically, which is exactly the targeting precision
this model exists to give.

**SUPERSEDES 4.63's aspect forest** and **closes 4.70** (the 13 accidental elements). Result: Magic 38,
Earth 9, Fire 6, Ice 6, Lightning 5. Review table: `working/.claude-working/spell_elements_proposed.md`.

**4.74 A FIELD IS THE APPLICATOR, THE STATUS IS THE DAMAGE, AND THE CHAIN OF COMMAND RUNS BACK TO THE
CASTER.** User, 2026-09-10, while testing live:

> "The cloud is the applicator, the status is the damage. The caster should always see damage they deal,
> even if it's caused by a field spell, which the world then owns. This should be reversable to keep the
> chain of command. Field spell -> caster -> world -> status"

> "The fire in the field should both deal damage and apply burn."

> "The poison cloud should not deal damage along side the status. The status is the damage. The cloud is
> the applicator. If it has that wrong it is indeed wrong."

**WHAT WAS WRONG, MEASURED ON THE LIVE DATA AND LOG.** Poison Cloud's field (outcome set 43) and Cloud
Kill's (set 46) each struck directly every second - o1 `damage` 1-6 / 1-8, the only row carrying
`grants_experience` - AND applied poison (o2). Every kill in the log came from that direct strike. Fire
Wall (set 41) and Fire Field (set 42) only struck; neither applied burn.

**"POISON TICKS ONCE AND THEN STOPS" WAS THE FLOOR, NOT A STOPPED STATUS.** Poison carried
`damage_floor_hp 1` (0067). A slime at 17 HP reaches 1 in one or two ticks, and every tick after that pays
0 - and a tick that pays 0 draws nothing. The follow-up report, that a CHASING NPC takes no poison, is the
same floor: npc 536876553 ticked every second through its whole pursuit and paid 0 at 1 HP each time. The
status sweep has no movement gate. A symptom that correlates with movement is not evidence of a movement
bug until the log says the ticks stopped; here the log said they never did.

**THE RULINGS.**

- **A field whose damage belongs to a status only applies it.** Poison Cloud and Cloud Kill lose their
  direct damage row.
- **A field that burns does both.** Fire Wall and Fire Field keep their damage and gain the burn rider that
  Mass Fire Strike and Meteor Strike already carry (magnitude 10, magic-scaled, 8 s).
- **Poison cannot kill; its 1-HP floor stays.** Asked what poison should do once it is a cloud's only
  damage, the user first chose "can kill, no experience", then reversed it minutes later: *"Poison should
  not kill entities. That is my mistake."* So Poison Cloud and Cloud Kill wear a target down to 1 HP and
  never finish it - accepted, and the reason the clouds' direct strike was the only thing that ever killed.
- **The chain.** A status a field applies already carries the field's CASTER as its source
  (`apply_status(..., field.caster_id, ...)`), so its ticks name the caster and the caster's client draws
  them. What is not recorded is WHICH field or spell applied it - the link that makes the chain walkable
  from the status end.

**SPIRIT DRIVES HEALING.** User: *"200 spirit should warrant ~200pt of healing per cast of great heal."*
Heal and Great Heal already scaled on Spirit, but at the 1999 MAG/3.3 rate (0.33333% per point) on a 12-32
base - about 37 at Spirit 200, which reads as no effect at all. The rate rises to about 4% per point, so
Great Heal averages ~200 at Spirit 200. The stamina spells' Spirit-scaled rows are untouched; the user
asked about healing.

**A TOOLTIP SHOWS THE READER'S OWN RANGE** (user's choice). A tooltip reading 12-32 on a heal that lands
~200 is exactly the lie Phase 1 exists to end - and every Magic-scaled damage band has understated the same
way since the bands shipped. The band is computed from the viewer's own stats by the SAME formula the
server rolls with, which is why that formula moves into `shared/`: two copies of it would be the tooltip
and the roll disagreeing by construction.

**Built by:** world.db 0113 (the four field sets, the heal rate, the descriptions); the server and the
client for the scaled tooltip band.

**4.75 "RESISTED" AND "IMMUNE" STAY NEUTRAL, WHATEVER THE ELEMENT.** User, 2026-09-10: *"Keep resisted and
immune neutral."* Once 4.73b made Magic a real element, the resist and immunity words began taking the
spell's element ink - violet on all 38 Magic spells, orange on a resisted Fireball. The element ink says
what HURT you; a resist or an immunity is the report that nothing did, so it carries no element colour.
Every resist and immunity word draws in the one neutral ink the elementless spells used before 4.73b.
Damage numbers keep their element ink. Built in the client wave that follows the scaled tooltip band.

**4.76 AN INVISIBLE CHARACTER STILL SHOWS ITS STATUSES TO ITS OWN SIDE, AND ITS SHIMMER MUST ACTUALLY
SHIMMER.** User, 2026-09-10, testing an invisible berserker at night:

> "Invisibility doesn't show the berserk - it shouldn't show for enemy players, but same faction should see
> all status effects that have visuals - invisibility also still needs a shimmer effect"

**AN EXCEPTION TO 4.53, NOT A REVERSAL OF IT.** The client resolves ONE record that "wins the body", so an
invisible berserker read as invisible and not as a blend - accepted at the time as *"more of a trade off
instead of a real issue"*. The Berserk light added under 4.74 inherited it, shining only while Berserk wins
the body. In play that loss is real for invisibility alone: an ally cannot tell a buffed invisible friend
from an unbuffed one. **Every status that has a visual draws on an invisible character for any viewer who
can see that character at all** - the body keeps its translucent treatment, and the others (Berserk's glow
and light, Electrocuted's static, auras and tints) layer with it instead of losing to it.

**INVISIBILITY IS THE ONLY STATUS THAT BLENDS.** User, the same day: *"Invisbility is the only status that
blends other status visuals."* Every other pairing - Berserk and Chilled, Poison and Burn - still resolves
one winner by priority, exactly as 4.53 built it. Do not generalise this into "statuses blend".

**ENEMIES SEE NONE OF IT, AND THAT IS ALREADY THE SERVER'S JOB.** An invisible character is concealed from
every viewer whose relationship to it is enemy (`concealed_from_viewer`, the shared relationship rather
than a faction compare), so an enemy never receives the body to draw anything on. **Detect Invisibility does
not reveal a still-invisible body - it REMOVES the status** (`remove_status` of `invisible` at radius 2), so
there is no state in which an enemy holds an invisible character. The client's part is only the layering,
plus not letting a visual outlive the body during the conceal hand-off.

**THE SHIMMER EXISTS AND DOES NOT READ.** 2026-09-08 authored it as an alpha modulation centred on
`body_alpha` - two waves at 1500 ms and a 1.37 beat - so the MEAN visibility stayed at the value the user
signed off. Centring is what kept it from dimming the body, and it is also why it is invisible in play: it
only moves a translucency the eye already reads as "faint". **It must be visible as a shimmer** without
lowering the mean visibility the user approved (they rejected an alpha of 96 as "super hard to see the
player"). Built in the client wave that follows the scaled tooltip band.

**4.77 A HARMFUL STATUS IS AN ATTACK, AND A STATUS TICK'S KILL IS JUDGED.** User, 2026-09-10, asked whether
casting a harmful status - poison, paralyze, confusion, before any damage - on a same-faction player should
open the same fight-back window a hit does: *"Yes, a harmful status is an attack."*

**WHAT THE SERVER FOUND FOLLOWING 4.74's CHAIN OF COMMAND.** A status tick damaged a player with no session
attached (`health_source{nullptr, source}`), so it never recorded PvP aggression and never judged the kill:
a burn could kill a same-faction player and brand nobody, even with its caster standing there. The spell
path always hands a player victim the caster's session, and the field path hands it
`find_session(field.caster_id)`. **Fixed with the 4.74 server wave:** a tick on a PLAYER resolves its
source's session exactly as the field tick does. A creature victim keeps the null session, so a status kill
still grants no experience (4.74); a self-inflicted death stays unjudged; a logged-out source leaves the
kill unbranded, as the field path already documented; object ids are never reused, so a stale source can
never resolve to someone else. **A consequence:** a burn kill now brands, and ticks open the mutual-combat
window.

**THE RULING.** Applying a harmful status - an affliction, in `outcome_harms_subject`'s sense - to a player
records aggression exactly as a blow does, so the victim may retaliate against the caster without being
branded. Without it, a status that takes no health (paralyze, confusion, poison already at its 1-HP floor)
opened nothing, and a victim who killed the caster after the window lapsed could be branded for defending
themselves. It is 4.74's chain of command carried into PvP: the caster is responsible for what their
statuses do.

**Built by:** the server - the tick fix with the 4.74 wave, the apply-as-aggression change as a follow-up.

**4.78 A TICKING STATUS'S TOOLTIP STATES WHAT IT TICKS FOR.** User, 2026-09-10, on learning that the
status bar's tooltip cannot show a rider's numbers: *"We should probably add it, if it is needed."*

**IT IS NEEDED, FOR A STATUS THAT TICKS.** Poison and Burn tell their victim how long is left and not how hard
they hit - and no description can say it, because the strength depends on the SOURCE (Poison applies 12,
Cloud Kill 18) and on the caster's stat. The server already holds the applied, stat-scaled magnitude on
every live status; the wire (`active_status_entry`) carries only the id, `remaining_ms` and `stacks`. A
status that does not tick (a ward, a hold) needs nothing: its own tokens (`{defense_bonus}`,
`{magic_protection_pct}`) already say what it does.

**THE CONTRACT, SET BY THE PM BEFORE EITHER SIDE IS WRITTEN.**

- `active_status_entry` APPENDS `std::int32_t magnitude` - the status's applied magnitude, already
  stat-scaled when it landed; 0 means none - and `std::uint32_t tick_ms` - 0 means not periodic.
- The status tooltip binds `{tick_min}` (always 1, a tick rolls `[1, magnitude]`) and `{tick_max}`
  (= magnitude) only when both fields are above 0; otherwise neither binds.
- It is the band BEFORE the victim's wards, which act at tick time. The tooltip describes the status, not
  the ward.

**Built by:** a follow-up wave after the 4.74-4.77 deploy - the server (the two fields, their
serialize/deserialize, `build_status_effects`, a round-trip self-test), the client (the binding), and SQL
(0115: the tokens in the Poison and Burn status descriptions, placed only where they bind).

**4.79 DEATH CLEARS EVERY STATUS, AND AN INVISIBLE BODY'S RINGS AND SPARKS FADE WITH IT.** User, 2026-09-10,
ruling on three findings from the 4.76 client wave:

> "Remove the light screen blend toggle / Fade status rings and sparks. / Yes statuses should all clear on
> death"

**DEATH CLEARS EVERY STATUS.** The client agent found that a status's body LIGHT does not fade on a corpse,
and did not establish whether the server keeps statuses on the dead. The ruling makes the question moot in
both directions:

- **Every death path clears the victim's statuses and announces the resulting set.** That covers melee,
  spell, field, status tick and debug kills, on players and creatures alike. The sweep already ASSUMES this
  on a tick kill ("the death already cleared and announced the set"); it is to be verified on every path,
  not trusted from one comment.
- **EXCEPT A STATUS FLAGGED TO PERSIST THROUGH DEATH.** User, the same day: *"Except for statuses that may,
  in the future, persist through death."* That is DATA, not a list in code:
  `status_effects.persists_through_death` (world.db 0116, default 0, 0 on every row today) - vocabulary
  landed ahead of its first use, exactly as 0096 landed `breaks_on_damage`. The death clear keeps any
  status whose row says 1.
- **The client drops status visuals at death by following the server's post-death set**, which it already
  replaces wholesale - tints, the invisibility veil, auras, static and body lights all go with a status that
  went, and none lingers on a corpse through a client-side fade. The client needs no knowledge of the flag;
  a persisting status simply stays in the set it is sent. A revived body carries only what survived.

**AN INVISIBLE BODY'S RINGS AND SPARKS FADE WITH IT** (amends 4.76). The 4.76 wave left auras and
Electrocuted's static at full strength on an invisible body, because they never depended on which status won.
The ruling: the veil's alpha scales them exactly as it scales Berserk's glow, the tints and the flat colour.
**The one exception stays the Berserk light pool**, which lights the ground around the body rather than the
body, and is what keeps an invisible berserker readable at night.

**AND THE "LIGHT SCREEN BLEND" GRAPHICS TOGGLE IS REMOVED** - a Graphics row that was saved, loaded and
shown while nothing read it. A setting that does nothing is a small lie in the UI. Not a spell decision;
recorded here because it came out of the same finding.

**Built by:** the wave that also builds 4.78 - the server (death clears statuses on every path), then the
client (visuals clear at death, rings and sparks fade under the veil, the toggle removed).

**4.80 INVISIBILITY SHIMMERS THE WAY THE TREES SWAY, AND IT HAS ITS OWN TOGGLE.** User, 2026-09-10, testing
4.76's retuned shimmer:

> "Invisibility fades in and out instead of shimmering. Basically doing what the tree's do to look like they
> are moving. Obviously we will want a toggle for this. The current fading in and out needs to be replaced
> with this ask."

**REPLACES THE ALPHA SHIMMER** (2026-09-08, retuned under 4.76). An alpha modulation reads as the body fading
in and out, however it is tuned - 4.76 made it visible and in doing so made it exactly what the user did not
want. Visibility never changes now: the invisible body holds a steady `body_alpha` (120, the value the user
signed off).

**THE SHIMMER IS A SPATIAL RIPPLE, BUILT ON THE TREE SWAY.** `tree_sway_offset` (`in_game_screen.cpp`) shifts
thin horizontal bands of the art sideways by two non-harmonic waves, so whole-pixel steps stack into a bend,
with the trunk pinned by a height curve. Invisibility reuses that mechanism rather than copying it, shaped for
a body instead of a crown: a tree's trunk-pinned curve would leave the feet still and wave the head, and the
body's shape is the client's call to make and report. The band draw already exists for the trees and is the
user's own reference, so this is that effect applied to a second subject, not new client-side slicing.

**THE USER'S OWN SUMMARY, the same day:** *"Invisibility should be a steady fade. The shimmer is the ripple
effect tree's have. The on/off switch turns the ripple on/off."* So there are three separate things: the
steady translucency (always, with the status's ordinary fade in and out as it lands and ends), the ripple
(the shimmer), and a switch that governs the ripple alone.

**A GRAPHICS TOGGLE, BESIDE "TREE SWAY"**, on by default and persisted exactly as `tree_sway` is. It turns
the ripple on and off and nothing else. Off, the invisible body draws steady and translucent with no ripple. Tuning lives in `statuses.json` where the status
presentation is data, and in named constants beside the tree sway's otherwise.

**Built by:** the client, in the wave that builds 4.78 and 4.79.

**4.81 A RE-CAST KEEPS THE STRONGEST AND THE LONGEST.** User, 2026-09-10, asked what re-casting Poison or Burn
on someone who already carries it should do: *"Keep the strongest and the longest."*

**WHAT WAS WRONG.** Both statuses use the `overwrite` reapply policy, which replaces magnitude, expiry, tick
interval and source outright (the server agent's reading, 4.78/4.79 wave). So a weak or grazing cast could
replace a strong poison, and a short one could cut a long one short: a re-cast worked as a pseudo-cure,
cheaper than Cure itself. The 4.78 magnitude floor stopped a graze zeroing a status; it did not stop it
weakening one.

**THE RULING.** A re-cast of Poison or Burn leaves the victim with the HIGHER of the two magnitudes and the
LONGER of the two remaining times. A re-cast can only ever make the status worse for the victim, never
lighten it.

**AS DATA, NOT A SPECIAL CASE.** This is a reapply policy of its own, `strongest = 4`, seeded on Poison and
Burn (world.db 0117), not a change to what `overwrite` means. **Correction (the server agent, measured at
schema 116): only Poison and Burn ever used `overwrite`** - the wards, Berserk, Invisibility and
Electrocuted use `refresh`, and the holds use `refuse`. This entry first said wards and holds overwrote too;
they never did, and after 0117 NO status uses `overwrite` at all. Keeping the code unchanged still matters: an
authored row may use it again.

**WHAT THE SERVER BUILT, AND TWO CALLS IT MADE.** Magnitude is the higher of the two (after 4.78's floor);
expiry is the later (indefinite ordering correctly); the source and tick interval come from whichever
application supplied the KEPT magnitude, the newer one on a tie; stacks are untouched.

- **A re-cast never postpones a tick already due.** `overwrite` restarted the tick clock on every arrival,
  so a status re-applied faster than its interval never ticked - another way of lightening it.
- **A re-cast that changes nothing is "not applied"**: it broadcasts nothing and records no 4.77
  aggression, exactly as a refused reapply.
- **An unknown `reapply_policy` code is now logged by name and value and its status disabled at load**
  (hard rule 9). It used to fall out of the dispatch and act as `refuse`, and a u8 cast could wrap a large
  value onto another policy.

**Built by:** the server (the policy, 712 self-test checks) and SQL (0117, which widens the column's CHECK
by drop-and-re-add of the column, because a table rebuild would trip `status_effects`' foreign keys or
cascade-delete its damage-modifier rows).

**4.82 SPELL SOUNDS MATCH 1999, BOUND PER SPELL.** User, 2026-09-10: *"now we need to start working on sounds.
We need to match the original as closely as possible"* - *"Sounds for spells"*.

**THE AUDIT** (`working/.claude-working/spell_sounds_audit.md`, from `working/reference/original/Client/Game.cpp`
`bAddNewEffect` / `DrawEffects` / `PlaySound` and `MapData.cpp`): every 1999 spell sound is already in
`sounds.hba`; 58 of 64 spells are bound in `sounds.hba: data/spell_sounds.json`, and the six 1999 left
silent (Poison Cloud, Cloud Kill, Spike Field, Ice Storm, Resurrection, Scan) stay silent. A status
landing was silent in 1999 and stays silent.

**THE RULINGS, the user's answers the same day:**

- **Keep the 57 bindings.** A note inside `spell_sounds.json` said spells were bound one at a time by ear
  and that a bulk 1999 effect-id join was rejected; no design doc recorded it. The audit checked each spell
  against what 1999 plays for THAT spell, which the user accepted.
- **Fire Wall and Fire Field loop their crackle while they burn**, as 1999 did - one looping voice per
  field from placement until its last tile goes out.
- **A launch sound is heard from the caster** - volume AND pan. 1999 attenuated it by distance to the
  TARGET while panning from the caster, which reads as a 1999 bug and is not copied.
- **The cast wind-up voice plays at natural speed for everyone**, as 1999 did. The earlier stretch of the
  local caster's voice to fill the wind-up is reversed.
- **A volley's launch sound plays per shot**, as 1999 did (the per-sound cap of 2 still bounds how many
  are audible together).
- **The instant-effect silence is a bug, not a choice:** `spell_player::update` never sounded an effect
  whose start delay is exactly 0, which silenced every spell without a projectile.

The eleven closest-mapping judgment calls in the audit stand unless the user overturns one.

**Built by:** client data (the bindings, deployed), then a client code wave for the zero-delay fix, the
field loop, the per-shot launch, the caster-anchored launch and the natural cast voice.

**4.82, THE USER'S LISTENING PASSES (2026-09-10).** By ear, after the code wave:

> "Energy Bolt - wrong sound / Celebrating Light - one sound per firework explosion" ... "The impact sound on
> Energy Bolt is correct, it just sounds different for some reason from the original to ours. Which is mostly
> fine. However Fire Strike plays 3 of the fire ball sounds at once. Energy Strike is supposed to play multiple
> sounds one after the other based on ground impact. Blizzard plays another sound randomly at the end"

- **Energy Bolt's binding is correct**; its launch and impact are 1999's own files, one of each.
- **Celebrating Light plays one pop per firework burst** - both fountain effects voice
  `effect_craft_complete`, which authors `max_voices` 6. Our art has six bursts where 1999 had five.
- **Simultaneous landings sound once.** Identical impact sounds from one cast beginning within 50 ms of each
  other (chained) play once. The stack reproduced on Mass Fire Strike, not on Fire Strike itself; the
  fold also removed Triple Energy Bolt's and Earth Shock Wave's doubled impacts.
- **Energy Strike sounds each strike as it lands.** 1999 created its strikes 80 ms apart, each playing E1,
  and never refused a third copy: its two-buffer sound pool restarted the oldest. Both carried over -
  E1 is Energy Strike's `impact`, and a spell impact at the cap restarts its oldest copy. That also let
  all five of Mass Lightning Arrow's landings be heard.
- **Blizzard is silent after its storm.** The late sounds were its climax: `burst_launch` whooshes after
  the last beat, and the comets reusing the storm's shard art hissed again. E1 is now Blizzard's
  `launch` at the resolve, and a climax's instances are silent.

**TWO MORE RULINGS, the same day.**

- **A damaging spell that lands plays the target's hit sounds, as 1999 did.** Traced end to end before
  ruling, because the user first doubted it: the server sent magic damage as the same damage motion
  a melee hit uses with `sV2 = 0` (`Effect_Damage_Spot`), and the client's `iObjectFrameCounter`
  played the C5 thud at frame 4 and, for a player, the C12 (male) / C13 (female) pain voice at frame 5
  - for a monster, its own grunt - on damage above 0 when the victim survives; a kill plays the dying
  sounds instead. Caveat: `working/reference/original/HGServer` is a later revision than 1999 (it carries
  Heldenian and Crusade code).
- **Bloody Shock Wave sounds every wave** - bound per landing the way Energy Strike is, so none of its four
  is lost to the cap.

**Built by:** client (the listening passes); the two rulings in the next client wave.

**ROUND 4, BUILT THE SAME DAY.** A damaging spell that lands and is survived plays the C5 thud at the
target's recoil frame 4 and its voice at frame 5 - 256/320 ms on a player, 440/550 ms on a creature - reusing
the melee hit bindings. A new recoil restarts the pair, so a target struck three times by one cast hears one
thud and one voice; a kill, a heal, a resist or an immunity plays neither. A ground field's damage tick
carries a spell id, so a burning field sounds the recoil too - 1999 sent the damage motion for fields as
well. Bloody Shock Wave binds its wave sound as `impact`, and all four waves are heard.

**Two gaps it found, not yet ruled on:**

- The town Training Dummy (creature 101, `training_dummy`) has no row in `monster_sounds.json`, so it
  thuds and never grunts - to a sword or a spell alike.
- A creature's MELEE blow plays the bare-hand thud. 1999's creature attack carried weapon type 1, which
  selected the blade impact (C6).

**Both ruled, 2026-09-11.** A creature's melee blow keeps the bare-hand thud (*"I think what it does now is
fine regarding the melee hitting"*). **Dummies match 1999, action by action** - first stated as *"All dummies
do not have a sound, and we should not invent one"*, then refined the same morning: *"dummies should have a
being hit sound, but not a hitting sound if I am not mistaken. Basically whatever the original 1999 version
has"* - and then *"If the 1999 version played a attack-hit sound for the attack-dummy - then that is fine for
all dummies to have. Especially since the only dummy that does attack is the Attack-dummy"*. So every dummy
shares one 1999 dummy sound set: the being-hit sound 1999's dummy type played, plus the attack sound if 1999
gave the Attack Dummy one (only it ever attacks, so only it ever plays it), and nothing 1999 did not have -
the 1999 SOURCE decides, not recollection.

**What the source showed, and what shipped.** 1999's `Dummy` and `Attack-Dummy` are both NPC type 34
(`display_id 24`). `CMapData::iObjectFrameCounter` gives type 34 exactly three sounds: being hit, M2 at frame 5
(the same file as the slime's attack cry); attacking, C2 through the shared default case; dying, M4 at frame 5
(the slime's dying cry). No other case names type 34. **The `dummy` and `attack_dummy` rows already matched
that** - round 4's "invented sound" reading was wrong. The real gap was `training_dummy` (creature 101), which
had no row at all; it now carries the same three bindings. Verified live: hitting the Training Dummy plays the
blade thud and then its being-hit sound. That includes the Training Dummy (creature 101), a remake
creature drawn as the 1999 dummy, which takes that dummy's 1999 sounds.
