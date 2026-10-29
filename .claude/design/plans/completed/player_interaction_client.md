# player interaction - the CLIENT side

> **STATUS: BUILT** (moved to `.claude/design/plans/completed/` 2026-09-05). Shipped in commit `ce87667` - the client half of the same change set.
> This file is the DESIGN RECORD of how that was decided and built - not a live to-do list.
> Anything it marks as deferred or open BELOW is still deferred: shipping the headline work
> did not close those, and they were not re-audited when this banner was added.
> The landed architecture belongs in the decisions ledger (`.claude/design/decisions.md`), not here.

*KEPT WHOLE (2026-09-04). This is one continuous argument, not a set of topics: section B's size
verdict depends on section A's split, section F's phasing depends on both, and section E only makes
sense once you know what a PvP test has to observe. Splitting it would make every question span
three files. Read A -> B -> C before F.*

Status: **BUILT** (commit ce87667). As written 2026-09-04 by the `client` agent, a review: no production code had been written when it was made, and no client or server was launched - every statement below was read off the source
at the line cited, as it stood on 2026-09-04. The work has since shipped (see the banner above). See "What was not verified" at the end.

**Companion document: `.claude/design/plans/completed/player_interaction.md`** covers the SERVER side - what is
streamed, the PvP permission gates, and tile contention as the server resolves it. Where this
document names a packet change it is a coordinated pair, and the server half lives there. Nothing
here restates it.

**The principle this whole review is measured against:** the client is the renderer, the server is
the composer. The server decides what happened; the client draws it. Prediction is allowed and
needed for feel - but a prediction is a guess the server can overrule, never a decision. Any place
the client would DECIDE an outcome is a finding.

---

## A. The cursor and targeting model

### A1. What exists today

`in_game_screen::creature_at_cursor` (`src/client/in_game_screen.cpp:3912-3951`) is the ONE cursor
pick in the in-game screen. It maps the logical point into world-view pixels
(`map_ui_to_world`, then `* m_camera_zoom`), walks `m_remote_entities`, hit-tests each candidate
against its drawn silhouette with a 5px margin (`creature_hit_margin_pixels`, line 346), and returns
the topmost in draw order (`tile_y * depth_tile_stride + tile_x`, line 3943).

It opens with the filter this whole review exists because of (line 3925):

```cpp
if (!remote.is_creature || remote.dead)
{
	continue;
}
```

`attackable_target` (`:3478-3493`) is the permission verdict: an invulnerable keeper is never
attackable; a `relationship::enemy` may be swung at freely; anything else needs
`m_context.ctrl_down`.

The six call sites are catalogued in `.claude/design/bugs/0007-players-are-invisible-to-the-cursor.md` and
are correct. **There is a seventh site the bug does not list, and it is a second, independent
filter:** `cursor_frame` re-checks `found->second.is_creature && !found->second.dead` at `:3527`
before it will show the sword. Relaxing line 3925 alone leaves the attack cursor off a player.

### A2. Three faults that "relax the filter" would not fix

**1. `attackable_target` cannot tell a player from a creature.** It takes a bare
`const game::entity&` and calls `identity_of(target, false)` at `:3485` - `is_player` hardcoded to
false, so every target is flattened as a CREATURE. `compute_relationship`
(`src/shared/game/relationship.cpp:26-96`) then takes Rule 2 (target is a creature) instead of
Rule 4 (PvP). The nameplate branch gets this right - it passes
`identity_of(subject, subject_is_player)` at `:3803`, because it has the `remote_entity` record and
the predicate does not.

The divergence is not cosmetic. Rule 2 tests `viewer.team == target.team` FIRST and returns
friendly; Rule 4 tests `target.criminal_count > 0` first and returns enemy. So a **criminal
same-faction player would read FRIENDLY**, and a **criminal traveler would read NEUTRAL** (Rule 2's
`case faction::traveler`). The criminal flag - the entire open-target mechanic - is silently
dropped the moment players reach this function. The engagement (civilian/combatant) is dropped with
it.

**2. The hitmask cannot hit-test a player, and fails silently.** `creature_hitmask` keys its cache
on `subject.display_id()` (`src/client/creature_hitmask.cpp:104`) and loads
`sprites/entities/<internal_name>` from the entity registry (`:35-47`). A player's `display_id()` is
0 - `src/shared/game/entity.h:266` says so outright: "0 = not a registry entity, e.g. a player" -
and the client never assigns one to a remote player (`in_game_screen.cpp:7052-7057` builds a
`game::player`, sets id / tile / direction / faction / engagement / criminal, and never touches
`display_id`).

