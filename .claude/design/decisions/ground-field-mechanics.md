# ground field mechanics: placement, per-cell gates, and ticking

_Part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`.
This file is an IMPLEMENTATION companion to `.claude/design/plans/completed/ground_fields.md` (which records the design
plan and is numbered 1-9 - a citation like "ground_fields.md 6c" points there). `spell-resolution-mechanics.md`
keeps the hashable-key packers (`same_field_slot`, `pack_field_hit_key`, `perpendicular_of`) in its own
geometry section since they sit beside the cast-time geometry code; this file covers everything else a placed
field does on its own: the per-cell placement gates, its identity and ownership across sessions, its tick
timing, and how a tick resolves damage/status/restore/drain outcomes against whoever stands on it._

_Moved verbatim (condensed) from `world_runtime.cpp` comments by the 2026-09-28 short-comments sweep (server
batch G3); the code keeps a one-line summary._

_KEPT WHOLE at ~12 KB. One pipeline, read in order - place, gate, tick, reap - and the tick-resolution section
is meaningless without the identity/ownership rules above it (a field's caster, damage type set, and aspect
snapshot are read by every outcome kind the tick resolves). A reader comes here for "how does a placed field
behave", not one constant in isolation._

## the third self-test: `self_test_ground_field_rules`

_CORRECTED 2026-09-28 (server batch G4): the anonymous-namespace pins are gone - `pack_field_hit_key` and
`same_field_slot` are now defined in `world_runtime.h` and this test lives in `world_runtime_self_test.cpp`; the
assertions below are unchanged._

`spell-resolution-mechanics.md`'s "self-tests pinned in this file" section says `world_runtime.cpp` keeps
"exactly three self-tests" that could not be promoted out of the translation unit, but names only two
(`self_test_aim_tolerance`, `self_test_line_splash_footprint`). This is the third, pinning `same_field_slot`
and `pack_field_hit_key` (both private to the translation unit, same reason the other two stay).

It asserts: a non-square rect (width and height are separate columns; a 5x1 wall-shaped rect is not a 1x5
one); rect sizes pinned at both 3 and 5 tiles so an off-by-one in centring cannot pass by luck at one value;
an even-width rect's extra cell centres on the POSITIVE side (the one arbitrary choice in the geometry,
pinned so it cannot be re-decided the other way); `field_height` unread on a wall (a wall is a line; authored
1 on Fire Wall so nobody wonders); shape 0 lays nothing, a second gate after the boot validator already
drops a shapeless `place_field` row; the 64-cell clamp must FIRE and SAY it fired (a field quietly two-thirds
its authored size looks identical to one authored that size); and the headline check - **a placed field
burns its own caster even under safe attack mode** (user rule, 2026-09-07), with three more assertions that
safe attack still governs everyone else. Deleting the caster branch as a "simplification" does not restore
old behaviour - it restores the exemption by another road, since a player is same-faction with themselves and
`attack_permission_of` hands back `needs_force`, which safe attack then refuses.

## placement: rect geometry, per-cell gates, and identity

- **`collect_field_cell_offsets`'s two arbitrary geometry calls are stated once so neither is re-decided
  elsewhere**: an even `field_width`/`field_height` cannot centre exactly, so the extra cell goes on the
  POSITIVE side (width 5 -> -2..+2, width 4 -> -1..+2), also stated in `spell_service.h`'s column comment.
  The `max_field_cells` clamp (ground_fields.md 9) bounds the OFFSET LIST, not the authored width/height, and
  TRUNCATES the shape rather than scaling it evenly - a truncated shape reads as truncated, a silently scaled
  one would look authored.
- **One `place_field` row is enough to make a whole outcome set a "field spell" for Gate 7b's safe-mode
  check** (`spell-resolution-mechanics.md` Gate 7b) - a set may pair `place_field` with ordinary damage
  (burns on impact and leaves fire behind), and it is still refused under safe attack mode, because the gate
  objects to the hazard left on the ground, not the rest of the set.
- **`place_ground_field` copies the outcome-set payload, never keeps a pointer to it** - the boot validator
  already proved the set exists and every row is legal for a field, so a null payload here can only mean the
  catalog was force-pushed out from under it between that check and this cast. That is exactly the case
  `pending_cast`'s own spell copy exists for, one level up and about a second long; a field lives thirty times
  longer.
- **A no-damage-zone cell is refused outright at placement, never placed inert.** Placing it and letting
  every tick resolve to nothing would put a visibly burning wall across a town gate that hurts nobody - a
  picture that lies in the opposite direction from the hazard it depicts.
- **`ground_field` keeps the caster's DURABLE identity separately from their per-session object id** - the
  object id is minted per world-enter and is what the wire and damage credit use; the durable identity is
  what the tick recognises the caster by, so a relog does not hand a player a pass through their own fire.
- **`ground_field` snapshots its damage TYPE SET beside `element`, not the same thing (world.db 0112)** -
  `element` is the five-code DISPLAY value that picks the damage number's colour, a lossy projection of the
  type set; the type set itself is what a standing entity's wards judge against.
- **Fields and cells have two more id ranges, separate from each other and from every other range (ground_fields.md 3;
  server batch G4, 2026-09-28).** Both numbers ride the wire and are looked up against ids minted elsewhere, so an
  overlap would make one object answer to another's name. A field and a cell are different lookups
  (`field_id` groups, `field_cell_id` addresses), and one shared range would turn "is 0x40000012 a field or a
  cell" into something the code must remember instead of see. Neither is persisted or seeded from a database:
  each allocator simply restarts at its base every boot.
- **`known_field_cell_ids` is cleared in `perform_warp`, and `known_ground_item_ids` is NOT - do not copy that
  omission.** For items it self-heals: `stream_ground_items` reconciles against what is in range, so a stale id
  from the old map is just "no longer in range" and costs one extra vanish. A field cell is worse to leave
  stale, because its vanish carries a REASON: the stale id would eventually be reported to the client as
  `expired` and play a death animation for a fire on a map the player has already left.

## ticking: timing and reap order

- **A field cell's first tick is seeded one full interval after placement, never at `now`** - ticking the
  instant a field lands would make walking THROUGH it cost a hit the moment a foot crosses the first cell and
  another on the very next step, not what a one-second cadence is meant to mean.
- **`tick_ground_fields`'s reap runs as a SEPARATE pass, after the tick loop, not before or folded in** - a
  cell cannot be half-processed; a cell whose tick and expiry land in the same sweep still gets its last
  tick, while a cell already past expiry when the sweep starts gets none (the reap removes it; ticking then
  reaping later would let a cell damage from beyond its own life).
- **The field sweep runs AFTER `tick_status_effects`, and the order is load-bearing (ground_fields.md 4; server
  batch G3, 2026-09-28).** It is a second sweep, not a branch in the first: a field walks HAZARD CELLS and asks
  who stands on them, the status sweep walks ENTITIES THAT CARRY A STATUS (free while nothing is afflicted), and
  folding them would destroy that property. Three reasons, in order of weight: (1) EXPIRY BEFORE DAMAGE - a
  ward that expires this iteration is gone before a field tick reads the victim's protections, so a status can
  never blunt a hit it no longer covers (fields-first would give every expiring ward one free extra tick);
  (2) THE POISON RULE - a Poison Cloud applying poison must not also tick that poison in the same window. Today
  `apply_status` seeds `next_tick_at` at `now + interval`, so both orders happen to agree, but that is a property
  of ONE line; the day a status seeds its first tick at `now` (an instant-damage poison), fields-first would
  double it, and ordering it here does not depend on that line; (3) RE-ENTRANCY - a field tick that kills runs
  `kill_player` / `kill_creature`, which SHED the victim's status vector, so the status sweep must never be
  walking a vector a field is about to shed. It sits on the 20 Hz sim tick rather than the 2 ms poll because a
  field's cadence is a full second (`spell_outcomes.tick_ms`): 50 ms of sampling jitter is 5% of one interval and
  invisible, unlike a beat, where 50 ms is a visible hitch between animation and damage.

## tick resolution: what a field's tick does to an occupant

- **`field_tick_may_strike`: the caster standing in their own field is always struck, unconditionally** - no
  `can_target_self`, no safe-attack check, no permission verdict, because a placed field is a thing on the
  map, not an attack its caster is making. Removing that branch would NOT restore old behaviour: it would hand
  the caster to the permission gate, which exempts them again via `needs_force` against their own identity. A
  non-offensive field asks nobody and reaches whoever stands on it, exactly as the beat resolver treats a
  non-offensive cast; everybody else is still judged by safe attack from the release-time snapshot, unchanged
  - only the caster's own case stopped going through that gate. `spell.can_target_self` is accordingly not one
  of `ground_field`'s three snapshots - it has no reader here.
- **A field's tick ignores safe attack mode (user rule, 2026-09-07) - the FIRST damage source to do so**,
  because safe attack is a property of an attack the player is making, and a placed field is no longer that
  player's action, it is scenery. The caster is recognised by character id, not object id: an object id is
  re-minted per world-enter, so keying on it would let a caster relog into a new id and walk their own field
  unharmed as an "ordinary bystander" - the twin of the disconnect exploit `ground_field` already refuses.
- **Every outcome kind but damage/apply_status/remove_status/restore_pool/drain_pool is refused as a field
  payload at boot**: `create_item` and `place_field` always were; summon/resurrect/scan_vitals/teleport joined
  once their resolvers were built. Reaching this branch means a world.db newer than this binary, or
  `satiate_hunger` (never legal on any field). Logged at debug, not warning, since a field would otherwise say
  it 30 times over its life.
- **A cell tick logs one line only when it actually did something** - a silent tick writes nothing, which is
  what keeps a 25-cell Cloud Kill burning over empty ground off the log entirely.
- **Field damage carries splash falloff and magic mitigation exactly as a beat does, but drops the caster's
  live output scale entirely (spells.md 4.50 item 18)** - a field holds a SNAPSHOT of the stats it was placed
  with (`field.caster_stats`), since the caster may since have logged out, died, or left the map; reading a
  live factor would mean a wall that burns harder because its author re-buffed elsewhere. A field wanting to
  carry a placer's boon needs its own snapshot column, not a live lookup.
- **A field's aspect-closure snapshot (world.db 0112) is read off the field itself, not the catalog** - the
  placing spell may have been rebuilt or deleted since the wall was laid. A rider is judged by that SAME
  snapshot set exactly as the field's damage is, or the gate reopens on one ordinal and not the other. A
  reseed can move the catalog's spell id out from under a field that is still burning, which is the same
  hazard `field_status_source` (below) is written to survive: `spell_id` is read from the field's own
  snapshot, never re-read from the catalog.
- **Since the caster's SESSION carries the PvP judgement, a field whose caster has logged out kills
  unbranded** - branding an absent player would need a write to their stored character record, a schema
  question flagged as a finding rather than papered over. The same rule holds identically for a harmful
  status application as it does for the damage row beside it - same judgement, same session lookup.
  `field_status_source` names the field's caster, the field, and the cast that placed it, so every tick the
  caster's client draws as their own damage, walkable back to the cast (spells.md 4.74's chain of command,
  `status-effect-mechanics.md`) - none of this needs the caster's live session.
- **An immune field tick tells the client nothing (user, 2026-09-08).** A cast says "immune" once; a field
  would say it 30 times a second - the user stood in a Cloud Kill under Absolute Magic Protection getting the
  label every second: "I would say we don't need to see immune for this", and "the status applies the damage
  not the cloud" (Cloud Kill's direct tick rolls 2-13 while its poison does far more). Scoped to immunity
  only, not amount-0: a RESIST still announces, since a resist is luck that varies tick to tick with no
  continuous indicator elsewhere. The log is untouched; only the client goes quiet. Refused status
  applications on a field are likewise recorded but silent on the wire (user, 2026-09-08: "It is also
  duplicated messages. I assume one for the application and the poison damage"). Not deduped against the
  damage ordinal, unlike the cast path, because a status-only field is legal and would then be the only thing
  narrating - a field narrates none of its refusals; the ward shows on the status bar instead. At a ward
  remainder of exactly zero, the tick did nothing to this victim at all, so it leaves no rider - a partial
  ward, by contrast, leaves the rider completely alone (no such thing as half-poisoned).
- **A rider naming a status_effect_id the catalog does not carry used to vanish silently** (spotted while
  closing the immunity gap, 2026-09-08) - now said out loud, though unreachable today since `spell_service`'s
  load pass drops any outcome naming an unknown status_effect_id. The beat resolver already said it; this
  closes the one blind spot.
- **A corpse takes no status. The ordinal makes it reachable**: a Fire Wall's damage is ordinal 1, its burn
  ordinal 2 (world.db 0113), so damage that kills leaves no burning corpse - same rule as the beat resolver's.
  Since 0113 a Poison Cloud's venom is its only row, so this is the fire fields' rule now, not the clouds'.
- **`resolve_field_remove_status_outcome` did not read `chance_pct` until 2026-09-08 - a 50% Cancellation
  field would have dispelled every time.** Fourth occurrence of the pattern (authored-but-unread column)
  after `roll_group`, `speed_scale_pct` and `castable_in_no_damage_zone` - closed the same day on both the
  cast and field paths, because a rule holding for a cast and not a field is worse than holding for neither;
  the symptom would only ever read as "dispel is unreliable inside clouds". Inert today: all 16 seeded
  `remove_status` rows carry 100.
- **Field drain mirrors field restore (spells.md 4.50 item 5)**: `apply_pool_delta` is signed, so a drain is
  just a restore with the sign flipped, no second path. No splash term and no graze, unlike the cast path's
  drain - a field cell is not an impact point with falloff, every cell is the same hazard, and a tick asks who
  stands here now rather than resolving a moving footprint. Draining hp on a field is unreachable - the boot
  validator drops a `drain_pool` row on hp, since draining hp is damage and damage has its own path. Stated so
  this switch never becomes the place someone adds a second one.

## the blocked-tile predicate is `is_passable`, not `is_walkable`

The gate uses `is_passable` (movement's own predicate, refusing blocked AND water). `is_walkable` taken
literally put fire on water (a cell nothing can ever step onto) - the exact "hazard nobody can reach" fault the
gate exists to prevent. `plans/completed/ground_fields.md` section 9 named `is_walkable` until 2026-09-28; corrected.

## `place_field` is a kind, not a flag (filed 2026-09-30, HB-0168 wave 3)

It is the only outcome that places something with a LIFETIME, which is why it is an outcome kind and not a flag on
`damage`: the row carries a SHAPE (`field_shape` / `field_width` / `field_height`), a LIFETIME and a CADENCE (its own
`duration_ms` / `tick_ms`) and a REFERENCE to the outcome set applied at each cell on each tick
(`field_outcome_set_id`). None of those mean anything on any other kind, and every one is inert while `field_shape` is
0, which is what every row written before migration `0093` carries. (From `shared/game/spell.h`.)
