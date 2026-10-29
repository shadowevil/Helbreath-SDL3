# player interaction - the SERVER half: what is streamed, what is not, and tile contention

> **STATUS: BUILT** (moved to `.claude/design/plans/completed/` 2026-09-05). Shipped in commit `ce87667` - players see and fight each other, with the criminal system behind it.
> This file is the DESIGN RECORD of how that was decided and built - not a live to-do list.
> Anything it marks as deferred or open BELOW is still deferred: shipping the headline work
> did not close those, and they were not re-audited when this banner was added.
> The landed architecture belongs in the decisions ledger (`.claude/design/decisions.md`), not here.

_BUILT (commit ce87667); as written, a PLAN opened 2026-09-04 by the `server` agent. A review of the world server's outbound stream about
a player, plus a design for the two things the user asked for: **completeness** (every action reaches
every observer in range) and **contention** (what happens when two players want the same tile). No
production code had been written for this document AT THE TIME IT WAS WRITTEN; the work has
since shipped (see the status banner above)._

_The CLIENT half - targeting, the cursor pick, remote rendering, prediction and reconciliation - is
`.claude/design/plans/completed/player_interaction_client.md`, written concurrently by the `client` agent. Where a
finding lands on that side it is named and handed over, not solved here._

_KEPT WHOLE on purpose. This is one continuous argument: the streaming inventory (A) is what makes
the visibility split (B) matter, the visibility split is what makes PvP (C) and contention (D)
resolvable or not, and the volume analysis (E) is the cost of every answer proposed in F. Splitting
it would make one question span four files._

## Contents

