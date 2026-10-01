# creature / npc data + server-side entity systems (PLAN, 2026-06-16, user-directed)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


The plan for bringing creatures/NPCs to life on the server. **DB schema is BUILT** (migrations on
disk + validated); the code is a phased implementation, not yet started.

This is the largest decision area in the ledger, so it is an INDEX: each phase lives in its own
file under `.claude/design/decisions/creatures-and-npcs/`. Read the one you need, and update a decision
where its detail lives. The canonical combat plan these implement is `.claude/design/combat_design.md`.

- **the data model, the boundaries, and the phased plan** - PLAN + BUILT schema - the world.db
  creature template and live spawn tables, the sim/combat boundary, the planned server code shape,
  the `entity_type` wire discriminator, disjoint guid ranges, the persistence philosophy, and the
  phase list itself. Read first, and before touching creature schema.
  -> [`creatures-and-npcs/creature-data-and-plan.md`](creatures-and-npcs/creature-data-and-plan.md)
- **loading, wander/presence, attack range, per-map spawns** - BUILT 2026-06-16 - `creature_service`
  and the 100-creature roster, the wander loop, `creatures.attack_range`, and the real per-map
  spawns ported from the 1999 server config (~4638 creatures at boot).
  -> [`creatures-and-npcs/creature-spawning.md`](creatures-and-npcs/creature-spawning.md)
- **facing, clustering, walk-animation and move-speed fixes** - FIXED 2026-06-16/17 - the
  wrong-facing render bug, spawns collapsing into a knot, walk-animation continuity, pinned spawn
  facing, move speed derived from the original ATime, and the Elvine town guards.
  -> [`creatures-and-npcs/creature-movement-fixes.md`](creatures-and-npcs/creature-movement-fixes.md)
- **the PvE melee core** - BUILT 2026-06-17 - phase 4 combat design and first slice, the end-to-end
  melee loop, the first polish pass, and impact-synced damage numbers.
  -> [`creatures-and-npcs/melee-combat-core.md`](creatures-and-npcs/melee-combat-core.md)
- **swing speed, stance walk, hold-to-attack, reach/timing** - BUILT 2026-06-17 -
  server-authoritative swing speed on the wire, the combat-stance walk, hold-to-attack, and
  reach/timing tuned against the original. Read before changing any combat timing.
  -> [`creatures-and-npcs/melee-combat-timing.md`](creatures-and-npcs/melee-combat-timing.md)
- **dash, criticals, respawn, ghost trail** - BUILT 2026-06-17 - the dash matched 1:1 to the
  original, criticals, swing recovery, creature respawn, the additive ghost trail, and the
  **binding server-authoritative broadcast model** (every player action is validated, then
  broadcast). -> [`creatures-and-npcs/melee-combat-dash-and-crits.md`](creatures-and-npcs/melee-combat-dash-and-crits.md)
- **identity/relationship, regen, safe zones, stat caps, pickup** - BUILT 2026-06-17 - phase 4a
  completion, remote-player action rendering, and corpse targetability.
  -> [`creatures-and-npcs/combat-identity-and-zones.md`](creatures-and-npcs/combat-identity-and-zones.md)
- **combat UI refinements and the Ctrl gate** - BUILT 2026-06-17 - cursor passivity, the Ctrl
  requirement for non-hostile attacks, the peace dash, and the text-baseline jitter fix.
  -> [`creatures-and-npcs/combat-ui-and-controls.md`](creatures-and-npcs/combat-ui-and-controls.md)
- **factions, retaliation, aggression, damage numbers** - BUILT 2026-06-17 - neutral retaliation,
  the resume-faction fix, creature-vs-creature aggression, the `/simplify` consolidation pass, and
  the floating damage numbers (faithful colour, font toggle).
  -> [`creatures-and-npcs/combat-factions-and-damage-numbers.md`](creatures-and-npcs/combat-factions-and-damage-numbers.md)
- **combat resolution: the damage funnel, handle_attack, and death judgment** - BUILT, filed 2026-09-28 -
  mitigation, PvP aggression tracking and `judge_player_kill`, `apply_health_delta`/`apply_pool_delta` as
  the one funnel every damage source shares, `handle_attack`'s gate order, and how a death is judged and
  broadcast. Read before touching any damage or death code path.
  -> [`creatures-and-npcs/combat-resolution-rationale.md`](creatures-and-npcs/combat-resolution-rationale.md)
- **summon mechanics: lifecycle, follow/leash, inheritance, placement** - BUILT, filed 2026-09-28 - the
  implementation behind Summon Creature: ownership by character id, the follow/heel/leash state machine,
  target-inheritance rules, and the placement/landing-tile search. Read before touching summon code.
  -> [`creatures-and-npcs/summon-mechanics.md`](creatures-and-npcs/summon-mechanics.md)
- **resurrection and revival: the four routes back to life** - BUILT, filed 2026-09-28 - the Revive button,
  the Resurrection spell's offer/accept/place-in-place cycle, and Recall's non-revival warp. Read before
  touching death/revive code.
  -> [`creatures-and-npcs/resurrection-and-revival.md`](creatures-and-npcs/resurrection-and-revival.md)