`entity_registry::entry_of(0)` does not fail cleanly. It returns entry 0, and the registry header
states plainly that "display_id 0 is a real entity, not a 'none' sentinel"
(`src/shared/game/entity_registry.h`, the class comment). So the player's mask resolves to some
other creature's art. `frame_for` then indexes `kind.sheets[subject.action()]` with a PLAYER action
index (0-11, `src/shared/game/entity_action.h`) into a creature's sheet list, so most actions fall
off the end and return `nullptr` (a clean miss), and any that do not are tested against another
creature's silhouette. Either way a player is unpickable and nothing logs it.

**Consequence for phasing:** admitting players to the pick without a player-aware hit-test changes
nothing observable. The mask is not an afterthought of this fix, it is part of it.

**3. The pick runs up to three times a frame, plus once per click.** `draw_entity_overlays` calls it
at `:3718`; `resolve_held_cursor` calls it at `:4364` and is itself called from both
`update_held_left_action` and `update_held_right_action`. Each call is an O(visible entities)
per-pixel test. Creatures-only keeps that small; PvP is exactly the situation that crowds it.

### A3. The right shape: one pick, two verdicts

Compute the pick ONCE per frame into a cached record, and let every call site read it:

```
struct cursor_pick
{
	std::uint32_t id = 0;                 // 0 = nothing under the cursor
	const game::entity* sim = nullptr;
	bool is_player = false;               // carried from remote_entity::is_creature, never re-derived
	bool dead = false;
	bool identifiable = false;            // may show a nameplate
	bool attackable = false;              // may receive a swing
	bool interactable = false;            // may open a conversation
};
```

- **Identify** admits every streamed entity - player or creature, living or dead. It answers "what
  is this", and it has no gate beyond "the cursor is on its silhouette".
- **Target** is a SECOND predicate over an identified pick. It answers "may I swing at this", and it
  is the only one that consults kind, relationship, the no-damage zone and the force-attack arming.
- **Interact** is a third predicate (`npc_interactable`, `:4655-4671`) already written this way.

The value of the shape is that it deletes the duplicate filters. Today `creature_at_cursor` filters
at `:3925`, `cursor_frame` filters again at `:3527`, and the pending/held-attack blocks re-run
`attackable_target` at `:6680` and `:6748`. Four places that must agree, and one of them already
does not. With a cached pick there is one place.

**This is what the 1999 client did, and the reference is unambiguous.**

`CGame::DrawObjects` (`working/reference/original/Client/Game.cpp:1921`) does the sprite contact test during
the draw for EVERY object, players included, and on contact captures ONE focus record - the tile
(`m_sMCX/m_sMCY`), `wFocusObjectID`, `sFocusOwnerType`, `cFocusName`, `iFocuiStatus`
(`Game.cpp:2040-2062`). That is Identify, and it never asks whether the thing is a player.

The command layer then applies a separate gate (`Game.cpp:31885-31887`):

```
default: // Other mobs
    if ( _iGetFOE(iObjectStatus) >= 0 ) break;
    if ( (sObjectType>=1) && (sObjectType<=6) && (m_bForceAttack==false) ) break;
    ... attack ...
```

Identify always; attack only when the target is a foe AND, for a PLAYER specifically, only when
force-attack is armed. That is the split, and it is canon rather than an invention.

### A4. Force attack: a latched toggle, not a held key

`attackable_target` gates a non-hostile swing on `m_context.ctrl_down` (`:3492`). The original used
`m_bForceAttack`, a latched mode toggled by **Ctrl+A** with an on/off event message
(`Game.cpp:25003-25011`, `DEF_MSG_FORCEATTACK_ON` / `_OFF`; the flag is declared at `Game.h:930`).

Three reasons to move to the latch:

1. **Fidelity.** The user's standing preference is 1999 behaviour over modern convenience.
2. **The held key is fragile in exactly the paths that already carry the scar.** Both the queued
   attack (`:6676-6704`) and the hold-to-attack repeat (`:6744-6765`) drop the target when
   `attackable_target` turns false, and their own comments name the cause: "Ctrl released
   mid-approach", "Ctrl released on a neutral". A four-tile chase with Ctrl held is not a real
   input.
3. **It is the only version a harness can drive.** See E1 - held Ctrl is unreachable over the
   bridge, and a Ctrl+A key chord is not.

Recommendation: make the latch the state `attackable_target` reads; keep held Ctrl as an immediate
alias if the user wants it. Surface the mode change through the existing notice line
(`show_notice`, `:4518-4537`) so it is visible, as the original's event list was.

One further 1999 divergence, noted rather than proposed: `_iGetFOE` opens with
`if (m_iPKCount != 0) return -1;` (`Game.cpp:22477`) - a CRIMINAL viewer sees everyone as a foe.
`compute_relationship` has no such rule. That file is shared and the server reads it for damage
permission and AI acquisition, so it is a coordination item for the companion document, not a
client change.

