# persistent ground fields

The six type-14 spells of `Magic.cfg` - **Fire Wall, Fire Field, Poison Cloud, Spike Field, Ice Storm,
Cloud Kill** - place a hazard that stays on the map after the cast resolves and acts on whoever is
inside it. Nothing in the engine holds a lingering area today: every outcome resolves and is gone.

Designed 2026-09-07. **BUILT** (six field spells live: migrations 0093/0094, `world_runtime_fields.cpp`; landed mechanics: `decisions/ground-field-mechanics.md`). As written then: no code. Items 9-14 of `spells.md` decision 4.50, and the first group
in the build order the user set there.

## 1. Three findings that shape the work

**The art is finished.** All six `spells.json` entries exist and all four sheets are baked, staged and
marked `one_per_tile`:

| spell | effect | stages | authored footprint |
|---|---|---|---|
| `fire_wall` | `fire_column_2` | ignite / burn(30000) / die | `space: facing`, `[0,-2]..[0,2]` - 5 across |
| `fire_field` | `fire_column_2` | same | world-space 3x3 |
| `poison_cloud` | `cloud_green` | gather / linger(30000) / disperse | world-space 3x3 |
| `cloud_kill` | `cloud_green` | same | world-space 3x3 |
| `spike_field` | `particles_blue` | bristle / hold(30000) / subside | world-space 3x3 |
| `ice_storm` | `tornado` | gather / spin(30000) / scatter | single tile `[0,0]` |

Per 4.33a the art is the specification, and for the first time in this effort it is complete before
the mechanic starts.

**The 1999 damage lives in the HANDLER, not in `Magic.cfg`.** The effect456/789 triples are dead data
for behaviour 14 - the same trap 0055 documented for Blizzard's `Last = 20`. Only Poison Cloud's
`Value5` is read. Anyone transcribing the config will invent numbers the original never had.

**A beat cannot carry a field.** A beat is a one-shot render event with no lifetime and no re-send, so
a player who walks into view 10 s after the cast receives nothing - invisible to exactly the observer
the mechanic exists for. **A field is a streamed world object**, and the pattern already ships:
`ground_item_appeared` / `_vanished` plus `stream_ground_items`.

## 2. What `effect101112` means

Decoded from `working/reference/original/HGServer/Game.cpp:19521` (`DEF_MAGICTYPE_CREATE_DYNAMIC`) against
`DynamicObjectID.h:2-15`:

| slot | meaning | evidence |
|---|---|---|
| Value10 | WHAT - the dynamic-object type | `:19533` switches on it and passes it to `iAddDynamicObjectList` |
| Value11 | THE SHAPE - 1 = wall, 2 = field | `:19555` `switch (m_sValue11) { case 1: // wall  case 2: // Field` |
| Value12 | THE SIZE, a half-extent | wall `for (i = 1; i <= m_sValue12; i++)` at `aim +/- i*(rx,ry)`; field `for (ix = dX - m_sValue12; ...)` |

| spell | triple | object | shape | cells |
|---|---|---|---|---|
| Fire Wall | `1 1 2` | FIRE | wall | 5 in a line, ACROSS the cast direction |
| Fire Field | `1 2 1` | FIRE | field | 3x3 |
| Poison Cloud | `10 2 1` | PCLOUD | field | 3x3 |
| Spike Field | `9 2 2` | SPIKE | field | **5x5** |
| Ice Storm | `8 1 0` | ICESTORM | *(neither read)* | **1** |
| Cloud Kill | `10 2 2` | PCLOUD | field | **5x5** |

**Ice Storm never reaches the shape switch** - `:19608` gives it its own case placing ONE object at
the aim, ignoring Value11/Value12. Its `1 0` is inert.

**The wall is perpendicular to the cast** - `cGetNextMoveDir` then a `(rx, ry)` table at `:19557-19566`;
all eight rows are the perpendicular axis. That is exactly what the client already authors as
`space: facing`, `[0,-2]..[0,2]`.

### What each field does, per second

`DynamicObjectEffectProcessor` (`:30420`) is the whole tick, gated once per second at `:47089`.

