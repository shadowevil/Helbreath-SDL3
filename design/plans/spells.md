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
Blizzard alone plus the freeze status it needs - not the other 64, and **no development database of
extra rows exists anywhere.** It is the right subject precisely because it is awkward: a line, an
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
   debug command and not a development database.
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
