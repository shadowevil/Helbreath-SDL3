# Combat system design

Planning spec for the combat slice (Phase 4); BUILT since (see decisions/creatures-and-npcs.md). Sect. 5's hit ratio, critical damage, hit location and armour are superseded by `plans/combat_stats.md` (built 2026-10-28, HB-0770). Grounded in the byte-frozen original (see
`working/reference/analysis/` and the file:line refs gathered during planning) but deliberately modernized and
data-driven. No code yet - this is the agreed shape before implementation. Tunable numbers live in
`bin/server/worldserver.json` (so non-technical edits need no DB tool); per-creature data stays in
`world.db`; per-character live state stays in `player.db`.
_(2026-10-06: "No code yet" is the planning-time status; combat has been built since - see the pointer under
Contents. The SQLite files `world.db` / `player.db` are now the MySQL schemas `hb_world` / `hb_player`
(MySQL plan P4-P6, 2026-09-29/30).)_

Terminology is split so "combat" is never overloaded:
- **faction** - which team an entity belongs to.
- **stance** - peace vs combat (an animation/intent toggle; NOT a PvP setting).
- **engagement** - civilian vs combatant (a player's PvP opt-in; shown on the nameplate).
- **criminal** - a counter on a player; `> 0` means flagged (red).
- **relationship** - a RUNTIME computation between two entities (never stored).

---

**Contents** (this file is kept whole on purpose: the sections resolve each other's edge cases, so a
real combat question usually spans several. Section numbers are cited from source comments.)

1. **Identity model** - what is stored: faction, stance, engagement, criminal counter.
2. **relationship(viewer -> target)** - the runtime computation, and its rule order.
3. **Targetability & AI** - what may be targeted, and how creatures pick.
4. **Attacks (phase 4a)** - the swing, reach, timing and hit resolution.
5. **Damage, HP/MP/SP, regen** - the reduced-but-faithful phase 4a trajectory.
6. **Zones** - `damage_allowed` and where combat is legal.
7. **Cursor & pickup** - client-side intent display (new system).
8. **Wire protocol additions** - explicit fields, deliberately not a bitfield.
9. **Phasing** - what lands in which slice.
10. **Edge-case resolutions** - from the adversarial design review; resolves the sections above.
11. **Client HUD / debugging UI**.

What was actually BUILT against this spec is recorded in
`.claude/design/decisions/creatures-and-npcs.md` (indexed by phase).

## 1. Identity model (what is stored)

### faction (byte, every entity)
| value | meaning | who |
|---|---|---|
| 0 | traveler | players only (unaffiliated) |
| 1 | neutral | creatures only (passive wildlife) |
| 2 | enemy | creatures only (hostile monsters) |
| 3 | Aresden | players + Aresden NPCs/guards |
| 4 | Elvine | players + Elvine NPCs/guards |

`is_aggressive` is derived from faction (enemy creatures aggress; neutral creatures are passive until
hit; faction guards aggress enemies). Players never carry faction 1/2; creatures never carry 0.

### criminal (int counter, player)
`criminal_count`; `> 0` = criminal (red nameplate; an **open target** anyone may attack with no block
and no penalty). Incremented **only by KILLING a player** - never by killing an NPC/creature, and never
by merely attacking. The kill is judged by the VICTIM: brand the killer if the victim was NOT already a
criminal AND (the victim is the killer's **same faction** OR the victim's engagement is **civilian**).
Killing an enemy-faction combatant, or a criminal, is legitimate (no brand). Travelers can't be killed
by players at all. The field exists now; the kill triggers land with the PvP slice.

### engagement (enum, player) - civilian | combatant
The PvP opt-in. **Civilian = cannot initiate attacks on ENEMY-faction players** (a civilian may still
fight monsters, hunt criminals, and - with Ctrl - strike a same-faction player). A civilian can still
BE attacked; the penalty falls on whoever KILLS a protected player (see criminal). Enemy creatures
attack civilians freely - this only gates the civilian's OWN PvP initiation.

### stance (enum, player) - peace | combat
Animation/intent toggle. Peace stance's "attack" is a bow (zero damage). Combat stance lands real
damage. Independent of engagement and faction.

### hunger (int, character table)
Added now (default full). The low-hunger regen penalty is wired later.

---

## 2. relationship(viewer -> target) : runtime, never stored

Returns one of `friendly | neutral | enemy`. Used identically by the server (damage permission), the
creature/guard AI (target acquisition), and the client (cursor frame + nameplate color). Three
ORTHOGONAL entity properties sit beside relationship - targetability and damageability are NOT the
same thing:
- `invulnerable` (bool) - immune to ALL damage (and knockback). Does NOT prevent targeting.
- `interaction` (enum: shop | dialogue | none) - what a left-click does.
- `targetable` (bool, default true) - false only for pure scenery you cannot select at all.

Proposed rules, first match wins:

1. target is a shop/quest keeper -> **friendly**, with `invulnerable = true` and `interaction = shop`:
   it is fully TARGETABLE (a click opens the shop), but no attack ever damages it - even with Ctrl held.
2. target is a creature:
   - `enemy` (2) -> **enemy** to every player and to Aresden/Elvine guards.
   - `neutral` (1) -> **neutral** (attackable; retaliates only once hit).
   - `Aresden/Elvine` guard (3/4) -> **friendly** to same faction (and same-faction summons);
     **enemy** to the opposing faction and to enemy creatures.
3. viewer or target is a summon -> resolve by the summon's OWNER faction (a same-faction summon is
   friendly; guards ignore it).
