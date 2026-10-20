# client-side spell rendering (design)

> **Evidence document.** The PLAN is `.claude/design/plans/spells.md` - intent, the settled
> decisions, the phases and the blockers. Read that first; this file is the render contract, the beat schedule and the mockup states.
> Where the plan disagrees with anything here, the plan wins: it carries the user's
> decisions and is later.


Status: **PLAN, 2026-09-04.** Nothing here is built. This is a clean-sheet design for how the
client DRAWS magic once the server owns it, written against a codebase where spells are 100%
client-side decoration and the wire knows nothing about them.

_KEPT WHOLE at ~62 KB after the wave-2 filing pass added H7-H18 (2026-09-28; documentation_standards
sect. 1, assessed rather than split). This is one
continuous argument, not a set of lookups: section B's contract is what makes C's recommendation
safe, D reuses B's "told, never inferred" rule, and E depends on both, so a reader arriving for any
one of them needs the ones before it. It is also read start-to-finish once, before the work, and
retires to `.claude/design/plans/completed/` when the work lands (documentation_standards sect. 7; the older
rule sent it to `working/reference/historical/docs/plans/`) - structure earns its keep on a
file consulted repeatedly, and this is not one. A Contents block is the navigation instead._

**Companions, written in parallel - do not duplicate them:**

- [`spell_system.md`](spell_system.md) - the cast pipeline, the `spells` table, requirements, cost,
  cooldown, and the cast request/response on the wire.
- [`spell_effects.md`](spell_effects.md) - the outcome vocabulary: damage, heal, frozen, burning,
  poison, item creation, and how an outcome is authored server-side.

This document is the RENDERER. Where the two overlap, the wire SHAPE is theirs and what the pixels
do with it is mine. Every packet named here is a requirement on them, not a decision by me.

## Contents

