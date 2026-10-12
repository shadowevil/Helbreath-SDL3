# summon mechanics: lifecycle, follow/leash, inheritance, placement (server batch G2, 2026-09-28)

_Split out of `.claude/design/decisions/creatures-and-npcs.md` to keep lookups cheap; this is still part of the
decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`. The
canonical combat plan is `.claude/design/combat_design.md`; the TUNABLE dials this mechanism reads
(`summon_max_per_caster`, `summons.lifetime_minutes`, `summon_placement_radius_tiles`,
`summon_follow_distance_tiles`, `summon_leash_tiles`, `summon_retarget_delay_ms`,
`summon_defends_summoner`) and their rulings are in `server-tuning.md`; the assertion that a summon
never spawns on its own summoner's tile is `world-self-test.md`._

**Superseded 2026-10-08 (HB-0412, user: "logging out should clear summons. They should look like they died"):** a
summoner's logout or disconnect now lays every summon dead on the spot (`dismiss_summons_of`, despawn reason
`summon_owner_left`; not a kill - no death spell, experience, loot or kill hooks). Nothing survives a relog, so the
relog re-adoption and "holds across a relog" text below (lines on the relog exploit, re-adoption and a relogged caster
commanding pets) describes retired behaviour; ownership stays keyed on the character id for the per-caster cap.
Summons also last `summons.lifetime_minutes` and are dismissed past twice the streaming radius or on another map.

_Moved verbatim (condensed) from `world_runtime.cpp` comments by the 2026-09-28 short-comments sweep; the
code keeps a one-line summary. This file is the implementation-level "why" behind Summon Creature (#31,
spells.md 4.50 item 7) that the tuning-value and self-test docs above do not carry._

_KEPT WHOLE at ~15 KB: a summon's lifecycle is one state machine read top-to-bottom (count/ownership ->
follow/leash -> who it may fight -> engaging a target -> where it is placed), each section only decidable
given the one before it - "why does the summon ignore this target" needs the inheritance rules AND the
engagement gate together._

## count and ownership

- **A dead summon does not count against its caster's cap** - the same reading `respawn_creatures` uses
  for a spawn's own cap: a corpse awaiting the reaper is not a creature standing in the world. A character
  id of 0 owns nothing (`npc::summoner_character_id`'s "not a summon" sentinel), so counting it would
  answer "every ordinary creature in the world" for a caller that lost its id.
- **Ownership is the CHARACTER id, never the object id, and the full "why" (the relog exploit, the
  `ground_field` precedent) is `server-tuning.md`'s** ("summoner_character_id, why character id not object
  id"). Every mechanic in this file that reads ownership - the cap, the follow/leash state machine, target
  inheritance - reads it through that one field for exactly that reason.
- **The summon carries the CASTER'S faction, which is 1999's own rule** (Game.cpp:19271 passes `m_cSide`
  into `bCreateNewNpc`) - a creature spawned with its TEMPLATE's faction is hostile to everyone, so the
  first thing an Orc summoned by an Aresden mage would do is attack the mage. Faction is NOT ownership: it
  only says who the summon will not attack. Ownership is the character-id link above, and the two stay
  separate because faction is a property every relationship test already reads, while ownership is a link
  only the pet rules read.

## follow, heel, and the leash

- **A summon with no owner on this map, on this world, is answered FIRST, ahead of any distance test** -
  a gap measured against somebody who is not there is not a small gap, it is not a gap at all. The caller
  turns this into "stop being a pet" (`decide_npc`), which is REVERSIBLE: a summoner who logs back in
  inside the summon's lifetime is recognised again, because the link is a character id.
- **"At the heel distance" is coded inclusive (`<=`, not `<`)** so a summon standing exactly at the
  configured distance reads as arrived rather than one that keeps closing to stand underfoot; the value
  itself and its 1999 citation are `server-tuning.md`'s ("summon_follow_distance_tiles").
- **The follow path drops its own tail.** The path is planned to the owner's OWN tile - which is occupied,
  since the pathfinder reads terrain, not bodies - so walking it in full would end with the summon trying to
  step onto its owner, being refused by the one-body-per-tile rule, and standing there looking like it lost
  interest. Dropping the last `follow_distance` steps stops it short by that many tiles; a negative distance
  is refused twice over (once by the config parser, once by this clamp), since "keep MORE steps than were
  planned" would walk the summon past its owner.
- **An absent owner never leashes.** The orphan rule has already turned the creature back into an ordinary
  one by the time the leash question is asked, so answering "leashed" here too would have two rules acting
  on the same tick with different anchors - the summon would break off a fight it is entitled to finish, for
  a reason that no longer applies.
- **A chase is dropped for the FIRST reason that fits, and the order is the rule**, not a style choice:
  gone (dead, logged out, or crossed a map boundary) is checked before either leash, because every other
  reason is a statement about a target that is STILL THERE - asking them of a target that has vanished would
  print a confident cause with no basis. Concealment is checked before the two leashes, because it is the
  only one of the three the target CHOSE: a player casting Invisibility while being run down the edge of a
  leash is escaping BY the spell, and crediting the leash for it would hide the very thing spells.md 4.67
  exists to make visible.

- **The owner is re-resolved EVERY decision tick, never cached** (user, 2026-09-08), because all three things
  that break a pet's link are invisible from the creature's side: the owner logs out, relogs (a NEW object id -
  which is why the link is a character id and the lookup can still find them), or warps to another map. A summon
  cannot follow across a map boundary (no cross-map pathing; teleporting a creature after its owner would be a
  whole mechanism), so an owner on another map counts as ABSENT, same as a logout. Cost: one `m_clients` walk
  per SUMMON per half second, nothing for an ordinary creature (`is_summon()` is a compare against 0).
- **An orphaned summon becomes an ORDINARY creature of the caster's faction, re-anchored where it stands, and
  lives out its own `expires_at_seconds`** - 1999's answer too (`ReleaseFollowMode` puts a follower back to
  `DEF_MOVETYPE_RANDOMWAYPOINT`, `Game.cpp:21112`, rather than deleting it). Re-seating `spawn_x/spawn_y` is the
  whole change: leaving it on the conjure tile would send it walking back across the map to a spot that means
  nothing. It never turns on anyone (faction untouched: a stray, never a monster) and it is reversible - a
  summoner who relogs or walks back inside the lifetime is re-adopted and put straight back to heel, which is
  the only behaviour that makes a character-id link worth having over an object-id one. ONLY a heeling summon
  is re-anchored: one orphaned MID-CHASE is left to finish - the chase-drop already falls back to the ordinary
  spawn-anchored leash once the owner is gone, and re-seating the anchor under a live chase would move the
  very thing the chase is measured against, so the leash would never fire.
- **A heeling summon keeps ACQUIRING on the ordinary terms** (nearest thing it is hostile to; passive
  creatures never start a chase): a KEEP, not an addition - before `follow` existed a summon sat in `wander`
  and hunted whatever its template aggression and its owner's faction made hostile, and moving it into `follow`
  while the gate read `wander` alone would have silently removed that (a pet standing beside its owner ignoring
  the enemy walking past). Inheritance ADDS to a summon's judgement, it does not replace it.
- **A summon never ACQUIRES its own summoner, and the faction alone does not cover it**: rule 3 of
  `compute_relationship` reads a CRIMINAL player as an enemy to a same-faction creature ("criminals are open"),
  so a branded caster's own pet would hunt them the moment it was conjured. Keyed on character id, so it
  holds across a relog.
- **Invisibility (#32, spells.md 4.67) hides from creatures too** ("enemy players OR ENTITIES"): a creature
  asks the same `concealed_from_viewer` question a player's streamer does, at ACQUISITION and at the CHASE-DROP -
  one definition, so pursuit and acquisition can never disagree about a pair. The chase-drop is a FIFTH drop
  reason routed THROUGH the existing exit, not beside it: a monster wanders on where it stands (it walked home
  until 2026-10-01, HB-0265), a pet heels, the path clears
  and `target_valid` is retracted (so the planner does not re-path at a vanished target) - behaviour a second
  exit would have to copy and keep in step forever. It is NOT in `nearest_player`, which is also the DORMANCY
  test: an invisible player would put the world to sleep around them and freeze every creature they walked
  past, a far louder tell than the one the spell removes. A concealed CREATURE is asked the same question
  (nothing seeds one, but a summon carrying Invisibility one content edit from now must break pursuit exactly
  as its caster does, not be the one body the rule skips). Invisibility IS a combat escape (user, twice:
  spells.md 4.67); `breaks_on_attack`/`breaks_on_cast` keep it honest (you cannot fight from inside it - a swing
  or a wind-up makes you visible and the gate re-acquires you). IF IT PROVES TOO STRONG the dial is the mana or
  a re-cast cooldown, NEVER re-attaching the chase - ruled on twice, recorded so nobody re-derives the
  overturned argument. A once-per-drop evidence line exists (only while someone is concealed) because
  concealment is the one drop a player deliberately causes and the creature "just turns around": without it a
  regression reads as "the AI got bored".

## target inheritance (`summon_inherit_verdict`)

- **Whose summon is this?**, asked first, keyed on the CHARACTER (a relogged caster still commands pets
  conjured before the relog). 0 on either side means "no character" and matches nobody - an ordinary
  creature must never inherit anything.
- **Never turn on your own summoner.** Reachable in play, not theoretical: a player standing in their own
  fire field is reported by the damage funnel as both source and victim, so without this the defensive half
  of the rule (see `combat-resolution-rationale.md`) would set every one of their summons on them.
- **Never turn on a littermate.** The offensive half fires whenever the owner harms something, and an
  owner's own splash or field catches their OTHER summons - without this a caster's three pets would end up
  fighting each other while whatever actually hit them walked away.
- **The defensive half's own switch is checked before the retarget floor**, so turning the dial off
  (`combat.spells.summon_defends_summoner`) is a clean "this never happens" rather than a rule that still
  consumes the retarget window for nothing.
- **The retarget floor's own rationale (why alternating swings need one at all) is `server-tuning.md`'s**
  ("summon_retarget_delay_ms"); the point here is only where it is checked, against the switch above.

## engaging a target (`summons_engage`)

- **The free test runs first**, because this executes off the damage funnel - the hottest shared path in
  the server (every swing, spell application, field tick, and status tick passes through it). A cap of 0
  means summoning is off, read once at boot, so a server configured that way can never HAVE a summon and
  this returns without touching anything.
- **Everything about the target is resolved once**, not per candidate summon, because all four target
  facts are properties of the TARGET rather than of any one pet - resolving inside the loop would walk both
  entity lists again per pet the caster owns. `target_owner_character` is what makes the sibling refusal
  decidable at all: non-zero only when the target is itself a summon, naming whose.
- **Same map as the TARGET, not the owner** - a summon left behind when its owner warps off is about to be
  orphaned anyway, and setting it on something it can never path to would have it walk into a wall for the
  rest of its lifetime.
- **Already on it: no floor refresh.** The retarget floor bounds how often the target CHANGES; charging it
  for a mere confirmation would let a summoner who keeps swinging at one creature freeze their pet's ability
  to switch when a genuinely new target arrives.
- **The summon's OWN permission decides, not its owner's** - the shared permission gate answers for a
  summon exactly as for any creature, and an invulnerable keeper is the case that matters: a pet must never
  swing at one, whatever its owner did. Only `forbidden` refuses; `needs_force` is deliberately let
  THROUGH, because it means "not hostile, so somebody has to say yes" - and somebody did, the summoner
  attacked it, which is the entire premise of inheritance. Requiring `allowed` would read as a pet that
  helps against enemy players and monsters but stands and watches while its owner fights a deer. A summon
  can never reach a PvP-immune player through this path anyway - the owner's own blow could never have
  landed on them either, so there is no damage to inherit from in the first place.

## placement (`nudge_summon_aside`, `find_free_tile_near`, `resolve_landing_tile`, `summon_creature`)

- **`nudge_summon_aside` picks the free neighbour FURTHEST from the owner** - every free neighbour is a
  valid answer, so the choice is made on the one thing that matters: stepping the summon further from its
  owner rather than around them, clearing a corridor in the direction the owner is not walking. The nudge is
  a one-tile path taken NOW (needing no new state - `tick_npcs` walks `path` in whatever state the creature
  is in), and the decision clock is pushed out one interval so `decide_npc` does not clear the plan before
  it is walked.
- **`find_free_tile_near` searches ring by ring, nearest first, starting at ring 1** - the origin (ring 0)
  is the summoner's own tile, the one tile this whole search exists to avoid, so a radius of 0 or less
  searches nothing and answers "no", which is why the configuration REFUSES that value rather than accepting
  it as a tight setting. Only the PERIMETER of each ring is walked (not a full square), which is both
  cheaper (avoids re-testing inner tiles once per ring) and preserves the nearest-first ordering.
- **`resolve_landing_tile` is the one rule every player-placement path shares** (world entry, warp/
  teleport/revive/recall arrival, standing up in place): land exactly on the target tile if free - the
  overwhelmingly common case, costing no search at all - or the nearest free tile within radius if not. At
  `tile_recovery_radius_tiles == 30` the worst-case search walks 3,720 ring tiles (4*radius*(radius+1)); a
  successful placement (the common case) stops at the first free ring, typically single digits of
  `is_free` calls. A REFUSAL pays the full walk, each `is_free` call being one O(1) `map->is_passable`
  lookup plus one `tile_occupied` scan bounded by `worldserver.json`'s `max_players` (500 today) and the
  world's spawn tables - bounded in absolute terms and never a per-tick cost, since this runs once per
  world-entry, warp, or in-place revive, never in the movement hot path.
- **Summon Creature's placement search is judged by WALKING it, not by a summary flag on the spell row**
  (`summon_placement_blocked`) - the outcome list is the authority on what a cast does, and a flag that
  disagreed with it would refuse casts that summon nothing.
- **The candidate creature needed no new mechanism at all**: `spell_outcomes.roll_group`/`roll_weight` has
  been a weighted pick-one since world.db 0055 (Create Food already used it), so N summon rows sharing one
  group each name their own creature and weight, and by the time `summon_creature` runs the choice is
  already made. The skill filter (`spell_outcomes.required_skill_level`) is a dormant forward slot,
  deliberately NOT built (PM instruction) - there is no skill table, id, or character skill row anywhere in
  the project yet to compare it against, and what it will cost when skills land is a REAL change to
  `pick_roll_group_winner` (excluding candidates BEFORE the weighted walk redistributes probability across
  survivors), not a line here.
- **The cap's own rationale (why it exists and where 1999's Magery/20 comes in) is `server-tuning.md`'s**
  ("summon_max_per_caster"); it is checked here, before the candidate roll, so a caster already at the cap
  never spends the roll at all.
- **The summoner is the placement anchor, and the aim has nothing to say about it** (user, 2026-09-08:
  "It should spawn on a free tile near the summoner"). Before this, the outcome placed the creature on the
  AIM tile, so a caster clicking their own feet - the natural way to cast a self-anchored spell - got a wolf
  conjured on top of themselves. "Free" means two things, and both are CORRECTNESS, not tuning: `is_passable`
  (not `is_walkable`, matching the correction ground fields needed at world.db 0093 - `is_walkable` says
  nothing about water, so a summon could otherwise appear on a lake) and unoccupied by ANY live body, with
  `exclude_id` deliberately 0 rather than the caster's own id - excluding the caster would restore the
  original bug, since the summoner's own tile is exactly the one that must be refused. The radius
  (`summon_placement_radius_tiles`) is the ONLY dial.
- **The boxed-in race is recorded as a NOTE, not a notice.** Reaching it should be impossible -
  `summon_placement_blocked` already refuses the cast at the release gate before mana is spent - but the
  gate ran a WIND-UP ago, and a second player or creature can step into the last free tile while the cast is
  resolving. That is a race, not a rule, so it is written to the resolution record rather than shown to the
  player, matching how `place_ground_field` and `may_resurrect` both treat their own equivalent races.
- **The instance is built through a SYNTHETIC spawn def**, routed through the same `roll_creature` ->
  `init_npc_from_template` path every other creature uses - identical stat rolls, pacing derivation, and
  facing roll. Its spawn id is 0 (belongs to no spawn - nothing counts it against a cap, and
  `respawn_creatures` will never try to replace it) and its facing is -1 (the monster default, random).
- **The lifetime is the `summons.lifetime_minutes` setting** (default 10, user 2026-10-08, HB-0412), the same for
  every summon; the outcome's `duration_ms` is no longer read for it. A summon is also dismissed when its online
  summoner is on another map or past twice the streaming radius (`server-tuning.md`, "summon_tuning::lifetime_minutes").
- **A summon is deliberately NEVER persisted** (`persist_new_creature` is not called for it) - a summon
  written to `gamedata.spawned_creatures` would be restored by every reboot for the rest of the world's
  life, with nothing left to cap or remove it. `reap_dead_creatures` treats an expired summon and a finished
  corpse as the two ways a creature leaves the world, and they meet at the same retirement code - but an
  expired summon is deliberately NOT routed through `kill_creature`: it never died, so it pays no
  experience, drops no loot, and credits nobody, the same reasoning `is_summon()` uses to skip the (nonexistent)
  `gamedata` row entirely on expiry.
- **The resolution note records where the summon actually landed** - not the aim tile the caller already
  printed - because the record has to say how far from the summoner it had to go to find room.
- **It heels from the moment it arrives.** `roll_creature` leaves every fresh creature in `wander`, which
  for a conjured one meant drifting near the cast tile while its owner walked off - the behaviour the user
  reported ("spawns as a basic entity and not an entity set to follow the summoner"). `decide_npc`
  re-derives the follow/orphan state every tick regardless, so this only fixes the STARTING pose.