- [0. The principle, and the one-line summary](#0-the-principle-and-the-one-line-summary)
- [A. What the server streams about a player today](#a-what-the-server-streams-about-a-player-today)
- [B. The visibility model, and the two notions of it](#b-the-visibility-model-and-the-two-notions-of-it)
- [C. PvP: would it work today if the client could ask?](#c-pvp-would-it-work-today-if-the-client-could-ask)
- [D. Tile contention](#d-tile-contention)
- [E. Rate and volume](#e-rate-and-volume)
- [F. What must change - the phased plan](#f-what-must-change---the-phased-plan)
- [G. Open questions](#g-open-questions)

---

## 0. The principle, and the one-line summary

The binding rule for everything below: **the client is the renderer, the server is the composer.**
The server decides what happened; the client draws it. Any place the client currently decides an
outcome - or would have to, to feel responsive - is a finding.

The one-line summary, before the detail:

- **Position** is streamed well. Nearly everything else about a player is not.
- **PvP does not work today**, and would not work the moment the client could ask: `handle_attack`
  resolves its target through `find_npc` only (`src/server/world_runtime.cpp:2546`). A player id
  returns `nullptr` and the swing is dropped silently. It is a missing path, not an untested one.
- **Tile contention resolves by vector order, not by arrival order** - the earlier-connected player
  wins every race, forever - and the loser's client abandons its entire journey, not just the
  contested step.

---

## A. What the server streams about a player today

The whole outbound surface is `hb::shared::net::connection::queue_message`, called from 50 sites in
`src/server/world_runtime.cpp`. Every message about a player is one of the rows below.

### A1. What IS streamed

| what happened | message | who receives it | trigger site |
|---|---|---|---|
| a player stepped | `entity_moved` (id 0x0084) | every entered session that already knows the mover | `broadcast_move`, `world_runtime.cpp:1206` (via `stream_to` returning "already known", `:1216`) |
| a player entered an observer's range | `entity_appeared` (0x0083) | that one observer | `stream_to`, `world_runtime.cpp:1136` |
| a player left an observer's range | `entity_vanished` (0x0085) | that one observer | `stream_to`, `world_runtime.cpp:1196` |
| a player entered the world | `entity_appeared` both ways | everyone in range, and the newcomer about them | `announce_enter`, `world_runtime.cpp:1270` |
| a player disconnected or warped away | `entity_vanished` | everyone who knew them | `announce_leave`, `world_runtime.cpp:1507`; called from `service_clients:933` and `perform_warp:1434` |
| a player swung (basic / dash / critical) | `attack_event` (0x0091) with `attack_type`, `stance`, `hit`, `damage`, `killed` | every entered session on the same map within AOI of the **attacker tile OR the target tile** | `broadcast_attack`, `world_runtime.cpp:2859`, called from `handle_attack:2725` |
| a creature struck a player | `attack_event` | same geometric rule | `creature_attack:2788` |
| a player was killed | nothing of its own - only the `killed = 1` flag on the blow's `attack_event` | whoever was in range of that blow | `kill_player`, `world_runtime.cpp:3070` |
| a player equipped / unequipped / broke / dropped a worn item | `entity_equipment_updated` (0x00A7), full worn set | every entered observer whose `known_ids` contains the player | `broadcast_equipment_change`, `world_runtime.cpp:1685` |
| a player spoke on `say` | `chat_message` (0x00EF) | the speaker, plus every observer whose `known_ids` contains the speaker | `broadcast_chat`, `world_runtime.cpp:4292`, `:4312` |
| a player spoke on `faction` | `chat_message` | server-wide: the speaker's whole side plus every traveler | `broadcast_chat:4316` |
| a player dropped an item on the ground | `ground_item_appeared` (0x00A0) | every entered session on that map, by re-running its AOI reconcile | `handle_drop:2247` -> `stream_ground_items:2070` |
| a player picked an item up | `ground_item_vanished` (0x00A1) | every observer who knew that item | `broadcast_ground_item_vanished`, `world_runtime.cpp:2116` |
| a player warped in | `entity_appeared` at the destination | everyone in range there | `perform_warp:1468` -> `announce_enter` |

### A2. What is NOT streamed - the deliverable

The user said "no exceptions". These are the exceptions.

**1. A player's HP is never sent to anyone but that player.** Every `entity_hp` (0x0092) site queues
onto the subject's own connection and nobody else's: `world_runtime.cpp:1893` (item heal), `:2796`
(creature hit), `:3120` (debug kill), `:3185` (revive), `:5167` (regen). The message already carries
`object_id`, so the wire shape is ready - it has simply never been broadcast. Consequence: an
observer can see a damage NUMBER (it rides `attack_event.damage`) but can never see how much is
left. In a PvP fight neither side can tell whether the other is nearly dead. This is the single
biggest gap.

**2. There is no player stop signal.** `entity_stopped` (0x008B) exists and is broadcast, but only
ever for creatures - the sole send site is `broadcast_npc_stopped` (`world_runtime.cpp:1254`, gated
on `known_ids` at `:1263`). A player who stops walking sends nothing. Observers must infer the stop
from the absence of a further `entity_moved`, which means a remote player's walk animation is
guessed client-side. The 1999 server broadcast `DEF_OBJECTSTOP` explicitly
(`working/reference/original/HGServer/Game.cpp:1121`); we do not. **This is a fidelity regression, not just
a gap.**

**3. Stance is never streamed as a state.** `attack_event.stance` tells observers which motion a
swing used, and nothing else does. A player who toggles peace <-> combat while standing is
invisible: `entity_appeared` (`src/shared/net/protocol.h:1321`) carries `faction`, `engagement`,
`invulnerable`, `criminal_count`, `dead` and `worn` - but **no action and no stance**. So an observer
who streams in a running player draws them standing until the next step, and an observer who streams
in a combat-stance player draws them in peace. `.claude/design/combat_design.md` section 8 specifies exactly
the message that would fix this - `entity_status_changed { faction, engagement, criminal, stance }` -
and section 10 says "status changes stream immediately (no buffering)". **It was designed and never
built**; there is no such id in `src/shared/net/protocol.h:22`.

**4. Engagement and criminal are read-only.** `handle_world_enter` loads them
(`world_runtime.cpp:543-545`) and puts them on the wire (`:663-664`, `:1167-1168`), but
`set_engagement` and `set_criminal_count` are never called again, and `save_player`
(`world_runtime.cpp:1555-1571`) and `persist_stats` (`:1591`) write neither column back. The
`characters.engagement` and `characters.is_criminal` columns exist (player.db migration
`stage/server/db/player/0005_add_character_faction.sql:9-11`), so **no migration is needed** - the
server simply never writes them. Worth stating plainly for the PM: **PvP phase 1 has no schema
dependency.**

**5. `relationship.h`'s civilian gate is declared and unimplemented.** `combatant_identity::stance`
(`src/shared/game/relationship.h:32`) is populated by `identity_of_player`
(`relationship.cpp:22`) and then **never read** by `compute_relationship` - rule 4
(`relationship.cpp:81-95`) branches on traveler, criminal and faction only. The field's own comment
says "reserved for the civilian PvP gate". See section C.

**6. Flinch is not streamed.** `session.flinch_until` (`world_runtime.h:96`, set at
`world_runtime.cpp:2777`) locks the player's movement server-side, and the client plays its own
flinch off the `attack_event`. That happens to line up today, but the server never says "this player
is staggered until T", so an observer's animation is a client-side inference of a server-side lock.
The original broadcast this as its own motion, `DEF_OBJECTDAMAGE` / `DEF_OBJECTDAMAGEMOVE`.

**7. Pickup has no motion.** `handle_pickup` (`world_runtime.cpp:2258`) removes the item and
broadcasts its vanish, and that is all an observer sees - the item blinks out with nobody visibly
bending down. The original had `DEF_OBJECTGETITEM` as a broadcast motion.

**8. A player's swing SPEED is not streamed.** `entity_appeared.attack_delay_ms`
(`protocol.h:1339`) is documented "0 for players (their swing speed rides
`world_enter_response`)" - but `world_enter_response.attack_swing_ms` (`world_runtime.cpp:651`) is
the LOCAL player's. An observer therefore has no authoritative timing for a remote player's swing
animation. Harmless while every player shares one `combat.attack_swing_ms`; wrong the moment weapon
speed varies.

**9. Level / name changes, and anything else identity-shaped, have no update channel at all.**
Everything identity-shaped rides `entity_appeared` and can only be corrected by leaving and
re-entering an observer's range.

**10. No periodic AOI reconcile exists.** `stream_to` runs only from `broadcast_move`,
`broadcast_npc_move`, `announce_enter` and the respawn path (`world_runtime.cpp:4675`). That is
provably sufficient today - distance cannot change without one of the two parties moving, and every
mover reconciles both directions (`broadcast_move:1216` and `:1222`) - but it means **the interest
set is only ever correct because nothing else can make it wrong.** Any future state that changes
visibility without a step (invisibility, a stealth skill, a sight radius that varies with light) has
nowhere to hook.

### A3. One adjacent finding, reported because it was spotted

`ground_item.owner_id` is documented as "the owning character id" (`world_runtime.h:190`) but stores
the **runtime object id** (`world_runtime.cpp:2216`), and that value is persisted into
`gamedata.ground_items` (`:2231`) and reloaded at boot (`:2044`). Object ids restart from 1 every
server launch (`world_runtime.h:621`). So a drop-protection window that survives a restart protects
whoever happens to receive that object id next. The window is 15 s against a 5-minute lifetime, so
the exposure is narrow, but it is a player-versus-player loot fault and the doc comment and the code
disagree. Not fixed here.

---

## B. The visibility model, and the two notions of it

### B1. How the interest set is maintained

`aoi_radius_tiles = 20` (`world_runtime.cpp:61`), Chebyshev, same map. The primitive is
`within_interest` (`world_runtime.cpp:1098`), and it is symmetric: `within_interest(A, B) ==
within_interest(B, A)`.

Each session carries four parallel interest sets, all plain `std::vector<std::uint32_t>` with linear
membership via `known_contains` (`world_runtime.cpp:162`):

- `known_ids` - players and creatures (`world_runtime.h:128`)
- `known_object_ids` - static map objects, radius 30 (`world_runtime.h:132`)
- `known_teleport_tiles` - packed `x<<16|y` (`world_runtime.h:135`)
- `known_ground_item_ids` - radius 30 (`world_runtime.h:152`)

`stream_to` (`:1136`) is the only reconciler for `known_ids`: in range and unknown -> `entity_appeared`
plus insert; in range and known -> return `true` so the caller may follow with `entity_moved`; out of
range and known -> `entity_vanished` plus erase.

**The interest CENTER is locked to the observer's own authoritative position** and cannot be asked
for (`world_runtime.h:125-127`). That is correct and is the anti-maphack property; keep it.

### B2. The edges

- **Walking into range mid-action.** The newcomer gets `entity_appeared`, which carries position,
  facing, faction, worn set and `dead` - but **not the current action**. A player mid-run is drawn
  standing until their next step lands; a player mid-swing is drawn standing for the rest of the
  swing. See A2.3.
- **Leaving mid-action.** `entity_vanished` and nothing else. The client drops the entity. Clean.
- **Warping.** `perform_warp` (`:1413`) does `announce_leave` on the OLD map first (`:1434`, while
  `session.map_name` still names it), then clears all four sets (`:1444-1447`), sends `world_warp`,
  then `announce_enter` (`:1468`). Ordering is correct.
- **Reviving.** `revive_player` (`:3157`) clears `dead` BEFORE the warp so destination observers
  stream a live player. A same-map revive produces vanish-then-appear for observers who were
  watching the corpse, which is the right shape.
- **Dying.** `kill_player` (`:3070`) marks the session and switches the pose. The only thing
  observers receive is the killing blow's `attack_event`, so an observer of a death **who was in
  range of neither the attacker tile nor the target tile at the moment of the blow** never learns
  the player died - they simply see them stop moving. Today the two tiles are within 2 of each other
  and both within AOI, so the reachable window is narrow; it is still a hole.

### B3. The two notions of visibility - can they disagree?

Yes, in one concrete way today, and structurally in general.

- **`known_ids`-gated** (the streamed set): `broadcast_equipment_change` (`:1695`),
  `broadcast_chat` for `say` (`:4312`), `broadcast_npc_stopped` (`:1263`), the corpse reap
  (`:3241`), `broadcast_ground_item_vanished` (`:2122`).
- **Geometry-gated** (`within_interest` computed fresh): `broadcast_attack` (`:2869-2872`).

For the ATTACKER the two agree, because `known_ids` is reconciled to exactly `within_interest`
on every step of either party, and `within_interest` is symmetric. The disagreement comes from
`broadcast_attack`'s second clause: it also sends to any observer within AOI **of the target tile**.
An observer can be within 20 of the target and outside 20 of the attacker - the two are up to
`crit_attack_range = 2` tiles apart (`src/server/combat_config.h:71`), so the band is 1-2 tiles
wide. Such an observer receives an `attack_event` naming an `attacker_id` it has never been told
about. What the client does with that is the client document's problem; that the server sends it is
this one's.

The deeper point stands regardless of how narrow that band is: **two notions of visibility is a bug
waiting to happen.** Every future broadcast has to pick one, correctly, by reading which one the
neighbouring function chose. The original had exactly one notion - a `+/-12 x +/-10` tile rectangle
around the SUBJECT, widened to `+/-13 x +/-11` for movement and dying
(`working/reference/original/HGServer/Game.cpp:3020`, `:3150`, `:13055`) - and no streamed set at all,
because every motion event re-sent the whole appearance blob. We chose the streamed set, which is
strictly better on bandwidth; having chosen it, we should use it everywhere.

**Recommendation B-1.** Make `known_ids` the ONLY notion for anything about an entity. Add
`broadcast_to_observers_of(subject_id, message)` next to `stream_to`, and route
`broadcast_equipment_change`, `broadcast_chat`(say), `broadcast_npc_stopped` and the new
`entity_status_changed` / `entity_hp` broadcasts through it. Keep geometry for events that are about
a PLACE rather than an entity - a ground-item drop, a future explosion, a weather change - and give
that its own named helper (`broadcast_at_tile`) so the choice is a visible decision at every call
site rather than an accident. `broadcast_attack` then becomes: observers of the attacker, UNION
observers of the target. That is a union of two known-sets, not a geometric test, and it cannot
produce an event about an entity the receiver does not know.

---

## C. PvP: would it work today if the client could ask?

**No.** It would be dropped in silence.

### C1. The trace

`handle_attack` (`world_runtime.cpp:2522`):

```cpp
// v1 melee is PvE only: the target must be a live, non-invulnerable creature on this map. Player-vs-
// player arrives with the PvP slice; an unknown/dead id is ignored.
npc* target = find_npc(request.target_id);
if (target == nullptr || target->dead || target->map_name != session.map_name ||
    target->entity.is_invulnerable())
{
    return;
}
```

`find_npc` (`:2474`) searches `m_npcs` only. A player object id is not in `m_npcs`, so `target` is
`nullptr` and the handler returns before the relationship check, before the range check, before
damage. There is no log line - the request vanishes. So `.claude/design/bugs/0007` closes an important
question: **the client filter is not the only thing in the way, and fixing the client alone would
produce a swing that plays no animation, deals no damage, and reports nothing.** Both sides must
land together.

Nothing below `find_npc` is reachable for a player target either: the whole damage body types
`target->current_hp`, `target->defense`, `target->flinch_until`, `target->target_id` - `npc` fields.
It is a genuinely missing path, not an untested one.

### C2. What the surrounding machinery WOULD do, once the target resolves

The permission layer is half-built and its verdicts, as written today, are:

`compute_relationship` rule 4 (`src/shared/game/relationship.cpp:81-95`):

| viewer -> target | verdict | can they swing? |
|---|---|---|
| traveler -> anyone, or anyone -> traveler | `neutral` | only with Ctrl (see below) |
| target `criminal_count > 0` | `enemy` | yes, freely |
| same faction (Aresden -> Aresden) | `friendly` | only with Ctrl |
| opposing faction (Aresden -> Elvine) | `enemy` | yes, freely |

The Ctrl rule is `handle_attack:2556-2561`: any target whose relationship is not `enemy` requires
`request.ctrl_attack != 0`, else the swing is dropped. The client already sends that flag
(`src/client/in_game_screen.cpp:4211`, currently marked "inert until PvP").

So, on the day the target resolves and no other gate is added:

- **An Elvine can hit an Elvine** - with Ctrl held. Correct per `.claude/design/combat_design.md:144-147`.
- **An Aresden can hit an Elvine** freely. Correct.
- **A traveler can hit anyone, and anyone can hit a traveler** - with Ctrl. **This is wrong.**
  `combat_design.md:94-96` says travelers have beginner PvP immunity and the permission layer blocks
  the swing entirely; `relationship.cpp:83` returns `neutral`, which the Ctrl rule then opens.
  Neutral is the correct RELATIONSHIP (it drives the cursor and nameplate); the missing piece is a
  separate permission check.
- **A civilian could initiate PvP on an enemy-faction player.** `combatant_identity::stance` is
  never read (A2.5), so the civilian opt-out does not exist.
- **A criminal is an open target.** Correct - but nothing ever sets `criminal_count` above what the
  database holds, so no player can ever become one (A2.4).
- **`damage_allowed` zones already work** and would apply unchanged (`:2634-2640`): map flag plus a
  per-tile no-damage pad, checked for BOTH tiles. Good.
- **Peace stance already zeroes damage** (`:2628`). Note this differs from the original, where safe
  attack mode BLOCKED the swing against a friendly rather than landing it for zero
  (`working/reference/original/HGServer/Game.cpp:28271`). Ours is the deliberate house rule
  (`combat_design.md:133`); flagging only so it is not later "fixed" by accident.

The original's damage gate (`Game.cpp:28250-28290`) also carried three things we have no equivalent
for: a **rag-protection window** for a freshly-entered player, a **party exemption**, and a
**per-tile safe attribute on the target's tile**. We have the third. The first is worth having and
is cheap.

**Recommendation C-1.** Permission is a SEPARATE function from relationship. Add
`hb::shared::game::pvp_permission(attacker_identity, target_identity, bool ctrl)` in
`src/shared/game/relationship.h` returning allow / needs-ctrl / forbidden, and give it the four
rules `combat_design.md:144-147` already specifies: traveler immunity (either side) -> forbidden;
target criminal -> allow; same faction -> needs-ctrl; civilian attacker vs enemy-faction target ->
forbidden. Shared, so the client's cursor and the server's gate cannot disagree - which is the whole
reason `compute_relationship` lives in `shared/` in the first place.

---

## D. Tile contention

This is the question the user asked most directly, so it gets the fullest trace.

### D1. Who owns occupancy

Nobody, as a structure. There is no occupancy grid. `tile_occupied` (`world_runtime.cpp:1108`) is a
**linear scan of every session and every npc on the server**, filtered by map, executed once per
candidate step:

```cpp
for (const client_session& other : m_clients)
{
    if (!other.entered || other.dead || other.entity.id() == exclude_id || other.map_name != map_name)
    {
        continue; // a dead player is a corpse - it does not block the tile (1999 behavior)
    }
    ...
}
for (const npc& other : m_npcs)
{
    if (other.entity.id() == exclude_id || other.map_name != map_name)
    {
        continue;
    }
    ...
}
```

The claim itself is atomic and immediate: `entity::start_move` (`src/shared/game/entity.cpp:39-40`)
jumps the logical tile to the destination the instant the step is accepted, and the render slide is
pure presentation. So a tile is claimed on ACCEPT, not on ARRIVAL, and there is no window in which
two entities both hold it server-side. **That part is right, and it matches the original**, which
did `ClearOwner` on the old tile and `SetOwner` on the new one in the same breath
(`working/reference/original/HGServer/Game.cpp:1350`, `:1356`) against a per-tile `m_sOwner` field
(`Map.cpp:180`, tested at `Map.cpp:282`).

**Bug D-a (found here).** The npc loop above has **no `dead` check**, while the player loop does. A
slain creature therefore keeps blocking its tile for `combat.corpse_linger_seconds` (default 1.5 s,
`src/server/combat_config.h:116`) until `reap_dead_creatures` retires it (`:3215`). Kill a monster
in a doorway and nobody - player or creature - can walk through for a second and a half. This
contradicts the player branch's own comment, contradicts the original (which kept corpses in a
separate `m_sDeadOwner` field precisely so they would not block, `Map.cpp:328`), and is a one-line
fix.

### D2. What actually happens when two players want one tile

Validation order in `handle_move` (`world_runtime.cpp:944`): dead (`:964`) -> teleport-locked
(`:972`) -> flinching (`:980`) -> origin match (`:987`) -> adjacency and facing (`:993-1005`) ->
terrain (`:1007`) -> speed floor (`:1014`) -> **occupancy (`:1022`)**. Occupancy is last, which is
correct: it is the only check that can change between two identical requests.

The service loop is `service_clients` (`:673`), called once per 2 ms network poll (`run:5347`,
`network_poll_interval` at `:35`). It walks `m_clients` **in vector order**, and for each session
does `pump_receive` -> dispatch every message that had arrived -> `flush`.

That produces the following, and the user should read it as the answer:

**The winner is decided by position in `m_clients`, which is TCP accept order, not by who moved
first.** Both requests may have been sitting in their kernel buffers for a millisecond; the session
whose socket is drained earlier in the loop is validated first, claims the tile, and the other is
rejected. `m_clients` order never changes except by disconnect (`:936`). So **the player who
connected earlier wins every contested tile against a given opponent, every time, for the whole
session.** It is not a coin flip and it is not first-come-first-served; it is a stable, invisible
seniority.

**The loser gets `move_reject` (0x0082) and nobody else is told anything.** `reject` (`:950`) sends
only to the mover, carrying the server's authoritative tile and facing. `broadcast_move` runs only
on accept (`:1044`), so observers never saw a step that did not happen. That part is clean.

**Answers to the four failure modes the brief named:**

1. **Does the client predict and then snap back?** Yes. The client predicts optimistically
   (`src/client/in_game_screen.cpp:4139`, `m_player.start_move` before `send_move_request`), and
   `reconcile_reject` (`:4823`) snaps rather than lerps - which is right for a >1-tile delta and
   arguably too harsh for a 1-tile one. **But the worse part is what else it does**: it clears
   `m_path`, `m_path_index` AND `m_has_move_goal` (`:4834-4836`). The player stops dead and does not
   resume walking anywhere. A single lost tile race in the middle of a long walk abandons the whole
   journey. `.claude/design/decisions/world-objects/movement-and-pathfinding.md` specifies the opposite -
   "REACTIVE - on a server REJECT for an obstacle we did not know about ... learn the blocking tile,
   re-path" - so this is designed-and-not-built, not a design choice. **Client-side; handed to
   `player_interaction_client.md`.**

2. **Can both briefly occupy the tile on different clients?** Yes, on the loser's screen, for about
   one round trip. Both clients predicted the step because both saw the tile free at prediction time
   (the client's pathfinder does include remote-entity occupancy - `map_passability` at
   `in_game_screen.cpp:1151` and the per-step re-validate at `:4113` - but only as a snapshot). The
   loser draws itself standing on the tile until `move_reject` arrives, while the winner's
   `entity_moved` slides the other player onto the same tile. So for one RTT the loser sees two
   bodies on one square. The server state was never ambiguous.

3. **Is there a rejection message, or does the loser just not move?** There is a message, and it is
   position-only. `move_reject` carries `sequence`, `x`, `y`, `direction` and **no reason**
   (`src/shared/net/protocol.h:630-641`). The client cannot distinguish "a wall" from "a player"
   from "you are moving too fast" from "you are staggered" - **nine** distinct `reject()` returns in
   `handle_move` (`world_runtime.cpp:966, 974, 982, 989, 997, 1003, 1010, 1016, 1024`), plus a tenth
   caller in `handle_attack` for a blocked dash lunge (`:2593-2599`, sent with `sequence = 0`), all
   collapse to one wordless snap. The client therefore cannot learn the blocking tile, which is the
   second half of why (1) is unrecoverable.

4. **The swap deadlock.** Two players standing face to face, each stepping into the other's tile:
   A is validated, B's tile is occupied, reject. B is validated, A's tile is occupied (A never
   moved), reject. **Neither can ever pass the other in a one-tile corridor.** This is faithful to
   the original - `bGetMoveable` returns false on any `m_sOwner != 0` (`Map.cpp:282`) with no swap
   exception - so it is not a bug, but it IS a hitch the user will feel, and the original softened
   it in a way we have not: on a blocked move the original set `m_bIsMoveBlocked`
   (`Game.cpp:1440`), which suppressed the next move-frequency check
   (`Game.cpp:46983-46986`) so the client could immediately retry without tripping the speed guard.
   We have no equivalent; our `min_move_interval_seconds = 0.18` floor (`world_runtime.cpp:51`) is
   measured from `last_move_seconds`, which a REJECT does not update (`:1035` is inside the accept
   path), so a retry is not actually throttled. That is correct by accident, and worth a comment
   saying so before someone "tidies" the floor to cover rejects too.

5. **The follow stall (not in the brief, but the same mechanism and more common).** A follows B down
   a corridor, one tile behind, both running. B steps forward, vacating tile T; A steps into T. If A
   sits EARLIER in `m_clients` than B, A is validated first, T is still B's, A is rejected - and by
   (1) A stops walking entirely. B walks away. This is the "hitch" a player will actually report,
   and it happens on the majority of steps for the unlucky ordering, not occasionally.

### D3. Can we do it better? Yes. Recommendation.

Four changes, in the order they should land. The first two are the ones that matter.

**D-1. Give `move_reject` a reason code.** One `u8`. Values: `blocked_terrain`, `blocked_entity`,
`too_fast`, `staggered`, `dead`, `teleport_locked`, `bad_origin`, `bad_step`. This is the enabling
change for everything else - without it the client is guessing, and a guessing client is a client
deciding an outcome, which is the principle violated. **Coordinated packet change (server + client,
same change set.)**

**D-2. On `blocked_entity`, the client re-paths instead of abandoning.** With the reason in hand,
`reconcile_reject` marks the tile blocked for this instant and re-runs `issue_move_to(m_move_goal)`
rather than clearing the goal. A follow stall then costs one step of hesitation instead of the whole
journey, and a genuinely impassable route degrades to A*'s existing path-to-nearest-reachable.
**Client-side change; the design already calls for it.**

**D-3. Do NOT add tile reservation or a same-tick arbitration queue.** The obvious "fix" - collect
all move requests for a tick and arbitrate them together - would replace a stable unfair order with
a random one, add a tick of latency to every step, and buy nothing a re-path does not already buy.
The original did not do it. The contention is not the problem; the loser's RECOVERY is. Fix the
recovery.

**D-4. Fix the seniority, cheaply, only if it still shows after D-2.** If a measurable bias remains,
the cheap correction is to rotate the start index of the `service_clients` walk each poll
(`m_clients` traversed from `poll_counter % size`), which costs one modulo and makes the advantage
uniform over time rather than permanent. This is a fairness patch, not a correctness one; do it only
with evidence from `test`, and say in the code that it is deliberate.

**D-5. Replace the O(N) occupancy scan with a per-map occupancy grid** - the original's `m_sOwner`,
which `.claude/design/decisions/world-objects/movement-and-pathfinding.md` already committed us to
("replicate the original `m_sOwner`") and which was never built. A `std::vector<std::uint32_t>` of
`width * height` per loaded map, written on accept and on warp/spawn/despawn/death. Turns
`tile_occupied` from O(players + npcs) into O(1), and is the prerequisite for the swap rule below if
we ever want one. Also fixes D-a for free, because a corpse simply clears its cell. Do this when the
population makes it matter, not before.

**On the swap deadlock specifically: leave it.** The user's standing preference is 1999 fidelity over
modern convenience, and a swap exception is a modern convenience with real costs - it lets two
players trade places through a doorway one of them is meant to be holding, and it needs a
simultaneity window that does not exist in a per-step model. It is listed in section G as a question
for the user rather than decided here.

### D4. What was already known

`.claude/design/decisions/world-objects/movement-and-pathfinding.md` ends with a standing TODO:

> **TODO - deferred until multi-entity exists (do not forget):** the dynamic tile-claim / occupancy
> race layer (server occupancy broadcasts feeding the client's dynamic blocked set; full contention
> handling - two movers one tile, stale occupancy, swap/follow stalls) can only be EXERCISED once
> remote entities + server occupancy broadcasts exist

Multi-entity now exists. This section is that TODO coming due, and D-1 through D-5 are its answer.

---

## E. Rate and volume

### E1. The per-step cost

Every ACCEPTED player step runs `broadcast_move` (`world_runtime.cpp:1206`), which is:

- a loop over all sessions, two `stream_to` calls each (`:1216`, `:1222`);
- a loop over ALL npcs on the server (`:1226`) - not just this map, filtered inside `within_interest`;
- `stream_objects` (`:1232`), `stream_teleports` (`:1233`), `stream_ground_items` (`:1234`).

`stream_objects` calls `map_service::objects_in_interest` (`src/server/map_service.cpp:199`), which
is `within_radius` (`map_service.cpp:25`) - **a full linear scan of every object on the map**, each
match copied into a `std::vector`. Measured from the shipped assets: `middleland` carries **14,827**
objects, `bisle` 6,072, `areuni` 5,446; 52,240 across 78 maps. A running player steps every 0.304 s,
so one player running across middleland costs ~49,000 distance tests per second in this function
alone, plus the vector churn, plus `known_contains` - a **linear** `std::find` over
`known_object_ids` (`world_runtime.cpp:162`), which at radius 30 in a dense town holds hundreds of
ids. The in-range x known product is the real cost, not the map scan.

None of this is per-observer, so it is O(N) in players, not O(N^2). But it is a large constant, it
is paid on the hot path, and it is entirely avoidable: objects and teleports never move, so their
reconcile only needs to run when the observer CROSSES a cell boundary, and the membership tests want
`unordered_set`, not `vector`.

### E2. The per-observer message volume

Per accepted step of one mover, each of the other N-1 sessions in range receives one `entity_moved`:
16 bytes on the wire (4-byte frame header + 12-byte payload - `protocol.h:1377`). So the broadcast
volume is:

```
messages/sec = N * (N-1) * steps_per_sec
bytes/sec    = messages/sec * 16
```

At the run cadence (3.29 steps/s) with everyone in one AOI:

| N players in one AOI | msgs/sec | outbound bytes/sec |
|---|---|---|
| 10 | 296 | 4.7 KB |
| 50 | 8,060 | 129 KB |
| 100 | 32,570 | 521 KB |
| 200 | 130,900 | 2.1 MB |

That is fine to about 100 and uncomfortable past it - and note this is movement ALONE, before HP
broadcasts (recommendation A2.1) which would add one 18-byte framed message (`entity_hp`,
`protocol.h:1462`) per damage event and per regen tick, per observer. It is the classic dense-crowd problem and the classic answers apply
(a smaller AOI for movement than for existence; coalescing a tick's `entity_moved` messages into one
batched message per observer). Neither is urgent. **Do not pre-optimize this; do measure it before
adding per-observer HP.**

### E3. The unbounded outbound buffer - is it reachable here?

`connection::queue_message` (`src/shared/net/connection.cpp:22-37`) appends to `m_outbound`
(`connection.h:61`) with **no cap on the buffer**, only a per-message cap
(`max_payload_size = 48 KB`, `connection.h:25`). `flush` (`connection.cpp:39`) treats
`would_block` as success and carries the remainder forward, so a client that never drains its socket
grows server memory without bound.

**Via broadcast alone: reachable, but slowly.** An entered-but-not-reading client in a crowd of 50
accumulates ~129 KB/s (E2). Real, but a session is bounded by a player being present.

**Via `cache_sync_request`: reachable fast, and before authentication.** In `service_clients`
(`:684-694`) the cache handshake is answered **before** the `client->entered` check, deliberately
("stateless, so it is allowed before OR after world entry"). And `accept_clients` (`:420`) has **no
session cap at all** - `m_max_players` is consulted only in `handle_preload` (`:319`), which is the
login server's reservation path, not the game port. So an unauthenticated TCP peer can open
arbitrarily many sessions, spam `cache_sync_request`, and never read - each request queueing up to a
48 KB response into an unbounded buffer. There is also no idle timeout on a connected-but-not-entered
session.

**Recommendation E-1.** Three small things, none of which touch the packet contract:

1. Cap `m_outbound`. On overflow, log and close - a client that is that far behind is gone anyway.
   The cap belongs in `connection`, so the login server gets it too.
2. Cap concurrent game-port sessions in `accept_clients`, and add an idle timeout on a session that
   has not sent a valid `world_enter_request` within a few seconds.
3. Rate-limit `cache_sync_request` per connection, or defer answering it until after world entry.
   The pre-entry allowance exists for the loading screen and can keep a small token bucket the same
   way chat does (`world_runtime.h:44-45`).

None of this is player-interaction work, but the crowd this document is designing FOR is what makes
it reachable.

---

## F. What must change - the phased plan

In project terms. **(P)** = coordinated pair; both sides land in one change set.

| phase | who | what | depends on |
|---|---|---|---|
| **1. Move rejection carries a reason** **(P)** | server + client | `move_reject` gains a `u8 reason`; the server fills it at each of the nine `reject()` returns in `handle_move` and the dash snap-back in `handle_attack`; the client stores it. Nothing behaves differently yet. | - |
| **2. Reject recovery** | client | On `blocked_entity`, mark the tile and re-path to the standing goal instead of clearing it. Kills the follow stall and the mid-journey abandon. | 1 |
| **3. Corpse does not block** | server | Add the missing `dead` skip to `tile_occupied`'s npc loop (`world_runtime.cpp:1122`). One line; fixes D-a. | - |
| **4. One notion of visibility** | server | `broadcast_to_observers_of(subject_id, msg)` + `broadcast_at_tile(...)`; route every entity-scoped broadcast through the first. `broadcast_attack` becomes observers-of-attacker UNION observers-of-target. No wire change. | - |
| **5. Observer HP** **(P)** | server + client | Broadcast `entity_hp` (already carries `object_id`) to observers of the subject at every existing send site. Client renders a remote HP bar / nameplate ratio. Measure the volume first (E2). | 4 |
| **6. Player stop + action on appear** **(P)** | server + client | Emit `entity_stopped` for players when their step's slide completes (mirroring `broadcast_npc_stopped`), and add `action` + `stance` to `entity_appeared` so a mid-run or combat-stance player streams in correctly. Closes A2.2 and half of A2.3. Restores `DEF_OBJECTSTOP` fidelity. | 4 |
| **7. `entity_status_changed`** **(P)** | server + client | The message `.claude/design/combat_design.md` section 8 already specifies: `{ object_id, faction, engagement, criminal_count, stance }`, broadcast to observers on any change. Closes A2.3 and A2.9. | 4, 6 |
| **8. Shared PvP permission** | server (+ client reads it) | `pvp_permission(attacker, target, ctrl)` in `src/shared/game/relationship.h`; wire in the traveler-immunity and civilian rules `combat_design.md:144-147` already specify; make `combatant_identity::stance` load-bearing. No wire change - the client already has both identities. | - |
| **9. PvP damage path** **(P)** | server + client | `handle_attack` resolves a PLAYER target as well as an npc: reach, zone, permission, mitigation via `player_defense`, flinch, `attack_event`, `kill_player`. Client: fix `creature_at_cursor` (`.claude/design/bugs/0007`) so a swing can be requested at all. **Neither half is useful without the other.** | 5, 8 |
| **10. Criminal accrual + persistence** | server | Set `criminal_count` on a qualifying player kill; write `engagement` and `is_criminal` back in `save_player`. **No migration** - `stage/server/db/player/0005` already has the columns. Server states: requires player.db schema v5 or later, which is already met. | 9 |
| **11. Mutual-combat window** | server | The 5-minute per-pair window `combat_design.md` resolved fork 1 specifies. In-memory, never persisted. | 10 |
| **12. Hardening** | server | Cap `m_outbound`; cap and time out game-port sessions; rate-limit pre-entry `cache_sync_request`. (E-1.) | - |
| **13. Occupancy grid** | server | Per-map `m_sOwner` equivalent; O(1) `tile_occupied`. Also: `unordered_set` for the four interest sets, and a cell-crossing gate on `stream_objects` / `stream_teleports`. Performance only - no behaviour change. Do it with a measurement, not on principle. | 3 |
| **14. Verify** | test | Two clients, one corridor: follow, head-on swap, simultaneous diagonal into one tile. Then a PvP pass: hover, target, swing, damage numbers on both screens, HP bars on both screens, a kill and a revive with an observer watching. | 2, 9 |

**Contract statements for the PM.** Phases 1, 5, 6, 7 and 9 are packet changes and must be agreed
with the `client` agent before either side is written. Phase 10 needs **no migration** - the columns
exist at player.db `0005`. No phase in this plan requires the `sql` agent.

**Release.** I propose `server_release` moves **Minor** once phases 1-9 land (PvP is a meaningful
addition, not a fix), and **Patch** if only phases 1-4 and 12 ship. That is a proposal for the user
to accept or refuse, not a decision.

---

## G. Open questions

Each with a recommendation, so none of them blocks by simply existing.

1. **Should two players be able to swap tiles?** Today they cannot, ever - a head-on pair in a
   corridor is a permanent deadlock (D2.4), faithfully to the original.
   *Recommendation: leave it.* The user's standing preference is 1999 fidelity, and a swap rule
   needs a simultaneity window a per-step model does not have. Revisit only if a player reports it.

2. **Should `move_reject` snap, or lerp, on a one-tile correction?** The snap is right for a warp and
   harsh for a lost tile race - the player's own body jumps backwards by a tile.
   *Recommendation: keep the snap (the position must be authoritative and instantly true), and let
   the CLIENT smooth the rendered position over ~80 ms while the logical tile is already correct.
   That is presentation, which is the client's job, and it does not weaken authority.* Client-side.

3. **Should observers see a remote player's exact HP, or a coarse band?** Exact numbers make PvP
   readable and also make it calculable - a bot knows precisely when to commit.
   *Recommendation: exact, matching the local bar.* The user's raw-interim-display preference points
   the same way, and the original transmitted enough state for the same inference. Revisit at PvP
   balance, not now.

4. **Is `aoi_radius_tiles = 20` right for movement broadcast, given E2?** Existence and movement share
   one radius today.
   *Recommendation: keep one radius until a real crowd is measured.* Two radii is a second notion of
   visibility, which is exactly the mistake section B is trying to remove. If the volume forces it,
   make it a documented split with one helper each, not an inline constant.

5. **Should a rejected step count against the speed floor?** It does not today (`last_move_seconds`
   is set only on accept, `world_runtime.cpp:1035`), which lets a blocked player retry immediately.
   That is what makes phase 2's re-path feel instant, and it mirrors the original's
   `m_bIsMoveBlocked` suppression (`Game.cpp:46983`).
   *Recommendation: keep it, and add a comment saying it is deliberate*, because it currently reads
   as an oversight and will be "fixed" by someone.

6. **A speed-hacked client can move ~1.7x run speed and every observer sees it smoothly.** The floor
   is 0.18 s (`world_runtime.cpp:51`) against a 0.304 s run cadence - the margin is for network
   jitter and matches the original's ~200 ms.
   *Recommendation: leave the floor, and add a counter*: log a session that sustains steps under the
   run cadence for N consecutive steps. Cheap, and it turns an invisible advantage into evidence.
   Tightening the floor instead would punish real jitter.

7. **Does a `say` bubble need a name until the hover nameplate exists?** `.claude/design/bugs/0007` shows the
   fallback the chat design leans on is not built, so a bubble in a crowd is currently
   unattributable.
   *Recommendation: no wire change.* `chat_message` already carries `speaker_name`
   (`world_runtime.cpp:4234`); this is entirely a client rendering decision, and phase 9's fix to
   `creature_at_cursor` restores the intended fallback anyway.

8. **What happens to a fight when one participant logs out?** Nothing today: `announce_leave` fires
   and the entity is simply gone. The original had a `m_dwLogoutHackCheck` stamped on every player
   who took damage (`Game.cpp:28272`) - a combat-logout guard.
   *Recommendation: defer to phase 11.* The mutual-combat window is the natural place to hang a
   logout delay, and building it earlier means building it twice.

9. **Bug 0004 (the same character entering the world twice) is unresolved and interacts with all of
   the above.** Two live objects backed by one `characters` row means two interest-set members with
   one name, two sets of broadcasts, and a save race.
   *Recommendation: decide it before phase 9.* PvP against your own duplicate is not a scenario
   anyone should have to reason about. The decision (reject the second claim, or evict the first) is
   the user's; the enforcement point is `handle_preload` (`world_runtime.cpp:319`).
