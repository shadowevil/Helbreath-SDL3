# spell resolution mechanics: gate ordering, geometry, and self-tests (server batch G2, 2026-09-28)

_Part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`.
This file is an IMPLEMENTATION companion to `.claude/design/plans/partial/spells.md`'s numbered design decisions
(4.1 onward) and `.claude/design/effects/staged.md`: where those record WHAT was decided and WHY (with the
user's own words), this file records the code-level mechanics - gate ordering inside `handle_spell_arm`/
`handle_spell_release`, the line/splash/scatter geometry, and the self-tests that pin them - that the design
log does not carry at this level of detail. A citation like "spells.md 4.35a" below points at the design
decision this mechanism implements; nothing here restates that decision's substance._

_Moved verbatim (condensed) from `world_runtime.cpp` comments by the 2026-09-28 short-comments sweep; the
code keeps a one-line summary._

_KEPT WHOLE on arrival at ~34 KB (re-measured 2026-10-29: 74,227 bytes; reassess before it grows further), unlike most docs this size. The sections are a strict pipeline (arm -> release
-> cancel/resolve -> geometry -> the self-tests that pin the geometry) and the geometry section in particular
is read alongside the self-test section constantly - "why does the corridor union work this way" and "what does
the self-test prove about it" are the same question asked twice. This mirrors why `spells.md` itself and
`world-objects/movement-and-pathfinding.md` stay whole: a reader chasing one cast's behaviour through arm,
release and resolution needs the SAME file at every step, and the geometry is the part expensive enough to be
worth reading whole rather than the part worth splitting away from it. Reassess if the self-test section alone
grows enough that most visits want only it - not the case today, since a self-test line is usually read
immediately after the mechanic it pins._

_REASSESSED 2026-09-28 (server batch G3): filing the rest of `resolve_spell_cast`'s scheduling machinery and
`apply_spell_beat`'s per-victim gates/outcome resolvers into this file (below) pushes it well past 34 KB - these
are the two pipeline stages between "release" and "the self-tests" that this file's own framing already claims
to cover, so cohesion still argues for keeping them here rather than fragmenting one continuous argument across
files. Ground-field-specific placement/tick content went to the new sibling `ground-field-mechanics.md` instead,
since that is a genuinely separate question ("how does a placed field behave") this file never claimed to
answer. PM: this file is now large enough that a split by pipeline stage (arm+release / geometry+self-tests /
scheduling+beats / per-victim resolution) may be warranted - proposed, not executed, per documentation
standards sect. 1._

## acquisition: `load_character_spells`, `grant_spell`

A learned-spell row is deleted only for NON-EXISTENCE (the catalog no longer holds a spell by that name); it
is never deleted for an unmet requirement (spells.md 4.14/4.17 - losing the INT for a spell disables it, it
does not unlearn it), because conflating the two would destroy a purchase the moment a ring came off.
`grant_spell` plans its gold debit BEFORE writing anything (`magic-shop.md` sect. 8: "a failed insert must
not keep the gold") - every early return inside the transaction leaves the guard uncommitted, so its
destructor rolls the gold rows back before memory ever sees them written.

## `handle_spell_arm`: step 1 of 2

The cast is split because the wind-up starts on the SELECT click, before an aim exists (spells.md 4.32,
amended; the 1999 flow at `Client/Game.cpp:32491`). This half runs the five gates that need no aim; the four
gates that DO need one live in `handle_spell_release` (step 2). Two kinds of refusal live here and are
deliberately different: a gate a legitimate player can hit answers with an `action_notice`, while an
ANTI-CHEAT signal (a forged spell id, an unlearned spell) is dropped SILENTLY and logged, exactly as
`handle_attack` does, so a modified client learns nothing from the reply. Mana is NOT spent here (only at
resolution), so every refusal below is free, and so is an arm the player cancels or walks away from. Every
early return leaves NOTHING ARMED and broadcasts no `spell_cast_begin`, so a refused arm gives nothing away
(no rune circle to retract, no concealment broken).

- **A re-arm REPLACES the arm, unconditionally, before every gate that will refuse the new one** (spells.md
  4.35d). This used to be a silent-drop gate, which the client agent measured as the player clicking a spell
  and NOTHING happening - no wind-up, no refusal, no notice - because the client had already moved its own
  selection to the new spell while the server still held the old one. Running the cancel FIRST, unconditionally,
  means the only state the server may hold afterward is the NEW cast or nothing at all; it also covers a cast
  that is already RELEASED and merely winding up, since nothing has been spent yet and there is nothing to
  refund.
- **A refused arm answers `status_forbids`, not `cast_interrupted`** - the latter said something untrue
  (nothing was interrupted, because nothing had started); the client reads its own `armed` state (it armed
  optimistically) to decide it must disarm, off a code that carries no false claim.
- **The unlearned-spell gate is silent + logged despite 4.32 assigning `spell_not_known = 10` a wire
  value** - the explicit "dropped silently, exactly as `handle_attack` does" rule wins over the mere
  existence of a code, since a legitimate client cannot reach this (the book knows what the character
  knows, from the `spell_learned` burst at world entry): anything arriving here is modified or badly out of
  date, and answering it would be exactly the reconnaissance the silent-drop rule exists to deny. The code
  stays defined for the acquisition path.
- **Gate 4 (INT/level/SPI) reports the FIRST unmet term in the order INT -> level -> SPI, and only one
  code.** The full self-tested rationale for that order lives in `world-self-test.md`'s "stat gate notice"
  entry; the implementation note here is that SPIRIT joined the terms with world.db 0096 (Resurrection is
  the first spell gated on a stat that is neither INT nor level), and the notice split into three codes -
  not two - stopped being deferred on 2026-09-09 once world.db 0102 seeded Resurrection at INT 100 / SPI 200
  and a caster with INT 200 was told their intelligence was insufficient.
- **Mana is CHECKED here, SPENT at resolution** - an arm that is later refused, cancelled, or fizzles the
  roll must not charge for a cast that never happened.
- **The armed cast holds the caster still as a CONSEQUENCE of the player's choice, never a lock** (spells.md
  4.35b) - a move request cancels the cast and walks; the arm ends when the player ends it, and only then.
  With no aim yet, the caster takes the client-reported facing at arm time, trusted only as far as a facing
  goes (`set_direction` wraps into 0-7, so a forged value cannot land an impossible state) - overwritten once
  a real aim arrives at release.
- **The wind-up breaks a concealment, at the ARM, not at the spend** (world.db 0104 `breaks_on_cast`; user,
  2026-09-08). This used to sit in `handle_spell_release`, on the argument that the cast itself is the
  giveaway; that argument was overruled by what the client actually draws - a rune circle at the caster's
  feet and the spell's name over their head, for every observer, the moment `spell_cast_begin` goes out. A
  concealed caster in a glowing circle would read as a rendering bug, not a mechanic. So an ARMED-THEN-
  CANCELLED cast now breaks concealment too (beginning the incantation is the giveaway; retracting it does
  not put the light back), while a REFUSED arm (above the five gates) breaks nothing, since it never started
  an incantation. The break sits BELOW the five gates and BEFORE the `spell_cast_begin` broadcast - that
  order is load-bearing the same way `handle_attack`'s concealment break is: `broadcast_to_observers_of`
  reaches only observers who already KNOW the entity, so breaking after the broadcast would put a rune
  circle on empty ground and have the caster appear mid-wind-up out of nowhere. It runs AFTER the arm state
  (including `set_direction`) is set, so the freshly re-streamed caster already carries the facing it will
  hold for the wind-up, and goes THROUGH `broadcast_status_effects` (which reconciles concealment before
  sending) rather than the lower-level `build_status_effects`, so the caster is re-streamed to enemies in
  the same beat the status leaves - a player who broke invisibility and stayed unstreamed would be worse off
  than one who was never invisible.
- **`cast_ms` on `spell_cast_begin` is authoritative, not a client constant** - every observer paces its own
  rune circle and charge animation to this number, which rides the wire even while cast speed is static
  today, because a future haste effect will vary it per cast and an observer must never have to look the
  spell up to animate it.

## `handle_spell_release`: step 2 of 2, the aim gates

Every gate here can only refuse THIS CLICK, never the cast itself - the wind-up keeps running, so an aim
refusal leaves the cast ARMED and the player free to click again for as long as they like (there is no aim
window any more, spells.md 4.35a). The one exception is the fizzle roll (gate 9), which SPENDS the cast.
Nothing armed, or armed with a DIFFERENT spell, are both anti-cheat signals (a correct client sends exactly
what it armed) and are dropped silently + logged, matching the unlearned-cast rule. Safe attack mode is
sampled ONCE here (spells.md 4.58, mirroring melee's 4.36 sampling-at-the-swing) and carried on the pending
cast as a snapshot, so the aim gate, the ward gate, and every beat up to a second later all judge one cast
under one fixed rule, rather than a live toggle that could drift mid-wind-up.

- **Gate 5b, inhibition re-asked at release, is why the gate exists at all** (spells.md 4.50 item 19).
  `blocks_cast` is already checked at the ARM gate, but an arm has no expiry - a player who armed before a
  silence landed could hold the wind-up indefinitely and release it once the silence wore off, so the whole
  spell would do nothing to anyone who pre-armed. It is numbered with the ARM's gates (re-asking gate 1),
  not the aim gates, because it is a STATE question, not an aim question, and sits ABOVE the four aim gates
  for the same reason: a silenced player must be told they cannot cast before being told their aim was out
  of range. It refuses the click and HOLDS the arm (mana is unspent, and "a status arrived" is deliberately
  not one of spells.md 4.35a2's six list of cast-enders). It answers `status_forbids` because `inhibited`
  has no icon or aura at all (client agent, 2026-09-08) - this notice is the only feedback that exists, not
  a redundant second one. A cast already released and winding up still lands (closing that window would need
  a cancel this gate deliberately does not do). The status set is walked ONCE here and read again, unchanged,
  at the success roll - a change from when 0104 first landed, when `breaks_on_cast` used to drop statuses
  just above the roll; the break moved to the WIND-UP (user, 2026-09-08), a whole `cast_ms` earlier, so a
  status carrying both `blocks_cast` and a break-on-cast column is already gone by this walk. Nothing seeds
  that pairing today, so this is a stated consequence rather than a live behaviour.
- **Gate 6, the aim tile, is explicitly NOT walkable** (user decision, 2026-09-06) - where a body may stand
  and where a spell may land are unrelated rules, and conflating them made every terrain edge unplayable for
  a caster (aiming PAST a target so a line spell's corridor passes through it is the standard use of a line
  spell). Aim at water, a wall, off a cliff, freely; movement stays gated exactly as `handle_move` already
  gates it. Range is checked BEFORE passability, so an out-of-range aim always answers `out_of_range` -
  checking passability first answered `no_valid_target` for an out-of-range unwalkable tile, the wrong
  reason.
- **An entity is a way of choosing a tile, never a target in its own right** (spells.md 4.56). The client
  picks pixel-perfectly against the sprite's hitmask - a standing humanoid's art covers tiles one to two rows
  north of the tile it stands on, so 63% of a male's pickable rows resolve to a tile the target is NOT on
  (client measurement, 2026-09-07) - and sends both the entity id it hit and that entity's own tile; the
  server resolves the id against its own list and uses ITS tile, with the sent tile fields only a fallback
  for a pick that named nobody. Whether an unresolvable id is a REFUSAL depends on `target_kind`: for an
  `entity`-kind spell an id naming nothing IS a refusal (`no_valid_target`); for a `ground`-kind spell the
  pick only chose the tile, so an id that resolves to nothing falls back to the sent tile and the cast
  proceeds - refusing there would turn a legal ground cast into a dropped click over an id the spell does not
  need. The id that actually RESOLVED (not the requested one) is what the one-tile aim tolerance re-reads at
  resolution, and is 0 whenever the aim fell back to a tile, so a fallback can never send the tolerance
  hunting an entity that is not there. The caster's OWN id is resolved here too (self-aimed wards became
  reachable once the pick started running over the caster's own sprite, 4.56) but is kept OUT of
  `target_player`, since the permission gate must never be asked what the relationship with yourself is -
  self-targeting is `can_target_self`, applied per victim at the beat.
- **Gate 7, the zone, was measured unreachable content the day it was written**: all 79 rows in world.db
  `maps` carry `damage_allowed = 1`, and a byte scan of the attributes plane of all 79 compiled maps in
  `bin/server/maps` - 3,122,376 tiles - found ZERO carrying the `nodamage` (0x08) bit. The gate lives at the
  ACTION gate (where the actor is known), never inside `apply_health_delta` (which sees damage ARRIVING and
  cannot tell whose action caused it - spells.md 4.31); creatures are NEVER zone-gated in either direction,
  since a keeper must be able to fight a hostile creature that wanders into town. `spells.castable_in_no_
  damage_zone` (world.db 0081; spells.md 4.57) is now READ after being migrated, seeded 1 on eleven rows, and
  read by NOTHING for a stretch - Cancellation, the spell the column was added for, was refused in a safe
  zone exactly as if the migration had never run (the bug 0018 pattern). The fix reads the exemption rather
  than deleting the column, because it is the user's settled ruling and dropping a column would need an
  append-only migration to undo a decision nobody reversed. The consequence (recorded in spells.md 4.57):
  every offensive-but-harmless spell is castable in a safe zone unless exempted otherwise.
- **Gate 7b, field spells refused under safe attack mode, is the SAME rule as gate 7's zone half, not a
  second one** (user, 2026-09-07). Every field spell is `category` offensive, so gate 7 already refuses it
  wherever damage is forbidden; `castable_in_no_damage_zone` is seeded 0 on all six field spells, so it would
  not open that gate even once read. This half is keyed on the OUTCOME KIND (places a field), never on a
  spell list, because a placed field burns everyone standing in it including its caster, and nothing about a
  player's attack mode reaches a field once it is on the ground - safe attack is a promise about what THIS
  ACT does, and a field cannot keep that promise, so the cast is refused rather than placing a hazard that
  quietly ignores the mode.
- **Gate 8, permission, applies only to an entity-aimed spell's named target** - a ground-aimed spell has
  nobody to ask about at request time, and its permission is applied per victim at resolution instead.
  `entity_aimed` is LOAD-BEARING here, not a tidy-up: before 4.56 a ground-aimed spell always arrived with
  `target_id` 0, so "a named target" and "an entity-aimed spell" were the same condition; now that the pick
  rides on every spell, without this term a Blizzard aimed at an ally's tile - an ordinary, legal cast -
  would refuse the WHOLE cast on `can_target_friendly` rather than skipping just that one victim at the
  per-victim gate in `apply_spell_beat`.
- **Gate 8a (`can_target_friendly` / safe attack) is two skips ORed, answering two different questions**
  (spells.md 4.58): the PLAYER's persistent safe-mode toggle (sampled at release, the moving part) and the
  SPELL's own reach (a row that cannot touch a friendly stays refused regardless of the player's mode;
  migration 0082 seeds it 1 on all 34 rows today, kept live for a future row that seeds 0 again). Without the
  safe-mode term, aiming an offensive spell straight at a protected ally would pass here and be skipped
  silently by the per-victim sweep - the player pays a wind-up and watches nothing happen; refusing outright
  here matches how melee refuses that swing outright, and both leave the arm held.
- **Gate 8b, bag room for a caster-targeted grant, exists because of WHERE the cost is paid** - mana is
  spent at resolution, up to a wind-up-plus-a-beat later, and refusing a `create_item` outcome at that point
  would charge for a cast that produced nothing. Deliberately narrow: it judges only a grant to the CASTER's
  own bag, right now - never an ally-targeted grant (the recipient may not be chosen yet) and never a bag
  that fills during the wind-up (`apply_spell_beat` re-checks and refuses those, the only honest thing left
  by then). Quantities SUM across one cast's caster-targeted grants, except a roll_group (exactly one member
  is picked), which contributes its LARGEST member so a pessimistic gate never refuses a cast that would in
  fact have fit.
- **Gate 8c, one ward at a time, is refused BEFORE the mana is spent - which is the whole point** (spells.md
  4.46). 1999 refused a second cast too, but only after deducting the mana (Game.cpp:19327), so the player
  paid, watched the animation, and got nothing silently (the same "spend then discover nothing happened"
  shape 1999 made in several places). The rule only means anything because wards run their FULL duration with
  no early removal - without that a refusal would be a formality (drop the ward, cast the other); the
  intended escape is Cancellation, already a seeded row rather than special code. The gate only works because
  the aim it reads is ID-RESOLVED: the four ward spells are ground-aimed rows (migration 0064), so before 4.56
  the aim reaching this gate was the tile under the CURSOR - 1-2 tiles north of a standing humanoid's body -
  and it read the occupants of empty ground, refusing nothing and letting a player pay a full wind-up to ward
  a tile their ally never stood on. `handle_spell_release` now resolves every named id, including the
  caster's own, to that entity's actual tile before calling this gate.
  - `exclusive_ward_blocked`'s collected splash/impact split is filled by the shared tile collector but
    deliberately unread here - the gate only asks how BIG the footprint is (refusing a cast whose footprint
    already contains one determinate tile someone warded); an outcome that applies a status carries no
    damage to split between impact and splash, so which tile is which says nothing about the question this
    gate asks.
  - The gate refuses only certainties, not maybes - a grouped outcome (`roll_group`) is drawn AFTER this gate
    runs, in `resolve_spell_cast`, so a member judged blocked here might not even be the one applied.
    Refusing on it would kill a cast that was going to succeed anyway. No seeded spell currently puts an
    `apply_status` in a `roll_group`, so this is a stated guard, not a live behaviour yet.
  - A volley (spells.md 4.48) names nobody at AIM time; its strikes roll at RESOLVE inside a scatter square,
    so the gate runs BEFORE the footprint test - `collect_outcome_tiles` would otherwise hand back only the
    aim tile for a `target_tile` row, wrongly judging whoever the volley later scatters away from.
  - A multi-tile ward footprint (area/corridor) is deliberately NOT gated - refusing a whole cast because one
    occupant in a crowd already carries the ward makes the spell unusable where needed. No such spell is
    seeded (the four protections, migration 0064, are single-tile) - dormant but intentional.
  - The gate refuses only when EVERY reachable occupant of the target tile already carries the ward. An empty
    tile is legal (0064). A tile can hold two entities mid-step (spells.md 4.4b); if only one is warded the
    cast proceeds and `apply_status` refuses the warded one.
  - The gate mirrors `apply_spell_beat`'s own skips (the safe-attack terms) so it only judges a victim the
    resolver would apply to. Every ward seeded today is category 2, so the mirrored terms cannot fire on
    current data - they keep it a MIRROR that cannot drift.
  - The gate's mirror of the self-skip only sees `apply_status` outcomes, so "does it harm" reduces to
    whether the status is an affliction (`status_effects.positive`) - a WARD is not, so a self-cast ward has
    always been reachable.
  - Re-casting the SAME ward is decided by `reapply_policy`, not this gate (migration 0061 seeds `refresh` on
    all four protections, so topping up resets the clock); a row seeded `refuse` is stated up front rather
    than silently dropped by `apply_status`.
- **Gate 8d, no free tile for a summon, exists for the identical reason as 8c**: refusing before the mana is
  spent, rather than spending it and conjuring nothing (1999's own mistake at the same line, Game.cpp:19327).
  It is NOT the enforcement - `summon_creature` searches again at resolution and refuses with a note if the
  ground closed up during the wind-up (see `summon-mechanics.md`'s boxed-in race). `no_valid_target` is used
  as the nearest honest EXISTING code rather than a dedicated one (a dedicated code is a wire change, so it
  is proposed rather than taken).
- **There is deliberately no concealment break on the release path.** `breaks_on_cast` used to fire between
  gate 8c and the roll, on the "cast is not given away until spent" reading; the user moved it to the
  WIND-UP on 2026-09-08 (see `handle_spell_arm` above), so by the time a release arrives, a carrier of
  `breaks_on_cast` has already lost the status - a second break here would be a no-op wearing a rule's
  clothes.
- **Gate 9, the success roll, is the ONE gate that SPENDS the cast** rather than merely refusing the click -
  everything above it may be clicked again as many times as the player likes. A fizzle costs no mana (the
  1999 behaviour, and the kinder one). Mastery defaults to 100 (no skill system yet) with `(INT-50)/2`
  contributing, so the mechanic is built honestly rather than deleted and rediscovered later. No status
  shifts this roll any more: world.db 0101's `cast_success_modifier_pct` (Confusion) was OUR invention, not
  1999's - the original's own notify string calls Confusion "impossible to determine player allegiance"
  (`Client/Game.cpp:39302`), a faction lie and nothing else, so world.db 0106 moved it to
  `disguises_factions` and every consumer of the modifier column was removed with it (see
  `status-effect-mechanics.md` for the four-edit cost of restoring it).
- **The resolve fires at `cast_resolve_seconds`, fixed at ARM time** - a release mid-wind-up waits out the
  remainder rather than short-circuiting it, and a release after the wind-up already elapsed resolves on the
  next 2 ms poll. This is what keeps `cast_ms` as authoritative as `spell_cast_begin` promised: a spell fires
  when it is WOUND UP, never as fast as the player can click.
- **The safe mode a cast was RELEASED under is held and carried, never re-read at resolution** - the request
  is gone by then, and re-reading a live toggle a wind-up later would let a player arm safely, release
  safely, and have the beats judged by whatever the toggle reads when they land.

## `cancel_cast`, `resolve_pending_casts`

- **The retraction is not optional on any route** (spells.md 4.35e): `spell_cast_begin` started a rune
  circle on every observer who could see the caster, and with no aim window, a cancelled cast has no natural
  end - the circle would burn forever without this message. It reaches the SAME audience the begin did,
  including the caster's own client (the one person guaranteed to be looking at their own circle).
- **The cancel notice is what separates a player-caused cancel from a world-caused one.** A move,
  right-click, or re-arm says nothing (the player just did it, their client already knows); death or a warp
  still explains itself, since from the player's side the cast vanished for no visible reason.
- **An unreleased arm has no expiry clock** (spells.md 4.35a) - there used to be one
  (`spell_arm_aim_window_ms`), now deleted, since moving, right-clicking, and re-arming are all exits already
  under the player's own hand; a timer could only take a spell away from someone still deciding where to aim
  it.
- **`resolve_pending_casts` schedules; it no longer applies anything itself** (spells.md 4.4a) - this is the
  drain of every cast's scheduled beats, running on the same 2 ms poll (so a beat lands within a poll of its
  own offset rather than up to a 50 ms sim tick late) and AFTER the resolve loop above it, so a cast that
  resolves this very iteration gets its `t = 0` beat drained in the same pass.

## line/splash/scatter geometry

- **`collect_line_tiles` ports the 1999 corridor exactly** (`CMisc::GetPoint2` +
  `working/reference/original/HGServer/Misc.cpp:135-200`, `Game.cpp:18104-18503`), cross-checked 2026-09-06
  against a faithful replication over all 4,992 (dx, dy, step) combinations Blizzard's geometry can produce:
  zero mismatches. Two details are load-bearing: the error term RESETS to zero before every step (carrying it
  forward would bend the corridor), and a requested step count beyond the line's own length CLAMPS at the aim
  point (rarely visible for Blizzard, but the reason `max_hits_per_target_per_tick` exists as a real knob
  rather than being hard-coded off). The cross-check is about the WALK, not the footprint - the sequence of
  step tiles stays bit-exact, and what each step PAINTS (the splash square) is ours, widening deliberately;
  splash 0 leaves both halves exactly where the cross-check found them.
- **Every corridor step's footprint is the per-step SPLASH SQUARE unioned with the 1999 PLUS**, never
  concatenated: `spell_outcomes.radius` gives a step a square of half-extent `splash`, `line_width_tiles`
  gives it a four-arm plus of half-extent `half_width`, and pushing both outright would push shared tiles
  TWICE (corridor duplicates are APPLIED, not de-duplicated, so doubling would be a silent damage bug). The
  square is pushed first and the arm loop starts PAST it (an arm at distance `arm <= splash` is already
  covered). Splash 0 degenerates exactly to the OLD code (a single step tile, arms 1..half_width, in the
  original push order) - a property of the code, not merely a claim about it. **The line IS the direct
  damage** (user, 2026-09-07: "those are line damage attacks, which means they should have a line of direct
  damage instead of a single tile") - the impact is the whole walked path, not one point: the exact tile each
  step landed on is direct, and everything else the step paints, including the plus's ARMS, is splash. This
  is recorded explicitly because the union is LOSSY (consecutive steps overlap heavily - step 3's own tile
  sits inside step 4's square - so once flattened, coordinates alone cannot separate a spine tile from a
  splashed one). The four 1999 plus arms are pushed in a PINNED order (W, E, N, S, asserted by self-test) and
  are never direct by definition (the loop starts past the square).
- **`collect_outcome_tiles`'s authority is `spell_outcomes.radius`, never `spells.area_x/y_tiles`** (spells.md
  4.32) - the latter is the CLIENT's ground preview, a different authority; Blizzard carries a 3 in both and
  they are not the same number. An area outcome's centre is the impact tile in full, and the rest of the
  square pays `splash_damage_pct` - at radius 0 the square IS the centre, so a single-tile row is unchanged
  whatever it authors. `radius` reaches the CORRIDOR too, since 2026-09-07 (spells.md 4.50 item 1) - before
  that fix a corridor row's radius was read by nothing, which is why Blizzard's authored splash never
  appeared however the row was seeded. A corridor's impact is its whole LINE, the one target shape where the
  impact is not a single tile.
- **`multi_strike_anchor` scatters caster-centred targets around the CASTER and everything else around the
  resolved AIM** - the same split `collect_outcome_tiles` makes. `line_caster_to_target` cannot arrive here
  at all: `spell_service` strips the multi-strike pair off a corridor row at LOAD, since a corridor has no
  single anchor to scatter around, and a resolver is the wrong place to die over an authoring fault the
  loader has already named.
- **`resolve_aim_tolerance`'s order matters, and is the order spells.md 4.56 states it in**: the ONE-TILE
  tolerance is judged against the AIM (what the client claimed), the range re-check against the CASTER - two
  different questions that cannot stand in for each other. The range re-check happens here rather than at
  the caller because it is part of the DECISION: the release gate measured range against the tile the client
  named, and the tolerance is the only thing that can move an aim after that - without a re-check, a target
  at the edge of range could step one tile further and still be struck, turning the tolerance into a free
  tile of reach.
- **`strike_beat_offset_ms` widens to a wider integer type BEFORE the add, not after** - both terms are
  clamped to `max_beat_offset_ms` at load, so the sum tops out around 2 x 65,535 plus
  `max_strike_count x 65,535`, roughly 16.8 million, comfortably inside an `int` - but only if the widening
  happens before the addition; doing it after would let the 32-bit add wrap NEGATIVE and schedule a beat due
  before the cast, the one failure this arithmetic cannot catch after the fact.
- **`roll_strike_points` scatters a SQUARE, not a disc**, because `scatter_radius` is a half-extent like
  every other area this schema carries (radius 1 is a 3x3, and so is a scatter of 1); x and y are rolled
  independently over `[-scatter, +scatter]`, so the scatter box and the damage box share both a shape and a
  centre. A scatter of 0 is legal and NOT degenerate: every strike lands on the anchor (a target there takes
  the whole volley, subject to the hit caps), and since 2026-09-07 `strike_count` sprites are drawn there
  rather than one, so two strikes on one tile carry different offsets and are no longer the same beat - the
  damage box is `max(scatter, radius)`, so a scatter-0 volley with radius 1 stacks N hits on the anchor AND
  covers the full 3x3 around it, exactly Mass Lightning Arrow's authored shape. A strike that rolls off the
  map is DROPPED, never re-rolled (re-rolling would bias the volley toward the map's interior) or clamped
  (which would stack strikes on the boundary tile); its roll index is not reused, leaving a gap in the
  volley's beat rhythm exactly where the lost strike would have landed.
- **`collect_strike_footprint`'s damaged area is `max(scatter, splash)`, computed once outside the loop**
  (PM, 2026-09-07, amending a same-day scatter-only box) - a property of the OUTCOME, not of any one strike.
  The max is what lets a concentrated volley still spread: at scatter 0 every strike lands on the anchor, so
  a scatter-only box would clip the splash away entirely, making "multiple hits on a single tile but spread
  damage as well" (user, on Mass Lightning Arrow) unsatisfiable. There is deliberately NO de-duplication -
  two strikes overlapping one tile push it twice and it is applied twice ("splash damage per strike" is the
  request; collapsing the overlap would quietly make a tight volley worth less), and each pushed tile
  remembers WHICH strike it belongs to (different roll indices, different beat offsets, different per-strike
  budgets) - a target standing where strike 2 landed and inside strike 5's splash takes one full hit and one
  splash hit, never two of either.
- **`pick_roll_group_winner` is kept PURE for the self-test**: the caller draws a ticket in `[1, total
  weight]` and this says which member it landed on, visiting members in catalog sort order (ordinal, then
  id) so one ticket always names one outcome, reproducible from the log. A member with `roll_weight` 0
  occupies no part of the range and can never win.
- **Three hashable-key packers exist because two hand-rolled copies of the same shift-and-mask is exactly
  how a de-duplication set quietly stops de-duplicating.** `pack_tile_key` (x high, y low) is written once
  because the resolver now packs a tile in two places (the footprint sweep, and the single beat a
  `single_at_aim` outcome drops on the aim). `pack_strike_key` (entity id low, roll index above it, outcome
  index above that) needs all three fields: two outcomes roll independently, so "strike 3" names a different
  projectile in each, and dropping the outcome index would let one outcome's volley spend another's hit
  budget. `pack_field_hit_key` (`ground_fields.md` 6c) is keyed by FIELD, not by CELL, because the failure
  being prevented is one field finding one entity twice in one sweep (which happens to an entity mid-step,
  standing on two of a wall's cells at once) - keying by cell would prevent nothing, and keying wider would
  stop two DIFFERENT fields both landing, which `ground_fields.md` 6b requires.
- **`same_field_slot`'s "one per tile" key is `(map, tile, field_group)`, and the spell id is the obvious key
  and it is WRONG** (`ground_fields.md` 6a) - the client matches its live effect instances BY EFFECT, and the
  server does not know effects, so a spell-id key would let a Fire Wall cast over a Fire Field (which share
  the effect `fire_column_2`) draw ONE flame on the shared tile while ticking TWICE - a player seeing one
  fire and taking two fires' damage, exactly the lie spells.md 4.33 exists to prevent.
- **`perpendicular_of` (the tile 90 degrees clockwise from a facing) is DERIVED, not transcribed from the
  1999 lookup table** (`Game.cpp:19557-19566`, which is what makes a Fire Wall lay ACROSS the cast rather
  than along it) - a hand-written table of eight pairs is eight chances to typo one, and the failure (a wall
  laid along the cast) still burns people, just wrong.

## self-tests pinned in this file

_CORRECTED 2026-09-28 (server batch G4): the three tests named here, and `self_test_move_rate_budget`, no longer live in
`world_runtime.cpp` - the constexpr key helpers moved into `world_runtime.h` and all four now sit in
`world_runtime_self_test.cpp` (see `world-runtime-self-tests.md`). The assertions below are unchanged._

`world_runtime.cpp` keeps exactly three self-tests that could not move to `world_runtime_self_test.cpp` in
the 2026-09-08 promotion (`.claude/design/plans/partial/cleanup_backlog.md` 3a) - the other twenty moved at zero
promotion cost; these three touch something private to this translation unit (an anonymous-namespace
constant or key packer), and promoting a symbol just to follow them was rejected. Each names its anchor:

- **`self_test_aim_tolerance`** pins `spell_target_tolerance_tiles` (1 tile), the range re-check that never
  existed before the tolerance shipped (an aim already past the release gate is judged again once it moves),
  the PRECEDENCE between the two refusals when they overlap (a target three tiles east is both past tolerance
  and out of a tight range, and the record must name the tolerance - the reason the aim was held), and the
  zero-range case (nothing seeds it today, but `cast_range_tiles` 0 is legal: the aim can only ever be the
  caster's own tile, so any step off it is out of range and nothing is ever followed).
- **`self_test_line_splash_footprint`** is the acceptance test for the whole line/splash/beat-mode change,
  built on a corridor walked BY HAND (due east, far past the resolved steps, so the "stop within one tile of
  the aim" break never fires) so every assertion is about the FOOTPRINT, never the Bresenham line (which has
  its own 1999 cross-check). It asserts: splash 0 reproduces the OLD code's exact tile ORDER, not merely its
  count (order is what the applications are pushed in - an agreeing set with the wrong sequence is a
  different schedule wearing the right total); a radius-1 square is 9 tiles, NEVER 14 (5 plus-tiles double-
  counted) - the count that catches a silent doubling of spine damage; no tile appears twice within one step,
  asserted directly rather than inferred from the count; the plus's arms still exist past the square (width 2
  over splash 1: 9 + 4 = 13) and are fully subsumed once the splash reaches the width (Blizzard's own case,
  the moment a radius is seeded on it); a negative splash (refused by the schema, clamped by the loader) must
  not invert the resolver's own loop bounds; a zero-length aim (cast at the caster's own feet) paints nothing,
  since a splash square around a step that was never walked would drop damage on the caster; the line IS the
  direct damage on EVERY lengths-and-widths case (user, 2026-09-07), including Bloody Shock Wave's easy-to-
  call-inert shape (radius 0 with a width: the square degenerates to the step tile, but the four arms still
  paint as splash, so the splash percentage still bites); Blizzard's and Earth Shock Wave's SHARED geometry
  (radius 1, width 1, nine tiles per step) reads two different ways - one storm dropping ice across the band,
  one wave travelling along its spine - off one identical footprint; `direct_only` over a real corridor is
  the fix for the "Earth Shock Wave draws three lines" report (user, 2026-09-08: "a single line of
  continuously repeated art, unlike blizzards") - the artefact was never three outcomes, it was one outcome's
  own three-tile-wide splash square drawing under `per_tile`, and `direct_only` is asserted (via
  `beat_mode_draws_tile`, never re-deriving "direct" from coordinates) to draw the spine and nothing else,
  with NOT ONE splash tile drawn, asserted per tile rather than inferred from a count; the sweep SURVIVES
  along a corridor whose spine tiles sit at distinct, increasing Chebyshev distances from the caster (so the
  drawn beats fan out in time, not all at once), including a corridor that starts two tiles from the caster
  (Blizzard and Earth Shock Wave both author `line_start_tiles` 2); and the OTHER three beat modes are
  BIT-FOR-BIT what they were before this change - the literal old rule ("draw a tile iff the mode is
  `per_tile`") re-asserted against the new predicate, with the fourth mode excluded BY NAME (not by
  inequality) so a future fifth mode cannot silently slip through unchecked. The set of modes is asserted as
  FOUR WIDE now, not three, so a loader that still repairs an unrecognised "3" back to `per_tile` cannot
  quietly turn every authored `direct_only` row back into a three-wide band.
- **`self_test_ground_field_rules`** is the third self-test kept in this file (pins `same_field_slot` and
  `pack_field_hit_key` - the ground-field slot identity and once-per-sweep hit key, both private to this
  translation unit, same reason the other two stay). Full coverage: `ground-field-mechanics.md`'s "the third
  self-test" section.

## `roll_outcome_magnitude` and `scaled_outcome_roll`

- The dice are rolled here (server-only); everything after - stat pick, floor, rate, rounding, bonus, in that
  order - runs through `hb::shared::game::scaled_magnitude`, the same function a client tooltip uses (spells.md
  4.74), so a tooltip and a roll cannot disagree. Seeded to reproduce the 1999 MAG/3.3 percent exactly.
- The caster's stat is picked the way the wire lays it out: `primary_stats_of` (one layout) feeds
  `primary_stat_of` (one pick) feeds one formula.

## `broadcast_spell_hit` and the announce_resisted/immune/no_payload family

- `broadcast_spell_hit`'s audience is the union of "knows the caster" and "knows the target" (plus the two
  participants themselves), never geometric - a geometric rule could address an observer in range of the
  target but not the caster, naming an entity it was never told about. (Mirrors `broadcast_attack`'s
  identity-based audience, `creatures-and-npcs/combat-resolution-rationale.md`.)
- `announce_resisted` (user, 2026-09-08: "But it should say resisted"): only `damage` reached a `spell_hit`
  before this, so a resisted Scan wrote a log line and nothing on screen - the user cast Scan twice, resisted
  twice, and could not tell working from broken. Fourth silent-feedback failure found in a day. No new
  vocabulary: `spell_hit_result::resisted` already exists and already draws.
- `announce_immune` (user, 2026-09-08: "If I have Absolute Magic Protection, the cloud should not apply
  poison"): a rider stopped by a ward reads IMMUNE, not resisted - resisted would invite retrying something
  that cannot change; immune is the same word `damage` already uses for this victim state.
- `announce_no_payload`: amount and killed are stated explicitly (0/false) rather than defaulted - a
  resist/immunity is the ABSENCE of a payload, not a payload of zero.

## `resolve_spell_cast`: retargeting and the aim tolerance at resolution

- `retarget_each_tick` re-reads an entity target's tile FRESH at resolution, never replaying the cast-time
  tile (spells.md 4.4). Previously unbounded: a target who ran 10 tiles during a 1280ms wind-up dragged the
  aim 10 tiles with it, silently exceeding `cast_range_tiles`. Fixed by IDENTITY: named entity still on its
  tile -> use it; on a neighbour (Chebyshev <=1) and still in range -> use the new tile; further or gone ->
  fall back to the named tile. The fallback is never a refusal.
- The two distances recomputed after are for the RECORD only (the decision is `resolve_aim_tolerance`'s); the
  record must distinguish "did not move" from "tolerance never ran".

## `resolve_spell_cast`: mana spend and the pending cast snapshot

- Mana is spent here, equivalent to the original's MAGIC_NOEFFECT point: a cast finding no valid target still
  costs mana; a fizzled/gate-failed cast already returned and cost nothing (spell_system.md 8.4). Spent ONCE
  at the start, never per beat - 4.4a moved WHEN a beat lands, not what a cast costs.
- What follows is the SCHEDULE, not the outcome: one application per (outcome, tile), each stamped with its
  beat's own offset (4.4a). The pending cast is self-contained (spell copy, caster stat/identity snapshot, own
  map name) because all three can change or vanish before the beats land.

## `resolve_spell_cast`: beat offset ramp, de-duplication, and the strike exception

- `retarget_each_tick = 0` locks beats too: every application due at offset 0, reproducing the old
  single-instant resolution byte for byte; the wire beat's own offset is unaffected (visual pacing only).
- `push_beat` is the ONLY place a beat is pushed, making de-duplication a cast-wide property: a tile drawn by
  any outcome draws exactly once, in either drawing mode, off one shared tile set (one drawn tile, one beat,
  regardless of how many outcomes reach it). The insert runs BEFORE the cap test so a capped tile is
  distinguishable from a repeat. Cap bounds the VISUAL only.
- A tile's beat offset ramps by Chebyshev distance from the CASTER at the spell's cadence
  (`spells.beat_step_ms`, 4.45); the wire ceiling clamps both consumers so a nonsense cadence degrades to a
  flat far end rather than a lie. Since 2026-09-07 a multi-strike outcome adds `roll * strike_step_ms` to the
  ramp (see `server-tuning.md`'s `strike_step_ms` entry for the Lightning Strike incident behind that column).
- A strike's beat is deliberately NOT de-duplicated (PM, 2026-09-07): the user seeded Energy Strike for 5
  strikes over a 3x3 and counted 4 on screen - arithmetic, not a bug (5 uniform draws from 9 tiles cover
  ~4.06 distinct tiles on average). The old "a repeat is byte-identical" reasoning broke once `strike_step_ms`
  gave same-tile strikes different offsets - they are distinct beats and both ship.
- `strike_beat_offset_ms` widens to a wider integer type BEFORE the add, not after - both terms are clamped to
  `max_beat_offset_ms` at load, so the sum tops out around 2 x 65,535 plus `max_strike_count x 65,535`,
  roughly 16.8 million, comfortably inside an `int` - but only if the widening happens before the addition;
  doing it after would let the 32-bit add wrap NEGATIVE and schedule a beat due before the cast, the one
  failure this arithmetic cannot catch after the fact.
- **One beat per strike (PM, 2026-09-07; spells.md 4.48): N strikes, N sprites, at the tiles the damage is about
  to land on.** Not one beat per damaged tile (each splash square would draw as a field of little impacts and
  lose the volley) and not one at the aim (the volley deliberately scattered away from it). The stagger is
  authored, not derived (`strike_step_ms`; the ~80 ms incident is `server-tuning.md`'s): strike i is due at its
  tile's ramp PLUS i * the step, through ONE expression so the damage deadline moves with the beat. Mode
  interplay: mode 0 still draws nothing however many strikes; mode 2 is meaningless on a volley ("one beat at
  the aim" cannot describe strikes scattered away from it), so the strike beats win and the record says the mode
  was ignored, rather than silently collapsing the picture back to the point 4.48 exists to spread; mode 3
  needs no branch, since `collect_strike_footprint` marks each strike's own tile direct and its splash square
  splash, so "one beat per impact tile" and "one beat per strike" name the same beats.
- **Mode 2 and the volley draw AHEAD of the tile sweep** - they are the beats the outcome exists to draw, so a
  wide earlier `per_tile` outcome that has already filled the list must not get the cap to turn them away. Only
  the third shape (`per_tile`, single-strike) draws inside the sweep. `direct_only` cannot be hoisted (its beats
  ARE footprint tiles); a small, bounded exposure - a corridor's direct set is one tile per step, so one long
  enough to be capped out from under is far longer than `cast_range` allows.
- **The schedule orders tiles by distance from the CASTER**, the only ordering that reads as a storm sweeping
  outward whichever outcome contributed the tile: a tile-list index restarts at zero per outcome (the area
  becomes a raster scan) and an index within one outcome would spread one corridor step's five-tile plus over
  five beats. The offset is ONE expression with two consumers (the wire beat's `offset_ms` and the
  application's deadline) - that identity IS 4.4a. The `roll * strike_step_ms` term is gated on `multi_strike`
  as well as on the roll - one guard more than the arithmetic needs (a single-strike roll is always 0),
  deliberate: `strike_step_ms` is the gap BETWEEN strikes and a stray value on a one-strike row must not become
  a delay the day anyone gives that branch a non-zero roll index.
- **One resolve broadcast; per-observer culling (4.24) is deliberately not implemented.** Sent NOW, before the
  first beat lands (it is the client's copy of the schedule), to everyone who can see the caster. Blizzard's
  footprint reaches at most `cast_range + area` = 14 tiles from the caster, inside any observer's tile-render
  radius, so there was nothing to cull for the only spell that existed.

## `resolve_spell_cast`: beat drawing modes (spells.md 4.42)

- **The mode is order-independent by construction.** `none` and `single_at_aim` skip the beat block ENTIRELY,
  the `beat_tiles` insert included: claiming a tile and then declining to draw it would make a later outcome
  on the same tile see a repeat and draw nothing, so a set's visual would depend on ordinal order (Energy Bolt
  survives only because its aimed outcome is ordinal 1). A tile drawn by ANY visible outcome is drawn. A
  `direct_only` outcome's skipped splash tiles do not claim `beat_tiles` either - a LATER `per_tile` outcome
  covering the ground still draws them; the mode narrows this outcome's own picture and reserves nothing.
- **THE DAMAGE DOES NOT FOLLOW THE PICTURE**: no `continue` after the beat block, so every in-bounds footprint
  tile still gets its application (caps, chance roll, occupancy graze). Collapsing the schedule with the beats
  would turn "damage you cannot see" into "no damage at all" - the one failure mode of this column that would
  look correct in a screenshot.
- **Mode 2 sits OUTSIDE the tile loop, and that is not cosmetic** (the Chill Wind / mode-0 report is spells.md
  4.42's, user 2026-09-06). The aim tile is not guaranteed to be IN the footprint (`area_around_caster`, or a
  corridor that stops short, both miss it), so a tile-loop `if (tile == aim)` would silently draw nothing for
  those shapes; taking the aim directly makes the mode mean the same for every `outcome_target`. It is
  single-strike only (an `else` of the volley branch).
- **The aim it draws at is the RESOLVED aim** - the same `aim_x/aim_y` the schedule is built from and
  `spell_cast_resolved` carries, after `retarget_each_tick` and the one-tile tolerance (4.56) - never recomputed,
  so picture and damage cannot disagree about where the spell landed. The client anchors aim-centred visuals to
  it and cannot infer it from the beats. Bounds-checked like a footprint tile: an off-map aim draws nothing
  rather than a beat the client would place at a clamped (0, y); an EMPTY in-bounds aim is no special case
  (anchor 0, the beat draws, the cast legitimately hurts no one).
- The aim beat is read BEFORE the emit because the two reasons an outcome may add no beat are different facts:
  the aim was already drawn by an earlier outcome (fine - still exactly one beat there) vs the beat cap turned
  it away (not fine - visual and damage now disagree).

## `resolve_spell_cast`: per-tile bookkeeping

- `tile_sources` is parallel to `tiles`: whose hit budget a tile spends and whether it is impact or splash. A
  multi-strike outcome's rolled strike points (4.48) are hoisted beside it, empty for single-strike outcomes.
- `tile_anchors` (tile -> entity id, 0 = nobody) feeds a beat's anchor when drawn, and `pending.anchored`
  (everyone the old instant-resolution could have struck) either way - never re-read once a beat lands, and
  never itself the occupant-damage record (that is the footprint sweep's alone), so a bystander on an
  undrawn `single_at_aim` tile is never falsely logged as walked-in/out (4.42).
- Every footprint tile is bounds-checked before becoming a beat or application - a footprint near a map edge
  legitimately runs off it.
- The three things a tile is worth (offset, anchor, direct/splash) are each written ONCE, since
  `single_at_aim` (4.42) needs all three for a tile that may not be in the footprint - the OFFSET must stay
  one expression, since it becomes both the beat's `offset_ms` and the application deadline (4.4a).
- The application is built for EVERY in-bounds tile, occupied or not: resolving an empty tile at t = 0 was the
  same as not scheduling it, but a tile empty now may hold a creature when its beat lands 800 ms later, standing
  under the ice the player can see falling on it. Duplicates are deliberate (a corridor's consecutive steps
  overlap, so an entity in it really is rolled more than once - `collect_line_tiles`). The strike identity is
  kept even on a LOCKED spell whose offsets flatten to 0 (the per-strike cap is about which projectile hit you,
  not when it arrived). Impact-vs-splash is settled at BUILD time, not at the beat: by then the footprint is
  flattened, sorted by offset and mixed with every other outcome's tiles.

## `resolve_spell_cast`: the debug resolution record

- Every `continue`/hit in the resolve loop used to be silent; the record now emits when the LAST beat lands
  (first moment all victims are known), summarising the sweep into counts and spelling out only victims
  (outcome, beat offset, tile share, damage/skip reason).
- Flags when a tile's ramped offset hit the u16 ceiling, and counts impact tiles - the one number proving a
  direct/splash split actually happened ("9 tiles, 9 direct" on radius-1 is the split silently not applying).
- Each field of the line answers a specific "why did that happen to me" report, which is why it is printed even
  when derivable. The strikes' landing list (count, scatter square, per-strike splash, damage box, tiles taken)
  is what makes "why did that hit me three times" answerable - without it the only explanation left is a bug in
  the caps. The damage box is printed although derived, since it is `max(scatter, splash)` and which of the two
  authored a reach two tiles out at scatter 0 is not obvious from either. A corridor prints BOTH tiles PUSHED
  and DISTINCT (PM, 2026-09-07): a count cannot describe a corridor (two columns widen it, unioned), and
  consecutive steps overlap - at Blizzard's geometry a radius-1 corridor pushes up to 98 tiles onto at most 30
  distinct ones, so a target on the spine is rolled six times; the ratio IS the overlap, the only thing in the
  shape that multiplies damage without appearing elsewhere, and only a corridor pays for the set. The
  direct/splash split prints on a DAMAGE outcome only (the one kind that reads the percentage; on a heal or a
  status it would advertise a control that does nothing), and is deliberately not called "splash" alone - the
  corridor and volley notes already spend that word on `spell_outcomes.radius`, a SIZE. The drawing mode is
  stated so "it did nothing" (tiles hurt, never drawn) and "it looks right now" (25 tiles, drew once) both
  answer from one line (4.42); `aim_note` carries the target resolution (4.56) so "why did that land a tile off
  my click" reads off it: named or not, moved or not, tolerance took the new tile / held the aim / range
  re-check refused.
- **Walk-outs are named** (the silent half of 4.4a): a walk-in announces itself with a note, a walk-out is the
  absence of one, so entities anchored at the resolve that no beat ever reached are listed rather than
  inferred from silence. The line is emitted once per cast as it retires, and also states whether the beat cap
  truncated the visual schedule (visual and damage would then describe different footprints).

## `resolve_spell_cast`: multi-strike rolls and the weighted pick-one

- Multi-strike (4.48): the N-strike scatter rolls HERE and only here, once per outcome per cast, sole source
  for both beats and applications. A single-strike outcome never enters this path (`strike_count` 1,
  `scatter_radius` 0 is every pre-existing row; the branch below is unchanged `collect_outcome_tiles`).
  Non-multi-strike = one strike, roll 0, filled by the collector itself; hit cap reads it as one throw.
- The weighted pick-one (`roll_group`/`roll_weight`) resolves ONE outcome once per cast, before tile
  collection (Create Food: Meat OR Bread, never both/neither). A LOSER IS NOT SCHEDULED at all, so the client
  never draws a visual for it. `roll_weight` 0 is legal ("never picked"); an all-zero group is caught loudly
  at boot, not silently at resolve.

## `apply_spell_beat`: per-victim gates and outcome resolvers

- **The caster is found FRESH, BY ID, for every beat - never held** (`advance_pending_casts`; indexed rather than
  ranged for the same reason: applying a beat kills, brands and saves, and an index survives a reallocation
  where a reference would not). `m_clients` is a vector and a disconnect erases from it, so a schedule that
  outlives its caster by up to a second would otherwise write through freed memory. DIED: the session is still
  here, the schedule runs on (ice already in the air does not stop because the thrower fell over). WARPED: the
  schedule carries its OWN map name, so beats land on the map they were cast on rather than following the
  caster. LEFT: abandoned - remaining beats are dropped rather than applied with a null session, because a null
  session cannot be judged for a murder and letting them land would turn "pull the plug mid-storm" into an
  unbranded player kill.
- **`step_occupancy` treats "settled" as the default**: a zero-length or already-elapsed step window is a settled
  entity, so nothing that fails to record a step (a spawn, a warp, a creature whose `step_interval` is still the
  unset sentinel) can leak a fractional occupancy into the common case. The server keeps its OWN step clock
  because `entity::move_progress()` is not maintained here (`entity.h:88`: the logical tile snaps on the step,
  the slide is render-only). The origin half of a straddle is guarded twice - on the clock (a settled entity
  contributes nothing to the tile it left) and on adjacency (a warp or a rejected-step snap-back cannot
  resurrect a tile the entity is no longer near). A creature's step is its GLIDE (`step_interval` long from the
  moment it started), not the whole move cadence, which includes the rest it takes once it has arrived. The
  p + (1 - p) == 1 property is spells.md 4.4b's.
- **Tile-level outcomes resolve ABOVE the occupant loop**, each for the half of "not about who is standing
  here" that applies: `create_item` on a tile (1999 Create Food, `Game.cpp:19282`: refuses unless the aimed tile
  is move-allowed, then `bSetItem(dX, dY)` - dropped at a distance whether or not anyone stands there) and
  `summon` work on an EMPTY tile, which the loop never runs for; `resurrect`'s subject is a CORPSE and
  `collect_tile_occupants` skips the dead on both sides, so it finds one through `dead_player_at`; Possession
  (#26, spells.md 4.50 item 29) is a remote pickup whose owner's own words make occupancy irrelevant ("This
  includes when another player is standing on said item"). `create_item` splits on its own `outcome_target`:
  caster / target_entity GRANTS into that bag (occupant loop), target_tile / an area PLACES on the ground.
  None of these rolls `chance_pct` - that roll is the original's PER-TARGET resistance check and is taken where
  a target exists to resist: a tile does not resist a summon, a corpse does not resist being raised (1999's
  resurrection has no `bCheckResistingMagicSuccess`, `Game.cpp:19965`), a rucksack does not resist (Possession's
  counterplay is the owner window and the caster's own bag space, both answered by `take_top_ground_item`).
  Scan is the outcome that DOES resist and lives in the switch. The audit label is built lazily inside each
  branch: this runs for every beat of every cast, and formatting a string only two rare kinds read would put an
  allocation on the hot path.
- **The 1999 walkable guard on a conjured item is kept, and it is NOT the aim rule** (2026-09-06: a spell may
  land on water or a wall): it is a rule about the ITEM, which must be reachable by someone who wants to pick it
  up. A conjured item has NO OWNER and therefore NO OWNER WINDOW - free for all from the moment it lands,
  because nobody lost it (an earlier comment said so while the call still stamped a protect deadline beside the
  empty owner; harmless, but not what the row allows - gamedata.db sets `owner_protect_until` exactly when
  there is an owner). Possession's caster is the taker whatever the target column says ("pulls it into THEIR
  inventory"); `outcome_target` still decides which TILES are reached (a radius would loot a square).
- **Conjured items, stolen items and summoned creatures are audited at `info`, like a shop purchase**: an item
  or a body entering the world out of nothing (or changing hands with neither party touching it) leaves no
  other trace, a duplication fault or a stopped cap would be invisible, and a theft nobody can reconstruct
  from the log is a support ticket with no evidence (`take_top_ground_item`'s own line says WHAT moved; the
  spell line says a spell moved it, and whose). The summon line names the tile the body LANDED on, not the aim
  (since 2026-09-08 the creature is placed near the SUMMONER - the placement ruling is `summon-mechanics.md`'s),
  or it would print a tile the creature is not standing on whenever the search went past the summoner's feet.
- **A resurrect that finds no body on its tile is a NOTE in the record, not a notice**: every gate has already
  passed and mana is spent, so a refusal arriving after the wind-up reads as a bug, not a rule (same reasoning
  as `place_ground_field`'s zero-cell placement, `ground_fields.md` 9, and the summon's boxed-in race).
- Graze (spells.md 4.4b) scales an outcome's MAGNITUDE only, rounded to nearest, NO FLOOR - a beat catching
  5% of a target can legitimately deal 0; a floor would reintroduce the all-or-nothing edge occupancy exists
  to remove. A restore or item grant is NOT a graze: a state change, not a quantity, so it pays in FULL. Full
  payout lands on the entity's LOGICAL tile only (`entity.h:88`; the render-only slide is not the logical
  position), so a straddling target is paid exactly once.
- Ground-aimed spells run permission PER VICTIM inside `apply_spell_beat` (spells.md 4.58), via the same
  `attack_permission_of` melee uses, so a cursor and a cast never disagree; a friendly caught in a splash is
  skipped. The ATTACKER side is a snapshot taken when the cast fired - a beat that brands the caster a
  criminal must not change who later beats may hit. `needs_force` is skipped per the safe mode the cast was
  RELEASED under, ORed with the spell's `can_target_friendly` (seeded 1 on all 34 rows by migration 0082);
  `forbidden` is unaffected by safe mode. The per-victim skip records the permission VALUE - `forbidden`
  (immune/invulnerable) and `needs_force` (safe mode protecting a non-hostile) are different bugs and used to
  be indistinguishable in the log.
- The per-target resist roll reads `spell_outcomes.chance_pct` (DATA), not a resist formula - there is no
  magic-resist stat, and inventing one would invent a mechanic. A failed roll is RESISTED (zero, not reduced)
  and is still announced.
- A cosmetic outcome (`outcome_kind::none`, e.g. Celebrating Light, spells.md 4.50 item 4) has its OWN switch
  case, not default - default means "no resolver yet", a lie for a firework that applies nothing by design;
  its beat was already emitted at schedule time. `apply_spell_beat`'s default handles exactly two things,
  neither "not built yet": `satiate_hunger` (item-only, validator refuses it on a spell; kept so item/spell
  enums stay number-identical) and an unknown code (world.db newer than the binary, also dropped by the
  validator).
- `resolve_damage_outcome` applies four multiplicative stages in fixed order: caster output scale
  (`damage_modifier_factor`, Berserk, spells.md 4.50 item 18) -> splash pct -> graze -> victim protection.
  Output scale first because it is about the roll, not where it landed. An impact tile skips splash
  arithmetic. Splash scales THIS application's own roll, never re-rolled. Berserk's row keys on "physical",
  which no spell declares (the loader refuses one that would). Magic mitigation did not exist before the aura
  wave (spells.md 4.39, design origin `plans/partial/spells.md` ~1477; file only the delta): roll -> graze ->
  `apply_health_delta` with no reduction, not even armour (worn armour deliberately does NOT reduce spell
  damage). Rounded to nearest, NO FLOOR (unlike melee's floor-at-1) - world.db 0078 inverted which end of
  `magic_protection_pct` means immunity, and a floor of 1 would leak damage through 100, the one value that
  must mean total immunity. The victim's protection walk asks the SAME aspect set (world.db 0112) as the
  caster's output-scale walk; the variable keeps the name `magic_scale` across the log line, `announce_immune`'s
  contract and the field tick's mirror (`ground-field-mechanics.md`) so the four readings are not mistaken for
  different quantities.
- Experience belongs to the PAYLOAD application, not the spell - 1999 paid only the aimed roll. A splash
  outcome passes the caster's id but NO live session (retaliation/aggro work; a kill pays no experience).
  Since sql migration 0084 collapsed nine direct+splash row pairs into one row, the paying question is asked
  per APPLICATION (`takes_full_payload()`), or every splashed tile would inherit the paying flag (sql agent,
  2026-09-07). The pool is read BEFORE the blow so the record states the delta applied, not the roll - a
  clamp at 0 and an overkill look identical from the roll. Reading back after is safe: `kill_*` only mark
  dead, never erase. A player victim's damage source always carries the caster's live session, whatever the
  outcome kind - it records PvP aggression and lets `judge_player_kill` brand a murder; a splash kill is
  still judged.
- The damage log line names direct/splash and the cut, printing the roll before and after - the old line read
  "rolled 8 grazed 8 paid 8" whether impact or two tiles off, which is why nobody saw a spell's splash was not
  applying at all. The output-scale segment prints only when `damage_modifier_factor != 1.0`, so the line stays
  byte-identical until a Berserk row lands. Zero damage logs as one of three distinct outcomes: resisted
  (failed chance), immune (scaled to nothing), landed 0 (e.g. a 5% graze of a small roll). Direct-vs-splash
  rides `spell_hit` as its own flag (from the application, not re-derived from the amount) so the client can
  draw a splash number beside the centre column in a smaller font (user, 2026-09-07) - two half hits and one
  direct hit can produce identical numbers. `pending_cast::announced_immune` is set on the DAMAGE ordinal (the
  first to speak for a victim), so its status rider does not repeat "immune" - regardless of authored order.
- `resolve_heal_outcome` announces what was ACTUALLY restored, not the roll - `apply_health_delta` clamps at
  `max_hp`, so a heal rolled 34 on a full target drew a green "+34" that changed nothing (user, 2026-09-06). It
  still sends at 0; the client draws nothing for 0. A heal's splash flag stays 0 - `splash_damage_pct` falloff
  is scoped to damage only, so an area heal is never quietly weakened at its edge.
- The occupant sweep relies on a stable sort by ordinal per tile so a corpse takes no further status - damage
  on ordinal 1 killing, a freeze on ordinal 2 must not leave a frozen corpse.
- `resolve_apply_status_outcome` consults the SAME magic-protection remainder the damage case computes (its
  own call - a status-only outcome set has no damage row to borrow); what a full or partial ward does to a
  rider is `status-effect-mechanics.md`'s `protection_blocks_status` rule (the concrete Absolute Magic
  Protection incident behind it is filed there). Every `apply_status` skip states the remainder or reason - a
  status ending with nothing in the log is a recurring bug shape on this project - and logs WHICH refusal:
  exclusive slot (4.46, one ward at a time) vs warded target used to share one string. An exclusive-slot
  refusal HERE (not at the arm-time gate) means the arm gate was bypassed - a second occupant arriving, or
  someone warded mid-wind-up.
- `resolve_remove_status_outcome` did not read `chance_pct` until 2026-09-08 - a 50% Cancellation would have
  dispelled every time. Fourth occurrence of the pattern (authored-but-unread column) after `roll_group`,
  `speed_scale_pct` and `castable_in_no_damage_zone`. Inert today: all 16 seeded `remove_status` rows carry
  100.
- MP/SP restores and drains never report through `spell_hit` (frozen packet, spells.md 4.32, no pool
  selector) - a negative amount there means only a green HP heal. MP/SP are OWNER-PRIVATE (`vitals_update`
  only), so a broadcast would leak them. The player still sees their bar move; a floating "+N SP" needs a pool
  byte on `spell_hit` - proposed, not taken one-sidedly (same for drain). Stamina Drain (#11, spells.md 4.50
  item 5, user: "literally opposite of Stamina Recovery") is `restore_pool` with the sign flipped - reusing
  `apply_pool_delta`. Unlike a restore it GRAZES (harm, 4.4b) and falls off into SPLASH; it spends no hit-cap
  budget. A `drain_pool` outcome targeting hp is dropped by the boot validator - draining hp IS damage, which
  has its own path (mitigation, PvP brand, the kill).
- **Gate 8b's bag-room check (see the release gates above) sums quantities across a cast's caster-targeted
  grants; a caster-targeted item grant that still finds a full bag at RESOLUTION refuses the whole grant -
  all or nothing, matching the shop-buy and pickup paths' `inventory_full`.** A PARTIAL grant would charge
  full mana for an arbitrary fraction; SPILLING to the ground would overrule the caster-vs-tile target
  distinction the spell already made. This is the second check for the rule Gate 8b enforces early - it
  catches an ally-targeted grant and a bag that filled during the wind-up, the two cases the release gate
  cannot honestly judge; currency stays exempt from the cap, as on the pickup path.
- **Armor Break (#66, spells.md 4.50 item 31) reuses `magnitude`/`quantity` as PERCENT OF MAXIMUM durability
  and item count, not new columns** - magnitude is read against max, never remaining, which is what makes the
  user's own arithmetic true (spells.md 4.50 item 31: "25% total per item durability on 3 random items... so 4
  strikes of this can potentially strip an item off of the player"): off max, 25% four times empties a piece
  exactly on the fourth hit; off remaining, four bites leave 32% and never zero it. Unequip-on-break stays
  `wear_item`'s job (`item-data-model.md`'s auto-unequip rule); this resolver only spends durability through
  that path. A durability-outcome spell wears EVERY equipped item type, not armor/clothing alone -
  `apply_armor_wear`'s armor-only filter (`item-data-model.md`) exists because a melee blow lands on armor; a
  spell whose own spec says "an attack on players equipped items" has no reason to spare a worn weapon or
  shield. The floor-at-1 and never-grazed rules for this outcome are `item-data-model.md`'s.

## the cast-range floor and the magnitude formula (filed 2026-09-30, HB-0168 wave 3)

_From the comments cut out of `shared/game/spell.h` and `spell_magnitude.h`._

- **A spell reaches at least as far as the player can see, and that is one rule, not 65 rows.** It is
  `spell_view_range_tiles`, applied as a FLOOR (`max(loaded, floor)`), never an override, so
  `spells.cast_range_tiles` stays meaningful for a spell deliberately SHORTER than the view (a touch spell, a
  self-cast). **Why 13:** at the 4:3 baseline (640x480 logical, 32 px tiles) the view is 20x15 tiles, the farthest
  visible tile is Chebyshev 10 across and the corner about 12.2; the client's own render radius records the
  farthest corner at about 12.7, so 13 covers the visible area with a little margin.
- **Known and deliberately not solved: "what you can see" depends on the resolution.** `renderer::ui_width()`
  widens with the window aspect, so a 21:9 window sees further than 4:3 and the server cannot know the client's
  window. The rule can only be honoured against the 4:3 baseline as ONE fixed server number; anything per-client
  would let window size buy range.
- **Applied in two places that MUST agree**: the catalog loader (`spell_service`, whose value the cast gate
  enforces) and the spell cache projection (`cache_service`, which is what the client's book and ground preview
  draw). Flooring only one reproduces the divergence a live mana edit produced on 2026-09-06, the book promising
  one number while the gate enforces another.
- **`behaviour` is read at one decision point** (the cast gate's "is it the `unimplemented` value" refusal; the
  loader only logs it) and nothing dispatches on it. That is why most of the catalogue is `spell_behaviour`
  "no bespoke geometry": the outcome set is applied at the aim point and each outcome row's own target and radius
  decide its tiles. A spell needing a walk the outcome targets cannot express (the 1999 line walk) takes its own
  value, as `ice_linear` does.
- **The formula's order is why the bonus is its own column.** `scaled_magnitude` evaluates in exactly the order the
  server's roll always did, so a double that rounds one way in the roll cannot round the other way in a tooltip;
  it is seeded to reproduce the 1999 MAG/3.3 percent exactly, so no 1999 constant is read at runtime.
- **The band helpers.** `scaled_band` (what a reader with this stat gets from one roll) gives the two ends scaled:
  the formula never falls as the roll rises (a non-negative rate multiplies by at least 1), so the ends of the roll
  are the ends of the payout and every roll between lands inside them. `status_tick_range` is what ONE tick of a
  periodic status can take: the magnitude is rolled and scaled ONCE when the status lands and every tick then rolls
  [`status_tick_roll_min`, magnitude], so the ceiling is the band's scaled top and the bottom is the tick floor.
  It is {0, 0} when nothing ticks, in both ways that happens (a row with no `magnitude_max` lands with magnitude 0,
  both resolvers gating on it; a magnitude that scales to 0 is skipped by the sweep). **Periodicity is not in the
  band**: a band for a status that never ticks is zeroed by whoever builds it (`cache_service`), because the
  function cannot see a tick interval. Wire and tooltip meaning: `decisions/wire-protocol.md` sect. 4.

## wind-up is uniform - user rule, 2026-10-08

"The windup is the same for all spells, and the cast/windup art is the same for all spells - so going forward make
sure that is your understanding" (user, 2026-10-08). A new spell's spec never lists wind-up time or cast art as a
choice; only its own effect, stats and outcome differ. A spell row's cast time column matches every other spell's.