4. both players (PvP):
   - either side is a **traveler (0)** -> **neutral**, and the permission layer BLOCKS any
     player<->traveler attack entirely. Travelers (new players) have **beginner PvP immunity**: they
     can neither attack nor be attacked by other players. Monsters/NPCs still damage them (PvE only).
   - target `criminal_count > 0` -> **enemy** (open target: anyone may attack a criminal with no block
     and no penalty - sanctioned hunting).
   - same faction (3==3 or 4==4) -> **friendly**.
   - opposing factions (3 vs 4) -> **enemy**.

Note: relationship answers "what is the cursor/AI default." Whether a swing is actually *permitted*
or *penalized* (civilian rule, criminal accrual, no-damage zone) is a separate server check (sec. 4).

---

## 3. Targetability & AI

- **Shop/quest keepers** (ShopKeeper-W, Howard, Tom, William, Kennedy, Gandlf, Gail) carry an
  `invulnerable` flag on the creature template (the original's `m_cActionLimit` analog): never
  targetable, never damaged, never knocked, full stop.
- **Guards** (faction 3/4) actively acquire faction-enemies: opposing-faction players and enemy
  creatures, ignoring same-faction players and same-faction summons.
- **Creatures**: enemy (2) acquire nearby players (existing `is_aggressive` path); neutral (1) only
  retaliate after being damaged (the retaliation hook lands with the damage path).

---

## 4. Attacks (Phase 4a)

Every attack is **server-authoritative**: client sends intent, server validates and resolves, all
observers receive the outcome. Attack types (all melee for now):

| type | trigger | range | 4a treatment | future requirement (room left; bow row BUILT, `plans/completed/bows_and_arrows.md`) |
|---|---|---|---|---|
| basic | left-click target | 1 tile | combat-stance swing | - |
| dash | quick-dash from 2 tiles | 2 -> 1 tile | step in + flat dmg/hit bonus | stamina (SP) cost |
| critical | hold Alt | 1 tile | flat dmg/hit bonus | super-attack charge |
| bow | combat-stance shot | ranged: whole screen, Euclidean <= `combat.ranged.max_range_tiles` | - | bow + matching arrows (`plans/completed/bows_and_arrows.md`) |
| spell | (shelved) | - | - | spell system |

Peace stance: the "attack" plays the bow animation and deals **zero** damage. Combat stance lands
damage. The flat dash/critical bonuses are `worldserver.json` values.

**On-tile rule:** every action except the dash (and movement itself) starts only when the actor is
fully on a tile (`move_progress` complete / at rest) - basic attack, critical, stance toggle, and
pickup all wait for the tile. The dash is the sole attack that begins mid-move (it carries the player
2 tiles). Sub-tile actions are disallowed because they break the animations.

### Server resolve sequence (per attack)
1. validate: target exists, in range, attack cooldown elapsed, target not `untargetable`.
2. zone check: if either tile is `damage_allowed = false`, the attack does no damage (no-op).
3. permission (PvP): a swing at a player is allowed UNLESS one of - traveler immunity (either side is
   a traveler), OR target is same-faction and the attacker is not (safe mode OFF and Ctrl held) - HB-0378, OR the
   attacker is a CIVILIAN swinging at an enemy-faction player (the civilian opt-out). Criminals are
   always open. The criminal BRAND is judged on the KILL (step 4), not per swing.
4. roll damage (sec. 5), apply, clamp target HP to `[0, max]`, broadcast action + result (+ damage
   number). HP 0 -> death; if the victim was a player, brand the killer per the criminal rule.

---

## 5. Damage, HP/MP/SP, regen (Phase 4a = reduced, faithful trajectory)

*Hit ratio, critical damage, hit location and armour: superseded by `plans/combat_stats.md` (built 2026-10-28); the 4a lines below are the planning-time shape.*

### Damage (reduced model for 4a)
- player hand: `roll(hand_damage.min .. max)` (worldserver.json, default 1..5) `+ flat bonus`
  (dash/critical) `- target mitigation`, floored at 1.
- creature: `roll(template.damage_min .. max) - player VIT-based mitigation`, floored at 1.
- hit: simple high base-hit for 4a. The original's `15-99%` hit-ratio (DEX vs defense ratio),
  critical multiplier, random hit-location, and per-location armor/shield absorption are **future**
  (they need DEX tuning + equipment).
- death: HP `0` -> dying animation -> respawn at the map's spawn point.

### Pools (worldserver.json; terms OPTIONAL; FLOAT multipliers; result floored)
A pool formula is a map of `term -> multiplier`. Term = any stat (`str/vit/dex/int/mag/chr`) or
`level`. Only listed terms contribute; the server reads the map, multiplies each present term's value
by its (float) multiplier, sums, and floors. Seeded to match the verified original:
```json
"max_hp": { "vit": 3.0, "level": 2.0, "str": 0.5 },
"max_mp": { "mag": 2.0, "level": 2.0, "int": 0.5 },
"max_sp": { "str": 2.0, "level": 2.0 }
```
(Original, verified: maxHP = VIT*3 + Level*2 + STR/2; maxMP = MAG*2 + Level*2 + INT/2;
maxSP = STR*2 + Level*2. Angelic/item bonuses and the curse reduction are deferred.)

### Regen (base only; hunger penalty + item % + potion-stock deferred)
| pool | per tick | interval (tunable) |
|---|---|---|
| HP | `dice(1, VIT)` | 15 s |
| MP | `dice(1, MAG)` | 20 s |
| SP | `dice(1, VIT/3)` + small level bonus | 10 s |

Intentionally slow (the original leaned on potions). 4a ships HP regen; MP/SP regen wait until
something consumes them.

### Stat caps (worldserver.json + server validation / anti-cheat)
- per-stat cap: **200**.
- total cap (computed, tunable inputs): `max_level(180) * per_level_stat_gain(3)
  + stat_type_count(6) * starting_per_stat(10) + starting_available_points(10) = 610`.
- the server treats stats above either cap as invalid (rejected / flagged as a hack attempt).
- level-up gains and the EXP curve are deferred; the cap inputs live in `worldserver.json` now.

---

## 6. Zones - `damage_allowed`

- map-level flag (buildings = small maps = `damage_allowed: false` everywhere) plus tile-level
  no-damage spots (teleport pads, waypoint pads). Default `true`.
- when `false`, no entity can be ACTIVELY damaged on that tile. Future carve-out: damage-over-time
  (poison) still ticks, but poison floors the victim at 1 HP (never kills) - implemented later.

---

## 7. Cursor & pickup (client; new systems)

### cursor (author our own pak; frames)
| frame | meaning |
|---|---|
| 0 | default pointer |
| 1,2 | hovering a tile holding an item (animate, cycle every 250 ms) |
| 3 | sword - attack an enemy (or a non-hostile with safe mode off and Ctrl held, HB-0378) |
| 4 | friendly / no-target spell cast |
| 5 | hostile spell / enemy target |
| 6 | actionable / activated |
| 8 | hourglass - input blocked (warps, transitions, scripted waits) |

**Safe mode and the Ctrl override** (HB-0378, user 2026-10-06; supersedes the 2026-09-05 "force-attack over
ANY player target" client narrowing). Enemy-faction and criminal targets are struck with a plain click in either
mode. Any other non-hostile target needs safe mode (the Ctrl+A latch, default OFF) off AND Ctrl held; with safe
mode on it can never be struck, and the player's own area effects spare them. Neither ever overrides traveler
immunity, the civilian gate, or an `invulnerable` NPC. Client cursor and server gate share one predicate,
`game::may_strike` (`relationship.h`); the table is in `decisions/creatures-and-npcs/combat-ui-and-controls.md`.
Frame chosen from the `relationship` result. Built animation-ready (frames 1/2 cycling proves the path).

### pickup
Click your own character to start a pickup: play the full pickup animation, then a 200 ms tail
before another pickup may start (anti-spam). Needs the ground-item wire framework
(item-appeared / item-vanished / pickup-request).

---

## 8. Wire protocol additions (explicit fields, not a bitfield)

- `entity_appeared` gains: `faction`, `engagement`, `criminal` (and the client derives relationship +
  nameplate color locally). Player HP/MP/SP streamed (HP needed for self + bars).
- new: `attack_request { target_id, attack_type }`; `attack_event { attacker_id, target_id,
  attack_type, action, result(hit/miss), damage }`; `entity_status_changed { faction, engagement,
  criminal, stance }`; `hp_changed`; ground-item + `pickup_request` messages.

---

## 9. Phasing

**4a (this slice):** faction/engagement/criminal fields + relationship computation; basic + dash +
critical melee (flat bonuses, requirements stubbed); HP/MP/SP from stats (HP consumed; clamp [0,max]);
death + respawn; base HP regen; guards attack enemies; shop immunity; stance gates damage; cursor
system + Ctrl-attack; nameplate faction/engagement/criminal coloring; `damage_allowed` zones; pickup
flow + ground items; player HP/stats on the wire; stat-cap validation; hunger field added.

**Deferred:** spells, knockback, level-up/EXP, items/equipment, hunger penalty,
poison/DoT (poison floors at 1 HP), full hit-ratio/crit/hit-location/absorption, MP/SP costs,
stamina/super-charge requirements.

---

## 10. Edge-case resolutions (from the adversarial design review)

Resolved with these defaults (flag any you disagree with):
- **invulnerable scope:** blocks ALL damage sources (melee, future AoE/DoT/knockback), checked before
  any damage type. Invulnerable NPCs are still solid (block movement) and still targetable (interaction).
- **neutral creature retaliation:** acquires ONLY the specific attacker on first damage, single-target,
  no switching when a second player hits it (no tag-team), resets when the target is lost.
- **creature-vs-creature damage:** permitted only when the relationship is enemy (enemy creatures &
  guards fight; same-faction creatures never hurt each other).
- **guard targeting:** uses `relationship()`; never targets same-faction or same-faction summons; drops
  a target that becomes untargetable; nearest-first, no mid-chase switching.
- **summon lifecycle:** faction bound to the owner at summon time; owner logoff -> summon removed; owner
  death -> summon persists; later faction changes affect only new summons. (All future - summons aren't
  in 4a.)
- **zone tile rule:** an attack is blocked if EITHER the attacker's or the target's tile is
  `damage_allowed = false`; the client also suppresses the attack cursor there (server still no-ops as
  anti-cheat). No brand accrues when no damage lands.
- **death in a no-damage zone:** impossible - damage on a `damage_allowed=false` tile is clamped to
  leave >= 1 HP.
- **damage_allowed storage:** per-MAP flag in `world.db` (buildings) PLUS a per-TILE no-damage flag in
  the map data (teleport/waypoint pads). Default true.
- **stance toggle:** affects only attacks initiated AFTER the toggle; an in-flight swing uses the
  stance at request time. Status changes stream immediately (no buffering).
- **attack cooldown:** server-authoritative on the server's monotonic clock; `attack_cooldown_ms` in
  `worldserver.json` (default 1000); early requests rejected + logged as possible speedhack.
- **death/respawn:** full heal to max HP on respawn; regen timers reset; no stat/item penalty yet.
- **pool formula parsing:** unknown stat term -> skip + warn (reject only if ALL terms unknown);
  multiplier must be >= 0 (negative -> boot error); result floored then clamped to >= 1.
- **stat-cap on load:** a character whose stored stats exceed 200/stat or 610 total is REJECTED at
  world-enter (logged), not auto-clamped - treated as corruption/hack.
- **HP/MP/SP persistence:** stored in `player.db` on logout + periodic world-save; loaded on login
  (default to max if absent); regen continues from the loaded value.
- **cursor priority** (high -> low): hourglass (input blocked) > held-item (1/2) > target relationship
  (sword/cast/actionable) > default.
- **pickup:** allowed in any stance/action; server validates within 1 tile, tile not otherwise
  occupied, and >= 200 ms since the last pickup. Ground-item + pickup_request messages defined now.
- **attack_event wire:** carries attacker_id, target_id, attack_type, action (swing/hit), result
  (hit/miss), damage; client computes the floating-number position; a miss is data-only (damage 0).

### Resolved forks
1. **Self-defense (mutual-combat window):** when A damages a same-faction B, a **5-minute mutual-combat
   window** opens between them - within it, B may strike or kill A back with NO criminal penalty (and
   repeated same-faction aggression keeps it open). A status-message pop-up will announce the window
   opening and closing - that pop-up is deferred to the status-updates UI, but the window logic lands
   with PvP.
2. **Respawn:** at the player's **faction-home town** (Aresden->aresden, Elvine->elvine,
   traveler->start map) via a warp.
3. **On-tile actions:** ONLY the **dash** attack may begin while moving (it is itself a 2-tile move).
   Every other action - basic attack, critical attack, pickup - starts only when the actor is **fully on
   a tile** (not mid-slide). Sub-tile actions break the animations badly.
   **CORRECTION 2026-09-05: the stance toggle is NOT on that list, and never should have been.**
   `player::set_combat_stance` was built to be mid-slide safe on purpose - it swaps a walk for its
   same-timing counterpart, so the gait neither restarts nor snaps. Gating it here would mean a walking
   player could never draw their weapon. The code is right and this line was stale; it is corrected here
   rather than deleted so that anyone who built against the old text can see why it did not fit.

---

## 11. Client HUD / debugging UI

Client-only HUD work (a debugging aid for the combat slice and beyond):

### Vital bars (bottom-left, vertical stack)
HP / MP / SP / Hunger as four vertically stacked bars in the bottom-left corner, top-to-bottom, colored
**red / blue / green / orange**, each with the iconic 1999 drop shadow so they read at a glance. Values
come from the player's pools (HP/MP/SP from the stat formulas; hunger from the new character field);
they show full until combat consumes them. Built animation-ready (smooth fill changes later).

### Hotkey drawer (under the minimap)
Move the hotkey legend ("what hotkeys do I have") out of the static HUD into a **sliding drawer** beneath
the minimap: hidden by default, with a small always-visible **stub/tab** to signal it's there; on
mouse-over the drawer **slides down** to reveal the legend and retracts on mouse-out. Built with a slide
transition (animation-ready). Maps without a minimap still show the drawer stub in the same corner.
