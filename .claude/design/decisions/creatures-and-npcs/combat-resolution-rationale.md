# combat resolution: the damage funnel, handle_attack, and death judgment (server batch G2, 2026-09-28)

_Split out of `.claude/design/decisions/creatures-and-npcs.md` to keep lookups cheap; this is still part of the
decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`. The
canonical combat plan is `.claude/design/combat_design.md`._

_KEPT WHOLE on arrival at ~27 KB. This is one pipeline read start-to-finish for one kind of question - "how
does a blow resolve" - and its sections presuppose each other in the order a blow actually travels: mitigation
feeds the aggression record, the aggression record feeds `judge_player_kill`, and both feed what
`apply_health_delta` does on a kill. Splitting by function (mitigation / aggression / the funnel / handle_attack
/ death) would turn one question - "why was this kill judged a murder" - into three files reassembled by the
reader. Split only if a section outgrows the others enough that most readers want just one of them; nothing
here has yet._

_Moved verbatim (condensed) from `world_runtime.cpp` comments by the 2026-09-28 short-comments sweep; the
code keeps a one-line summary. This file collects the resolution-pipeline rationale that grew past what
`combat_design.md` and the phase-history sidecars recorded: how a blow is mitigated, how PvP aggression is
tracked, how `apply_health_delta`/`apply_pool_delta` became the one funnel every damage source shares, how
`handle_attack` orders its gates, and how a death is judged and broadcast._

## mitigation: a capped fraction, and a broken piece protects nobody

**Defense removes a capped FRACTION of a hit, not a flat subtraction**: `mitigation = min(cap,
def/(def+k))`. A high-defense target is tanky but never immune - a hit always lands for at least 1. A
player's defense is worn armour plus any status lending it (a shield); a creature carries a flat template
roll plus the same status bonus, added at the same call site so a third reader can never compute a
different total than melee does. The item definition's `defense` field is 0 for anything but armor
(`item_service` enforces this), so summing worn items naturally only counts armor. The status contribution
can go NEGATIVE if a future debuff ever authors one, so the total is floored at 0 - `mitigated_damage`
already reads a negative defense as "no defense", but a negative total leaking into a character sheet
would be a different bug.

**A broken piece protects nobody** (user, 2026-09-08: "we don't want players walking around with broken
armor and still using them"). The auto-unequip at `wear_item` and the load-time repair
(`item-data-model.md`) mean this should be unreachable - and `player_defense` states the rule explicitly
anyway, because "unreachable" here rests on every current path holding, not on a rule. `handle_attack`'s
weapon-range pick states the same rule for the attacker's side: a broken weapon falls through to the bare
hand range.

## PvP aggression: who gets to answer a kill

`is_retaliating_against` answers "is this a fight I'm already in" and prunes every expired mark in the
same walk, so a long session cannot accumulate marks - the surviving list is only ever the fights this
player is currently in. Object ids are minted by a monotonic counter never reused within a server run, so
a mark naming a disconnected player simply never matches again and ages out on its own.

- **An `aggression_mark` is held on the player who was STRUCK and keyed by the striker (server batch G4,
  2026-09-28).** The exemption has to be earned against a specific person: keyed any looser, being punched
  once would license killing anyone. It is transient by design and never persisted - it describes a fight in
  progress, not character state, so a relog is not a way to launder an exemption OR to escape one, and there is
  nothing for the SQL agent to store (no migration, no column). `harm_is_self_inflicted` is keyed on the
  causer's ID, never the session pointer, so it holds for a source with no live session (a status tick, a
  field whose caster is gone); `apply_health_delta` and the aggression record share that one definition. A
  blow that pays 0 (peace stance, no-damage zone, resist, ward) opens nothing, and faction is not a term:
  `attack_permission_of` refuses a forbidden harm before it lands.

- **`note_pvp_aggression`'s retaliation branch refreshes the STRIKER's own exemption, and does not mark
  the victim as an aggressor.** If the striker already holds a live mark naming the player they just hit,
  that player threw the first punch - so this blow is retaliation, not a fresh act of aggression, and the
  fight stays one fight. Without this branch the second blow of every exchange would mark BOTH sides, the
  original attacker would also become exempt, and "the first attacker is the criminal" would decide
  nothing.
- **An unprovoked blow makes the striker the victim's aggressor of record**, and every further blow
  refreshes the window - a long beating never runs the victim's right to answer it out from under them.
  Recorded for ANY player-on-player damage, not only the same-faction case `combat_design.md` phrases the
  rule around: the record costs nothing to keep, and keeping it unconditional is what makes the exemption
  still correct if an operator later lifts a PvP gate.
- **`harm_is_self_inflicted` compares by ID, never by session pointer** - a status tick or a field whose
  caster has logged out carries a causer id with no live session, and a pointer comparison there would
  silently be "no comparison" rather than "no match". Id 0 means "nothing caused this".
- **`note_harm_aggression` records on HARM, not on the swing.** A peace-stance or no-damage-zone attack
  harms nobody, so it makes nobody an aggressor and buys nobody the right to answer it later - the record
  is read only when one of the two lands a killing blow (`judge_player_kill`). A source with no live
  session (a creature, or a disconnected player) is recorded against nobody, since there is no session to
  hold the mark.
- **A harmful STATUS is an attack too** (user, 2026-09-10: "Yes, a harmful status is an attack" -
  `spells.md` 4.77). Before this, a status that took no health directly - paralyze, confusion, a poison
  already at its 1-hp floor - opened no aggression window at all, and a victim who later killed the caster
  after an earlier window had lapsed could be branded for defending themselves. `note_status_aggression`
  invents nothing: it hands the same blow-shaped rule (`note_harm_aggression`) a status-shaped harm, using
  the identical source/self/landed reading a blow uses, and a non-harmful (boon) status is never treated
  as an attack.
- **Self-damage must never enter the PvP record.** A player can hurt themselves for real (standing in
  their own fire field, or a self-targeted offensive spell); without an explicit `self_inflicted` check the
  aggression record would list a player as their own aggressor, and `judge_player_kill` would be asked to
  rule on a murder with one person on both sides of it. This survives TODAY only by accident of the
  self-mark making `is_retaliating_against` answer true (read as "self-defense") - that accident evaporates
  the moment `mutual_combat_window_seconds` is configured to 0, at which point dying in your own field
  would brand you a murderer for killing yourself. Killing yourself is not a crime, and self-defense is not
  the reason it should not be judged as one; the reason is that there is no second party.
- **`judge_player_kill` traces to the 1999 `ClientKilledHandler`** (`working/reference/original/HGServer/Game.cpp:16070-16155`),
  which routes a player kill to one of three handlers by the victim's town and criminal count:
  `ApplyPKpenalty` (the brand, Game.cpp:24877), `PK_KillRewardHandler` (a bounty for killing a criminal,
  Game.cpp:24964), or `EnemyKillRewardHandler` (the war kill, Game.cpp:24989). `ApplyPKpenalty` itself
  guards on the victim's town (Game.cpp:24886) so the traveler branch calling it (Game.cpp:16073-16077) was
  always a no-op - killing a traveler never actually branded anyone in the original either; our
  `traveler_immunity` gate reaches the same end by not letting the blow land at all. Where OUR rule
  differs: the original has NO aggression record and NO retaliation exemption of any kind - its only
  near-relative is the safe-attack-mode accident clause at Game.cpp:24885 (forgiving a kill made with
  friendly-fire disabled), which is not self-defense. The exemption is ours, from the user's rule ("the
  first attacker is the criminal") and the window recorded in `combat_design.md`'s "Resolved forks" 1.
  Self-defense in `judge_player_kill` reads exactly that record: the victim struck the killer first and the
  window is still open, so the killing blow closes a fight the VICTIM started, and the brand belongs to
  whoever opened it.
- **The brand condition is `combat_design.md` section 1**: a same-faction victim, or any victim who never
  opted into PvP. The civilian half is normally unreachable (the symmetric civilian-immunity gate already
  stops an enemy-faction civilian being damaged at all), so it only matters once an operator turns that
  gate off - exactly when it is needed.
- **The brand and the criminal counter's decay are banked immediately, not at the next world save** - a
  brand is rare, consequential and earned, and a crash reinstating a count already paid for would be a
  fairness fault, not a lost convenience. Broadcast to the killer AND to everyone watching, because a flag
  nobody can see is not a punishment: it changes the killer's nameplate, opens them as a target to anyone,
  and (through the criminal-viewer relationship rule) turns every keeper hostile to them.

## `apply_health_delta`: the one health path

Every blow in the world - a claw, a blade, a spell outcome, a status tick, the debug kill - funnels through
`apply_health_delta`, and that funnel is what lets each of the following rules live in exactly one place
instead of five copies waiting to fall out of step.

- **Zero is neither harmful nor restorative, and it is a real case**: a peace-stance swing and a swing in a
  no-damage zone both land no blow, yet both still announce the motion and refresh the bar. Only a
  NEGATIVE delta is harmful; only a change that does NOT restore can kill (rather than "harmful and at
  zero"), which keeps a heal at 0 hp from ever reading as a death while still letting a blow that takes
  exactly what is left kill (the debug kill's own case).
- **Being hit closes any conversation the victim was holding**, whatever connected - a monster, another
  player, or a spell.
- **Being hit breaks any cast the victim was holding** (spells.md 4.35a2) - written once here rather than
  at every damage site, because every damage site already funnels through this call. Only a NEGATIVE delta
  qualifies (a heal or a zero blow leaves the wind-up alone). It KEEPS its notice, unlike a player-initiated
  cancel (spells.md 4.35f): the world took the cast, the player did not choose to drop it. Cancelled BEFORE
  the health is applied, so a lethal blow cancels exactly once - `kill_player` (which cancels for its own
  reasons) then finds nothing armed and never broadcasts a second retraction.
- **Being hit releases any hold that breaks on damage** (world.db 0096; spells.md 4.50 item 15 - Hold
  Person). Broadcast IMMEDIATELY rather than at the end, so the victim's icon bar and every observer's view
  lose the hold in the same message order the hp bar arrives in; a lethal blow's later death broadcast
  simply supersedes it with the complete surviving set.
- **Only a non-restoring change can kill.** Target inheritance for a summoner's pack fires from BOTH
  directions here (user, 2026-09-08): the offensive half (a summon takes what its owner just harmed) and the
  defensive half (a summon defends its summoner) - the "why ship the half nobody asked for as a switch" case
  for that second half is `server-tuning.md`'s ("summon_defends_summoner"). Self-inflicted damage fires
  NEITHER half (a player standing in their own field is both source and victim; without the guard the
  defensive half would set a caster's whole pack on the caster) - `summon_inherit_verdict` (`summon-mechanics.md`)
  refuses it a second time as a second, independent lock.
  See `summon-mechanics.md` for the full inheritance rules.
- **Announce, then push the bar, then die** - the order every inline call site used, and the order the
  wire depends on: the `killed` flag rides the same motion message, so a death broadcast overtaking the
  blow would play the corpse before the swing that made it. Overkill reports the damage DEALT in full, not
  the amount that fit the pool - exactly as it always has. The bar is sent for every call, blow or not,
  because every damage site's own inline copy already did that.
- **A kill is judged BEFORE the death is applied** - `judge_player_kill` reads the victim's criminal count
  and faction as they stood when the blow landed, and `kill_player` is about to shed one count off that
  same victim (the death decay). Judging afterward would let a criminal victim's last count expire into
  innocence and turn a bounty into a murder. A SELF-KILL IS NEVER JUDGED: burning to death in your own
  field is a death, not a murder, and there is no second party for the brand.
- **The creature overload mirrors the player one for symmetry**: a creature's hold breaks on the same
  signal (Hold Person's spec is "the player or entity"), staggers on a surviving hit the same way, and
  retaliates on first damage if it can wander OR is aggressive - purely passive fixtures (wander 0, not
  aggressive - the practice dummy) stay still targets, and damage from nobody (source id 0) gives a
  creature nothing to turn on. **A summon never retaliates against its own summoner** - reachable in play
  (an owner's field or splash lands on a pet standing beside them), not theoretical: without this a
  caster's own fire wall would turn their pet on them. The offensive half of target inheritance lives HERE,
  in the damage funnel, rather than in `handle_attack`, because "engaged" has five entrances (melee, a
  spell outcome, a field tick, a status tick, the debug kill) and a hook in the attack handler would have
  covered only the swing. It is explicitly NOT applied on the killing blow - the victim is still alive at
  this point in the function, so setting every summon on a body about to become a corpse would waste a
  decision tick.
- **A creature kill pays experience only - no `entity_hp` push (creature hp has never been on the wire; no
  health bars exist yet) and no gold (no inventory/currency system yet).** A creature that kills a creature
  is paid nothing; only a player earns experience.

## `apply_pool_delta`: everything that is NOT hp

`apply_pool_delta` deliberately REFUSES hp changes - `apply_health_delta` is not "the same arithmetic on a
different field", it kills, judges a murder, cancels a cast, ends a conversation, staggers the victim and
broadcasts the bar, and duplicating even the clamp here would start a second HP path, the exact thing the
shared funnel exists to prevent. It returns what was ACTUALLY applied, not what was requested - a restore
into a full pool legitimately applies 0 and still spends the cost (the same rule a potion drunk at full
health follows), and a drain can only ever take what is there; reporting the requested number instead would
make the log and the player's bar disagree. MP and SP are OWNER-PRIVATE (carried in `vitals_update`, never
broadcast the way `entity_hp` is), so there is no observer-facing half to send. A creature carries MP and no
SP at all - an SP change on one applies nothing rather than inventing a pool that does not exist - and a
creature's MP has never been on the wire, so pushing it here would be a wire change wearing a refactor's
clothes.

## `handle_attack`: the gate order

- **`cast_armed` and a `blocks_attack` status both refuse the request.** An armed cast roots the caster, so
  an attack mid-cast is simply dropped (a well-behaved client never sends one). A `blocks_attack` status
  now ANSWERS with `notice_code::status_forbids` instead of staying silent - the old silence assumed the
  client "already knows it is afflicted", which was never true of the player's own attempt to swing, and
  the client agent independently confirmed `inhibited` carries no icon at all. `dead` and `cast_armed`
  above it stay silent, because those are states the client already renders and drives its own input lock
  from.
- **The swing-speed floor is the swing duration minus a 150 ms grace** (600 ms swing floors at 450 ms),
  absorbing server-tick quantization and client frame jitter so a swing the client paced to its own
  animation ALWAYS lands - no "swing twice, one registers" race. 450 ms also matches the original's
  anti-speedhack attack floor. A slowing status stretches the floor by the same `speed_scale` the movement
  floor stretches by.
- **The per-swing stance latch is a safety net for a `stance_change_request` that was refused, dropped, or
  never sent** - a client that swings while claiming a stance is telling the truth about it regardless.
  Checked AFTER the swing floor (bounding how often this implicit path can flip stance) and BEFORE the
  target checks (the player really is in that stance whether or not the swing itself is valid).
- **Target resolution tries a creature first, then a player, and a player may never target itself** (find_session
  would happily hand back the attacker). An unresolvable target now LOGS instead of vanishing in silence -
  the old silent drop made a swing at a player look like a client bug for as long as the handler was
  creature-only.
- **Permission is a separate question from relationship**, which only drives cursors and nameplates: an
  invulnerable keeper is never damaged, a traveler/civilian is shielded by the two symmetric PvP gates, and
  a same-faction or non-hostile target needs the force modifier. The rule lives in `shared/game/relationship.h`
  so this gate and the client's cursor cannot disagree; the server side is the authority; the client's is
  only an affordance.
- **Safe attack mode (spells.md 4.58) inverted the gate that used to stand here.** It used to read
  `ctrl_attack == 0` (protection default-on, Ctrl forcing through it); it now reads the player's persistent
  safe-mode toggle sampled at the swing, with the bit meaning the opposite (1 protects). One line decides
  friendly fire for melee, and the cast path decides it with the identical bit the identical way.
- **Reach is resolved by attack type, and the original's skill-mastery gate on dash/critical is nullified**
  (there is no skill system yet - gating on it would disable them outright). Dash is the original
  `DEF_OBJECTATTACKMOVE`: a two-tile lunge, only from EXACTLY the dash distance, stepping the player one
  tile toward the target then striking from adjacent (move-then-attack, faithful to 1999). Critical reaches
  `crit_attack_range`, the only attack overriding the 1-tile hand reach. A blocked lunge tile snaps the
  client back with a deliberately UNSPECIFIED reason rather than `blocked_terrain`/`blocked_entity` - this
  is a cancelled attack, not a step of a journey, and `blocked_*` would license the client to re-path
  somewhere it never asked to go. A dash is charged to the movement budget like any other tile
  (`movement-and-pathfinding.md`), and the player counts as "still arriving" for the swing's whole duration
  so a creature cannot strike them mid-lunge.
- **The swing is committed - the cooldown stamp - at the point it breaks a concealment** (world.db 0104
  `breaks_on_attack`). Every return above this line is a swing that never happened (dead, mid-cast, gated,
  inside the floor, an unresolvable/forbidden target, wrong dash distance) and costs no cooldown, so none of
  it is an attack. A peace-stance swing and a swing in a no-damage zone BOTH reach here and both break
  concealment - they still swing, even though they land no damage; `breaks_on_damage` reads the identical
  swing as harmless and leaves a hold standing, and that disagreement is intentional (one column asks what
  was TAKEN, this one asks what was DONE). The break runs BEFORE the swing broadcast, not after, and that
  order is load-bearing: `broadcast_attack` reaches only observers who already KNOW the attacker, so a break
  running after the broadcast would leave the victim taking damage from nobody with the attacker appearing
  out of nowhere mid-swing. It also runs after the dash step, so the re-streamed attacker already stands on
  the tile the blow is thrown from.
- **Stance gates damage for every attack type, including the dash** (it still lunges, it just lands no
  blow); the zone gate suppresses damage the same way (a building/safe town, or a per-tile no-damage pad) -
  the swing always plays and always consumes the cooldown either way, only the damage is a no-op.
- **A worn weapon's range REPLACES the bare-hand range**, not additive; a broken weapon swings as a bare
  hand (see mitigation section above). The roll is scaled by STR as one of three equal damage thirds (base
  weapon / STR / future mods), ramping from +0% at the stat floor to a configured max at the per-stat cap;
  there is still no hit roll (every swing lands), since weapon-skill mastery is the hit-ratio input and it
  belongs to the skills effort.
- **Berserk is the first melee site to ever name an aspect** (spells.md 4.50 item 18;
  `shared/game/damage.h` had called `physical` "declared and unreachable" until now). It scales the raw
  total, ABOVE mitigation and BELOW the flat dash/critical bonus, so armour still takes its fraction of a
  berserker's blow (a damage boon, not an armour-piercer) and a berserker's dash lands harder too. The
  factor is read at the swing COMMIT (the hoisted output-factor read, ahead of the concealment break),
  because `breaks_on_attack` may empty a status out of the set between commit and here, and a swing is
  judged under what the attacker carried when they threw it. The swing carries `{melee, physical}` (world.db
  0112; spells.md 4.73b), not a bare code, so a future Melee-only rule is a seed row rather than a code
  change.
- **Wear happens outside `apply_health_delta`, on both sides, because METAL MET METAL is a property of a
  physical swing, not of losing health** - a spell (which the original does not even let armour reduce)
  must not inherit weapon/armor wear by standing on the shared damage path. A landed hit wears one random
  worn piece on the defender and the attacker's weapon; either reaching 0 breaks and auto-unequips it.
  `creature_attack`/`creature_attack_creature` apply armor wear the same way, for the same reason.
- **The swing's motion fields (damage, killed) are stamped from what `apply_health_delta` actually
  applied**, never computed separately, so the number on the wire can never disagree with the number
  dealt. The attack event echoes the STANCE, not a bare no-damage flag - observers need to know which
  motion played, and a combat swing in a no-damage zone is still a real swing that simply harms nobody.

## creature-side melee: `begin_creature_swing`, `creature_attack`, `creature_attack_creature`

A creature's strike cadence is its `attack_delay_ms` (== its move ATime in 1999) with random variance
shaved off and a floor, mirroring the original's NPC attack timing so a slow creature does not strike like
a metronome. A slowing status stretches this cadence by the reciprocal of the speed factor - the 1999
"freeze" applied that bonus to NPCs only; here the SAME scale gates a player's move/attack floor too, so a
chilled player is slowed exactly as a chilled creature is. A creature's swing is melee too, carrying
`{melee, physical}` and reading the identical output scale a player's does (nothing seeds a creature with
Berserk today, so it multiplies by exactly 1.0, but the three melee sites cannot drift apart later).
`creature_attack_creature` mitigates by the VICTIM creature's defense (its template roll plus any status
bonus, so a guard actually wears a monster down) and lets the victim RETALIATE against its attacker through
the shared health path - a creature killer is credited nothing; only a player earns experience.

## observer feedback: `broadcast_entity_hp`, `broadcast_status`

Observers need `entity_hp` to read a fight at all - a damage number says how much was TAKEN, never how much
is LEFT, so watching a fight with no bar leaves every hit unreadable. `broadcast_status` sends the update to
the SUBJECT too, not only to observers: the subject's own engagement/criminal flag previously had no update
channel of its own, so every relationship verdict its own client computed against everyone else went stale
from world entry onward - a criminal player's client, for instance, never learned it should now be reading
every entity as an enemy (see the criminal-viewer rule in `combat-identity-and-zones.md`).

## `broadcast_attack`: participants, not geometry

The audience is the UNION of the two participants' own streamed observer sets, not a geometric test. The
old rule (within AOI of the attacker's tile OR the target's tile) could address an observer in range of the
target but out of range of the attacker, handing them an `attack_event` naming an attacker id they had
never been told existed; `known_ids` is also implicitly map-scoped (`stream_to` vanishes a subject the
moment its map changes), so the separate map filter the geometric rule needed disappears with it. The two
participants are addressed by IDENTITY - neither appears in its own `known_ids` - and a zero `attacker_id`
(the debug kill's "nobody struck them") matches no session and no known id, so the event degrades cleanly
to observers of the target alone.

## `kill_creature`: dying pose and shared statuses

Stops all AI and switches the pose to dying; the creature stays streamed (a corpse playing out its death)
until `reap_dead_creatures` retires it once the dying animation has had time to play. Statuses die with it,
except any its catalog row flags to persist (`status_effects.persists_through_death`, world.db 0116;
spells.md 4.79) - the SAME shed `kill_player` makes, through the same function, so a creature and a player
can never disagree about what survives death. Broadcast only when the set actually changed.

## `kill_player`, `handle_debug_kill`: death and its bookkeeping

A killed player stays exactly where they fell, immovable and unable to act, until a revive or a disconnect
(the save writes the revived state) - no warp, no heal. The cast and every non-persisting status are
cleared BEFORE the post-death status broadcast, so one flush carries the death and the new (mostly empty)
status set rather than leaving a frozen corpse burning an aura on every screen; the cast's own retraction
notice still fires (death keeps its notice, spells.md 4.35f - it is not something the player chose to do to
their own cast). This is THE one place a player's death sheds statuses, and every death - a melee blow, a
spell beat, a field tick, a status tick, the debug kill - reaches it through `apply_health_delta`.

- **The criminal counter's decay itself (one count per death, whatever kills the criminal, and its full
  1999 citation trail) is `server-tuning.md`'s** ("criminal_config fields"). The point here is only that
  `kill_player` applies it BEFORE the death broadcast, so one `entity_status_changed` carries both the death
  and the new count, and banks it immediately for the same reason the brand is (a crash reinstating a count
  already paid for is worse than the write).
- **Death is broadcast to EVERY observer, not only whoever saw the killing blow.** The killing blow's
  `attack_event` (`killed = 1`) only reaches observers who could see the swing; anyone who streamed the
  player in afterwards, or who was watching the victim but not the attacker, never learned they died and
  simply saw them stop moving. A dedicated broadcast closes that gap.
- **`handle_debug_kill` takes the EXACT route a creature's lethal blow takes** - `apply_health_delta` with
  the player's whole remaining pool as the delta - so there is no second death routine to drift, and the
  resulting state is indistinguishable from a real death. It is also the one caller with no attacker at
  all, which is what proves a `source` may legitimately be empty: the event carries the "no entity" id (the
  same sentinel `chat_message` uses for a non-entity speaker), so a client that cannot resolve an attacker
  plays no swing - exactly right, since the victim just dies on every screen. It logs loudly, because a
  character dying with no creature anywhere near it is otherwise an unexplainable line in the log.
