# the spell system - plan

**Status: designed, not started - but the design is now SETTLED.** Nothing is built; no code, no
schema, no wire message. Pick this file up first: it carries the intent and every decision taken, so
the three review documents beside it are evidence rather than reading you must repeat.

**THIS FILE IS CANONICAL.** A long design session on 2026-09-05 settled ~19 further decisions
(sect. 4.12 - 4.30) and overturned several conclusions in the evidence documents. Where any of them
disagrees with sect. 4, **sect. 4 wins** - they are marked where they were corrected, but the marks
are a courtesy and this file is the authority. The first milestone is ONE spell: see sect. 5.

Index of this effort:

| file | what it holds |
|---|---|
| **this file** | intent, the settled decisions, the vocabulary, the phases, the blockers |
| `spell_system.md` | the cast pipeline, the `spells` table, and the 1999 mechanics read out of `reference/original/` |
| `spell_effects.md` | the outcome vocabulary, status_effects, and the argument for sharing it with items |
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

**4.17 Learning is PERMANENT; losing the INT disables, never unlearns.** No revocation message and no
`disabled` column - castability is DERIVED as `learned AND character.int >= spell.required_int`. A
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
four font colours for normal / hover / pressed / current. The wheel changes circle and does NOT wrap.
Rows carry the spell name in `black_chancery.ttf` with its element beneath in the element's colour,
indented and smaller, and the mana cost on the right; there is no MP pool in the dialog. A spell that
cannot be cast still shows, greyed, with its reason. **Right-click in the WORLD clears the arm** -
there is no Clear button. The old Effects tab survives wrapped in `DEF_CLAUDE_TESTING`.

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
existing column's meaning. Blizzard's live row already carries `line_width_tiles 1` and `radius 2`,
i.e. a 3-wide corridor into a 5x5 impact.

**The cache row must carry the line fields for this to work.** It ships `area_x_tiles` /
`area_y_tiles` today but not `line_width_tiles` / `line_start_tiles` / `line_length_tiles`, so the
client cannot currently derive a corridor. Adding them is a contract addition, and they are display
geometry rather than an input to any outcome, so shipping them leaks nothing a player cannot already
see land.

**4.34 PENDING SEED VALUES - live rows only, not yet in any migration.** Blizzard is being tuned by
editing `world.db` directly rather than by writing a migration per change (`team_workflow.md`,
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
`reference/original/Files/GameConfigs/Magic.cfg`:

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

    spell_outcomes.emits_beats INTEGER NOT NULL DEFAULT 1   -- 0 = damage only, nothing drawn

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
ammo, no ranged path. A column reading 0 or 100 is exactly the failure `design/bugs/0018` documents
twice over: authored content that looks wired and is silently dead. The ABSENCE of the column is the
documentation, and its localized description must promise an aura rather than protection.

## 5. What must be built, in order

**The first milestone is Blizzard, end to end** - not the spell system with 65 rows seeded. One
spell, cast by a real player, resolved by the server, drawn on every observer's screen, reviewed and
tuned. The rest of the catalogue is a seeding exercise once the pipeline holds (4.30).

Phases marked **pair** are coordinated and land in one change set.

0. **Prerequisite - extract `apply_health_delta`.** Damage is applied inline at three sites in
   `world_runtime.cpp` (`:3163` handle_attack, `:3298` creature_attack, `:3349` creature_attack_creature, plus handle_debug_kill) sharing only `mitigated_damage`. A spell must not
   become a fourth, or there are two death paths. Do this before anything else.
1. **SQL** - migration 0055: `spells`, `spell_outcome_sets`, `spell_outcomes`, `status_effects`,
   `character_spells`. Seeded with **Blizzard alone** plus the freeze status it needs.
2. **Contract (PM)** - freeze the wire: `spell_cast_request`, `spell_cast_begin`,
   `spell_cast_resolved` (`cast_id` + `beats[]`), `spell_hit`, `spell_learned`.
3. **A way to LEARN Blizzard in dev.** Nothing downstream is testable until a character can hold a
   spell, and there is no wizard tower. Decided: a `character_spells` row written directly, not a
   debug command, and not a seed row in a migration.
4. **Server** *(pair with 5)* - the nine cast gates, the success roll, the line + area + tile
   resolution, the hit caps, damage through phase 0's single path, the freeze status and its expiry,
   and the three broadcasts.
5. **Client** *(pair with 4)* - send the request; render from `beats[]`; draw the rune circle for
   REMOTE casters off `spell_cast_begin` with the wind-up voice; show refusals; drop `"name"` from
   `spells.json` and read names from the cache.
6. **Client - the spell book, rebuilt** (4.25). The old two-tab book goes dormant behind
   `DEF_CLAUDE_TESTING`. Exercised with client-side fixture rows (4.30), since Blizzard alone cannot
   fill a page.
7. **Client - a stoppable one-shot (IS-0011)**, so a cancelled or interrupted remote cast does not
   leave a rune circle burning on empty ground.
8. **Verify** - two clients: one casts, the other watches. The circle, the beats, the damage, the
   freeze, its expiry, and the hit caps holding on a target standing in the corridor.
9. **Review and tune** - on ONE spell, before 64 more inherit whatever is wrong with it.
10. **Then** seed the rest, and only then: `circle` banded by quantile and reviewed,
    `cast_range_tiles` hand-assigned, every spell bound to its existing `display_id`.

**Deliberately NOT in this milestone:** the six renderer gaps (Blizzard needs none - its caster is
rooted and its beats land on tiles), `create_dynamic`, and the other 64 spells.

## 6. Blockers to clear BEFORE starting

- **Nobody can acquire a spell in dev.** `character_spells` starts empty and there is no wizard
  tower, so casting is untestable end to end whatever gets built. **RESOLVED 2026-09-05:** write the
  `character_spells` row directly for the test character - no debug command, no development
  database. It is phase 3 of sect. 5, on the critical path rather than beside it.
- ~~**The agent bridge cannot drive a cast.**~~ **CLEARED 2026-09-05, and the reason it read as
  broken is no longer true either.** It always could drive one; back then the wind-up swallowed the
  aim click in silence. **Superseded 2026-09-06 by the two-step cast (4.35 and sect. 4.32):** the
  spell-row click arms and starts the wind-up, the target click aims DURING it and is no longer
  swallowed, and the whole thing no longer has to sit inside one `hb_batch`. `cast_click_ignored`
  now carries a three-value `reason` (`charging` / `cancel_too_early` / `aim_sent`). Current
  mechanics: `claude_docs/agent_bridge_playbook.md` sect. 7.
- **`entity_status_changed` is specified in `combat_design.md` sect. 8 but was never built** - the
  name is taken by something that does not exist. **This is now ON the critical path:** Blizzard
  applies a freeze, so the status broadcast has to be real for phase 4 to finish. It was avoidable
  while the test spell was undecided; picking Blizzard decides it.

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
