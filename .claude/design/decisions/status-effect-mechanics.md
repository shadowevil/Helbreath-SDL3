# status effect mechanics: how statuses compose, gate, and expire (server batch G2, 2026-09-28)

_Part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`.
The spell/status DESIGN decisions this implements (Hold Person, Berserk, Confusion, speed/slow rulings,
magic protection, persists-through-death) are `.claude/design/plans/partial/spells.md`, numbered `4.50` (the status
catalogue) onward - this file is the runtime MATH and composition rules behind that catalogue, moved out of
source comments where `spells.md` records only the design intent._

_Moved verbatim (condensed) from `world_runtime.cpp` comments by the 2026-09-28 short-comments sweep; the
code keeps a one-line summary._

_KEPT WHOLE at ~17 KB (re-measured 2026-10-29: 36,527 bytes). Every section answers the same one question from a different angle - "how do two
statuses on one entity combine" - and the three-composition-rules section at the top is the key the other
four sections all read through (gates OR, speed multiplies-with-a-floor, protection/damage-output multiply
mirrored columns, defense sums). A reader who does not have the top section in view cannot safely reason
about any of the others, so splitting would force re-reading the same key every time._

_REASSESSED 2026-09-28 (server batch G3): grew to ~31 KB filing duration/reapply and periodic-ticking
rationale. These answer a DIFFERENT question than the composition rules above ("what happens when a status is
applied/reapplied/ticks over time" vs "how do simultaneous statuses combine"), so the original KEPT WHOLE
reasoning no longer covers the whole file. PM: a split into `status-effect-mechanics/composition.md`,
`duration-and-reapply.md` and `periodic-ticking.md` (index + sidecar, documentation standards sect. 2) is
proposed but not executed - the three questions are each read start-to-finish on their own, and none needs
the others in view the way the composition section's parts need each other._

## three composition rules, and why they differ

A live entity can carry several statuses at once, and three different quantities on `status_effects` compose
in three DIFFERENT ways - the difference is the design, not an inconsistency to tidy away:

1. **A gate is a PERMISSION, so it composes by OR** (`fold_action_gates`): one status carrying `blocks_move`,
   `blocks_cast`, `blocks_attack`, `blocks_pickup`, `disguises_factions` or the reversed-control flag is
   enough, and no second status can hand the permission back. This is what makes Hold Person, Paralyze and
   Inhibition Casting pure DATA (spells.md 4.50 items 15, 16, 19): `blocks_move` IS the hold, `blocks_cast`
   IS the silence, and a row that sets both is simply a stronger hold with no code aware either spell exists.
2. **A speed modifier is a FACTOR, so it composes by PRODUCT** (`fold_speed_factor`), with a single clamp
   applied once to the finished result (`speed_scale_of`), never to an individual term.
3. **A defense bonus is a QUANTITY in the same unit as worn armour, so it composes by SUM**
   (`status_defense_bonus`) - two shields add exactly the way two pieces of armour do. It once composed by
   "the worst one wins"; that shape is gone (see the speed-factor entry below for why compounding was chosen
   instead), and the mitigation curve (`min(cap, def/(def+k))`) already bounds the result, so nothing here
   needs a cap of its own.

**The knowledge that outlived its code.** Until world.db 0106, `fold_action_gates` also summed a fourth
field, `cast_success_modifier_pct` (Confusion, world.db 0101), because two Confusions have to be worse than
one while two silences are exactly as silent as one - a QUANTITY folded by `+=` sitting beside five pure
ORs. 0106 moved Confusion onto `disguises_factions` (the 1999 spell is a faction lie and nothing else,
`Client/Game.cpp:39302`), and the shift lost its only author: the field, its addend in
`fold_action_gates`, and the self-test pinning `fold({&confusion, &confusion}) == -80` were all removed with
it. The world.db column survives as a recorded future capability (user, 2026-09-08: "It's a good thing to
have for the future, so we can leave it but remove it from all consumers"). **The next quantity added to
`status_gates` must not copy the OR lines above it** - a permission ORs, a percentage-point quantity SUMS, a
factor MULTIPLIES with one post-pass clamp - and picking the wrong one is silent: an ORed quantity simply
makes the second application free, which reads as a balance decision nobody took. Restoring the removed term
is FOUR edits, not one: a field on `status_effect_definition`, a read in `spell_service`, a SUMMED addend in
`fold_action_gates`, and a term inside `handle_spell_release`'s success-roll clamp (`spell_success_min_pct`
is a floor on the FINISHED chance and is what stops a pile of penalties making a cast certain to fail).

## speed: the product, the floor, and why slows compound

`fold_speed_factor` multiplies every live status's `speed_modifier_factor` with nothing selecting and
nothing stopping at normal (user, 2026-09-07: "All multiplications should be cumulative... speed at 1.0,
50% reduction -> 0.5, another 50% reduction -> 0.25... the multiplication happens on the actual current
value not the base value"). Slows therefore COMPOUND on purpose: two 50% reductions are 0.25 speed, not 0.5
- an earlier shape had the worst factor win outright, and that is gone rather than hedged. Increases need no
separate rule: a product handles any mix, so "the increase applies first, then the reduction" is satisfied
automatically (1.5 x 0.667 is normal in either order). Two slows require two DIFFERENT status rows - a
status carrying `stacks = 3` folds in ONCE (re-applying the same status finds the existing entry and lets
its `reapply_policy` decide; `stacks` is a display count on the wire that nothing numeric reads, and making
speed its first numeric consumer would be a design decision nobody has taken). Nothing is clamped inside the
fold itself; the world.db `CHECK` on the column is the only per-row bound.

**The floor is a game rule, not a division guard** (user, 2026-09-07: "a minimum of 0.25 speed would avoid
the full stop"). Because factors compound, enough slows would otherwise approach a standstill; quarter
speed is the slowest anything can be made by stacking, so a third 50% slow on top of two changes nothing,
and a full stop stays the exclusive job of `blocks_move` (Hold Person, Paralyze). It applies ONCE, to the
finished product, in `speed_scale_of` rather than in the fold - one clamp, one reason, and deliberately no
second defensive epsilon-guard beside it, since 0.25 is nowhere near zero. The increase direction is
unbounded on purpose; no maximum was asked for. The scale converts back into ACTION TIME (every cadence's
actual multiplier, and the reciprocal of a speed) in one place, so a factor of 0.667 stretches an action to
1.5x and the floor caps that stretch at 4x - the conversion happens once so no call site has to know the
column's shape.

**`begin_creature_swing`'s cadence applies the identical scale to creatures that a player's move/attack
floor uses.** 1999 applied its "chill" action-time bonus to NPCs only; here the same factor slows a chilled
player exactly as it slows a chilled creature.

## protection and damage output: multiplied remainders, mirrored walks

- **Protections multiply what they let THROUGH, not what they stop** - two 30% protections leave 0.49 of a
  hit (not 0.40), and two 60%s leave 0.16 rather than compositing into an immunity neither row asked for. A
  protection of 100 leaves exactly 0.0, and the resolver reports that as `spell_hit_result::immune`, never
  as a 0 that reads like a miss. `catalog_protection_scale` does the inversion internally (world.db 0078: a
  row states how much is STOPPED; the function needs how much GETS THROUGH), clamping each row before the
  subtraction so an out-of-range entry cannot flip a hit's sign. It is ONE PASS over the statuses asking
  MEMBERSHIP rather than equality: a bow shot is `{physical, arrow}`, so a modifier row keyed on exactly one
  aspect can match at most one member and folds at most once, which is the same multiplied-remainders rule
  used both WITHIN one aspect and ACROSS aspects - one composition rule in the system, not two, and aspect
  order cannot matter. A spell's aspect set comes from its `aspect_closure` computed at load (world.db 0112)
  - nothing here walks a parent at resolve time. The modifier list is SPARSE: a status with no entry for any
  carried aspect protects against nothing, so the inner loop skips rather than defaulting.
- **`fold_protection_scale` is the one-line inversion**, lifted out of the walk above so the composition
  rule is independently self-test-drivable; it is the exact mirror of `fold_damage_output_factor` on the
  OTHER column of the same table.
- **`protection_blocks_status` is one POINT, not a curve** - a partial ward changes nothing about a rider,
  and only a remainder of exactly zero stops one (occupancy graze scales the MAGNITUDE only, spells.md 4.4b -
  "50% poisoned" is not a state, so between zero and full nothing changes either). `resolve_apply_status_outcome`
  (`spell-resolution-mechanics.md`) asks this of the SAME magic-protection remainder the damage case computes,
  and leaves NO RIDER on a fully-warded target (user, 2026-09-08). Before this: a player under Absolute Magic
  Protection took "damage x0.00 IMMUNE" then still took the poison/chill/burn rider - Blizzard's chill, Mass
  Fire Strike's and Meteor Strike's burn and five electrocuted riders were landing on targets that had just
  taken zero. The gate stops AFFLICTIONS only, classified by `outcome_harms_subject` (not a local `!positive`)
  - `absolute_magic_protection` is itself a positive `apply_status` (status 8, the only row authoring 100 on
  magic), so a remainder-only gate would refuse the ward's OWN renewal and evaporate every friendly Defense
  Shield, Berserk or Invisibility on an already-warded player. A fully-warded rider is announced IMMUNE, not
  resisted, once per victim per cast - the first refusal speaks (user, 2026-09-08), because the client draws
  one label per `spell_hit` with no de-dup and Poison Cloud on a warded player stacked two "Immune" labels.
  The LOG is not deduped. An unrecognised status row is treated as an AFFLICTION by default at this
  caster-self-skip check (`outcome_harms_subject`) - the safe direction; safe mode still protects a caster
  from an outcome nobody can classify.
- **`protection_scaled_damage` is the one rounding rule for every quantity a ward touches**: round to
  nearest, halves away from zero, and NO FLOOR - a floor of 1 would leak damage through a remainder of 0.0,
  and total immunity is the one thing that value exists to express. Lifted out of three sites that had each
  hand-written the identical expression (the beat resolver's damage case, the field tick's, and the periodic
  status tick), so a ward cannot round one kind of damage differently from another - the drift spells.md 4.68
  rules against by requiring a tick be scaled "exactly as a spell's damage outcome is scaled". The remainder
  is already clamped to `0..1` by the protection walk, so this step cannot amplify.
- **`catalog_damage_output_scale` is the mirror of the protection walk**, on the OTHER column
  (`damage_modifier_factor` - Berserk, spells.md 4.50 item 18). It is the FIRST read of that column ever:
  it has been loaded and range-checked since world.db 0078 and read by nothing, so until Berserk's row is
  seeded this loop finds no entry, returns exactly 1.0, and no live damage number moves - the acceptance
  test for the whole change, pinned by `self_test_damage_output_composition`. Sparse the same way protection
  is (no entry means no change), which is also WHY a Berserk row on `physical` cannot reach a spell: a cast
  asks its own `aspect_closure`, no seeded spell declares `physical` or anything beneath it, and
  `spell_service` refuses a declaration that would - `self_test_damage_type_model` asserts that negative
  over every shipped spell, because widening the key is exactly the change that could hand every mage a
  berserker's damage with no symptom anyone would notice. Deliberately NOT clamped here (unlike the
  protection walk): a protection is a remainder that must stay in `0..1` or a hit changes sign, while an
  output factor has no asked-for upper bound and a genuine meaning at zero; the per-row floor is applied at
  LOAD (`spell_service.cpp` clamps to `damage_modifier_factor_floor`), so nothing negative can reach here to
  flip a blow into a heal.
- **`fold_damage_output_factor` is a product with no floor and no ceiling** - the same shape as the speed
  fold, and for the same reason: two boons compound (two +50% rows give 2.25x, not 1.5x). Nothing composes
  today (Berserk is one status, `max_stacks` 1, so re-applying it can never produce two live terms), which
  is a reason to keep the rule to one line, not a reason to doubt it. No floor/ceiling because damage has
  neither of speed's hazards - no division waiting, and 0.0 is a value a row may legitimately author to mean
  "deals nothing".
- **`scale_damage_output` rounds to NEAREST and is not floored at 1** - the floor-at-1 belongs to
  `mitigated_damage` (the DEFENDER's rule, "a swing always lands for at least 1") and still runs afterward on
  every melee path; a second floor here would mean a status authoring 0.0 still dealt damage, when "deals
  nothing" is the one thing that value exists to say. A factor of exactly 1.0 returns the input UNCHANGED
  rather than approximately unchanged, which is what makes it safe to put on every damage site before any
  row authors the column.

## breaking, surviving, and expiring

- **`damage_breaks_status` reads the delta the SAME negative-only way the cast-cancel check does**: harmful
  is `delta < 0`, so neither a heal nor a zero blow (a peace-stance swing, a no-damage-zone hit) releases a
  hold - "released by damage" (spells.md 4.50 item 15) means exactly that.
- **`status_breaks_on` is a switch with no default, on purpose.** Three causes, three columns, no
  cleverness: the one failure this function must prevent is a cause reading the wrong column, and a switch
  is the form in which that mistake is visible on the page. The enum is closed, so a fourth cause is a
  compiler error here rather than a silent `false` found in play; an out-of-range value cast in from outside
  the enum breaks NOTHING, failing toward leaving statuses alone - the same direction every absent column
  already defaults toward.
- **A status whose catalog row has gone away is left alone by `break_statuses_for`, but does NOT survive
  death (`status_survives_death`) - the two defaults are deliberately opposite**, and each fails toward its
  own column's zero: a break that guessed would DELETE a status on a content edit, while a death that
  guessed would KEEP one past the event the ruling says ends them all. Only a row that explicitly says so
  survives (`status_effects.persists_through_death`, world.db 0116; spells.md 4.79) - the ruling is "death
  clears every status", with the exception written as data, so the burden of proof sits on the survivor.
- **`break_statuses_on_damage` runs from the SAME funnel the cast cancel uses** (spells.md 4.35a2): every
  blow in the world already routes its health change through `apply_health_delta`, so this is one check in
  one place instead of five copies that could fall out of step - a hold that only broke on melee would be
  exactly that bug, reading as a balance quirk rather than a missing hook. The delta is PASSED IN rather than
  re-derived, so the pure, self-tested rule (`damage_breaks_status`) is the one production actually runs.
- **`break_statuses_on_cast` has no filter in front of it, because starting a cast IS the whole event** -
  by the time it is called the cast is SPENT, and what it goes on to do (land, resist, find nobody on the
  tile) cannot un-spend it.
- **`break_statuses_on_attack` also has no filter, but that absence is a DECISION, not an omission** - a
  peace-stance swing and a swing in a no-damage zone both reach this line (they commit the swing, play the
  animation, consume the cooldown), and this column is about the ACT, the deliberate opposite of
  `breaks_on_damage`'s zero-delta reading: a mimed punch frees nobody from a hold, and it still costs the
  swinger their concealment.
- **`shed_statuses_at_death` keeps survivors in their applied order** (`erase_if`), so the set a death
  announces lists them exactly as the pre-death set did, minus what went.
- **`status_expired` tests the indefinite sentinel FIRST, not folded into the comparison** - the naive
  `expires_at <= now` reads true for an indefinite status on the very first sweep after it lands, which is
  not a status expiring early, it is a status applied, broadcast, and gone within one 2 ms poll - which from
  a client looks exactly like the spell not working at all.
- **`expiry_outlasts` exists because the 0.0 sentinel SORTS below every real deadline while MEANING later
  than all of them** - a plain `>` comparison gives the wrong answer in both directions: it would let a
  60-second reapply put a clock on an indefinite status, and it would stop an indefinite reapply from
  lifting the clock off a timed one.

## duration: indefinite vs timed, and the landing floor

- **Zero duration is INDEFINITE** (user, 2026-09-08: Invisibility "doesn't expire. It is indefinite. It does
  go away on spell cast, attacking, taking damage or detect invisibility"). This used to be refused outright,
  meaning an unbounded status could not be authored at all - seeding `duration_ms` 0 silently dropped the
  application and the boot validator refused the row too. Three changes were required together (accepting 0
  here, the validator, and the sweep no longer comparing `expires_at` inline) - any one left out is an
  invisible failure, not a compile error. A negative duration is still nothing, not "longer" - it is an
  authoring mistake that would land as a deadline already past. The indefinite duration is stored as the
  sentinel, never a computed `now + 0` - the latter would be a deadline already in the past and get swept on
  the very next poll. An indefinite status reports `remaining_ms` 0 by an explicit branch, not
  `max(0, 0-now)` landing there by accident (only holds while `now` is positive) - matches the client's read
  of 0 as "no duration" (no ring, untimed fade), so no wire change beyond the 64-bit widening (spells.md 4.41).
- **A status tick interval is converted to wire milliseconds by rounding to nearest, never truncating**
  (spells.md 4.78). The seconds value comes from an integer divided by `milliseconds_per_second`, and most
  such quotients have no exact double representation; truncating can land a result one millisecond short
  (measured: 372 of the intervals from 1 ms to a minute, the first failure at 1001 ms). Rounding recovers the
  authored value exactly on every interval the self-test sweeps. `graze_paid` rounds to nearest with NO FLOOR
  (moved from the beat resolver unchanged, so a test can reach it): a beat catching 5% of a body deals 5%, and
  a small roll's 5% share can honestly be 0 - flooring it would reintroduce, in miniature, the all-or-nothing
  edge the occupancy share exists to remove. A status's landed magnitude is the one exception, floored
  afterward in `landed_status_magnitude`, never here.
- **An authored status magnitude never lands below the smallest a tick can roll** (SQL agent finding while
  writing world.db 0115; spells.md 4.78). A landed 0 is not a weak status but a broken one - it never ticks,
  its tooltip band cannot bind, and because poison/burn OVERWRITE on reapply, a 0 landing on an already-
  afflicted target zeroed the live status for its remaining duration: a glancing second cast cured the first.
  A row that authors NONE still stays at 0 - that 0 is the wire's "no status", and flooring it would invent a
  magnitude nobody asked for. The same floor applies on the field-tick path too (`ground-field-mechanics.md`)
  - no seeded field row rolls a `magnitude_min` of 0 today, so this changes nothing yet, but it closes the
  door before one does.

## provenance: the chain of command

- **A status names its SOURCE as the chain of command** (spells.md 4.74): caster, spell, and cast, walkable
  back to the cast that applied it - `ground-field-mechanics.md`'s `field_status_source` is the field
  instantiation of this same rule (caster, field, and the cast that placed the field). A harmful status is
  judged as an attack exactly like damage (spells.md 4.77): a caster who has logged out marks nobody, on
  either row. After an overwrite, the status's provenance becomes the ARRIVAL's (spells.md 4.74) - the chain
  must name the arrival's field and spell as well as its caster, since the live status on the victim now IS
  the arrival.

## exclusive status groups

- **Exclusive status groups: the ARRIVAL loses** (spells.md 4.46) - two statuses sharing a non-zero group
  cannot coexist, and the second one now gets refused rather than replacing the first. It used to replace:
  re-casting the cheap Defense Shield over Greater silently dropped a player from +30 defence to +15 with the
  aura still glowing. A ward runs its full duration with no early removal by design; the intended escape is a
  Cancellation spell (`outcome_kind::remove_status`), not a cheaper cast of the same school. This is
  enforcement BELOW the cast gate (`handle_spell_release` already refuses the cast before mana is spent) -
  it is what makes the rule hold for every other route into a status list: a second occupant of the aimed
  tile, a target warded mid-wind-up, or a future creature caster that never passes through the cast gate at
  all. `exclusive_group` 0 is the default and means "shares the slot with nothing" - freeze lives there and
  must keep stacking normally; answering nullptr for group 0 is what keeps every ungrouped status untouched
  by this rule. The rival search excludes the SAME status id deliberately - re-applying the same status is
  `reapply_policy`'s decision (a seeded column), and pre-empting it here as a group conflict would leave that
  column dead on exactly the rows that authored it.

## re-cast keeps strongest and longest, and the reapply dispatch

- **A re-cast on an already-afflicted target keeps the strongest magnitude AND the longest clock** (user,
  2026-09-10; spells.md 4.81). Under plain overwrite a weak or grazing re-cast REPLACED a strong poison and a
  short one cut a long one short - making a re-cast a cure cheaper than Cure itself (the 4.78 floor only
  stopped a graze zeroing a status, not weakening one). The two halves are decided independently: a
  stronger-but-shorter cast raises the magnitude while keeping the longer clock. The kept magnitude has
  already passed through `landed_status_magnitude` in both resolvers, so a sliver arrives as 1 and always
  loses to a live status. The source and tick cadence belong to whichever application supplied the KEPT
  magnitude - credit and tick follow the poison actually doing the damage - and on an exact tie, the arrival
  (the newer of two equal poisons) wins. A periodic arrival's next tick is the SOONER of its own first tick
  and the live instance's already-scheduled one, never later - plain overwrite restarts the clock at
  `now+interval`, so re-applying faster than the status's own interval would otherwise push its next tick
  back every time, and a poison re-applied faster than it ticks would never tick at all.
- `apply_status`'s reapply dispatch moved whole into `reapply_active_status` so the self-test drives the
  switch itself, not just its steps (spells.md 4.81) - the four older policies are unchanged, strongest is the
  fifth. An enum code the dispatch does not name is refused and logged, never run as a policy (hard rule 9) -
  checked on the raw integer BEFORE the cast to the enum's u8, since the cast alone would wrap 260 onto
  strongest silently and let out-of-range values fall through the switch as an unreported refusal.
  Refuse-on-conflict is the 1999 default too, exactly what the ICE handler did: it applied a freeze only
  `if (m_cMagicEffectStatus[ICE] == 0)`, dropping a second freeze on an already-frozen target. A refused
  reapply is silent - nothing changed, so nothing broadcasts. The "refresh" policy keeps the live magnitude
  and extends the clock, never shortens it - `expiry_outlasts` is what makes that hold across the indefinite
  sentinel too; Invisibility is a refresh row, so re-casting it on yourself while already concealed lands here
  and correctly changes nothing. "overwrite" is the one policy whose meaning really is "the arrival wins",
  including across the indefinite sentinel in both directions - a timed arrival over an indefinite status
  really does put a clock on it, and vice versa; it deliberately does NOT ask `expiry_outlasts`, which would
  quietly turn it into refresh. Poison was the overwrite row until 4.81. The "strongest" policy takes the
  worse of the two for the carrier, each half decided independently (spells.md 4.81) - and, like a refused
  reapply, broadcasts nothing when a re-cast is neither stronger nor longer than what is already live.

## periodic ticking

- **A periodic tick now announces itself through `broadcast_spell_hit` like any damage source** - it never
  did (that path was reachable only from the spell resolver), hence "the mechanic is correct, the feedback is
  missing" (user, 2026-09-07: damage after the cloud ended was real and invisible); burn inherits it. Three
  fields: `cast_id` 0 (no cast; `m_next_cast_id` starts at 1 so 0 can mean that); `spell_id` 0 (a status is not
  a spell - the applier may be a spell/potion/item, and the client resolves spell-vs-not only by this field);
  `element` 0, now Magic (spells.md 4.73b renamed code 0 from `none`; the catalogue has no element column,
  wards judge a tick as Magic). Always sent as `landed` (resist/immune rolled once, at application) and only
  for a tick that took health - which is how a WARDED tick stays quiet (spells.md 4.68): nullified, it
  announces nothing, since the ward already shows on the status bar. `note_tick` (debug) still records every
  nullified tick, one log::debug line per due tick even nullified - gating it on `applied > 0` would leave NO
  evidence the tick happened, exactly the incident this fixed (102 hp lost while every damage line read
  IMMUNE). Every tick log line carries the full chain of command (spells.md 4.74) - caster, spell, cast and
  field - so one line walks back to the field and cast that placed it, and keeps both the roll and what the
  ward left ("rolled 7 magic x0.00 paid 0") - only the zero would be indistinguishable from a status whose
  magnitude was never seeded (spells.md 4.68).
- **`status_tick_payable` asks `damage_floor_hp` of the WARDED amount, never the raw roll** - the floor is
  about damage about to land, and a nullified tick is already 0. `damage_floor_hp > 0` is poison's rule; at 0
  (burn) a tick pays in full and can kill.
- **`tick_status_effects` sweeps only entities carrying a status** (replacing the old global
  `DEF_DELAYEVENTTYPE_MAGICRELEASE` scan). Due ticks are gathered, then applied AFTER the walk: a killing tick
  runs `kill_player`/`kill_creature`, which shed the victim's status vector mid-walk and would invalidate the
  iterator. Live, not hypothetical - burn has no `damage_floor_hp` (world.db 0088), and since 0113 Fire Wall,
  Fire Field, Mass Fire Strike and Meteor Strike apply it, so a burn tick can kill after the victim leaves the
  fire, its own caster included.
- **A ward-scaled tick asks `magic_pass_aspects()`** - `{magic, elemental}`, not a bare code (world.db 0112;
  spells.md 4.73b) - since a status has no type column and inherits nothing from its spell. Before 0112 it
  read a bare `magic`, which would have stopped Absolute Magic Protection nullifying poison once Magic
  Protection re-keyed onto the hidden `elemental` group - the fault spells.md 4.68 closed. Computed LAZILY on
  the first due tick, since the common sweep carries no periodic status.
- **`takes_ticks` (`player_/creature_takes_status_ticks`) is the carrier's gate on ticking at all**; the
  health call's return answers only whether THIS tick killed. Both arrived with spells.md 4.79 because a
  status can outlive its carrier's death, so an emptied status list is no longer proof of a kill. A corpse
  takes no tick, but a persisting status's clock keeps running (4.79) - it resumes on its cadence on revival
  rather than firing a backlog. Paying a corpse would strike a body at 0 hp, read by `apply_health_delta` as
  a second kill, judged and decayed twice. When a due tick kills, the rest of that sweep's ticks are not paid
  to the corpse - this was gated on `statuses.empty()`, which held only while death emptied every list; once
  a status could persist through death (4.79) the next due tick would have struck the corpse.
- **A tick-kill's log line reads the victim's session id and pool-BEFORE ahead of the health call**, while
  the session is unambiguously the victim; reads the pool back AFTER, safe only because `kill_player` MARKS
  dead and never erases the session - so the line states the delta applied, not the one rolled.
- **Concealment is reconciled inside `broadcast_status_effects`** because its contract is already "this
  entity's status set changed" - every apply/removal/expiry/death funnels through it, so no call-site list can
  fall out of step. It runs BEFORE the broadcast (an enemy who lost sight must drop from `known_ids` first).
  The message always carries the COMPLETE set, never a delta - an empty list is how an expiry is announced.

## `outcome_harms_subject`, `status_jumbles_chat`, `gates_of`

- **Whether an outcome harms its own caster (the safe-mode self-skip) is answered per KIND**: `damage` and
  `drain_pool` both take something away by construction (`drain_pool` is the signed twin of `restore_pool`,
  spells.md 4.38, authored only negative-going). `apply_status` is the ONLY kind whose answer lives in the
  row it names - `status_effects.positive` is exactly this question already answered by the content (1 is a
  boon, 0 an affliction), so chilling yourself with your own Blizzard is harm and safe mode still stops it,
  while warding yourself is not. `place_field` is listed as harm for completeness even though it is
  unreachable today (a field is applied above the occupant loop, acting on the map rather than on whoever is
  standing there) - answering it correctly costs one line and means a future refactor that DOES route it
  through here cannot quietly open a hole. Every REMAINING kind defaults to NOT harm, and the direction is
  chosen rather than inherited: an unknown kind (a world.db newer than this binary) would already have been
  dropped by the boot validator, so the default only decides what a future kind does before anyone
  classifies it, and making a new outcome visibly wrong on a self-cast is better than silently skipping it.
  `damage_durability` is explicitly listed as not-harm: Armor Break's durability outcome always travels
  beside a damage row, and that row is what safe mode already protects the caster from - making the
  durability half harm too would duplicate the same decision in two places.
- **`status_jumbles_chat`'s early exit is the point**: almost every line in the world is spoken and heard by
  somebody carrying no status at all, and for them this is an empty-vector test and nothing else.
- **`gates_of` is one running PRODUCT**, because the underlying column can point both ways (world.db 0078
  replaced the action-time percentage `speed_scale_pct` with the SPEED factor `speed_modifier_factor`, where
  1.0 is normal, below is slower, above is faster) and every live status multiplies into it - starting at
  normal, so an entity carrying nothing (or only statuses that leave the column at its 1.0 default) composes
  to exactly normal.

## the protection and factor conventions (filed 2026-09-30, HB-0168 wave 3)

_From the comments cut out of `shared/game/spell.h`; the composition rules above say how rows fold, this says what
a stored number MEANS._

- **Protection convention** (user 2026-09-07: "magic_protection_pct, 100 = full immunity, 0 full damage" / "Same for
  all"). The value is how much the victim is protected against ONE damage aspect: 0 takes the pass exactly as
  rolled, 50 halves it, 100 is immunity. The bounds are shared constants because three files must agree on them:
  the catalog loader (`spell_service`), the resolver (`world_runtime`) and the cache projection (`cache_service`,
  which ships one of them to the tooltip).
- **It meant the exact opposite until world `0078`, and it was renamed WITH the meaning, as a rule.** The old column
  `magic_damage_pct` held the percent TAKEN (100 unchanged, 0 immunity). Anything that inverts and keeps its name is
  read wrong by every comment around it and every future reader; the rename also made the deploy safe, since an old
  binary cannot find the new name and a new one cannot find the old, so neither silently reads the other's numbers
  under the other's meaning. `0078` then moved it off `status_effects` into `status_effect_damage_modifiers`, keyed
  by (status, damage type), so a status protects against several aspects at different strengths and a new element
  costs a row, not a column; `magic_protection_pct` and `arrow_protection_pct` never shipped as columns.
- **No protection is the default on every path that can fail, and the inversion makes that free.** A status whose
  row is missing, unreadable or out of range must protect against NOTHING, and an absent row (or an absent table on
  an unmigrated world) already means exactly that. Under the old meaning the same absence meant blanket spell
  immunity and had to be repaired on every path that could see it: the safe value and the failure value are now the
  same, so there is nothing left to get wrong.
- **Factor convention** (user 2026-09-07: "we should treat it as a floating percentage. 1.0 = default, no
  reduction - 0.5 => 50% reduction. 1.5 => 50% increase"). A factor is a REAL where 1.0 is unchanged, below it less,
  above it more; `speed_modifier_factor` and `damage_modifier_factor` are this shape. REAL is a deliberate
  departure from the schema's integer-percentage convention (the user's instruction); it also removes the rounding
  a percentage forces on a value like two-thirds. The speed and damage numbers are NOT protections: they have no
  "immune" end to point 100 at.
- **The unsafe default is back in a new place, which is why the floor constants exist rather than a bare 1.0 at
  each site.** A protection's safe value is 0 and an absent row reads 0; a factor's safe value is 1.0 and an absent
  column still reads 0.0, which is an infinite action time for speed and "deals nothing" for damage. So every load
  path tests the column's PRESENCE and repairs it, as `magic_damage_pct` had to be before `0078`: never read a
  factor with a bare `cell_real`.
- **`speed_modifier_factor_floor` (0.01) is a floor, not a game rule.** world CHECKs `speed_modifier_factor > 0`
  because a factor of 0 is an infinite action time and a division by zero a line later; a database older than that
  CHECK can still hold one, so the loader clamps too. 0.01 is "a hundred times slower", far past anything authorable
  as a slow with nothing sane between it and zero. Immobility is `blocks_move` / `blocks_attack`, never a factor of 0.
- **The reapply set is closed and contiguous** (refuse through strongest): a code outside it is authoring, or a
  schema that has run ahead of the code, and never a sixth behaviour; `spell_service::load` disables the status that
  authors one (hard rule 9). Ask `is_known_reapply_policy` of the INTEGER before casting: the enum is a u8, so a cast
  wraps 260 onto strongest and 256 onto refuse.
