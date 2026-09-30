# creature combat: identity/relationship, regen, safe zones, stat caps, pickup scaffolding

_Split out of `.claude/design/decisions/creatures-and-npcs.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`. The canonical combat plan is `.claude/design/combat_design.md`._

**Phase 4a completion - identity/relationship, regen, zones, stat-caps, pickup scaffolding (2026-06-17).**
Closed out the rest of the 4a slice from .claude/design/combat_design.md section 9 (the melee mechanics were already
done; this is the surrounding systems). **Identity model (shared):** `faction` (traveler/neutral/enemy/
aresden/elvine) on the base `entity`; `engagement` (civilian/combatant) + `criminal_count` on `player`;
`invulnerable` on the base entity (keepers). **`relationship()` (new `shared/game/relationship.{h,cpp}`):**
a PURE function over a flattened `combatant_identity` POD (team + is_player + invulnerable + criminal +
engagement), NOT entity pointers/RTTI - so the server (AI + permission) and client (cursor + nameplate)
compute the identical friendly/neutral/enemy verdict. Rule order mirrors combat_design section 2 and covers
all four viewer/target kind combos (player/creature x player/creature) including the guard-vs-player and
enemy-monster-vs-player AI cases. **Wire:** `entity_appeared` + `world_enter_response` gained faction/
engagement/criminal (+ invulnerable on entity_appeared); `attack_request` gained `ctrl_attack`; three new
SCAFFOLDING messages (`ground_item_appeared`/`vanished`, `pickup_request`). **Server:** the creature
template's faction/invulnerable now mirror onto the shared entity (roll_creature); guard/enemy AI acquires a
target only when `relationship()==enemy` (so guards are aggressive again but ignore travelers + their own
citizens - the blanket is_aggressive=0 pacify in gen_creatures_seed was removed); handle_attack gained a
zone gate (per-map `maps.damage_allowed` + per-tile `map_flags::nodamage` -> swing animates, zero damage,
like a peace basic); base HP regen wired into the tick (dice(1,VIT) every `regen_hp_interval_ms`, entity_hp
push); stat-cap validation at world-enter (reject over per-stat/total caps - reused `server_error` rather
than a new wire result). **Client:** identity stored on the sim entity (remote + local from the wire);
nameplate is TWO lines, 1:1 with the original `DrawObjectName` (Client/Game.cpp:29216): line 1 the NAME in
WHITE (we additionally redden it for a criminal player; the original keeps it white), line 2 the FACTION/
status text colored by the FOE relationship - **foe = red (255,0,0), neutral = BLUE (50,50,255), friend =
green (30,200,30)** (the original's exact `_iGetFOE` -> sRGB values; an earlier pass used invented pale/soft
colors - corrected after the user pointed at the source). Two later refinements (user 2026-06-17): the neutral
blue was brightened to azure **(96,156,255)** because the original's low-luminance (50,50,255) was unreadable
on dark/blue ground, and the shadow was deepened to near-opaque black (0,0,0,240) for contrast on any
background; and the nameplate colour is computed from the target's FACTION IGNORING the invulnerable keeper
flag (the nameplate identity sets invulnerable=false), so an invulnerable shopkeeper - a neutral NPC - reads
BLUE like every other neutral instead of friendly-green. The keeper flag still drives the cursor (actionable)
and attackability; it just no longer recolours the nameplate. The faction text mirrors the original labels:
"Traveler" / "Aresden Combatant"|"Aresden Civilian" (combatant = soldier, civilian = the original's Hunter)
/ the Elvine pair / "Criminal"|"Aresden Criminal"|"Elvine Criminal", plus "Neutral"/"Enemy" for creatures.
**The allegiance-withheld colour** (the "(Unknown)" faction line a viewer under Confusion or Illusion gets
instead of a faction, world.db 0106 `disguises_factions`) is the original's own mid grey (150,150,150),
verbatim from `Client/Game.cpp:29127` and NOT brightened like the neutral blue: a mid grey already carries
against both dark ground and daylight, and reading clearly as NEITHER of the three relationship colours is
its entire point (filed 2026-09-29 from `in_game_screen.cpp`).
The plate sits a bit below the feet, each line centered on the entity. Strings live in lang.json. A
`screen::cursor_frame()` hook drives the cursor sprite
(sword over attackable, friendly/actionable over keeper, hourglass while warping) via the active screen;
ctrl-attack flag read from the live modifier in send_attack_request; pickup is click-your-own-tile ->
`pickup_request` gated by a 200ms cooldown. **DB:** player.db migration 0005 (faction/engagement/is_criminal,
default traveler/civilian/0), world.db 0012 (maps.damage_allowed default 1); 0009 creatures reseeded (guard
aggression). Regenerated world.db + gamedata.db (player.db preserved). **Deliberately inert until later
slices:** ground items + pickup (no item system), damage_allowed zones (no map is flagged 0, no tile carries
nodamage yet - the map compiler authors those later), ctrl-attack + criminal/engagement (no PvP). **LANDED 2026-09-05 (the PvP slice):** player-vs-player permission and kills
(`attack_permission_of` + symmetric traveler and civilian immunity), and the criminal brand-on-kill with
a 5-minute mutual-combat window - a retaliator killing their aggressor inside it takes no brand. The
counter decays by 1 on each of the criminal's own deaths, which is the 1999 server's only decay path.
A criminal viewer also now sees every entity as an enemy (the 1999 client's `_iGetFOE`), which closes
NPC dialogue and shops to them. **Still deferred:** faction selection + faction-home respawn,
creature-vs-creature AI (guards attacking enemy MONSTERS needs npc-targets-npc, not just
npc-targets-player), and the hit roll (deferred to the skills effort, since skill mastery is its input -
so every swing currently lands).

**Remote-player action rendering (interim + agreed design, user 2026-06-17).** The server already validates
then broadcasts every player action (movement via broadcast_move/entity_moved; attacks via broadcast_attack/
attack_event carrying attack_type). The CLIENT now renders a remote player's swing too: the `is_creature`
gate in the attack_event handler was dropped, so a remote player plays the combat swing (or the peace pose on
a no-damage blow); a CREATURE still plays its creature attack action. **Critical = a plain swing** - it is a
basic swing with extra reach; the future visual difference is added particle effects (deferred), so it needs
no special animation. **A remote DASH is INFERRED from its dash attack_event** (user decision: infer, do NOT
stream a dash tag) - on a dash attack_event the observer should drive the attacker as a lunge (the move+swing
blend + ghost trail) rather than a plain step + swing. That inference is the remaining piece and lands with
the PvP slice, where a second client can actually verify it (untestable solo); for now a remote dash shows as
the streamed step plus the swing.

**Corpse targetability (user 2026-06-17).** A CREATURE corpse is untargetable: `creature_at_cursor` skips a
remote whose `dead` flag is set, so a dead creature gets no hover nameplate, no attack cursor, and no click-
to-attack (the server already rejects attacks on a dead target - this is the matching client gate). PLAYER
corpses are deliberately left targetable for future resurrection spells; player death/corpse + the resurrect
targeting come with the PvP/death slice, so there is nothing to gate yet (player entities are a separate kind
that `creature_at_cursor` does not consider).

**The resurrection offer dialog runs its own clock (`resurrect_offer_dialog`, BUILT; spec: `plans/spells.md`
sect. 8).** The lapse is never announced: the server sweeps its own offers and sends nothing when one runs
out (an answer to a lapsed offer is dropped), so a dialog waiting to be told would stand on a dead player's
screen forever. It counts down from the offer's `expires_ms` and closes itself at zero WITHOUT answering - a
timeout is the absence of an answer, not a "no", and the two must not be conflated on the wire.
`expires_ms` is a display hint, not the authority: the server decides whether an offer is live, and a late
Yes is simply dropped by it. A second offer REPLACES the first server-side, so the dialog replaces its
message and restarts its countdown rather than queueing - the newest caster is the one most likely still
standing over the body, and refusing a second offer would turn one cast on a corpse into a lock on it.
`m_answered` is cleared on a replacement, or the next offer's buttons would be dead on arrival.
_(Moved from source comments by the 2026-09-28 short-comments sweep.)_

## why the relationship and permission rules read the way they do (filed 2026-09-30, HB-0168 wave 3)

_From the comments cut out of `shared/game/relationship.{h,cpp}`; the mechanics are in the section above._

- **Rule 0 is checked FIRST, ahead of even the invulnerable keeper: that ordering is the rule.** A criminal viewer has
  no friends; the 1999 client's `_iGetFOE` returns the foe verdict on its first line before it looks at the target.
  The ordering is what produces the consequence: reddening only the vulnerable entities would leave the shopkeepers
  friendly and a criminal would still be served. Only players carry a criminal count, so an AI viewer (always a
  creature) never takes the branch and creature target acquisition is untouched.
- **The same faction never fights**: without it the catch-all `enemy` faction makes hostile monsters attack each
  other and a same-faction guard read as a foe.
- **A criminal attacker swings at any creature with safe mode ON, deliberately.** Rule 0 makes everything read hostile
  to them and `allowed` ignores the mode, matching the original where a criminal's plain click attacked anything the
  client drew as a foe (`_iGetFOE(...) >= 0` gates the click). The keeper check still runs first, so no criminal can
  damage an invulnerable NPC.
- **Relationship and permission are two questions.** The relationship answers "what is this to me" (cursor frame,
  nameplate colour, AI default); the permission answers "may I swing at it", and they do not line up: a friendly is
  attackable with safe attack off, a traveler reads neutral yet may never be attacked.
- **`needs_force` stays three-way after 4.58.** Safe attack mode replaced the ANSWER to one third of the verdict, not
  the verdict: `needs_force` names exactly the targets whose fate the player's safe mode decides, and without it
  there is no way to say "protectable" apart from "hostile" and "never". The NAME outlived the held Ctrl because
  renaming it is a shared-header rename the client's cursor code also reads and the meaning is unchanged.
- **The two player-vs-player gates are symmetric on purpose** (a one-way immunity makes the immune side a griefer with
  impunity): a traveler neither attacks nor is attacked by another player (creatures still damage them: PvP immunity,
  not invulnerability); a civilian neither deals nor takes damage against an ENEMY-faction player, and a criminal is
  exempt (an open target is open to everyone). Server-tunable (`worldserver.json` `combat.pvp`), both default ON,
  neither touches creature combat.
- **The `rules` argument defaults to the shipped defaults** so the client, which cannot see the server's config, gets
  the same verdict for its cursor. If an operator turns a gate off the cursor may be a shade conservative: it is an
  affordance and the server's refusal stays the authority. A non-player pair keeps the plain relationship rule.