### A5. The dead player under the cursor

The filter excludes `remote.dead` too, and the comment at `:3927-3929` already anticipates the
question: "Player corpses are a separate kind and will stay targetable for resurrection when that
slice lands."

The split answers it cleanly:

- **Identify a corpse: yes.** Reading who died is exactly the question a corpse answers, and it is
  what makes a fight legible after the fact in a game with no killfeed. The nameplate branch needs
  no change to draw it.
- **Target a corpse for a swing: no.** The server rejects attacks on a dead target, and its
  occupancy rule already treats a corpse as not blocking
  (`src/server/world_runtime.cpp:1113-1115`, "a dead player is a corpse - it does not block the tile
  (1999 behavior)").
- **Target a corpse for a future revive or loot: yes, later.** That is a fourth predicate over the
  same pick, not a fourth filter in front of it.

**One client-side consequence to fix now.** `tile_entity_occupied` (`:3971-3985`) iterates every
remote entity with NO dead check, while the server's `tile_occupied`
(`world_runtime.cpp:1108-1134`) skips dead sessions. So the client paths AROUND a corpse the server
would let it walk over. In a fight that means the ground where someone just died becomes impassable
to you alone - a pure client divergence, visible, and client-only to fix.

---

## B. What the client renders about another player

This is the section that decides how big the work is. Eleven display concerns, and they fall into
four very different piles.

| # | Concern | Creatures | Players today | Verdict |
|---|---|---|---|---|
| 1 | Hover nameplate (name, faction line, criminal red) | works | fully written, unreachable | free behind the pick |
| 2 | Cursor frame (sword / actionable / pointer) | works | second filter at `:3527` | one line behind the pick |
| 3 | Remote attack pose | works | works | already player-aware |
| 4 | Floating damage numbers over a remote | works | anchor is wrong | needs the player mask |
| 5 | Hit reaction (flinch) | works | **freezes permanently** | creature-only path |
| 6 | Death pose + corpse fade | works | pose right, fade broken | creature-only path |
| 7 | Equipment changes | n/a | works | already player-aware |
| 8 | Stance (peace / combat) | n/a | **not on the wire** | packet, coordinated |
| 9 | Criminal / engagement changes | n/a | **not on the wire** | packet, coordinated |
| 10 | Remote HP | n/a | self only, by design | leave alone |
| 11 | Say bubble attribution | n/a | needs #1 | free behind the pick |

**1. Nameplate.** `:3728-3817`. The `subject_is_player` branch at `:3734` is complete: the streamed
character name (`remote_entity::display_name`), a criminal-red name line (`:3796-3798`), and a
faction line built from `faction_label(team, is_player, engagement, is_criminal)` (`:284-310`) that
already renders "Aresden Combatant" / "Elvine Civilian" / "Aresden Criminal". It anchors through
`entity_overlay_anchor` (`:3696-3710`), the same anchor the say bubble uses, so it cannot drift from
the sprite. Nothing here needs writing.

**2. Cursor frame.** `:3495-3560`. Everything in the body already reads relationship rather than
kind; only the `is_creature` guard at `:3527` stands in the way. Note the no-damage-zone suppression
at `:3533-3535` is exactly right for PvP too - a swing in a safe zone should not advertise a sword.

**3. Remote attack pose.** `:7210-7228` explicitly branches: a creature plays `creature_action::attack`,
a remote PLAYER plays `entity_action::attack_combat` or `attack_peace` from `attack_event.stance`.
The comment even names the dash trail as a PvP-slice follow-up. Already correct.

**4. Damage numbers.** `attack_event` schedules an impact at `attack_impact_fraction` (0.45) of the
swing (`:7237-7243`), and `:6795-6799` spawns the number anchored at
`foot.y + m_hitmask.silhouette_top(*target)`. For a player that runs through the same broken
display_id-0 lookup as A2.2, so it falls back to `default_top_offset = -32`
(`creature_hitmask.cpp:157`) or measures another creature's art. The number appears; where it
appears is luck. Fixed for free once the player mask exists.

**5. Hit reaction - the biggest creature-only path.** `:6810` starts `entity_action::hit` on a
remote player at the impact. **Nothing ever ends it.** The settle-to-stand pass at `:6657` is
gated:

```cpp
if (remote.second.is_creature && !remote.second.sim->is_moving() &&
    remote.second.sim->action_finished())
```

`entity_action::hit` is `{64, 4, false}` (`entity_action.h`) - non-looping, holds its final frame.
The only other thing that restores a remote's rest pose is `entity_stopped` (`:7152-7163`), which
the server sends on a move-to-idle transition. So **a remote player struck once freezes in the hit
pose until they next walk somewhere and stop**, and the same is true of their swing. In a standing
melee both players see the other locked mid-flinch for the whole fight.

**6. Death and the corpse.** The dying pose is correct - `:7260-7262` plays
`entity_action::dying` for a remote player. The FADE is not. `entity_vanished` sets
`fade_elapsed = 0.0` (`:7128`), and the draw takes the fade branch at `:2726-2734`:

```cpp
if (item.fade_elapsed >= 0.0)
{
	const auto alpha = ...;
	compositor.draw_with_alpha(*item.entity, screen_x, screen_y, alpha);
}
else
{
	// ... the else half is where the worn equipment is drawn ...
}
```

Two faults in one branch. `player_renderer` does not override `draw_with_alpha`, and the base
implementation discards the alpha and routes to the opaque draw
(`src/client/entity_renderer.h:41-45`, "Players never fade today"). And the fade branch skips the
equipment passes entirely. So a slain player **strips naked the instant the server retires them,
holds full opacity for `corpse_fade_seconds` (0.5, line 381), then pops out.**

**7. Equipment changes.** `entity_equipment_updated` full-replaces the cached worn set
(`:7164-7177`), and `build_worn` / `worn_of` feed the draw. Works today.

**8. Stance is not on the wire at all.** There is no stance message in `message_id`
(`src/shared/net/protocol.h:22-110`), and `entity_appeared` (`:1321-1357`) carries no stance field.
A remote player is constructed at `stand_peace` (`:7054`) and never leaves it. The only stance that
crosses the wire is `attack_event.stance`, echoed per swing - which the protocol comment correctly
explains is there because the client "does not track a remote player's stance". So **a player who
draws their weapon in front of you looks unchanged.** For a PvP fight where the stance decides
whether a swing does damage at all, that is a real legibility gap. Coordinated with server.

**9. Criminal and engagement never update.** Both reach the client exactly twice: for self via
`world_enter_response` (applied at `:1365-1367`), and for a remote via `entity_appeared`
(`:7071-7072`). No update channel exists. So a player who goes criminal mid-fight keeps a white
nameplate on every observer who was already watching them, and the local player's own flag never
moves after entry - which means their own relationship verdicts against everyone else go stale too.
Coordinated with server.

**10. Remote HP.** `entity_hp` is documented self-only and the handler drops any other object_id
(`:7283`). The 1999 client showed no HP over other players' heads either; damage numbers were the
feedback. Recommend leaving it, and see G6.

**11. Say bubble attribution.** `chat_message.speaker_id` exists (`protocol.h:1088`), so a bubble is
already attributable to a visible entity. `.claude/design/plans/completed/chat_system.md` deliberately draws no name
in the bubble and justifies it by pointing at the hover nameplate. Fixing the pick is what makes
that design whole; nothing in the chat work needs revisiting.

**Size verdict:** of eleven, **three already work**, **two are one line each behind the pick**,
**four are real client render work** (flinch settle, corpse fade + gear, damage anchor, the player
hitmask), and **two need a packet the server does not send**. This is a medium client change with
one small coordinated pair - not a rewrite.

---

## C. Smoothness - prediction and reconciliation

### C1. Does the local player predict its own movement? Yes, and it says so.

`advance_along_path` (`:4057-4188`) calls `m_player.start_move(dir, running)` at `:4140` with the
comment "predict immediately (optimistic)", and only then `send_move_request` at `:4174`.
`entity::start_move` (`src/shared/game/entity.cpp:30-47`) jumps the logical tile to the destination
and begins a render slide from wherever the sprite currently IS, so back-to-back steps never pop.

Prediction is bounded: `max_in_flight_moves = 6` (line 1132) blocks a further step at `:4109`.

Confirmation is a bare counter, not reconciliation: `move_confirm` just decrements
`m_unconfirmed_moves` (`:7015-7021`). The client never re-simulates from an authoritative snapshot.
That is fine while snap-back is the only correction.

### C2. What a disagreement looks like today

`reconcile_reject` (`:4823-4853`):

- `m_player.set_tile(x, y)` - and `set_tile` calls `end_slide()` (`entity.h:90-99`, `:257-263`), so
  the sprite **teleports mid-slide**, up to a tile of visible rubber-band.
- `m_player.start_action(game::entity_action::stand_peace)` at `:4833` - **a combat-stance player is
  visibly dropped to the peace pose by a rejected step.** A one-line fault: `start_rest()` is
  stance-aware (`player.h`) and is what every other settle path uses.
- `m_path.clear()`, `m_path_index = 0`, `m_has_move_goal = false` - the whole walk command is
  abandoned. The player stops dead and must be clicked again.

Snap distance is bounded by how far prediction ran ahead. A walk step is 68ms x 8 frames = 544ms
(`entity_action.h`) and a step only starts once the previous slide finishes, so in practice this is
1 tile; the ceiling is `max_in_flight_moves`. Anything over `slide_snap_distance_tiles = 2.0`
(`entity.cpp:20`) is a hard teleport by design, and correctly so.

### C3. Two players walking into the same tile

The server rule is `handle_move` step 5 (`world_runtime.cpp:1013-1019`), and its own comment states
the model: "Two movers racing for one tile are resolved by processing order - the first to be
serviced claims it, the second is rejected and snaps back."

**The client cannot pre-filter its way out of this.** `tile_walkable` -> `tile_entity_occupied`
(`:3953-3985`) reads the client's own occupancy copy, which is only updated by `entity_moved`. At
the instant both players commit, each sees the other ONE TILE AWAY, not on the contested tile. Both
believe it is free. Both predict. Both send. It is a genuine race, and the loser's client is the
only thing that can stop it looking broken.

**What the loser sees today:**

1. Their character starts sliding into the contested tile, walk animation running.
2. One round trip later the reject lands.
3. Hard snap back to the origin, mid-slide.
4. Pose drops from combat stand to peace stand.
5. The walk goal is gone. They stand there. The winner is now standing in the tile they were walking
   to, and nothing re-routes.

Steps 3, 4 and 5 are each independently wrong, and together they read as a hitch plus a dropped
command. That is exactly the thing the user asked to design out.

**What it should do.**

- **Do not clear the goal on a tile-claim rejection.** This reject is not a desync, it is "someone
  got there first". Keep `m_move_goal` and re-run `issue_move_to(m_move_goal)` from the
  authoritative tile. The winner is now in the occupancy set, so the fresh path routes around them
  and the player keeps walking; the detour is the only thing they notice. Clear-everything remains
  correct for a desync reject (origin mismatch, speed floor, dead, teleport lock) and is wrong for
  this one.
- **Glide a sub-tile correction instead of snapping it.** `set_tile` is the deliberate teleport path
  and is right for a warp. For a correction under one tile, begin a slide back over one step-time -
  the machinery is already there (`begin_slide`'s catch-up, `entity.cpp:96-104`), and
  `slide_snap_distance_tiles` already draws exactly this line for remotes. A half-tile rubber-band
  glided over ~200ms reads as a stumble; snapped, it reads as a bug.
- **`start_rest()`, not `start_action(stand_peace)`.**
- **The reject must carry a REASON.** `move_reject` carries `sequence / x / y / direction` only
  (`protocol.h:630-640`). The client cannot distinguish a lost tile race from an anti-cheat snap,
  and the two want opposite handling. Guessing between them would be the client deciding an outcome
  - the exact thing the principle forbids. **Coordinated pair: add a reason byte.** The server half
  is the companion document's.
- **Optional and cheap: a local soft claim.** When the client sends a step, mark the destination
  locally claimed for a short window so the same client cannot queue a second step into it. This
  does nothing for the cross-player race - it only removes a self-inflicted variant.
- **What NOT to do:** never let the client resolve the race (no "I sent first, I win"). Processing
  order is the server's.

### C4. Remote smoothness is already sound

`entity_moved` -> `entity::slide_to` (`:7109-7112`, `entity.cpp:49-59`) starts each streamed step
from the sprite's current interpolated position, and `begin_slide` keeps the step's nominal duration
however far it has to travel - so an entity that is behind travels proportionally faster and drains
the backlog, capped at 2x gait before the snap takes over (`entity.cpp:96-104`). Nothing needed.

One nit worth fixing when the pick moves to a per-frame cache: `creature_at_cursor` hit-tests at
`entity_render_center(creature, 0.0, ...)` (`:3935`) while the draw uses `extra_seconds`, so the
pick lags the art by one frame. For a running player (38ms x 8 = 304ms/tile, ~105 px/s) that is
about 1.8px at 60Hz - inside the 5px margin, so it is acceptable today and free to fix later.

---

## D. Real-time feel

### D1. Predicted immediately, and correctly

Movement (`:4140`), the swing pose and its busy timer (`begin_attack`, `:4553-4558`), the dash lunge
and its ghost trail (`:4610-4616`), the pickup animation (`:4468-4470`), the facing turn
(`face_cursor`, `:3999-4008`), the stance toggle (`:5900`). Every one of these is animation and
intent, none is an outcome. Correct under the principle.

The local player's own swing is deliberately NOT re-played when its `attack_event` echoes back
(`:7210`, "NOT for the local player, whose swing was already predicted"). Also correct - and note
that a swing the server refuses simply produces no `attack_event`, so no damage number and no
flinch. The prediction is overruled by omission, which is the right failure mode.

### D2. Waits for something it could show immediately

- **Nothing in the cursor / nameplate / target path needs the network at all.** It is entirely local
  state: the streamed identity, the local player's identity, and the mouse. Today it waits for
  nothing and shows nothing, which is the bug rather than a latency problem.
- **A remote's stance** and **a remote's criminal / engagement flag** are not round trips - they are
  absent packets (B8, B9). The client would render them the frame they arrived.

### D3. Shows something immediately that it should have waited for

I looked for a client-side outcome decision and did not find one. Damage, hit/miss, death, HP, kills
and rejections all originate server-side. The two predictions (step, swing pose) are both
overrulable and both are overruled correctly.

Two things are worth naming anyway:

- **`attackable_target` returning true is a client PERMISSION verdict**, and the moment players are
  admitted it becomes a PvP permission verdict computed from an identity snapshot taken at first
  sighting (A2.1, B9). It does not decide damage - but it decides whether a request is ever SENT, so
  a stale criminal flag means a legitimate swing is never attempted and the player sees nothing at
  all. Treat the client gate as an affordance (what the cursor advertises) and let the server's
  refusal be the authority. Concretely: when the pick is a player, prefer sending and letting the
  server refuse over silently swallowing the click.
- **The corpse occupancy divergence** (A5) is the client deciding a tile is impassable when the
  server says it is not. Small, but it is the shape the principle warns about.

---

## E. Harness gaps

Already known and documented (`.claude/docs/agent_bridge_playbook.md`, sections 7 and 8): `hb_probe`
cannot aim at a player; a multi-character `hb_text` arrives as one event so per-keystroke logic never
runs; there is no way to inject a raw wire packet into a connected GUI client; two clients launched
identically can come up at different window sizes.

Nine more, each read off the code rather than guessed:

**1. Held modifiers are unreachable over the bridge - ALL THREE, not just Alt.** The playbook
currently says "the bridge carries shift and ctrl only, and `alt_down` is read from real keyboard
state". That is wrong in a way that matters here.
`screen_context::shift_down / ctrl_down / alt_down` (`src/client/screen.h:177-179`) are overwritten
EVERY FRAME from `window::current_modifiers()` -> `SDL_GetModState()`
(`src/client/window.cpp:203-211`, called from `src/client/application.cpp:220`). The bridge sets
`event.shift` / `event.ctrl` on the injected event only, and in `in_game_screen` those event fields
are read by exactly three key chords (`:5871`, `:5878`, `:5884`) and by nothing else. So over the
bridge there is **no Ctrl force-attack (`:3492`), no Alt critical (`:4580`), no Shift dash
(`:4584`), and no Shift run (`:4138`)** - every modifier-gated combat path is untestable. Fix the
playbook line. And note this is a second, independent argument for A4's latch:
`hb_key {name:"a", ctrl:true}` IS deliverable (`agent_bridge.cpp:696-720`, and `a` is in the key
table at `:273`), and the existing Ctrl+R run toggle already proves the shape works.

**2. `hb_probe` reports one entity, and only an attackable one.** `agent_probe`
(`:9096-9127`) emits `creature_id` and `attackable` for whatever `creature_at_cursor` returned. To
test two players fighting, a harness first has to FIND the other player, and today that means
pixel-hunting - bug 0007's repro cost four probes on a visible sprite before concluding.
Wanted: a `visible_entities` array (id, kind, name, tile, dead) so a harness can compute a screen
point from a tile; plus `identifiable` / `attackable` / `interactable` reported separately (the A3
verdicts), the local player's `dead` flag, and the force-attack state.

**3. There is no world-tile -> screen-point tool.** The inverse of `tile_at_screen` is not exposed
anywhere. Every aim is "screenshot, guess a pixel, probe, adjust, re-probe after every move because
the camera is player-locked". A `space:"tile"` on the mouse tools makes aiming at another player
exact and screenshot-free - which also cuts directly into the 20MB screenshot cap that has bitten
this repeatedly.

**4. The journal is blind to remote combat.** `journal_record` appears ten times in
`in_game_screen.cpp` (`:1378`, `:1462`, `:3905`, `:4161`, `:4841`, `:7088`, `:7131`, `:7144`,
`:9034`, `:9055`). **There is no record for `entity_moved`, `attack_event`, `entity_hp`,
`entity_stopped`, `entity_equipment_updated`, or the hover pick.** So a harness cannot assert "B's
client saw A swing and land 7 damage" - the only content-bearing evidence is
`visual_damage/damage_number` (amount, heal, x, y), which names neither attacker nor target and does
not fire at all on a MISS. `net_packet` records only the message NAME and byte count
(`src/client/world_connection.cpp:126-133`), so it can time and count an `attack_event` but never
inspect one.
Wanted: `state_entity` records for `entity_moved` (id, destination, running), `entity_stopped` and
`entity_equipment_updated`; a combat record for `attack_event` (attacker, target, hit, killed,
damage, stance); and `attacker_id` / `target_id` on `damage_number`.

**5. The tile race IS observable - the one bright spot.** `reconcile_reject` journals `player_moved`
with `predicted:false` and `reason:"move_reject"` (`:4841-4851`). So the loser of a tile race can be
detected from the journal with no screenshot. Keep it; it is the model item 4 should follow.

**6. No way to make two clients act on the same frame.** Two `hb_batch` calls to two bridges are
sequential MCP round trips. A tile race needs both steps committed inside one server tick, and there
is no synchronised trigger, so "two players walk into the same tile" is currently reproduced by
luck. Wanted: either a scheduled execute (`hb_batch {at_ms}`) or, cheaper, an `hb_wait_for` both
clients can arm on the same condition. Note the prerequisite: `hb_wait_for`'s EVENT condition has no
known working shape (playbook 3b) and must be pinned down first.

**7. One bridge socket per client, and the MCP server holds it for its whole process lifetime.** The
playbook's raw-socket fallback and the MCP connector are mutually exclusive (section 8), so the
second client in a PvP test is driven by a hand-rolled socket script while the first is driven by
tools - two different mechanisms with different argument names (`value` / `name` / `path` versus the
tool schemas). That asymmetry is where verification budget goes. Wanted: the MCP server addressing N
clients by port, e.g. `hb_* {client: 2}`.

**8. A nameplate assertion costs a screenshot.** The plate is drawn text with no journal record and
no probe field, so "B sees A's name in criminal red" is a full-frame PNG per check against a hard
20MB cap. Wanted: a `hovered` object on the probe carrying the strings the plate actually drew -
`{id, name, faction_label, relationship, criminal}`.

**9. `hb_kill_player` kills SELF only.** For PvP the interesting death is the one another player
caused, and there is no way to have client A actually kill client B without a real landed fight -
which needs items 1 (modifiers), 3 (aiming) and 6 (timing) first. That dependency chain is the
honest reason PvP verification is currently expensive, and it is worth fixing in that order.

---

## F. What must change, phased

Coordinated pairs with the server are marked **[PAIR]** and must be agreed before either side is
written.

### Phase 1 - make a player identifiable (client only)

1. Replace the ad-hoc pick with a once-per-frame `cursor_pick` (A3). All six call sites read it;
   `cursor_frame`'s duplicate filter at `:3527` is deleted.
2. Identify admits players and corpses. The pick carries `is_player` from
   `remote_entity::is_creature` rather than re-deriving it.
3. `attackable_target` takes the kind (or the whole pick) so `identity_of` is no longer hardcoded to
   `false` at `:3485`. This is what restores the criminal / engagement rules.
4. Player hit-testing: a player-aware mask keyed on sex, loading `sprites/body_male` /
   `sprites/body_female` - the same groups `player_renderer::ensure_loaded` uses
   (`src/client/player_renderer.cpp:98-101`) - indexed by (action, frame), exactly as
   `creature_hitmask` already is. If that is too much for one pass, the interim is the
   `pointer_on_self` box (`:253-255`, 18 half-width / 52 up / 10 down), which is already tuned for a
   player body. What must NOT happen is players continuing to route through `creature_hitmask`.
5. `tile_entity_occupied` (`:3971-3985`) excludes dead entities, matching the server.

### Phase 2 - make a player read correctly in a fight (client only)

6. Settle-to-stand for remote PLAYERS (`:6657`): a finished `attack_*` or `hit` returns to the
   stance-appropriate stand. This is the frozen-flinch fix.
7. Player corpse fade: override `draw_with_alpha` in `player_renderer`, and make the fade branch
   (`:2726-2734`) still draw the worn gear.
8. Damage-number anchoring for players, once the player mask exists (`silhouette_top`, `:6798`).
9. `reconcile_reject`: `start_rest()` instead of `start_action(stand_peace)` (`:4833`).

### Phase 3 - authentic targeting, and a harness that can see it (client only)

10. Force-attack as a latched Ctrl+A mode with an on/off notice, read by `attackable_target` (A4).
11. Bridge work, all inside `DEF_CLAUDE_TESTING` and hung off the existing bridge - no new harness:
    `visible_entities`, `hovered`, and the three A3 verdicts on `hb_probe`; `space:"tile"` on the
    mouse tools; journal records for `entity_moved`, `entity_stopped`, `attack_event`,
    `entity_equipment_updated`; `attacker_id` / `target_id` on `damage_number`.
12. Correct the held-modifier claim in `.claude/docs/agent_bridge_playbook.md` section 7 (E1).

### Phase 4 - coordinated packet work

13. **[PAIR] `move_reject.reason`** (a u8: desync / blocked / occupied / dead / locked / rate).
    Client: on `occupied`, keep the goal and re-path; on everything else, snap and stop. Glide a
    sub-tile correction, snap beyond `slide_snap_distance_tiles`.
14. **[PAIR] Remote stance.** Either an `entity_stance_changed` message or a stance byte on
    `entity_appeared` plus a change push. Client: drive `player::set_combat_stance` on the remote -
    it is already mid-slide safe (`player.h`), so a stance flip mid-walk will not restart the gait.
15. **[PAIR] Identity updates.** A message carrying `faction` / `engagement` / `criminal_count` for
    an object id, applied to a remote and to self. Without it every relationship verdict against a
    live player is a snapshot from first sighting.
16. **[PAIR, decide first]** Whether `entity_hp` streams for a targeted player. See G6 - the
    recommendation is no.

### Phase 5 - named so it is not forgotten, out of scope here

17. Spell casting on a player (explicitly excluded by the user; not built server-side).
18. Corpse looting and resurrection targeting - a further predicate over the same pick (A5).
19. The remote DASH visual, already flagged as the PvP slice's job in the code (`:7206-7209`).

---

## G. Open questions, each with a recommendation

1. **Held Ctrl, or latched Ctrl+A?** *Recommend the latch.* Authentic (`Game.cpp:25003-25011`),
   robust across a chase (the two existing "Ctrl released mid-approach" comments are the evidence),
   and the only version a harness can drive (E1). Keep held Ctrl as an alias if the user wants the
   convenience.
2. **Does a corpse show a nameplate?** *Recommend yes.* Identify and target are different questions,
   and reading who died is exactly what a corpse is for.
3. **Do enemy-faction players need force-attack too, or only neutrals and allies?** The 1999 line is
   unambiguous - `if ((sObjectType>=1)&&(sObjectType<=6) && (m_bForceAttack==false)) break;` runs for
   EVERY player target, after the foe test. *Recommend matching it:* force-attack required for any
   player, never for a creature. Our current rule (enemy faction = free swing) is the modern
   convenience, and the user's standing preference is the other way.
4. **Should the client keep pre-filtering occupied tiles at all?** *Recommend yes, but only as a
   pathing preference, never as a refusal.* It removes most races and costs nothing. It must not be
   the reason a step is withheld once C3's re-path lands.
5. **Glide or snap a sub-tile correction?** *Recommend glide under one tile, snap at or beyond
   `slide_snap_distance_tiles`.* This depends on item 13 - without a reason byte an anti-cheat snap
   would be smoothed into a glide, which is worse than the hitch.
6. **HP over a target's head?** *Recommend no.* 1999 had none, damage numbers were the feedback, and
   the user's preference is fidelity over convenience. Revisit only if PvP proves illegible in play.
7. **Does `compute_relationship` gain the "criminal viewer sees all as foe" rule** from `_iGetFOE`
   (`Game.cpp:22477`)? *Recommend raising it with the server agent rather than deciding here* -
   `relationship.cpp` is shared, and the server reads it for damage permission and AI acquisition.
8. **Which entity is display_id 0?** *Not verified* - the registry is an entry inside `general.hba`
   and was not opened for this review. It matters only as evidence for how loudly the current player
   hit-test fails; the fix in Phase 1.4 does not depend on the answer.
9. **Should the client send an attack request it believes the server will refuse?** *Recommend yes,
   when the pick is a player and the identity may be stale* (D3). A silently swallowed click is
   worse than a refused one, and the server is the authority either way.

---

## What was not verified

Stated plainly, because an unverified claim that reads as a measurement is worse than no claim.

- **No client was launched and no server was started for this review.** Every statement above is
  read off the source at the line cited. Nothing here is a live observation.
- **No timing was measured.** The round-trip latency of a rejected step, the visible snap distance in
  pixels, and the per-frame cost of the cursor pick are all unmeasured, and none of them is asserted
  here. The one arithmetic figure quoted (~1.8px of pick lag for a running player at 60Hz) is derived
  from the frame table in `entity_action.h`, not measured on screen.
- **The contents of `entity_registry.json` were not read** - it lives inside `general.hba` and the
  Workbench was not opened.
- **The server's PvP damage gate was not read in this pass.** Whether a swing at a player would be
  permitted today if the client ever sent one belongs to `.claude/design/plans/completed/player_interaction.md`.
- **The 1999 reference was read for the client's targeting and naming only** (`Game.cpp` around
  `DrawObjects`, `DrawObjectName`, `_iGetFOE`, and the two force-attack gates). The original's
  server-side PvP rules were not examined.