| object | in the sweep? | area | damage | rider |
|---|---|---|---|---|
| FIRE | yes | 3x3 around EACH object | `dice(1,6)` | breaks Hold/Paralyze on damage |
| PCLOUD | yes | 3x3 around EACH object | `dice(1,6)`, `dice(1,8)` if `iV1 >= 20` | poison, level = `iV1` |
| ICESTORM | yes | **5x5** around the object | `dice(3,3) + 5` | freeze on failed resist |
| SPIKE | **no** | 1 tile | `dice(2,4)` | none |

SPIKE fires only from the player move handler (`:1360`), on the step ONTO the tile - so standing still
on spikes is free, and **NPCs never trigger it**. Poison Cloud's `iV1` is `Value5`: 15, Cloud Kill 40,
which is also why Cloud Kill rolls d8.

**DO NOT PORT the per-object 3x3.** A 5-cell Fire Wall would damage a 7x3 region, and a target at the
wall's centre sits inside three objects' 3x3s - three d6 per second, ~315 over 30 s, from a picture
five tiles wide. That is the fault 4.33 exists to prevent plus 4.48's damage-budget hazard. **A cell
damages its own tile**, and a wider tick is authored as data. Ice Storm keeps its 5x5 because there
the wide tick IS the spell.

## 3. Ownership and lifetime

A new pair of vectors on `world_runtime`, beside `m_ground_items`. Not on the caster (they log out),
not on `map_data` (shared, read-only, compiles into the client - the mistake `active_status.h:12-17`
refuses for statuses), not on `pending_cast` (it retires when its last beat lands).

    struct ground_field                    // one per cast that placed one
        field_id (own base 0x40000000), caster_id, map_name, spell_id, spell_name,
        field_group, caster_stats, caster_identity, payload, tick_interval

    struct ground_field_cell               // one per tile
        cell_id (own base 0x50000000), field_id, x, y, placed_at, expires_at, next_tick_at

The three snapshots copy `pending_cast`'s reasoning: the caster can log out, the catalog can be
force-pushed out from under it, and **a brand earned at second 3 must not change who a tick at second
25 may strike.**

- **Caster dies** - the field stays. *"Ice already in the air does not stop because the person who
  threw it fell over."*
- **Caster warps** - the field stays, on its own `map_name`.
- **Caster logs out - THE FIELD KEEPS TICKING.** This is the one place a field must NOT follow
  `pending_cast`, which abandons a schedule whose caster is gone because *"a null session cannot be
  judged for a murder"*. That cannot apply to a 30-second hazard: it would make disconnecting the way
  to cancel your own field, and would make a field vanish from under the feet of people standing in
  it. The right precedent is `tick_status_effects`, which damages with `health_source{nullptr,
  source_id}` because *"the applier may well have logged out"*. **A field is a poison that lives on the
  ground.** Write the divergence into the comment so nobody "fixes" it into consistency.
- **Server restart - fields do NOT persist**, no `gamedata.db` table. They last 30 s; a restart is
  longer than the whole content of the state. The real rule is *state whose lifetime is shorter than a
  restart is not worth a table* - if a future field lasts ten minutes, this re-opens.

## 4. The tick

**A SECOND sweep, `tick_ground_fields(now)`, in the 20 Hz block immediately after
`tick_status_effects(now)`.** Not folded in: the two run in opposite directions. The status sweep
iterates ENTITIES THAT CARRY A STATUS - *"which is what makes it free in the common case"*. A field
iterates HAZARD CELLS and asks who is on them. Folding would destroy that property.

Each **cell** fires on its own `next_tick_at`. **Seed 1000 ms** - the 1999 gate read out of `:47089`,
not a chosen number - held in `spell_outcomes.tick_ms` so it is tunable without a migration.

**Order is load-bearing:** fields tick after statuses, so a Poison Cloud applying poison this tick does
not also tick that poison in the same window.

**Re-entrancy:** a kill can erase from `m_clients` while the sweep holds an index into
`m_ground_fields`. Use `advance_pending_casts`'s discipline - index rather than range-for, look the
victim up fresh by id, collect-then-apply.

**Per-cell lifetime jitter:** `expires_at = placed_at + duration_ms + roll(0..4000)`, reproducing
`iDice(1,4)*1000` (`:25543`). A wall dies raggedly instead of blinking out.

## 5. Occupancy - binary, not the graze

**A cell tests occupancy BINARY: `share > 0` is present and pays FULL magnitude.** 4.4b's proportional
graze does NOT apply, though it uses the same `collect_tile_occupants` primitive.

