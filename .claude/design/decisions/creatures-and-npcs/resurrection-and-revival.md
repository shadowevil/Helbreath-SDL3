# resurrection and revival: the four routes back to life (server batch G2, 2026-09-28)

_Split out of `.claude/design/decisions/creatures-and-npcs.md` to keep lookups cheap; this is still part of the
decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`. The
canonical combat plan is `.claude/design/combat_design.md`. The client-side resurrection OFFER DIALOG's own
clock is documented in `combat-identity-and-zones.md`; this file is the server mechanics behind it, plus the
Revive button and Recall._

_Moved verbatim (condensed) from `world_runtime.cpp` comments by the 2026-09-28 short-comments sweep; the
code keeps a one-line summary. There are four ways a dead (or displaced) player returns: the Revive button
(`revive_player`, home town, full hp), the Resurrection spell (`revive_player_in_place`, half hp, no
schema, no warp), and Recall (`recall_player`, a live player's teleport, not a revival)._

_KEPT WHOLE at ~11 KB - the offer/re-validate/occupancy vocabulary is shared across all four routes, so a
question about any one of them usually touches at least one other (e.g. why an offer dies with the corpse
is only answerable next to the Revive button's own hp-bar broadcast)._

## the Revive button: `revive_destination`, `revive_player`

- **The destination is the faction-home town's initial point** - Aresden to `aresden`, Elvine to `elvine`,
  and a traveler (everyone, until faction selection lands) to the starting map. If a faction's home map is
  not loaded, it falls back to the starting map so a revive always resolves somewhere valid.
- **`revive_player` clears `dead` BEFORE the warp**, so `perform_warp`'s re-stream (`announce_enter`) shows
  home-area observers a LIVE player, not a corpse (`entity_appeared` carries the dead flag). If the home
  spawn cannot resolve, `perform_warp` aborts before touching anything, so the session reverts to dead - the
  player stays a corpse and the request can be retried (the client, which clears its own dead state only on
  `world_warp`, is never left soft-locked believing the server thinks it is alive).
- **A revive is not a step, so it RESETS the movement budget rather than spending from it.** The player has
  just been placed somewhere else entirely by the server; starting them with a full burst allowance would
  let them cross two tiles the instant they materialise, and starting them mid-budget would throttle a step
  they have every right to take. One floor from now is neither.
- **A standing resurrection offer dies with the corpse it was made to.** Without this the offer outlives the
  body: a player raised by the Revive button keeps a caster's still-open offer for the rest of its window,
  and if they die AGAIN inside it, a stale "yes" would raise them off an offer made for a death that is
  over - possibly on a different map, from a caster nowhere near. `accept_resurrection`'s own re-validation
  cannot catch this, because every term it checks (an offer stands, has not lapsed, the target is dead) is
  true again by then. Clearing it the moment the player stops being dead is what makes the offer mean the
  specific death it was cast on; silent, the same way `expire_resurrect_offers` is silent.
- **The player is told they are alive again, on every observer's screen, not only their own.** `perform_warp`
  repositions but never touches hp, and the warp only re-streams observers at the DESTINATION - so without
  an explicit `broadcast_entity_hp` + dead-flag broadcast, a revived player stayed a corpse on every screen
  that had been watching the body since the death, with no other channel to say otherwise.

## the Resurrection spell: `may_resurrect`, `offer_resurrection`, `handle_resurrect_answer`, `accept_resurrection`

- **`may_resurrect` is four PURE, STATIC terms**, so the whole table can be pinned without a running world -
  none of these answers is visible in play, since the spell puts a question to somebody ELSE's client, and a
  refusal and an unanswered prompt look identical from the caster's side. `entered` (a session with no
  position and no client to ask), `dead` ("which can revive players when they are dead" - the one term 1999
  also checks explicitly, Game.cpp:19977), `not self` (a corpse cannot cast, so self-resurrection is
  unreachable through the cast path today - refused anyway, because unreachable-today is not
  impossible-forever), and `same map` (the beat resolves on the cast's own map, and a body found on it is by
  construction on it - stated because the alternative, trusting the tile alone, is exactly how a cross-map
  resurrection would arrive the day anything else calls this). THERE IS DELIBERATELY NO FACTION TERM: nothing
  in the user's spec limits who may be raised, the answer belongs to the person being asked (that is what
  makes it a request rather than an application), and a faction gate here would silently make the spell
  useless in the one place it matters most - a mixed party, or a traveler.
- **A second offer REPLACES the first** (`client_session::resurrect_offer_caster_id`). Refusing a second cast
  instead would turn one cast on a body into a LOCK on it - cast Resurrection on a corpse with no intention
  of raising it, and nobody else can until the timer runs out, which is a griefing route, not a rule. The
  newest offer is also the one whose caster is most likely still standing there.
- **The prompt goes to ONE session: the dead player, never the caster** (user: "It is a request revive not a
  forced revive" - mirroring 1999's own `DEF_NOTIFY_RESURRECTPLAYER` / `DEF_REQUEST_RESURRECTPLAYER_YES/NO`,
  Game.cpp:11533/46853). Nothing is sent to the caster: from their side, a refusal, a lapse, and a target who
  alt-tabbed are the same event (the body did not stand up), and inventing a way to tell them apart would
  hand out information about somebody else's choice the spell does not owe them. The target's name rides raw
  on the wire - server-authored content, resolved or shown raw by the client, never pre-localized here.
- **The offer is checked BEFORE the answer is read, and that order is the anti-cheat rule, not tidiness**:
  both a yes and a no are dropped when no offer stands, so a modified client cannot use a "no" to probe
  whether one does. 1999 disconnected for the same shape (Game.cpp:46868); our rule everywhere else
  (`handle_attack`, the unlearned-spell gate) is the silent drop plus a log, so a forged message teaches the
  sender nothing.
- **`accept_resurrection` re-validates EVERYTHING from scratch** - the offer, its expiry, and the target
  still being dead - because the seconds between the prompt and the click are seconds in which any of the
  three can have stopped being true. Being revived by the player's OWN hand (the Revive button) while the
  prompt was still up is not a fault and not a hack, just an answer to a question that stopped applying, so
  the offer is cleared and nothing else happens. A REFUSAL clears the offer too (rather than letting it
  lapse) - a body that said no can be offered again by the next caster immediately, instead of staying locked
  for the rest of a window nobody is waiting on. The offer is spent EITHER WAY: `revive_player_in_place`
  re-checks the one thing `accept_resurrection` cannot (whether the death tile, or anything near it, is
  still free), and a caster whose target could not stand up simply watches the body stay down, exactly as
  for a resurrection nobody answered - the target's own Revive remains available regardless.
- **`expire_resurrect_offers` is silent to both sides.** Nothing was spent by the player who did not answer,
  and telling a corpse that an ignored offer has lapsed is noise; the caster is not told either - they
  watched the body not stand up, which is the whole of the information there is.
- **`expire_resurrect_offers` runs on the 20 Hz sim tick, not the 2 ms poll (spells.md 4.50 item 8; server batch
  G3, 2026-09-28).** A resurrection offer is the only server state with a deadline that nothing else touches, and
  its window is 30 seconds, so 50 ms of sampling jitter is 0.17% of it and invisible - the same reasoning as a
  field's cadence. It is cheap while nobody is dead: it walks the session list and every live player fails the
  first term.

- **`dead_player_at` is the exact complement of `player_at`, as two functions and not one with a flag**: every
  caller in the server wants the living and exactly one (the resurrect outcome, whose subject is a corpse that
  `collect_tile_occupants` skips) wants the dead, and a shared function with a bool would put the burden of
  remembering that on ~30 call sites instead of this one. It has NO straddle and no share: death ends the step
  (`kill_player` clears `moving_streamed`, the corpse holds its dying pose), so a body is on exactly one tile
  and there is at most one per tile.

- **`advance_entities` stands a revived player up the frame the dying fall completes.** A revive landing INSIDE
  the dying animation (640 ms for a player, `entity_action.h`) is still refused by `can_start` - the body is
  genuinely still falling - and the revive paths call `start_rest()` once and never again, so the pose would
  stay `dying` for an ALIVE player until their next step happened to be accepted. The clock alone does not make
  this repair; that frame is both the correct animation order and the only moment the gate allows it.
  Creatures carry the same dying lock (`creature.h`); this concerns a live one's one-shots, not corpses (a
  reaped creature respawns as a fresh entity).

## `revive_player_in_place`: the Resurrection spell's own placement rule

- **"They revive at their death location, not their recall point"** (the user). So there is NO WARP here at
  all - a dead player never moved (`kill_player` leaves them exactly where they fell, corpse pose held), so
  their current tile IS the death location and standing them up needs no destination to resolve. This also
  means the function needs NO SCHEMA: a death location only needs to be PERSISTED for a player who died,
  disconnected, and came back - and that case cannot reach here, because `save_player` writes a dead player
  as the state they will revive INTO (full hp, home spawn), so they are already alive somewhere else by the
  time anyone could cast on them.
- **The half-hp fraction's own rationale and 1999 citations are `server-tuning.md`'s**
  ("resurrect_hp_fraction") - the Revive button gives full hp at town, this gives half where the player
  fell, and what the difference buys is not losing their position. MP, SP, and hunger are deliberately
  untouched (our own Revive button does not touch them either; 1999's wand topping all three up is a
  divergence for the user to settle deliberately, not to smuggle in here). The result is FLOORED, not
  rounded, matching how the old integer division behaved.
- **The death tile's occupancy is re-checked at the moment of standing up, not earlier.** A corpse does not
  hold its tile (`tile_occupied`, 1999 behavior), so a live player can walk onto the exact tile a body is
  lying on while it is still down; standing it up without checking would put two live bodies on one tile,
  the invariant the move validator, the spell step-occupancy rule, and every other placement path rest on.
  Checked HERE, not earlier, because only now - the instant the corpse is about to become a live body again -
  does the tile's occupant actually matter. If the death tile was taken while the player was down (rare -
  someone else had to walk onto a corpse's exact tile), `perform_warp` is reused rather than a bare
  `set_tile`, because it is the one existing path that tells the OWNING client its new position unprompted
  (`world_warp`) as well as re-streaming observers - the destination is this player's own map, so it is a
  same-map reposition, not a zone change. The impossible-after-a-fresh-check guard mirrors the one
  `revive_player` already carries: undo, stay dead, let the body be raised again on the next attempt.
- **The movement budget is reset the same way `revive_player`'s is** - the body stands up rather than being
  moved, but it has been immobile just the same and its budget is stale.
- **The two broadcasts are exactly `revive_player`'s two, for exactly its reasons**: the hp bar on every
  screen watching, and the dead flag itself - without the second, a revived player stayed a corpse on every
  screen that had been watching the body, since `entity_appeared`'s dead flag is only re-read on a fresh
  stream and there is no warp here to trigger one.

## Recall is not a revival

Recall (spells.md 4.50 item 6, `recall_player`) warps a LIVE player home and never touches hp or death -
its mechanics are recorded with the rest of the warp system, in
`world-objects/teleportation.md`, not here.