- [0. The starting fact, and the principle that decides everything](#0-the-starting-fact-and-the-principle-that-decides-everything)
- [A. What the renderer can already do](#a-what-the-renderer-can-already-do)
- [B. The render contract](#b-the-render-contract)
- [C. Multi-hit rendering](#c-multi-hit-rendering)
- [D. Status effects on screen](#d-status-status_effects-on-screen)
- [E. Casting feedback](#e-casting-feedback)
- [F. What the mockup must show](#f-what-the-mockup-must-show)
- [G. Open questions](#g-open-questions)
- [H. Findings and discrepancies spotted on the way](#h-findings-and-discrepancies-spotted-on-the-way)

---

> **SUPERSEDED IN PLACES - 2026-09-05.** `spells.md` sect. 4 is canonical and later. B.1's
> `spell_cast_resolved` + `beats[]` shape WON and is the contract; B.4's cache dependency is right
> but `display_id` is TEXT. Beats cull at the client's TILE RENDER radius, not the visible edge
> (4.24). A timed state is a `status_effect`.

## 0. The starting fact, and the principle that decides everything

**Spells today do nothing.** They are a display catalog. `data/spells.json` (inside `effects.hba`)
holds 66 authored spells composed from 150 baked effect sheets in the same archive; arming one in
the spell book and clicking a tile plays a sequence of sprites and a sound, and that is the whole of
it. There is no cast message, no mana, no target, no damage and no requirement check anywhere in
`src/server/` or `src/shared/net/protocol.h`. The client picks the aim point, the facing, the timing
and the outcome, because nobody else exists to.

So this is not a migration. Nothing has to be preserved except the art and the authoring vocabulary,
both of which are good.

**The principle (user, binding, this session): the client is the renderer, the server is the
composer.**

For spells that means the client never decides:

- whether a cast was allowed to happen,
- where it landed,
- what it hit,
- how much it did,
- whether a status applied, or when one ends.

It asks, and it draws what it is told. Everywhere below, a design that would have the client
deciding one of those is called out as an error rather than a trade-off - because the interesting
failures are not the obvious ones ("client computes damage") but the quiet ones: a status that
expires on a local timer, an impact drawn because a projectile arrived, a wind-up that completes
itself when the server never answered.

The precedent is already in the tree and it is the right one. `attack_event`
(`src/shared/net/protocol.h:1438-1457`) carries the attacker's stance explicitly, and its own
comment says why: *"The client cannot infer this ... so the fact travels with the event that causes
the sound."* Spell rendering is that rule applied about twenty more times.

---

## A. What the renderer can already do

### A.1 The two data layers, as BUILT

`effect_player` (`src/client/effect_player.h`) loads `data/effects.json`: one record per effect,
naming a baked sheet in `effects.hba` and how it plays. `spell_player`
(`src/client/spell_player.h`) loads `data/spells.json`: one record per spell, composing effects into
choreography. Both are parsed at load; nothing is coded per spell.

**Authored as DATA today, per EFFECT** (parsed in `effect_player::load`):

| key | what it does |
| --- | --- |
| `sheet` | the `effects.hba` entry |
| `frame_start` / `frames` | which slice of a shared sheet this effect is (several effects, one sheet, no re-bake) |
| `frame_ms` | per-frame delay, authored to match the original's `m_dwFrameTime` |
| `frames_per_direction` | > 0 marks a directional sheet (8 facings x N frames) |
| `blend` | `add` / `alpha` / `none` |
| `tint` | sprite colour multiply (a green poison recolour of a shared sheet, no re-bake) |
| `shadow` | draw a sun-directional drop shadow of the sprite |
| `one_per_tile` | a second cast on the same tile refreshes rather than stacks |
| `stages` | named frame spans (`ignite` / `burn` / `die`), each optionally `repeat` |
| `light` | the emitter: `threshold`, `gain`, `tint`, `height`, `produces_shadows` |

**Authored as DATA today, per SPELL** (parsed in `spell_player::load`):

- Spell level: `speed_tiles` (flight speed, and the impact's wait), `count` (volley size),
  `jitter_ms` (even step or a random `{min,max}` window), `cast_ms` (the post-cast movement lock),
  `spread` (re-aim each shot: an explicit `tiles` pattern in world or facing space, a `radius` disk,
  a `width`x`height` rectangle, or `path_width` along the caster-to-target line).
- Two layer GROUPS, `projectile` and `impact`, each a single object, a bare array, or
  `{ "mode": ..., "layers": [...] }` with mode `all` / `single` / `order` / `random` /
  `random_cast`.
- Per LAYER: `effect`, `frame_start` / `frames`, `frame_ms`, `blend`, `tint`, `light` override,
  `repeat`, `spawn_height`, `fall_ms` (constant-acceleration drop on its own clock),
  `spawn_point` (`caster` or `target` - the ice-falls-from-the-sky case), a `stages` selection with
  `duration_ms` on the repeating one, and a `position` emitter: `offsets`, `count`, `tiles` (+
  `space: facing`), `along_path` + `start_tiles`, `scatter` (elliptical, as a fraction of the
  effect's own sprite radius), and its own `jitter_ms`.
- A full procedural lightning `beam` on any layer: both endpoints anchored to caster or target with
  a pixel offset, `splits` / `wander` / `roughness` / `forks`, `core_width` / `glow_width`, three
  colours, and a four-phase strike (leader, surge, hold, fade) with its own millisecond timings.

That is a real authoring language, and it is doing real work. Blizzard is 24 shots on a
3-tile-wide path spread, each a randomly chosen ice shard spawning 220 px above its own landing
point and falling for 269 ms, with a three-layer impact. Earth Shock Wave is two layers of ten
instances stepped along the cast line from one tile out. Fire Wall is one staged effect on five
facing-space tiles holding its `burn` stage for 30 s. **None of that is code.**

### A.2 What still needs CODE

Verified by grep across `effect_player.cpp` and `spell_player.cpp` (zero matches for `follow`,
`kind`, entity ids, `motion`):

1. **Attaching an effect to a moving entity.** There is no `follow` and no aura motion. Every
   instance is spawned at a fixed world point and stays there. `spell_player::cast()`
   (`spell_player::cast`) takes `(spell_id, dir, from_x, from_y, to_x, to_y, launch_height)` -
   pixels, not entities. A buff that should ride a walking player cannot be expressed at all.
   **This is the single biggest gap for status status_effects (section D).**
2. **Modifying an ENTITY sprite.** `entity_renderer` (`src/client/entity_renderer.h:39-44`) offers
   `draw_with_alpha` and nothing else. There is no colour-mod draw, so the 1999 frozen look (a
   blue-shifted body) has no path today.
3. **An overhead marker anchored to an entity's silhouette.** The nameplate and floating damage
   numbers do this for TEXT (`in_game_screen.h:350-362`), but nothing anchors a SPRITE to a
   silhouette top.
4. **A per-entity effect registry.** Instances are a flat vector with no owner. Nothing can answer
   "is this entity already burning" or "remove that entity's aura".
5. **An externally driven clock.** A cast is a single `cast()` call that then runs to completion on
   its own. There is no way to add a beat after the fact, to truncate a cast in flight, or to place
   one at a time the server chose.
6. **Camera shake.** Zero matches for `shake` in `camera.h/.cpp` or `in_game_screen.h`. The 1999
   Earth Shock Wave shook the camera by distance (`SetCameraShakingEffect(sDist)`,
   `working/reference/original/Client/Game.cpp:6616`). Ours does not.

Items 1-4 are the status-status effect work. Item 5 is the multi-hit work. Item 6 is optional polish.

### A.3 The four 1999 draw switches, and where they are

Verified in `working/reference/original/Client/Game.cpp`. A ported effect touches four functions, each with
a `switch` on the effect's case number:

| # | function | line | switch at | what it decides |
| --- | --- | --- | --- | --- |
| 1 | `bAddNewEffect` | 5629 | 5635 (detail cull), 5667 | `m_cMaxFrame`, `m_dwFrameTime`, start position, the launch sound |
| 2 | `DrawEffectLights` | 7519-7694 | 7525 | the UNDER-entity layer (ground circles); called first, at 30700 |
| 3 | `DrawEffects` | 6671-7498 | 6681 | the over-entity sprite: which `m_pEffectSpr[N]` and which blend call; called at 30705 |
| 4 | `bEffectFrameCounter` | 14610-15486 | 14627 | per-tick behaviour: travel, gravity, what it spawns, trail sounds, retirement |

**Correction to the `porting-a-1999-spell` memory:** it describes the fourth site as "a FOURTH,
earlier draw pass around 7660-7691". The line range is right but it is not a separate pass - it is
the tail of `DrawEffectLights()`, whose switch begins at 7525. The function's name is misleading
(it draws no lights; it draws the under-entity ground layer), which is presumably how it got missed
the first time.

**Our equivalent is zero switches.** A ported spell today touches `effects.json` and `spells.json`
and no C++ at all. That is the property to protect: every extension below should ask "can this be a
key" before it asks "where does the switch go".

### A.4 The two facts asked about, verified

**Fact 1: an effect's case number is its magic number + 100. CONFIRMED, and it is a WIRE fact, not
a client convention.** The server computes it and sends it:

- `working/reference/original/HGServer/Game.cpp:20127-20128` -
  `SendEventToNearClient_TypeB(MSGID_EVENT_COMMON, DEF_COMMONTYPE_MAGIC, mapIndex, casterX, casterY,
  dX, dY, (sType+100), m_pClientList[iClientH]->m_sType)`, where `sType` is the magic number. The
  Korean comment on line 20126 says exactly that: magic number + 100 is the effect number.
- `working/reference/original/Client/Game.cpp:4719-4723` - the client's `DEF_COMMONTYPE_MAGIC` case passes
  the received value straight into `bAddNewEffect(sV3, sX, sY, sV1, sV2, 0, sV4)`.

So the 1999 render contract was, in full: **`(effect_id, from_tile, to_tile, caster_sprite_type)`,
broadcast once per cast to everyone nearby.** The caster's sprite type is there for one job - the
client indexes `_iAttackerHeight[]` with it to lift the effect to the caster's body height
(`Game.cpp:5669-5671`). Even in 1999 the visual ORIGIN HEIGHT was derived client-side from an id the
server sent, rather than sent as pixels. That is a good instinct and worth keeping.

Note the separate `+100` at `working/reference/original/Client/Game.cpp:41958-41959`: `m_sRecentShortCut`
and `m_iPointCommandType` are also magic number + 100, but for a different reason - the pointing-mode
command id is a shared namespace where 0-49 means an item and 100-199 means a spell
(`Game.cpp:2558-2566`, `30426-30429`). Two unrelated uses of the same offset. They agree by
coincidence, not by design.

**Fact 2: casting through the agent bridge renders no effect. DIAGNOSED for the current build; the
older report is a separate, still-open question.**

The current client makes a cast TWO phases, added 2026-09-03 (commit `9ec8c67`):

1. Selecting a spell row in the book calls `on_select_spell`, which immediately calls
   `begin_spell_charge()` (`in_game_screen.cpp:2934-2946`). The caster is rooted for
   `spell_charge_seconds = 1.28` (`in_game_screen.cpp:200`).
2. **Every left click during those 1.28 s is swallowed** -
   `in_game_screen.cpp:6107-6110`: `if (is_charging_spell()) { return; }`.
3. Only after the charge completes does the next left click reach `release_charged_spell()`.

A bridge script that clicks the spell row and then clicks the ground fires the second click well
inside the charge window, so the click is consumed and nothing casts - and because the branch
returns before the movement code, the player does not move either. That is precisely the symptom
recorded in `.claude/docs/agent_bridge_playbook/3c-finding-and-reaching-things.md` and the `bridge-spell-cast-gotcha`
memory: *"the click is consumed but the cast never fires"*.

**The recipe that should work:** arm the spell, `hb_wait` at least 1400 ms, then `hb_click` the
target tile. Right-clicking during a charge cancels rather than casts
(`in_game_screen.cpp:6187-6195`), so do not send one.

**Honest caveat:** the original report predates the charge system. Before `9ec8c67` a single click
cast directly (`git show 9ec8c67^:src/client/in_game_screen.cpp`, lines 5681-5704), so whatever
broke it then was something else, and I could not reproduce it statically. The next tester should
try the wait-then-click recipe; **if it still fails, that is a second, undiagnosed bug and should be
reported as one rather than folded into this explanation.** Until a bridge cast is confirmed
working, everything in this document is verifiable by the user with a mouse and not by an agent.

---

## B. The render contract

### B.1 Two messages, not one

A cast has two moments the client must draw and they are separated by a round trip, so they are two
messages.

**1. `spell_cast_begin` - server to observers (the caster included).** "This entity is winding up."

| field | why the client cannot derive it |
| --- | --- |
| `caster_object_id` | - |
| `spell_display_id` | resolved from the server's `spells` row through the content cache (see B.4) |
| `target_object_id` (0 = ground-aimed) | the server decides what was legally targeted |
| `target_x`, `target_y` (tiles) | may differ from where the player clicked - the server may clamp to range |
| `facing` (0-7) | the client CAN compute `direction_to`, but only if it uses the same rule the server does; the server already owns facing and broadcasts it for movement. Send it, per the `attack_event::stance` precedent |
| `wind_up_ms` | the server owns cast time (mastery shortens it in the original); the client's 1.28 s constant already says it is interim (`in_game_screen.cpp:197-199`) |

This drives: the caster's `spell_charge` action (already in the shared vocabulary,
`src/shared/game/entity_action.h:26`, timed 16 frames x 80 ms = 1.28 s at line 50 - the constant and
the animation are the same number by construction), the feet effect, and the shouted spell name over
the caster's head that the original drew (`working/reference/original/Client/Game.cpp:32502-32509` for the
caster, `40466-40481` for observers).

**2. `spell_cast_resolved` - server to observers.** "It fired; here is the choreography."

| field | notes |
| --- | --- |
| `cast_id` (u32) | so later spell_outcomes and a cancel can reference this cast |
| `caster_object_id`, `spell_display_id` | - |
| `origin_x`, `origin_y` (tiles) | where the visuals launch from; usually the caster's tile, but a sky strike is not |
| `facing` (0-7) | re-sent: the caster may have turned between begin and resolve |
| `beats[]` | the schedule - see C |

Each **beat**: `tile_x`, `tile_y`, `offset_ms` (from the resolve, not from the begin), `variant`
(u8, optional - which of several authored looks), `target_object_id` (0 = a ground beat). A single
target spell is one beat at `offset_ms` 0.

**3. Outcomes ride their own messages.** A damage number, a heal, a status applying, a kill - none
of those belong in the cast broadcast. Their shapes are `spell_effects.md`'s call; the renderer's
requirement is only that each one carries `cast_id` (so it can be attached to the beat that caused
it) and that **nothing in the cast broadcast implies an outcome.**

### B.2 What the client must NOT be sent

Not "does not need" - **must not**, because sending it makes the client capable of cheating or of
seeing through the fog:

- The target's HP, max HP, resistances, level, or defence. (`entity_hp` already exists for the
  viewer's own bar; extending it to arbitrary observers is a separate decision, not a spell one.)
- Any input to the damage formula, and the RNG roll.
- The mana, INT, mastery or cooldown state of any player other than the viewer.
- A beat on a tile outside the viewer's interest area. The server culls per observer. Sending the
  full beat list to everyone would draw impacts inside unexplored ground and leak positions.
- The list of entities the cast is ABOUT to affect. The client draws tiles; it never enumerates
  targets. A beat's optional `target_object_id` is only there to anchor a visual to a body the
  viewer can already see - it is not a hit list, and a beat carrying an id the viewer does not know
  is drawn at its tile with the id ignored.
- The spell's mechanical values (damage range, radius, duration, cost). Those live in the server's
  `spells` table. The client needs the display id and nothing else.

### B.3 What the client must NOT infer

Each of these is a bug the design has to be shaped to prevent, not a rule to remember:

- **A projectile arriving is not a hit.** The client draws an impact because a beat said so, and a
  number because an outcome said so. A beat with no outcome draws its burst and no number - which is
  exactly what a miss or a full resist should look like.
- **A status does not end because its duration elapsed.** The client is never told a duration
  (section D). Only an explicit clear ends one.
- **A cast did not succeed because the wind-up finished.** A wind-up ends in exactly one of three
  ways: a resolve, a refusal, or the caster's own cancel. Never a timer.
- **An entity is not un-frozen because it moved.** Whatever the server says, stands.
- **The player's own cast is not special.** The caster renders from the same two broadcasts every
  observer gets. The one local prediction allowed is the wind-up (section E), and it is
  server-cancellable.

### B.4 The one cache dependency

The renderer needs `server spell id -> client display id`. That follows the existing content-cache
pattern exactly (`src/shared/net/protocol.h:1115-1127`): a `spells` structure resource carrying
`{ id, internal_name, display_id, ... }` and a `loc_spell` strings resource for the names, the same
way `items` + `loc_item` already work. Un-localized spell names show RAW on purpose, per the house
rule. The table and its columns are `spell_system.md`'s; the display id column is the renderer's
only requirement on it.

---

## C. Multi-hit rendering

### C.1 What 1999 actually did, which is not what it looks like

Blizzard and Earth Shock Wave look like repeated hits over time. They are not.

**The visual** is one broadcast that starts a locally sequenced director. Effect 191 (Blizzard) is
an invisible instance with 8 frames at 80 ms; on each of its own ticks
(`working/reference/original/Client/Game.cpp:15287-15301`) it spawns a child ice effect at a random offset
within +/- 60 px of the target and plays a sound. Effect 196 (Earth Shock Wave) walks a point 40 px
per tick from caster toward target for 30 ticks, spawning two dust bursts each tick and shaking the
camera (`Game.cpp:15303-15325`). One message; 8 or 30 locally timed repeats.

**The damage** is not repeated at all. `DEF_MAGICTYPE_ICE_LINEAR` (Blizzard) resolves in a single
server-tick loop over 8 points along the caster-to-target line, all at once, the instant the cast
lands (`working/reference/original/HGServer/Game.cpp:18099-18190`, `for (i = 2; i < 10; i++)` with
`GetPoint2`). Every damage roll, every freeze check and every status timer is registered before the
first snowflake is drawn.

So 1999's multi-hit is **multi-target in space, resolved atomically, decorated by a locally timed
flourish that is not synchronised with anything.** The client's 640 ms of falling ice is pure
theatre over an outcome that was already complete. Worth knowing, because it means "1999 fidelity"
does not answer this question - the original simply never had the problem.

### C.2 The three options

**Option 1 - one message, client sequences from `spells.json`.** Cheapest: one packet. But the
client's own content file then decides how many beats Blizzard has and how far apart. If the server
later resolves Blizzard over 12 points and the client's data says 24, the player watches 24 impacts
for 12 spell_outcomes. The client is authoring something the player can see and the server disagrees with.
That is the principle violated, not bent.

**Option 2 - one message per tick.** Perfectly truthful; every beat is server-timed and
server-counted. Two costs. First, volume: a 24-beat Blizzard with 20 observers in range is 480
broadcasts for one cast, and the mass spells are exactly the ones cast in a siege. Second, and
worse for the look: each beat's ARRIVAL becomes its draw time, so a 30 ms latency spike stutters the
storm. Network jitter becomes a visual artifact.

**Option 3 (recommended) - one message carrying a server-authored beat SCHEDULE.** The
`spell_cast_resolved` beat list from B.1: N entries of `(tile, offset_ms, variant)`. The client
sequences locally, but every number it counts down arrived from the server in that packet.

### C.3 The recommendation, and why it is not option 1 in disguise

**Recommend option 3.** The distinction that makes it right is narrow and worth stating precisely:

> Local sequencing is fine when the schedule is server-authored data that arrived on the wire. It is
> wrong when the schedule is client content.

Under option 3 the client keeps TIME but not AUTHORSHIP. The count, the tiles and the spacing are
the server's; only the interpolation between them is local. And the drift that local timing can
cause is bounded to what drift is allowed to cost: a beat drawn 40 ms late is a cosmetic error,
because **no outcome is ever attached to a beat by the client.** Damage numbers, status changes and
kills arrive on their own messages carrying `cast_id`, and the client attaches each to the nearest
beat of that cast - or, if it has already played out, floats it immediately. There is no path by
which a late beat produces a wrong number, because the beat never produced the number.

This is not a new pattern in this client. `in_game_screen.h:1160-1169` already holds
`pending_impact`: an `attack_event`'s damage number is not shown when the message arrives but is
scheduled to a locally timed point in the swing animation, *"so the number reads as connected to the
blow rather than popping at the wind-up."* Server owns the number; client owns when in the animation
it appears. Multi-hit is the same trade at a larger scale.

**Three requirements this puts on the server side** (for `spell_system.md`):

1. The beat list is per-observer culled. A beat outside a viewer's interest area is dropped from
   that viewer's copy, and the client must tolerate a sparse list (it does not renumber).
2. A cast can be TRUNCATED. If the caster dies or is silenced mid-sequence, a `spell_cast_cancel`
   carrying `cast_id` stops the remaining beats. The client must never decide to stop on its own -
   and must never keep playing because it was not told to stop, which is the same bug from the other
   side. **Recommendation: an un-cancelled cast plays its whole schedule; the schedule is bounded by
   the server, so a lost cancel costs a few extra sprites and nothing more.**
3. `beats[]` needs a hard cap on the wire (Blizzard is 24 today; a cap of 64 is generous and keeps
   the message bounded).

**One thing to give up:** the volley `jitter_ms` random mode in `spells.json` cannot survive on a
server-composed cast. Random local timing is exactly the drift the schedule exists to remove. The
even-step mode is fine and becomes a client-side default for a spell the server sends a single beat
for; the random mode should be retired for server-driven casts, or the randomness moved to the
server, which then bakes it into `offset_ms` per beat. **Recommend the latter** - the organic
staggering is worth keeping and the server can roll it as easily as we can.

---

## D. Status effects on screen

### D.1 The three drawing idioms, taken from 1999

The original used exactly three, and they are still the right three:

**1. Body tint - a re-draw of the entity sprite with a colour shift.** Frozen is this. The `ICE`
bit (`0x40`) makes the body draw through `PutSpriteRGB` with a halved colour instead of
`PutSpriteFast` (`working/reference/original/Client/Game.cpp:8630-8632`), and berserk (`0x20`) adds a second
tinted pass over the finished body (`Game.cpp:8837-8838`). Reads instantly, costs no extra art, and
survives any pose because it IS the pose.

**2. Aura sprite anchored to the entity.** Poison is this: bit `0x80` draws effect sprite 81 at 70%
alpha, offset by the entity's own body height, cycling a 21-frame loop
(`CheckActiveAura2`, `Game.cpp:42148-42155`). The shields and illusions are the same idiom with
different sheets and offsets (`CheckActiveAura`, `Game.cpp:42095-42141`).

**3. Overhead marker.** Not used for magic in 1999, but the art exists and it is the right idiom for
something that must be legible in a crowd.

Two details of the 1999 aura are worth copying deliberately. The frame index comes from a GLOBAL
counter (`_tmp_iEffectFrame % 21`), not a per-entity clock - so ten poisoned players pulse in
unison, which costs nothing and reads as one status effect rather than ten. And the offset is
`_iAttackerHeight[sOwnerType]`, a per-entity-type body height, not a silhouette measurement per
frame - so the aura does not bob with the walk cycle. The say-bubble anchor made the same call for
the same reason (`src/client/say_bubbles.h:30-35`).

### D.2 The recommendation

| status effect | idiom | art |
| --- | --- | --- |
| frozen | body tint, blue-shifted | none needed (code) |
| poison | aura sprite behind/over the body | `poison_cloud_small` - 21 frames, present in `effects.hba`, currently unused by any spell. This IS the 1999 sheet |
| burning | aura sprite at the feet, over the body | `fire_flames` or `flame_small` exist; the composition is invented (see F) |
| paralyzed / held | body tint (desaturate) + no walk cycle | none needed |
| shields / protections | aura ring | `shield_defense`, `shield_defense_great`, `magic_protect` all present |

Burning is the only one with no original: 1999 had no burning status. Its art exists; its LOOK is a
decision for the user, and the mockup should offer it.

### D.3 What the client must be told, and how often

**A per-entity status SET. Not a duration, not a tick count, not a remaining time.**

- On `entity_appeared`: the entity's CURRENT set, so a viewer who walks up to an already-frozen
  player sees them frozen. This is precisely how `dead` already works
  (`src/shared/net/protocol.h:1349-1351`: *"an observer entering range after the killing blow still
  sees a corpse"*). `entity_appeared` has no status field today; it needs one.
- On change while visible: an `entity_status_changed { object_id, status_bits }` broadcast carrying
  the COMPLETE new set, not a delta. The sets are tiny and a full replace cannot desync - the same
  reasoning `entity_equipment_updated` already uses (`protocol.h:1360-1363`).
- **Nothing else. No periodic refresh, no heartbeat, no duration.**

The duration is the important omission. A duration on the wire would be a client-side timer, and a
client-side timer is the client deciding when a status effect ends. It will be wrong - a resist, a
cure, a cancellation, a death, a re-application all move the end - and it will be wrong invisibly,
because the entity will simply stop looking frozen while the server still thinks it is. **The
server clears the bit and the client stops drawing. That is the whole mechanism.**

The 1999 shape was messier and worth not copying: `DEF_NOTIFY_MAGICEFFECTON` / `OFF`
(`working/reference/original/Client/Game.cpp:39148-39346`) went only to the AFFECTED player and only drove
text plus a few local booleans, while the visible-to-others state travelled separately in the
`iStatus` bitfield on every motion broadcast. Two mechanisms for one fact. Ours should be one
broadcast set plus, optionally, a personal notice line for the player themselves - and if there is a
personal notice, it must be derived from the same bit rather than sent independently.

### D.4 Warp, death, and leaving view

All three resolve the same way, and the resolution is a property of the design rather than three
special cases:

**The status set is a field of the entity record, so it lives and dies with the entity record.**

- **Warp**: an `entity_vanished` then an `entity_appeared`. The set is re-sent by construction. No
  special handling.
- **Leaving view**: `entity_vanished`; the client drops the entity, its aura, and its tint together.
  Re-entry re-states the set. No special handling.
- **Death**: the server decides whether a corpse still burns. **Recommend it clears the set on
  death** - a poisoned corpse reads as a bug - but the client must not implement that rule itself.
  It draws whatever set it holds, corpse or not.

**The failure to design out**: an aura instance that outlives its entity. Because effect instances
today are a flat list with no owner (A.2, item 4), a naive implementation would spawn a follow
effect and leak it the moment the entity vanished. Status visuals must be owned BY the entity
record and torn down with it - not registered with `effect_player` at all. That is a structural
requirement, not a cleanup step.

### D.5 The engine work this actually needs

Small, and all of it is item 1-4 from A.2:

1. `entity_status` on the client's per-entity record, seeded by `entity_appeared` and replaced by
   `entity_status_changed`.
2. A per-entity aura slot: at most one looping effect instance per status bit, drawn at the entity's
   foot anchor plus its type's body height, on a global frame counter, torn down with the entity.
3. `entity_renderer::draw_with_tint(subject, x, y, color)` beside the existing `draw_with_alpha`.
4. A status-to-idiom table in one place, so adding a status effect is one row.

No new art is required for frozen or paralyzed. No render-time scaling is required for any of it -
the aura sheets are already baked at world scale.

---

## E. Casting feedback

### E.1 What the caster sees today

Verified in `in_game_screen.cpp`:

- Selecting a spell in the book starts the wind-up immediately (2934-2946) - deliberately matching
  the original, where `UseMagic()` sets the command the moment a spell is chosen (`Game.cpp:41938-41962`).
- The caster is rooted, any walk is dropped, and `entity_action::spell_charge` plays (2973-2977).
- A feet effect (`energy_ball_8`) is paced to fill the charge exactly (2979-2985).
- A voice line plays, resampled so the clip fills the charge whatever the charge length is
  (2994-3002).
- The cursor becomes the hourglass while charging and the cast cursor once charged (3502-3521).
- After the charge, a left click casts; a right click cancels (6105-6118, 6187-6195).

**There is no cast bar, and there should not be one.** The animation IS the cast - that is the
original's whole model, and the constant's comment says why anything longer shows as dead air
(`in_game_screen.cpp:188-192`). 1999 fidelity over modern convenience is the standing preference,
and a progress bar over a character's head is the most modern thing we could add. **Recommend: no
bar. The pose, the feet effect and the hourglass cursor are the wind-up.**

### E.2 The prediction, and its one rule

The client should keep starting the wind-up locally on the player's own input. A 1.28 s spell that
waits for a round trip before it starts to look like anything feels broken, and the wind-up is
purely cosmetic - it moves nothing and decides nothing.

**The rule that makes it safe: a locally started wind-up may only end in a way the server chose.**
Three endings:

1. `spell_cast_resolved` - it fired. Play the choreography.
2. A refusal - it did not. Abort the pose visibly and say why (E.3).
3. The player's own cancel (right click) - which is still a message to the server, not a local
   decision, because the server may have already resolved it.

What must NOT happen: the wind-up timer expiring and the client concluding anything. If the timer
runs out with no answer, the caster stands up and the spell is neither cast nor refused - and if
that state can be reached, the player has to be told (see G).

**Nothing else may be predicted.** Not the mana cost (do not decrement the bar and snap it back -
the server sends the new value), not the cooldown, not the projectile.

### E.3 The refusals, and why silence is the bug

The failure cases the renderer has to have a reading for:

| refusal | notes |
| --- | --- |
| not enough mana | the most common by far |
| INT / mastery too low | should not normally be reachable if the book greys it |
| out of range | the server may instead clamp - `spell_system.md`'s call, but the client must be able to render either |
| on cooldown | - |
| target gone / invalid | it died, warped, or went invisible between the click and the resolve |
| item in hand | the original refused a cast with an item on the cursor (`Game.cpp:41946-41949`) |
| already casting | - |
| silenced / inhibition-casting | 1999 had this as a status bit (`0x00100000`) |
| dead | - |
| no such spell / not learned | - |

**The original is the anti-pattern here, not the model.** `UseMagic()` refuses an unaffordable cast
with a bare `if (iGetManaCost(iMagicNo) > m_iMP) return;`
(`working/reference/original/Client/Game.cpp:41945`) - no message, no sound, no animation. The two refusals
either side of it DO print a line (`Game.cpp:41946-41953`), so the silence is an oversight rather
than a style. The single most common spell failure in the game gave the player nothing. 1999
fidelity is the preference for how things LOOK; it is not a reason to reproduce a bug.

**The chat system learned this the hard way last week and the lesson transfers exactly.** The
`chat_rejected` message exists because a rule that lives on one side only fails invisibly, and the
comment on it says so (`src/shared/net/protocol.h:1036-1039`). More pointedly, `chat_overlay::reject`
(`src/client/chat_overlay.h:297-304`) renders **every** reason *"including the ones the client
already prevents locally ... a reason arriving for a rule we thought we enforced is exactly the
client/server drift that the dead case proved is otherwise invisible."*

Applying that here, from the start:

1. **Every refusal is rendered, including ones the client pre-checks.** A refusal for a rule the
   client thought it enforced is a drift alarm, and suppressing it is how the alarm gets disabled.
2. **The client may pre-check only to shape an AFFORDANCE, never to suppress a request.** Greying an
   unaffordable spell in the book is good. Silently swallowing the click is not: if the client
   refuses locally it must say the same sentence the server would, through the same path, so the
   player cannot tell which side refused - and neither can a bug report.
3. **A refusal has a visible ending, not just a message.** The wind-up must abort in a way that
   reads as a fizzle - the pose settling, the feet effect cutting, and a short sound. A notice line
   with the caster still standing there mid-charge reads as two unrelated things.
4. **Where it reads:** the muted notice line the chat overlay already draws
   (`chat_overlay.h:261-271`), which ages, scrolls, and collapses consecutive duplicates into one
   line with a count. A mana refusal spammed by a held key should collapse the same way a rate-limit
   burst does. **Recommend reusing that path rather than the centred `action_notice` toast**
   (`in_game_screen.cpp:8718`) - a spell refusal is conversational and repeatable; the toast is for
   one-off inventory rejections.
5. **The wire shape**: `notice_code` (`protocol.h:1574-1587`) is the existing pattern - a shared
   enum, localized client-side through `lang.json`. Whether spell refusals extend that enum or get
   their own is `spell_system.md`'s decision. The renderer's requirement is only that **there is a
   code for every refusal above, and no "generic failure" bucket** - a bucket is how a specific
   reason becomes unreportable.

---

## F. What the mockup must show

Composited over real game frames, the way the chat mockup was. For each state: what stands in, and
where we would be inventing.

| # | state | art that exists | inventing? |
| --- | --- | --- | --- |
| 1 | **Wind-up / charge** - caster rooted, feet ring, hourglass cursor | `energy_ball_8` at the feet, `entity_action::spell_charge` pose | No. In use today. |
| 2 | **Cast in flight** - a projectile mid-travel with its shadow | `magic_missile` (32 frames, 8-facing directional), `flame_loop_orange` | No. |
| 3 | **Impact** - the burst on the target tile | `bolt_impact` (15), `fireball_impact` (12), `hit` / `hit_critical` | No. |
| 4 | **Multi-hit sequence** (Blizzard) - three or four beats caught mid-storm | `ice_shard_a/b/c` falling, `blizzard`, `sparkle_white`, `footprint_dry` - all authored and working | No. Show 3 frames of one cast so the SCHEDULE reads. |
| 5 | **Instant strike** (Lightning) - a procedural bolt, no sheet | none needed; the beam is geometry | No. |
| 6 | **Held ground field** (Fire Wall) - five tiles burning across the facing | `fire_column_2` with `ignite`/`burn`/`die` stages | No. |
| 7 | **Status: frozen** - a body tint on an entity | **nothing** - it is a colour-mod on the character sprite, and `entity_renderer` has no tint path. Nearest supporting art: `frost_burst_small`, `cloud_ice` for the applying moment | **Yes, for the tint.** Fake it in the composite (tint the character in the image) and let the user judge the hue and strength. |
| 8 | **Status: poison** - an aura on a walking entity | `poison_cloud_small` (21 frames) - the actual 1999 poison aura, baked, present, and used by nothing | No art. But the ANCHORING (body-height offset, global frame counter) is new behaviour and worth drawing on a moving character. |
| 9 | **Status: burning** - an aura at the feet | `fire_flames`, `fire_flames_smoke`, `flame_small` | **Yes.** 1999 had no burning status; the composition is ours. Offer two options (feet flames vs full-body). |
| 10 | **A refusal** - "Not enough mana", wind-up aborting | **nothing** - it is pure UI: the chat-overlay notice line plus the caster settling | **Yes.** Draw the notice text in the overlay's own muted style, and show the aborted pose beside the completed one so the difference reads. |
| 11 | **Damage number from a beat** | exists - the same floating number melee uses (`in_game_screen.h:1079-1087`) | No art, but a QUESTION: should a magic number read differently from a sword's? Draw both and ask. |
| 12 | **Item created by Create Food** | **nothing for the creation moment.** The item ICON exists in `items.hba` and lands as an ordinary `ground_item_appeared`. Today `create_food` binds `confusion_stars`, which is a placeholder | **Yes.** Propose: a short `sparkle_white` or `burst` on the tile, then the item icon settling. Draw the icon appearing so the user can judge whether a flourish is wanted at all. |
| 13 | **Interrupted cast** - caster struck mid-charge | nothing; the wind-up just stops | **Yes.** Worth drawing precisely because it is the state most likely to be shipped as "nothing happens". |
| 14 | **The same cast from an observer's view** | reuses 1-4 | No. Include one: it is the frame that proves the client draws only what it is told, with no local knowledge of its own cast. |

**Notes for the mockup**

- States 4 and 14 are the two that earn their place most: they are what the render contract is FOR.
- State 10 is the one most likely to be skipped and most likely to be regretted, per the chat
  precedent.
- **Nothing in this list needs render-time scaling.** Every sheet named is already baked at world
  scale. If a mockup state would need art at a different size, that is a finding to raise with the
  user, not a code choice - there is no supported re-bake path today.
- All screen-anchored elements (the notice line, the cursor) must be positioned against
  `renderer::ui_width()`; the mockup should be composited at 4:3 as the regression baseline and
  ideally shown once at a wider aspect.

---

## G. Open questions

**G1. Does the beat schedule carry a variant per beat, or does the client roll it?**
Blizzard picks randomly among three ice shards per shot today (`"mode": "random"`).
**Recommend: the client rolls it.** Which of three shard sprites falls is not a fact about the world
and no player decision depends on it; sending it costs a byte per beat for no truth. The line is
whether a player could ever tell two variants apart mechanically - if a variant ever means anything,
it moves to the server that day.

**G2. Should the caster's own client predict the projectile, or wait for the resolve?**
**Recommend: wait.** The wind-up already covers the latency (1.28 s is a very long round trip), so
there is nothing to hide, and a predicted projectile that the server then refuses has to be
un-drawn - a visible retraction for no gain.

**G3. What happens if `spell_cast_resolved` never arrives?**
The wind-up cannot end on a timer (B.3). **Recommend: a client-side deadline of wind-up + a generous
margin that produces a REFUSAL notice ("the cast was lost"), not a silent stand-up** - and treats it
as a connection problem, not a spell one. Silence here is exactly the bug the chat rejection notice
was added to kill.

**G4. Does an out-of-view beat get sent and culled by the client, or culled by the server?**
**Recommend: server.** Client-side culling means the client received positions it was not allowed to
know, and interest-area filtering already exists for entities.

**G5. Should status auras be drawn for creatures as well as players?**
1999 set the bits on both (`SetIceFlag` and friends switch on owner type,
`working/reference/original/HGServer/Game.cpp:45282-45302`). **Recommend: yes, both**, using the same
per-type body-height offset the nameplates already resolve. A frozen orc that does not look frozen
is the same information failure as a frozen player that does not.

**G6. How many simultaneous auras may one entity draw?**
Four or five statuses at once is reachable (poison + frozen + a shield + a protection).
**Recommend: cap the drawn auras at two, by a fixed priority order, and let the tints stack
separately** - a body tint costs one extra draw and cannot occlude anything, while a third aura
sprite over one character is illegible. The cap is a display rule; the entity still HOLDS every bit,
and the character sheet can list them all.

**G7. Does the camera shake come back?**
Earth Shock Wave and Meteor Strike shook it in 1999, scaled by distance. We have no shake at all.
**Recommend: yes, as a per-spell authored key in `spells.json` (`shake_px`, `shake_ms`), not a
hardcoded case** - and off by default, with a graphics setting, because it is exactly the kind of
effect some players cannot tolerate.

**G8. Does the shouted spell name come back?**
1999 drew the spell's name over the caster's head as a chat message on every cast
(`working/reference/original/Client/Game.cpp:32502-32509`). We now have a say-bubble system that could carry
it. **Recommend: yes, but as a distinct style, not a say bubble** - it is not speech, and reusing
the speech bubble would make casters look like they are talking. It also has to resolve through the
spell name cache, so it shows the raw internal name until localized, per the house rule.

**G9. Should a magic damage number look different from a melee one?**
No recommendation - this is a look question for the user, and F item 11 exists to ask it.

**G10. Do the `spells.json` random `jitter_ms` windows survive?**
Per C.3, not for server-driven casts. **Recommend: the server rolls the stagger into each beat's
`offset_ms`, and the client's random jitter mode is retired from spells that the server composes**
(it can stay for anything the client still triggers on its own, such as a level-up burst).

---

## H. Findings and discrepancies spotted on the way

Reported here because chat is the only channel and an unwritten finding is lost. None of these were
fixed - this document changes no code and no data.

**H1. `.claude/design/effects/schema.md` documents a schema that does not exist.** Section 6 describes a
two-layer model of base effects plus composed `fx.<name>` recipes, with a `phases` array, a `motion`
key per phase, six named motion primitives (`at_caster`, `at_target`, `travel`, `overhead`,
`on_ground`, `follow`) and a `kind` field per base effect. **None of it is in the code or the data.**
Grep across `src/client/effect_player.cpp` and `src/client/spell_player.cpp` returns zero matches for
`fx`, `phases`, `motion`, `kind`, `at_caster`, `at_target`, `on_ground`, `travel` or `follow`. The
shipped schema is `effects.json` `effects[]` plus `spells.json` `spells[]` with `projectile` /
`impact` layer groups, documented accurately in the header comment INSIDE `data/spells.json` and in
`effect_player.h` / `spell_player.h`.

This matters because `CLAUDE.md` names `.claude/design/effects/schema.md` as the thing to read before
editing either file, and calls it *"the only spec for that schema"*. It is currently the only spec
for a schema nobody implemented. **Suggested fix (project work, not mine): replace section 6 with
the real key list, or mark it explicitly as a superseded proposal and point at the JSON header.**

**H2. Same file, smaller: `frame_ms` per-frame arrays are not supported.** Section 6 says *"a
per-frame array is allowed if an effect ever needs non-uniform timing."* The loader reads a single
number (`effect_player::load`, `record.value("frame_ms", 70.0)`); an array would fall back to 70 ms
silently.

**H3. `peak_light` is authored but no longer read.** Eight beam layers in `data/spells.json` still
carry `"peak_light"`, which `spell_player::bolt_style` documents as deliberately removed (the comment
above `max_beam_light_intensity`). Harmless
(unknown keys are ignored) but it is a promise the code does not keep, sitting in the file authors
copy from.

**H4. `.claude/docs/agent_bridge_playbook/3-the-tools.md` contradicts `CLAUDE.md` on the screenshot
cap.** The playbook says *"the 20 MB hygiene rule is suspended during a shot-heavy session"*;
`CLAUDE.md` states the 20 MB cap is a hard user rule restated 2026-09-03, *"not a threshold with an
exemption for shot-heavy tasks"*. The playbook predates the restatement.

**H5. The bridge-cast gotcha now has a code-level explanation for the current build** (A.4, fact 2),
which both the playbook and the `bridge-spell-cast-gotcha` memory predate. Both should get the
wait-1400 ms-then-click recipe once someone confirms it works. The pre-charge failure is still
undiagnosed and may be a separate bug.

**H6. The `porting-a-1999-spell` memory mislocates the fourth switch** - it is the tail of
`DrawEffectLights()` (7519-7694, switch at 7525), not a separate pass. Corrected in A.3.

**H7. A single-beat resolve was drawing only ONE sprite for a spell whose art multiplies itself**
(`spell_player::cast_volley_beat`, filed wave-2 2026-09-28). `cast_beat` lays one shot per beat and
ignores the authored `count`/`spread` outright, on the reasoning that a multi-beat resolve already
carries the footprint the damage landed on. That reasoning fails for a resolve carrying exactly ONE
beat: Ice Strike's 21 shards and Energy Strike's 8 strikes then drew exactly one sprite, which is not
the spell anyone authored (user, 2026-09-06: *"Ice Strike ... right now it only drops 1 ice sprite"*).
The fix reads the beat COUNT and nothing else: one beat means "the art is the whole picture" and plays
the authored volley in full (Bloody Shock Wave is the live multi-layer case); many beats still mean
"the server owns the footprint". Needs no wire change - the distinction was already on the wire.

**H8. A layer's own hold time needed a per-layer key because 1999-style "retire the frame after the
last" pops a resting final pose out of existence** (`effect_layer::hold_last_ms`). Earthworm Strike
named it: its twelfth frame IS the worm's closed mouth, so retiring immediately after playing it reads
as the animation being cut off (user, 2026-09-08: *"it closes its mouth and then disappears instantly
and does not look flattering"*). Authored per LAYER in `spells.json`, not per effect, because the
layers of one impact finish together and holding every layer as long as the worm would outstay the
burst; it is a HOLD, not an extra loop, so a longer hold can never turn a one-shot into a stutter.

**H9. The impact-sound coincidence window (`spell_player::coincident_impact_window_seconds`, 50 ms)
has to sit between two things it tells apart, tuned against `world.db` authoring on 2026-09-10**: a
strike CLUSTER spread only by its distance ramp (Mass Fire Strike's strikes land 33 ms per tile of
reach apart, and the window chains across those steps so the whole cluster still sounds once) and a
strike SEQUENCE (Energy Strike's 80 ms stagger, never closer than 68 ms after its own 6 ms ramp),
whose landings must still be heard one at a time. 50 ms is about where two onsets stop fusing into one
event for the ear.

**H10. An effect voice leaked past the end of a cast it belonged to** (`spell_player::cast_end_burst`,
filed wave-2 2026-09-28). Blizzard's climax comets reuse the storm's ice-shard layers, and their impact
voice fired again once the storm itself was already over (user, 2026-09-10: *"Blizzard plays another
sound randomly at the end"*). Fixed by silencing every instance's effect voice after the loop plays,
since every beat of the resolve already sounds its own landing - the burst is what the arrival LOOKS
like, not a second thing that needs its own voice. A shot may still LAUNCH under its own key
(`burst_launch`): Blizzard binds it because 1999 raised the comet launches as the cast resolved, where
ours previously sounded them at the end of the whole cast.

**H11. A beam's impact timing needed its own path because a bolt does not fly.** `shot_flight`
(distance over projectile speed) is a number about nothing for a beam, so timing a strike's burst off
it put the impact during the LEADER phase, well before the channel reached full brightness (user: *"the
impact effect needs to happen during impact"*). A beam's impact now carries no flight at all and puts
its whole wait in the start delay, landing on contact exactly once; the beam layer itself lives in the
IMPACT group, not the projectile one, since a bolt strikes rather than travels.

**H12. A shot's timing needed three named numbers because every fault in it had been invisible from
outside the function** (`spell_player::spawn_shot`). `deadline_ms` is what the server's beat schedule
asked for; `airborne_ms` is how long the burst waits for its own cause to reach the ground (0 with
nothing in the air, the authored fall when something drops, the fitted flight when something crosses
the gap); `impact_at_ms` is when the burst actually fires, measured from the cast - and on a wire beat
this must equal `deadline_ms` for the picture and the damage to land together. This is deliberately NOT
named `arrival_ms`, though that is what it is: `cast_beat` already publishes an `arrival_ms` that is the
server's deadline (surfacing here as `deadline_ms`), and the two sit next to each other in a debug
readout, where one name carrying two meanings would be read wrong on sight. A phantom flight billed to
spells with nothing in the air survived across 51 `spells.json` entries before this invariant made the
mismatch visible (see `effects/schema.md`'s `speed_tiles` table).

**H13. An impact's wait for its cause was charged TWICE - once as its start delay and again as a flight**
(`spell_player::cast`, `spawn_shot`, `live_fx::flight_seconds`; filed wave-2 2026-09-28). An impact waits for
whatever causes it inside its `start_delay`, BEFORE its life begins, but it was also handed the same seconds as
`flight_seconds`. That did not move the art (an impact's sprite plays from its own life); it moved the LIGHT:
both light paths held off until life passed `flight_seconds`, so every burst lit a whole flight time after it
appeared, and a burst shorter than its flight never lit at all - lightning's is 8 frames at 18 ms against a
travel timer several times that. Fixed at the source: an impact carries NO flight (the `0.0` at its spawn is
deliberate), so `flight_seconds` means what its name says, a projectile's travel, and only a projectile reads
it. The draw and the light each lost their second test, leaving one ("not begun": life is negative for the
whole wait), which is also the guard that keeps an impact from lighting the ground while it waits - otherwise a
pool would sit on the target tile the instant the spell was cast. The same commit tightened what a burst waits
FOR (extends H11):
- **A beam supplies the group's timing only when it is the ONLY thing the cast throws** - true of all three
  lightning spells today, and not a property of the schema. A spell that strikes AND flies a real projectile
  used to hand the bolt's contact time (about 0.07 s) to every layer in the group, so the burst went off while
  its own missile was still most of a flight from landing, and its light went with it because an impact's
  light follows its own art. When something IS in the air the burst waits for the last of its causes.
- **The bolt itself starts at once; only what it CAUSES waits.** They share a group, so without that split
  the channel would be delayed by its own contact time - waiting for an event that cannot happen until it has
  already been drawn. A same-tile cast still shows the brief travel because the travel timer has a floor.

**H14. A sprite, its shadow and its light each carried their own copy of "which frame is this", and each
copy drifted** (`effect_player::current_frame`, filed wave-2 2026-09-28). `current_frame` is the one
resolver (sect. 12a of `effects/spell-player-internals.md`); three hand-rolled copies had already
diverged from it, each in a different way and each showing far from the cause:
- the SHADOW's copy wrapped with `% count` and dropped the one-shot hold, so a one-shot resting on its last
  frame kept its art while its shadow wrapped round to frame 0 underneath it;
- the light EMITTER's copy wrapped on the def's raw `frame_count` and added an unclamped `frame_start`
  where `current_frame` clamps start into `[0, total-1]` and count into `[1, total-start]`, so a def whose
  window overruns its sheet drove the ground pool from a frame the art was not on - on a shared sheet,
  from a NEIGHBOURING effect's;
- the light's DRAW copy was the last one standing and worse than a wrong shadow: the lightmap mirrors the
  sheet's frame rects, so a mismatched index blits a DIFFERENT frame's light field at this frame's pivot
  and the glow sits off the art.
A window that runs past the sheet is now also reported at load: the draw's clamp is to the whole SHEET, so
it would otherwise be absorbed silently and, on a shared sheet, draw a neighbouring effect. The same trap
sat in placement: `frame_extent_y` and `frame_extent_x` are CLAMPED THE WAY `current_frame` CLAMPS,
deliberately, so an over-running window is measured over the frames it will actually DRAW - unclamped, a
placement on a shared sheet is derived from a neighbouring effect's art.

**H15. A bolt's geometry was built INSIDE the draw, after the light had already been declared**
(`spell_player::rebuild_bolt_geometry`, called from `update()`; filed wave-2 2026-09-28). The
geometry was rolled from a seeded RNG inline in `draw_beam` and kept nowhere, so it did not exist until the
draw - and the light is declared BEFORE the draw, so it had nothing to follow and fell back to a disc at the
impact: a bolt lit a disc at its feet instead of its own length. It is now built ONCE per frame from the same
seed, before anything reads it, and kept on the instance (empty for any layer that is not a beam), and both
readers - the light running along the channel and the draw - share the one result. Building it twice would
also be a standing chance for the two to disagree about where the bolt is, the same drift `m_draw_items` is
built once to avoid.

**H16. An unresolved `display_id` was silent** (`spell_player`'s four cast entry points; filed wave-2
2026-09-28). All four returned on an unresolved id with a bare "harmless no-op" comment, so a `world.db` spell
row naming a display id that `data/spells.json` does not carry drew nothing AND reported nothing - on screen
indistinguishable from a spell whose art is simply subtle. Not hypothetical: `world.db` migration 0101 seeded
seven display ids and its own header noted that none was verified to exist. Now logged (hard rule 9: invalid
authored data is logged and disabled, never silently accepted), ONCE PER ID rather than once per cast - a
mis-seeded spell is cast repeatedly and a per-cast warning would be a scroll of one line, which trains the
reader to ignore the log. Two cases stay silent ON PURPOSE: the EMPTY id (migration 0097's three status rows
say in so many words that `display_id ''` is deliberate for a cast with no art; warning would be a boot-time
scroll of expected lines) and a resolved spell with no `end_burst` (the common, correct state - only blizzard
carries one - and a warning would bury the fault the unknown-id branch reports).

**H17. A resolved cast emitted no journal row per shot, so "how many did the client draw" had to be inferred
from the art** (the `cast_beat` journal row in `spell_player::cast_beat`, DEF_CLAUDE_TESTING only; filed wave-2 2026-09-28). `cast()` had
`spell_start` (the whole volley) and `spell_shot` (each shot it invented); the beat path invents nothing and
emitted neither. It had already cost one wrong diagnosis - a spell drawing one missile where three were
authored looked like a `spells.json` fault and was in fact the server's beat count, which nothing on the client
reported. A beat is exactly one shot, so one event per beat counts the shots. `instances` is the SPRITE count,
a different number: one shot lays one instance per active LAYER plus whatever the layer's emitter multiplies it
by; reporting only the beat let the second half of the footprint fault hide - the log said ten beats, the
screen showed two hundred sprites. Read it as "beats x layers" on a resolved cast; anything above that is an
emitter replaying a pattern the server already owns. It is recorded AFTER the spawn so `instances` is counted
rather than predicted, which puts the row after the same beat's `shot_timing` rows in a drain; it counts NEW
instances, so a `one_per_tile` layer topping up a tile it already burns on shows 0 (nothing new was drawn).
`dx` / `dy` match `spell_shot`'s convention (tiles from the beat's own tile) and `arrival_ms` is the deadline
the shot is fitted to.

**H18. The "a light-emitting effect casts no shadow" rule lived in the draw, so every read of the flag
lied** (`effect_player::load`, filed wave-2 2026-09-28). The rule first went in as an early return in
`draw_effect_shadow`, so `casts_shadow` kept its authored value: a caller asking "will this effect draw a
shadow?" was told yes for a lit effect that would silently draw nothing, and the shadow pass went on
arbitrating a light for it and reserving a mask scratch it could never use. Fixed by folding the rule into
the data at LOAD (a lit effect's `casts_shadow` is forced false), so the flag means the same thing to the
draw and to everyone asking, and the draw is one test with no special case. Nothing is lost: zero of the
151 records at the time authored both, so the load-time warning exists for the next author. The same
lie one level up (an unlit ask of `world_sprite_casts_shadow`) is `effects/spell-player-internals.md` 12a.