4.4b exists because a beat is *an instant with a deadline* - at that moment an entity really is half
on two tiles, and an all-or-nothing test is exploitable. Both halves of that argument fail on a field:

- **Nothing to dodge by timing.** Crossing a 5-tile wall takes 2-3 seconds and is sampled 2-3 times
  regardless of sub-tile phase.
- **The sum-to-1 guarantee is about ONE event.** Across thirty samples it means nothing, and applying
  it would make a field weaker against a moving target and full-strength against a stationary one -
  inverting the design. A field is area denial; walking through it is supposed to cost you.

The temptation to unify will recur. Say so in the comment.

## 6. Stacking - three questions, three answers

**6a. Two cells on one tile: one per tile PER GROUP, and the NEWEST wins.** 1999 refused the new
placement (`:25502`). We diverge twice, deliberately. Refuse-the-new is wrong and the client already
shipped the right rule (`effects/staged.md` 10a): *"the tile's fire belongs to whoever placed it
last"*, and re-igniting is invisible because it resumes mid-loop. Under 1999's rule, topping up your
own dying wall does nothing.

**"One per tile" must be SCOPED or the picture and the damage diverge.** The client matches instances
BY EFFECT; the server does not know effects. Keyed by `(tile, spell_id)`, a Fire Wall cast over a Fire
Field draws ONE flame (shared `fire_column_2`) and ticks TWICE - a player seeing one fire and taking
two fires' damage, exactly the lie 4.33 exists to prevent. Hence `field_group`, with the server's key
`(map, tile, field_group)`, authored so fields sharing an effect share a group.

**6b. Two DIFFERENT fields overlapping: a target takes both.** Refusing would be 4.46's one-ward rule
applied where it does not belong - exclusivity stops a player silently downgrading their own buff, and
there is no such trap here.

**6c. The existing caps do NOT apply.** `max_hits_per_target_per_tick` / `_total` / `_per_strike` are
CAST-scoped, living on `pending_cast`. A field is the object the cast left behind and ticks thirty
times. Do not reuse any of the three. The one cap a field needs is the straddle: **a per-sweep
de-duplication keyed by `(field_id, entity_id)`** - one field hits one entity at most once per sweep.
Two different fields still both land.

**6d. The damage budget.** Thirty ticks of d6 is ~105 for standing in a Fire Wall its whole life,
against Blizzard's ~40 for a cast. Ice Storm at `3d3+5` x 30 is ~330 over a 5x5. These are the 1999
numbers and they are what should be seeded - but per 4.30 they get a review pass on ONE field before
six ship.

## 7. Schema

    -- world.db: the mechanism, no content
    ALTER TABLE spell_outcomes ADD COLUMN field_shape          INTEGER NOT NULL DEFAULT 0 CHECK (field_shape  >= 0);
    ALTER TABLE spell_outcomes ADD COLUMN field_width          INTEGER NOT NULL DEFAULT 0 CHECK (field_width  >= 0);
    ALTER TABLE spell_outcomes ADD COLUMN field_height         INTEGER NOT NULL DEFAULT 0 CHECK (field_height >= 0);
    ALTER TABLE spell_outcomes ADD COLUMN field_group          INTEGER NOT NULL DEFAULT 0 CHECK (field_group  >= 0);
    ALTER TABLE spell_outcomes ADD COLUMN field_outcome_set_id INTEGER REFERENCES spell_outcome_sets(id);

- `field_shape` 0 = not a field, **1 = rect** (`field_width` x `field_height` centred on the aim),
  **2 = wall** (`field_width` cells ACROSS the cast direction).

  **THE NUMBERING IS INVERTED AGAINST `Value11`, NOT a mirror of it.** An earlier draft of this line
  claimed it "mirrors Value11 one for one so the transcription is checkable" - that was WRONG, and it
  contradicted this plan's own decoding table in section 2. `Game.cpp:19554` is unambiguous: 1999 is
  **1 = wall, 2 = field**; ours is **1 = rect, 2 = wall**. The conversion is `1 <-> 2`, every time.

  This is the most dangerous kind of error the content migration can inherit, because BOTH values are
  legal in both schemes: transcribing `Value11` straight across turns Fire Wall (`1 1 2`) into a rect
  and Fire Field (`1 2 1`) into a wall, and each still resolves and draws without looking broken. The
  shape ASSIGNMENTS in the seed table below are correct as written (Fire Wall is the only wall); it was
  only the claim about the numbering that was false. Do not name a constant after `Value11`.
