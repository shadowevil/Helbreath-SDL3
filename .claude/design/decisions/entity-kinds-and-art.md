# polymorphic entity kinds + entity art pipeline (2026-06-16, user-directed)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


The 2026-06-12 base `entity` baked the player's action model in (the 12-value `entity_action`
enum + its `action_timings`), and the client `entity_renderer` was a player-only layered
compositor. User directive: **the base entity is generic; the player is just one kind; each
entity (e.g. amphis) uses a default or defines its own logic; the player must NOT be baked into
`animation_frame()` or the renderer.** Implemented:

- **Generic `entity` base.** Holds position, movement, the action state machine and the animation
  clock, but stores the current action as an **opaque `std::uint8_t` index** and asks the derived
  kind for the action model via virtual hooks (`action_count`, `action_timing_at`,
  `rest/walk/run_action`, `is_moving_action`). `animation_step/frame`, `advance`, `move_progress`,
  `is_moving`, `start_move`, `can_start` all route through these. Generic animation primitives
  (`action_timing`, `frame_index`, `direction_count`) moved to `animation.h`; the base depends only
  on it.
- **Per-entity SHARED classes are the source of truth for an entity's action set + mechanics**
  (user directive). `player` owns `entity_action` (12) + its table (now in `player.h`, with a typed
  `start_action(entity_action)` overload so every existing player call site is unchanged); `creature`
  owns the 5 canonical `creature_action` { stand, walk, attack, hit, dying } + a modern-feel table.
  **Each entity gets its OWN class** (`amphis : creature` is the first), compiled into BOTH client and
  server, so the action set/timing/mechanics can never drift and changes are explicit. Every entity
  has the 5 canonical slots, but a class may **DEFINE fewer** actually-used actions (e.g. a static NPC
  defines only `stand`) or **MORE than 5** (extra actions get their own indices + timing in that
  class) - documented in the class. The class-defined count is `entity::action_count()` (public; the
  one source - not the registry, not the pak). The wire `action_id` **is** the action index.
- **Polymorphic renderer.** `entity_renderer` is now an abstract interface; `player_renderer`
  (the former layered compositor) and `creature_renderer` (single action-sheet pak, resolved by
  display_id) implement it. The game owns a `player_renderer`; monster screens use a
  `creature_renderer`. Remote streamed entities are `player` for now (other characters); they move
  to polymorphic `make_entity` storage when monsters start streaming.
- **No wire/db impact.** The action enum never crossed the wire (the server streams
  position/direction/running), so this was internal only. Server change was minimal: NPCs became
  `creature`, and the teleport-slide duration now comes from the moving entity's own
  `action_duration`.

  **CORRECTED 2026-09-09: "each side runs its own clock" described the INTENT, not the state.** The
  server ran no animation clock at all - it never called `entity::advance()` once - so a server-side
  action never finished and `player::can_start` refused every change after a death, permanently. A
  resurrected player therefore streamed `running = 0` on every step while their tiles advanced at run
  cadence, and their `settled_at_seconds` read the dying animation's 640 ms instead of the gait's 304,
  making them harder for creatures to strike and doubling how long spell beats saw them straddling a
  tile. `world_runtime::advance_entities()` now makes the sentence true. See
  `src/shared/game/entity.h`, whose own timing note was written as a guarantee before either side
  kept it.

**entity display_id registry (2026-06-16, user-directed).** The server addresses an entity on the
wire by a stable **`display_id`** ("show entity N doing action A") - the same indirection tiles /
objects / items use. `shared/game/entity_registry.{h,cpp}` mirrors `object_registry`: dense,
**0-based** ids (entity 0 is real, not a "none" sentinel), persisted JSON. Unlike the tile/object
registries (build-time, under `working/reference/analysis`), the entity registry is **runtime client data** -
the client reads it to resolve a display_id to `sprites/entities/<internal_name>.pak` - so it
lives at `stage/client/entity_registry.json` (deployed with the client tree alongside
items.json/lang.json). **Single source of truth, no duplication:** the registry's ONLY job is
`display_id -> internal_name` (the pak) - it carries nothing else. An entity's action set/count is
owned by its CLASS; its art (sheet count, frames, pivots) is owned by its PAK; provenance (which
1999 mob the art came from) lives in the assetc recipe. So no field is duplicated across sources,
and the only sanctioned duplication would be a deliberate override file (the items-system pattern).
The runtime file is a **generated projection** of the one entity catalog (the original mob table +
our naming decisions); the recipe generator will emit it (it was hand-bootstrapped for the first
slice). Seeded with all 82 entities (display_id 0-81, internal name); names are data (open
CamelCase/typo normalisation can be edited without moving ids). `make_entity(registry, display_id)`
builds the right subclass (amphis where one exists, else default creature).

**entity art = restructured action sheets.** A monster pak (e.g. `Amp.pak`) is restructured to the
same layout as the player body: **one output sprite per action = an action sheet holding all 8
directions in direction-major order**, built by the existing recipe pipeline (`assetc` recipe ->
`pack_sheet`, colorkey-bake, pivots carried). Source layout verified from the original draw code:
the monster body sprite is `m_pSprite[base + action*8 + (cDir-1)]` at frame `cFrame`, so source
sprite = `action*8 + direction` with 4 animation frames each. Standard monster = 5 actions (slots
0-4 = stand/walk/attack/hit/dying, unanimously verified); special types carry fewer sheets
(Wyvern/Gate 3, vehicles/Abaddon 4, static NPCs 1). First conversion: `Amp.pak` (Amphis, type 22)
-> `stage/client/sprites/entities/amphis.pak` (5 sheets x 8 dirs x 4 frames). Remaining 81 entities
roll out via a recipe generator (deferred; the registry is the input).

**Entity art is verified through the production path** - registry -> `make_entity` -> shared
`animation_frame` -> `creature_renderer` + projected shadow + tile movement on real ground - so each
entity's art, animation, directions, shadow and motion are checked before it is wired to a live
server entity. Verified: player unchanged (real login spawn renders correctly), server boot +
enter-game still pass, amphis renders/animates/casts a shadow and walks tile to tile. (The standalone
entity test screen this was first done on is retired; drive the running client over the agent bridge.)

## `creature_renderer`, filed from source (2026-09-28 sweep)

- **One sheet, so one pair of blits.** A creature's art is a single composited sheet with everything it
  carries already drawn into it, so there is no layer order to interleave and no piece that can ghost through
  another - the whole reason `player_renderer` needs three entry points (body, equipment, equipment-under-body)
  collapses here to this one. The action sheet index IS the canonical action id, and the frame is the
  direction-major `animation_frame` from the shared clock - the same clock that drives the player drives
  creatures too. An out-of-range sheet returns an empty no-op sprite.
- **The self-composite is the sprite's own texels added back over itself, scaled per channel**: highlights
  bloom, dark hide stays dark, and the creature reads as lit from inside rather than washed with a flat
  colour - the same mechanism `worn-equipment.md` describes for player gear, but here it is the whole body in
  one pass since there is only one sheet.
- **The upright footprint is the body sprite alone** - the same sprite the shadow casts from. `worn` is
  accepted but ignored for a creature: a creature's art is one sheet with everything it carries already drawn
  in, so there is no separate gear to stamp. The parameter exists only so the abstract interface can pass the
  same call to `player_renderer`, which does have separate gear.
- **Each action sheet's real frames-per-direction is derived, not authored**: frame count / 8 directions,
  slot-ordered by action (the recipe packs one sheet per action) so the per-action frame vector is
  action-indexed.