- `field_width` / `field_height` are **FULL tile counts, not half-extents** - the user's addition,
  scoped to `field_shape != 0`, so every other row's half-extent meaning is untouched. That scoping is
  exactly why it is acceptable here and was refused for the strike spells (4.49 BLOCKER 1).
- `duration_ms` and `tick_ms` on the placement row carry the lifetime and cadence.
- `spell.h` gains `outcome_kind::place_field = 12`.

**Every existing row is unchanged by construction**: `field_shape 0` is "not a field", the resolver's
only test is `kind == place_field`, and no seeded row carries kind 12. Acceptance test is 0072's,
reused verbatim - apply to a copy of the live db and diff both tables row by row; the mechanism
migration must move ZERO rows.

**It lands on `spell_outcomes`, not `spells`**, per 4.32: the server must never read the spell columns
to resolve. `spells.area_x/y_tiles` stay the client's ground preview and are authored to match.

**Correction: `spells.duration_ms` is retired.** 0055 wrote it as "how long a FIELD this spell places
persists", but it is 0 on all 34 live rows and the lifetime belongs on the placement OUTCOME - that is
where a rider's duration already lives, the table CHECK already guards it there, and one cast placing
two fields with different lifetimes is only expressible on the outcome. SQLite cannot rewrite a column
comment without a table rebuild, so the correction lives in the migration header, as 0069 corrected
0063.

**How a field knows what to apply: a REFERENCED outcome set.** Each tick, at each cell, the field
applies `field_outcome_set_id`'s whole set as if the cell were the aim. No new outcome vocabulary:

- Fire Wall: one `damage` row, `target_tile`, radius 0.
- Poison Cloud: `damage` plus `apply_status` -> `poison` (id 6, already exists) - the same two-row
  shape Blizzard's corridor + freeze uses, ordinal load-bearing for the same reason.
- Ice Storm: `damage`, `area_around_target`, **radius 2** - the 1999 5x5 tick around a single drawn
  tornado, with zero new semantics.

**Boot-validator gate:** a `place_field` row must carry `field_shape != 0`, `duration_ms > 0`,
`tick_ms > 0` and a non-null `field_outcome_set_id`; a payload row may only use `target_tile` or
`area_around_target`. A bad row is dropped and logged, never resolved wrong.

### Seed

| spell | shape | w x h | group | per tick | rider |
|---|---|---|---|---|---|
| Fire Wall | wall | 5 x 1 | 1 | `1-6` | - |
| Fire Field | rect | 3 x 3 | 1 | `1-6` | - |
| Poison Cloud | rect | 3 x 3 | 2 | `1-6` | poison **12** |
| Cloud Kill | rect | 5 x 5 | 2 | `1-8` | poison **18** |
| Spike Field | rect | 5 x 5 | 3 | `2-8` | - |
| Ice Storm | rect | 1 x 1 | 4 | `8-14` (3d3+5), area radius 2 | freeze |

All six: `duration_ms 30000`, `tick_ms 1000`, `beat_step_ms 0` (4.51 - nothing flies), `emits_beats 0`
on the placement row (the cells are the picture), ground-aimed, INT and mana straight from `Magic.cfg`.

**THE POISON RIDERS ABOVE ARE CONVERTED, NOT TRANSCRIBED.** `Magic.cfg`'s `Value5` says 15 and 40 for
these two, and an earlier draft of this table repeated those numbers unchanged. They are 1999 poison
LEVELS ON A TWELVE-SECOND TICK (`DEF_POISONTIME = 12000`, `Game.h:67`). Migration 0088 re-based our
poison onto a ONE-SECOND tick and converted the same pair for the Poison and Mass Poison spells - 15 ->
12 and 40 -> 18 - so these two land on exactly those magnitudes and now match the live `poison` /
`mass_poison` rows byte for byte.

Transcribing 15 and 40 would have given Cloud Kill ~1517 total against a 1067 HP warrior. It is the
same fault class as the `damage_type` renumber that silently made Magic Protection mitigate nothing
(0078, fixed by 0080, hard rule 9's motivating case): **a number that stayed still while the thing
underneath it moved.** No validator can catch it, because the value is wrong but correctly named.
Line 75 of this plan states 15 and 40 as 1999's raw `Value5` and remains true - do not "restore" them
here from it.

**Spike Field's 1999 shape is a step-on trigger, not a tick.** Seeding it as a 1 Hz tick is a
deliberate improvement - standing on spikes hurts, and creatures trigger it where 1999's never did.
Say so in the header rather than letting it read as a transcription.

## 8. The wire - a client <-> server contract, frozen before either side is written

Ids **0x00C7** and **0x00C8**. `protocol.h:128` claims `0x00C5-0x00CF` are unused but `0x00C5`/`0x00C6`
are taken by `spell_cancel_request` / `spell_cast_cancelled` - **that comment is stale and is corrected
in this change set.** Re-grep the enum before committing to the numbers.

    struct ground_field_appeared          // 0x00C7 - on placement AND on stream-in, same message
        field_cell_id, field_id, x, y, spell_id,
        age_ms,        // how long this cell has already burned. 0 = placed NOW
        remaining_ms,  // a DISPLAY HINT, never a timer
        caster_id      // presentation only; 0 when the caster is gone

    struct ground_field_vanished          // 0x00C8
        field_cell_id, reason   // 0 expired, 1 removed early, 2 left the interest area

- **`age_ms` AND `remaining_ms`, both u32.** `age_ms` picks the stage - 0 plays the intro, non-zero
  joins the repeating stage mid-loop. This is 1999's `bIsEvent` boolean done honestly with a number.
  **u32, not u16:** 30 s fits in u16, and that is exactly the reasoning that shipped `remaining_ms` as
  a u16 and made every status past ~65 s report a wrong countdown (4.41). Do not repeat it.
- **`reason` on the vanish.** Expiry plays the outro; leaving the interest area must drop the instance
  with NO outro, or walking away from a burning wall plays it dying while it still burns. Ground items
  need no such field because an icon has no outro - this is the one place the ground-item pattern is
  genuinely insufficient.
- **Per CELL, not per field.** A field straddling the AOI edge has cells in and out; a per-field
  message would be all-or-nothing and would re-send the list every time one cell expired. Cost: 25
  messages of ~26 bytes for a Cloud Kill, comparable to a loot drop.
- The definition does not ride the wire - the client resolves `display_id` from its own spells cache
  row, per the `ground_item_appeared` rule.

`stream_ground_fields(observer)` copies `stream_ground_items` at all three of its call sites (after an
accepted step, on `announce_enter`, in the periodic reconcile). `client_session` gains
`known_field_cell_ids`, **cleared in `perform_warp`** - note `known_ground_item_ids` is NOT cleared
there today; it self-heals into redundant messages rather than a bug, but do not copy the omission.

**Client side** needs genuinely new `spell_player` capability - today it is fire-and-forget plus
`clear()`: a keyed live-instance registry (80% exists in `refresh_tile_instance`), entering a staged
layer at an offset (`layer_frame_at` already computes a frame from a life, so this is seeding
`fx.elapsed`), and retiring ONE instance with or without its outro. The hold length comes from the
wire, clamped not trusted, as `staged.md:47-49` already anticipated.

**`spell_cast_resolved` ships with an empty `beats` vector for the first time** (`emits_beats 0` on the
placement row). Both the writer's clamp and the client's reader must tolerate 0 - a test case, not an
assumption.

**`spell_hit` from a field tick** carries `cast_id = field_id`; the client's handler already tolerates
an unknown cast, so the damage number reads out immediately. No client change needed for it.

## 9. Per-cell placement gates

Applied to EACH cell, because a field straddles boundaries a single aim tile cannot: out of bounds ->
skip; `!is_passable` -> skip (movement's own predicate, refusing blocked AND water - `is_walkable` put fire on water; **all four types**, diverging from 1999 which checked it for FIRE only,
which is why 1999 clouds hang inside buildings); `is_nodamage` -> skip; occupied by the same
`field_group` -> replace; and a `max_field_cells` clamp (64) so a mis-authored 40x40 cannot flood the
wire.

If EVERY cell is refused the mana is already spent and the cast does nothing, as in 1999. **Log it;
send no notice** - the gates already passed and an `action_notice` after the fact reads as a bug.

**Criminal branding: keep OUR rule, which is BRAND ON THE KILL** (user, 2026-09-07, correcting an
earlier draft of this section that said "we brand on the hit" - that was wrong about our own system).
1999 branded at PLACEMENT, per tile, before anything was standing in the field. We do not brand on
contact at all: a blow only records an aggression mark (`note_pvp_aggression`), which exists solely to
decide the self-defense exemption later, and the brand is applied in `judge_player_kill` when someone
actually dies.

**A field therefore needs no branding code of its own.** Its tick routes damage through
`apply_health_delta` like every other damage source, so the aggression mark and the kill judgement both
happen already. The requirement is the negative one: do NOT add a per-tick or per-placement brand, and
do NOT bypass the shared damage path to apply field damage. A field that kills brands its caster; a
field somebody merely walks through does not.

The divergence from 1999 worth recording is that theirs branded before any harm occurred and ours
brands only on a death - so standing a wall in a doorway is not itself a crime here.

**The wall's direction is `direction_to`, not `cGetNextMoveDir`** - `staged.md:117-120` already settled
this and it binds the server: the drawn pattern and the damaged pattern are the same list.

## 10. Order of work

0. **PM** - freeze the three contracts (the five columns, the two message ids, the `duration_ms`
   retirement); take the backup set.
1. **SQL alone** - the five columns, no content. Prove the zero-rows-moved identity.
2. **SERVER and CLIENT in parallel** against the frozen packet, landing in one change set.
3. **SQL** - the six spells, their placement sets, four payload sets and localization. Separate from
   the mechanism migration for 0067's reason: *switching on a dormant loop is worth being able to
   point at, and worth being able to revert on its own.*
4. **CLIENT, small** - widen `spike_field` and `cloud_kill`'s authored tiles from 3x3 to 5x5.
5. **TEST** - two clients: walk one through a Fire Wall; walk out of view and back (still there, right
   stage, no replayed intro); log the caster out mid-field (keeps ticking, credit intact); overlap a
   Fire Field on a Poison Cloud (both tick) and on a Fire Wall (one flame, one tick); straddle two
   cells of one field (one tick).
6. **REVIEW on ONE field** before the other five are tuned.

## 11. What reaches backwards into shipped behaviour

1. `spells.duration_ms` is retired; its 0055 comment becomes wrong and is corrected in a header.
2. A second periodic sweep joins the 20 Hz block, and its ordering against `tick_status_effects`
   becomes load-bearing for the first time.
3. `spell_cast_resolved` with an empty `beats` vector becomes a normal case.
4. `outcome_kind` gains 12 - `spell.h`, the 0055 comment and `outcome_kind_name()` move together; that
   switch has no `default`, so the compiler finds the third site.
5. `spell_player` gains per-instance lifetime control.
6. `protocol.h:128`'s "0x00C5-0x00CF are unused" comment is already stale and gets corrected.
7. `known_field_cell_ids` must be cleared in `perform_warp`, where `known_ground_item_ids` is not.

## 12. Findings for the user

1. **No art is missing.** Rare, and worth saying plainly.
2. **Two authored footprints disagree with `Magic.cfg`**: `spike_field` and `cloud_kill` are authored
   3x3 and their triples say 5x5. The server owns the footprint either way, so the game will be right -
   but the Magic tab would then disagree with the game, which is the comparison 4.33a made the test.
   Recommend widening both.
3. **Ice Storm is deliberately drawn != damaged** - one tornado, a 5x5 tick. The 1999 spell, and the
   one place here where the picture is narrower than the damage. Named, not accidental.
4. **Four `[?]` marks in the effects catalog are resolved** by the 1999 draw switch: effect 9
   `fire_column` is the Fire Wall flame, 13 `tornado` the Ice Storm, 17 `particles_blue` the Spike
   Field, 23 `cloud_green` the Poison Cloud.
5. **Our stage splits diverge from the original's cycling**: 1999's `cloud_green` was 8/8/8, ours is
   6/12/6; 1999's spike and tornado cycled the whole sheet with no stages at all.
6. **Two small fidelity items, not blockers**: 1999 drew `glow_blue` frame 1 under fire and ice storm
   at a randomly picked 25/50/70% each frame (a flicker), and re-played the fire crackle on every
   24-frame loop. Ours does neither.
7. **The 1999 damage numbers live in the handler, not `Magic.cfg`.** Any future reader who transcribes
   the config will invent numbers the original never had.
