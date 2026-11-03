# Herbalism (HB-0815) - the contracts

The three contracts the sql, server and client agents build herbalism against. The user decisions are in
`herbalism.md` (the plan), and this file does not reopen them. Ids and free slots were measured on 2026-10-31 against
DEV `hb_world` and the staged `items.hba` / `tiles.hba`. Re-check them before writing if another branch lands first.

Contents: A packet contract - B schema contract - C spawner rules - D id allocation - E work split - F judgement calls

## A. Packet contract (client <-> server)

### A.1 Messages

The ids after `statistics_snapshot = 0x023C` are free: no `0x023D`-`0x024F` anywhere in `src/` (measured). The start
REUSES `object_interact_request` (0x00F9), so the walk-in path the client already has (`begin_object_use` ->
`send_object_interact_request`) carries it unchanged.

| id | name | direction | purpose |
|---|---|---|---|
| 0x00F9 | `object_interact_request` (existing, unchanged) | client -> server | start a gather on this plant |
| 0x023D | `herb_gather_cancel_request` | client -> server | stop my gather (a new world click) |
| 0x023E | `herb_gather_state` | server -> the OWNER ONLY | started / gathered / ruined / cancelled |
| 0x023F | `herb_gather_motions` | server -> viewers, bundled | other players' held pick-up motion |
| 0x0222 | `profession_skills` (existing) | server -> owner | the skill after a gain |
| 0x00A9 | `action_notice` (existing) | server -> caller | a refused start |

Declare them in `message_id` outside the `DEF_CLAUDE_TESTING` block, with the comment
`// HB-0815 herbalism (layouts at the structs). Ids MEASURED free on 2026-10-31.`

### A.2 Structs (protocol.h style: snake_case fields, `serialize` / `deserialize`, little-endian)

```cpp
// Client -> server: stop the gather in hand. No payload; trailing bytes refused. Answered herb_gather_state
// cancelled / reason none; dropped silently when no gather runs.
struct herb_gather_cancel_request
{
	static constexpr message_id id = message_id::herb_gather_cancel_request;
	[[nodiscard]] message serialize() const;
	[[nodiscard]] static std::optional<herb_gather_cancel_request> deserialize(const message& received);
};

// herb_gather_state.state. Wire enum: stable values.
enum class herb_gather_phase : std::uint8_t
{
	started = 0,   // the 2 s pick began on object_id; gather_ms says how long
	gathered = 1,  // item_id x qty went into the bag (the inventory_update follows); the plant is used up
	ruined = 2,    // the roll failed: nothing granted (item_id names the herb); the plant is used up
	cancelled = 3, // reason says why; the plant is untouched
};

// herb_gather_state.reason. Wire enum: stable values.
enum class herb_gather_end_reason : std::uint8_t
{
	none = 0,        // every non-cancel phase, and a cancel the player asked for (herb_gather_cancel_request)
	interrupted = 1, // moved, attacked, cast, was hit, died, warped, clicked another object / NPC / ground item, equipped
	bag_full = 2,    // the bag filled during the pick; no roll was made (plan 7.4)
	gone = 3,        // the plant left the world during the pick (a GM despawn, a map unload)
};

// Server -> the OWNER ONLY, immediate. Layout: u8 state, u8 reason, u32 object_id, u32 item_id (gathered and ruined,
// else 0), u16 qty (gathered, else 0), u16 gather_ms (started, else 0) = 14 bytes. Trailing bytes refused; the enums
// pass unchecked.
struct herb_gather_state
{
	static constexpr message_id id = message_id::herb_gather_state;
	herb_gather_phase state = herb_gather_phase::started;
	herb_gather_end_reason reason = herb_gather_end_reason::none;
	std::uint32_t object_id = 0;
	std::uint32_t item_id = 0;
	std::uint16_t qty = 0;
	std::uint16_t gather_ms = 0;
	...
};

// herb_gather_motion_entry.phase. Wire enum: stable values.
enum class herb_motion_phase : std::uint8_t
{
	hold = 0,   // play entity_action::pickup to frame index 1 (its second frame) and hold it there
	finish = 1, // play the rest of the pickup (frames 2..3), then the stand pose
};

// The most entries one herb_gather_motions message carries (a u8 count).
inline constexpr std::size_t max_herb_gather_motions = 0xff;

struct herb_gather_motion_entry
{
	std::uint32_t entity_id = 0; // the gathering player
	herb_motion_phase phase = herb_motion_phase::hold;
	std::uint8_t direction = 0;  // 0-7, facing the plant (hold; repeated on finish)
	[[nodiscard]] bool operator==(const herb_gather_motion_entry&) const = default;
};

// Server -> a viewer: bundled once per viewer per tick, split past max_herb_gather_motions. Layout: u8 count, count x
// {u32 entity_id, u8 phase, u8 direction} = 1 + 6 per entry. Never sent to the gatherer (herb_gather_state drives
// it). A hold also goes to a viewer that sees a holding gatherer appear. An unknown entity_id is ignored.
// Trailing bytes refused.
struct herb_gather_motions
{
	static constexpr message_id id = message_id::herb_gather_motions;
	std::vector<herb_gather_motion_entry> entries;
	...
};
```

New `notice_code` values (the last used is 72, measured):

| value | name | when |
|---|---|---|
| 73 | `herb_weapon_equipped` | start refused: a weapon or tool is equipped (A.4 gate 4) |
| 74 | `herb_bag_full` | start refused: no room for `yield_qty` of the herb's item |
| 75 | `herb_in_use` | start refused: another player is already picking this plant |

These existing codes are reused: `profession_not_learned` (49), `profession_skill_too_low` (47), and the object-use
range refusal that `object_use_refusal` already sends.

### A.3 Flow

```text
click plant (hover only if learned) -> client walks in (use_range 1) -> object_interact_request(object_id)
  server gates (A.4) -- fail --> action_notice(code)                   [no herb_gather_state]
                     -- pass --> claim plant, face it, herb_gather_state(started, gather_ms 2000)
                                 viewers: herb_gather_motions{hold}
  ... 2000 ms server timer ...   any cancel trigger (A.5) --> herb_gather_state(cancelled, reason), motions{finish}
  completion: re-check gates 1-3, 5, 6 (bag full -> cancelled/bag_full, plant untouched)
     roll success (B.4) -> grant item -> herb_gather_state(gathered) -> inventory_update
                    else -> herb_gather_state(ruined)
     either way: motions{finish}; object_vanished to viewers (plant used up); raise_profession ->
                 profession_skills (0x0222) when it changed; herb spawner queues the respawn (C.6)
```

### A.4 Server gates, in order (at the start; 1-3, 5 and 6 again at completion)

| # | gate | refusal |
|---|---|---|
| 1 | alive, entered, object streamed to the session (`known_object_ids`), herb type, not used | dropped silently |
| 2 | Chebyshev distance player -> plant tile in 0..`herb_gather_range_tiles` (1); plants never block, so 0 is allowed | the existing object-use range notice |
| 3 | plant still present and not claimed by ANOTHER session | `herb_in_use` (75); at completion: cancelled / `gone` |
| 4 | herbalism learned (`learned_profession(session, 5)`) | `profession_not_learned` |
| 5 | skill >= the herb's `required_skill` | `profession_skill_too_low` |
| 6 | no equipped item of `item_type` 1 (weapon) or 8 (tool) | `herb_weapon_equipped` |
| 7 | the bag fits `yield_qty` of `item_id` (the shared bag-slot rule) | `herb_bag_full`; at completion: cancelled / `bag_full` |

A start that passes ends the NPC conversation and the object dialog, interrupts a fishing line and a station use, and
cancels an armed cast. This is the same "a new action replaces the old" rule those systems follow. A second start on
the plant you are already picking is ignored. A start on another plant cancels the first with `interrupted`, then
runs its own gates.

### A.5 Cancel triggers and who detects each

| trigger | detected by | how |
|---|---|---|
| move | server | `move_request` handling (the `interrupt_fishing` sites in `world_runtime_movement.cpp`) |
| attack (incl. a resource strike) | server | `handle_attack` (the `world_runtime_combat.cpp:948` site) |
| cast | server | the arm path (`world_runtime_casting.cpp:300`) |
| being hit | server | the landed-damage path (`world_runtime_combat.cpp:625`) |
| death, warp, disconnect, map change | server | the death and warp paths (`world_runtime_death.cpp:51`) |
| equipping or unequipping anything | server | the equip handler |
| another object / NPC / ground-item click | server | the `object_interact`, `npc_interact` and `pickup_request` handlers |
| any other new world click (ground, self, the same plant) | client | sends `herb_gather_cancel_request` BEFORE whatever the click does |

Every server site calls one `interrupt_gathering(session)`, next to `interrupt_fishing`. It answers
cancelled / `interrupted`, except for the explicit request, which answers `none`.

### A.6 How the client knows a plant is a herb (reusing the `gameobject_interactions` cache)

No new cache and no row change. The client gets one new enum value, `gameobject_action::gather = 4`
(`shared/game/gameobject.h`, a comment says "HB-0815: a herb, picked by hand; action_kind = the professions id").
For every gameobject with a `gameobject_herbs` row, the server's `interactions_blob` emits:

| field | value |
|---|---|
| `gameobject_id` | the herb's gameobject id |
| `use_range` | `herb_gather_range_tiles` = 1 |
| `action` | 4 (`gather`) |
| `action_kind` | 5 (herbalism) |
| `required_item_type` / `required_item_sub_type` | 0 / 0 (no tool) |
| `required_skill` | `herbs.required_skill` |
| `display_id`, `color_id` | from `gameobjects` |

The client's `object_interaction()` returns a gather row only while profession `action_kind` is in its
`profession_skills` set. Otherwise it returns nullptr, so the plant has no hover brighten, no cursor and no click, and
stays plain scenery. Herbs above your skill still hover, and the server's too-low notice explains them. The cursor is
the generic interact hand (`cursor_frame_actionable`). The hover brighten is the existing interactive-object brighten
(`object_hover_brighten`). The client sets `m_last_strike_profession_id = action_kind` before the request so the
too-low and not-learned notices name Herbalism. An `attack_request` aimed at a gather node is dropped by the server.

### A.7 The motion

- **Owner:** on `started`, face the plant, then play `entity_action::pickup` (4 frames x 100 ms) to frame index 1 and
  hold it. On any end state, play frames 2..3, then stand. A move the player started takes over at once.
- **Viewers:** the same, driven by `herb_gather_motions`. It is bundled per viewer per tick, as `fishing_bobbers` is,
  so a field full of pickers costs one message per viewer per tick and never one message per picker.
- The server holds no movement lock, because a step simply cancels the gather.

## B. Schema contract (server <-> sql)

### B.1 `maps.herb_density` (extended)

The column goes directly after `rock_tier`, in the spawner group. It is
`t.integer("herb_density").defaults("0").check("herb_density BETWEEN 0 AND {herb_density_max}")`, with
`herb_density_max = 100` in `src/schema/models/models.h`, beside `rock_density_max`. 0 means no herbs. The comment
reads `// HB-0815: the herb spawner. density 0 = no herbs; the cap is herbalism_contracts.md C.5.`

### B.2 `herbs` (new): one row per herb (27). These are authored ids and equal the plan's #

| column | type / check | group |
|---|---|---|
| `id` | int key, `id > 0` | identity |
| `internal_name` | text unique, lower-case, `max_length(authored_name_max_length)` | identity |
| `herb_group` | int, `BETWEEN herb_group_first AND herb_group_last` (B.6) | what it is |
| `item_id` | int, FK `items(id)` NO ACTION, indexed | what it is |
| `yield_qty` | int default 1, `BETWEEN 1 AND herb_yield_qty_max` (10) | what it is |
| `required_skill` | int, `BETWEEN profession_required_skill_min AND profession_required_skill_max` | the gate |
| `spawn_weight` | int default 1, `>= 1` | population |

Rank is not stored. The plan's rank is the skill step, and `required_skill` holds it: rank 1 = 1, 2 = 50, 3 = 100,
4 = 175, 5 = 250, 6 = 325. Re-ranking a herb is a data change.

### B.3 `gameobject_herbs` (new): one row per world variant (31)

| column | type / check |
|---|---|
| `gameobject_id` | int key, FK `gameobjects(id)` CASCADE |
| `herb_id` | int, FK `herbs(id)` NO ACTION, indexed |

**Variant choice: one gameobject per variant.** `display_id` is per gameobject, and that is how the client draws.
Variants link to one herb, so the group, skill and item are written once. The spawner rolls a herb first and then one
of its variants uniformly, so a two-variant root is no more common than a one-variant flower. The loader refuses a row
whose gameobject is not category 5. The 31 `gameobjects` rows are category 5, `no_see_through` 1, `color_id` NULL,
with no `gameobject_footprints` rows (they do not block, per 0178), no `gameobject_use_rules` row and no
`gameobject_resource_rules` row.

### B.4 Constants in code, not schema (`src/shared/game/profession.h`, by the wood precedent)

| constant | value | meaning |
|---|---|---|
| `profession_herbalism_id` | 5 | joins mining 1 - wood 4 |
| `herb_success_permille_at_start` | 200 | 20% at skill 1 |
| `herb_success_permille_at_max` | 800 | 80% at skill 400 |
| `herb_success_permille(skill)` | `200 + 600 * (skill - 1) / 399`, integer, clamped | linear in the player's skill, not the gap |
| `herb_gather_ms` | 2000 | the server timer, also sent as `gather_ms` |
| `herb_gather_range_tiles` | 1 | Chebyshev, 0 allowed |
| `herb_respawn_seconds_min` / `_max` | 900 / 1800 | respawn uniform in [15, 30] min ("within 30 min") |

The skill gain on gathered AND ruined is `raise_profession(session, 5, profession_gain_hundredths(skill,
required_skill))`, the same curve as mining. A ruin teaches the same amount as a success. A gathered herb adds to
`statistic_table::gathered` (HB-0794).

### B.5 Rows in migration `0182_herbalism.sql` (world data, `-- release: 0.4.5-alpha` unless the PM says otherwise)

| what | row |
|---|---|
| profession | `(5, 'herbalism', kind 1, skill_max 400, top_step_cost 2500, learn_cost_gold 1000)`, Mining's and Wood's numbers |
| trainer | `npc_offerings (4113, creature 53 'marta', kind 9, profession_id 5, sort_order 4)`. Marta is "General Goods", the only shopkeeper; she already teaches Cooking (4110) and Fishing (4111) |
| items 196-222 | D.1, using `make_item_art.py` display ids; `item_type` 6, `item_sub_type` 38, `material_type` 12, `profession_id` NULL (0180), `max_stack` 100, `is_sellable` 1, `value` by rank 5/10/20/40/80/160, every other column as `tree_log` |
| gameobjects 1175-1205 | D.1 |
| herbs 1-27, gameobject_herbs x31 | D.1 |
| maps.herb_density | 50 on the wild maps: travelerzone, promiseland, afarm, efarm, agardens, egardens, middleland, procella, bloodyisle, battlefield, heldenianrampart, rockyhighland, eternalfield, silentwood, icebound, amiddlewestroad, amiddleeastroad, emiddlewestroad, emiddleeastroad. 50 on the rock maps (Glowcap): adungeonlv1, edungeonlv1, dungeonlv2-4, tohlv1-3; 25 on middledungeon and middlemine (half, as rocks). 0 everywhere else (cities, interiors, arenas, jails, barracks, revival zones) |
| localization | `profession.herbalism.name` "Herbalism", `profession.herbalism.description` "Pick wild plants by hand to gather herbs."; `item.<item_name>.name` / `.description` x27. This is server content and reaches the client through the cache, never lang.json. Gameobjects carry no names |

### B.6 New magic values (to the wiki, `hba-documentation`)

| table.column / wire | value -> meaning | defining file |
|---|---|---|
| `professions.id` | 5 -> herbalism | `shared/game/profession.h` |
| `items.item_sub_type` | 38 -> herb (resource, gathered by Herbalism) | `shared/game/item.h` |
| `items.material_type` | 12 -> plant | `shared/game/item.h` |
| `herbs.herb_group` | 1 flower (incl. fern), 2 root, 3 berry bush, 4 mushroom, 5 glowcap (underground) | `shared/game/herbalism.h` (new: `enum class herb_group`, `herb_group_first/last`, `herb_yield_qty_max`) |
| `maps.herb_density` | 0 off, 1-100 percent of the full cap (C.5) | `schema/models/models.h` |
| wire `gameobject_action` | 4 -> gather (cache only, not stored) | `shared/game/gameobject.h` |
| wire `notice_code` | 73, 74, 75 (A.2) | `shared/net/protocol.h` |

## C. Spawner rules (`src/server/herb_spawner.h`, in the shape of `rock_spawner`)

The pool is computed from terrain at map load, like `compute_rock_pool`, and never stored. Plants are runtime object
instances and are NOT persisted: a boot fills fresh. Each constant below is a named `constexpr` in `herb_spawner.h`.

### C.1 The server's notion of grass: `<assets>/data/herb_ground.json`

`src/tools/grass_painter/export_grass.py` (PM tooling) writes the file alongside `grass_tiles.json`, using the same
selection (a painted mask wins, otherwise the classifier mask at 75%+). It lists the tile ids whose grass mask covers
at least `grass_tile_min_share_permille` = 500 of the tile's 1024 pixels. The format is authored JSON:
`{"version": 1, "min_share_permille": 500, "tiles": [ids ascending]}`. `deploy_assets.py` ships it with
`holidays.json`. The server tests `grass(x, y)` as `map.tile_id[x, y]` in the set. A missing file is logged once,
and the grass-based groups then get no tiles.

### C.2 Base predicates (tile t = (x, y) on map M)

| name | definition |
|---|---|
| `walkable(t)` | `map.is_passable(x, y)`: no terrain block, no water, no object footprint |
| `grass(t)` | C.1 |
| `wall(t)` | `rock_terrain_wall`: terrain blocked, not water, in bounds |
| `tree_anchors` | the placements on M whose gameobject has category 1, at their placement tile; `tree_tiles` = the anchors plus their footprint tiles |
| `cover_distance(t)` | the Chebyshev distance to the nearest `tree_tiles` tile or `wall` tile |
| `shade(t)` | for some tree anchor (ax, ay): `dx = x - ax` in [-2, 2] and `dy = y - ay` in [-3, 0], with t not one of that tree's `tree_tiles` ("behind" = north, the canopy side; "beside" = dy 0) |
| `forest_edge(t)` | the nearest tree anchor is at Chebyshev distance 3..5, AND at least 2 tree anchors lie within Chebyshev 6 |
| `open_grass(t)` | `grass` on t and on all 8 neighbours |
| `underground(M)` | `maps.rock_density > 0`: the dungeon rock spawner's maps are the dungeons |

### C.3 Exclusions (every group)

A tile is eligible only when all of these hold:

- `walkable` is true.
- The tile is in a 4-connected walkable component of at least `rock_pool_min_component_tiles` (100) tiles.
- No placed object's anchor sits on it.
- It carries no `map_tile_flags` flag `farm` (2).
- It is at Chebyshev >= 3 from every building (category 2) anchor and footprint tile.
- It is at Euclidean > 4 from every teleport source tile on M and every arrival tile into M.
- It is at Chebyshev >= 2 from every fixed `creature_spawns` point (range_width = range_height = 0: NPCs, guards).
- At placement time, no live plant is within Chebyshev 1. Berry cluster members are exactly the spacing allowed
  below.

### C.4 Groups. Each tile joins the FIRST group it qualifies for, so the pools are disjoint

| order | group | qualifies when |
|---|---|---|
| 1 | glowcap (5) | `underground(M)`, and the tile has a `wall` 4-neighbour |
| 2 | mushroom (4) | not `underground(M)`, and `shade(t)` |
| 3 | root (2) | `grass(t)`, and `cover_distance(t)` is 1..2 |
| 4 | berry (3) | `grass(t)`, and `forest_edge(t)` |
| 5 | flower (1) | `open_grass(t)` |

A map's groups therefore follow from its terrain (settled point 1), with no group list stored.

### C.5 Cap

`cap_G = min(herb_group_cap_max, |P_G| * herb_density / (100 * herb_pool_fraction_divisor))`, in integer arithmetic,
with `herb_pool_fraction_divisor` = 200 (density 100 = 0.5% of a group's tiles live at once; the default 50 gives
0.25%) and `herb_group_cap_max` = 300 per group per map. The map's total is the sum over its groups. Both constants
are tuning knobs and are unmeasured.

### C.6 Fill, areas, respawn

- **Area:** the map is cut into squares of `herb_area_size_tiles` = 32, aligned at (0, 0). The area of a tile is
  `(y / 32) * ceil(width / 32) + x / 32`, and a plant belongs to the area of its tile.
- **Pick:** a herb of the group is chosen by `spawn_weight`, then one of its gameobjects (variants) uniformly.
- **Boot fill:** each group places `cap_G` plants on tiles drawn uniformly from P_G, so the areas fill in proportion
  to their eligible tiles.
- **Berries come in clusters.** A cluster rolls a size of 2..4 (`herb_berry_cluster_min/max`). Its members are one
  herb (the variants may differ). They sit within Chebyshev `herb_berry_cluster_radius` = 3 of the seed and at
  Chebyshev >= 2 from each other, and every member tile is in P_berry. A cluster that finds too few tiles keeps what
  it placed.
- **Respawn:** a used plant leaves the world at once (`object_vanished`). Its slot is due after a delay uniform in
  [`herb_respawn_seconds_min`, `_max`]. At the due time the same herb, with a fresh variant roll, is placed on a free
  eligible tile of the same group in the SAME AREA, and never on the tile just used.
  - A berry first tries a tile 2..3 tiles from a live bush of that herb in the area whose cluster has fewer than 4
    bushes. Otherwise it seeds a new cluster of one, which later respawns can join.
  - If the area has no free tile, the slot retries every `herb_retry_seconds` = 60. After `herb_area_retries` = 5
    failed tries it takes any free tile of the group on the map, so the cap holds.
- The spawner owns the claims (A.4 gate 3), so a claimed plant is never re-rolled.

## D. Id allocation (measured free 2026-10-31)

- **Items:** 196-222 (max 195). **Item displays:** 424-450 (items.json ends at 423; the gaps 297 and 377-379 are left
  alone). **Atlas frames:** inventory and ground frames 438-464 (both end at 437). Each ground frame is the half-size
  bake of its bag frame.
- **Gameobjects:** 1175-1205 (max 1174). **Object displays:** 1589-1619, appended to `sprites/objects/06`, which has
  52 frames (displays 1537-1588), as frames 52-82 (`display = 6 * 256 + frame + 1`). The `object_draw_layers.json`
  ground range `[1537, 1588]` widens to `[1537, 1619]`.
- **Light emitter:** `light_emitters.json` gets `{"object_id": 1618, ...}` for Glowcap. It is a subtle fluorescent
  light: brightness about 0.5, a cool tint about `[140, 255, 210]`, flicker 0.03, and floor pool radii about 1.5 x
  0.8 tiles. The emitter x/y are measured on the baked frame.
- **Drop tables:** none. The yield is `herbs.item_id x yield_qty`.
- **Client lang.json keys** (new; `world.notice.profession_skill_too_low` and `profession_not_learned` are reused):

| key | text | shown on |
|---|---|---|
| `world.notice.herb_weapon_equipped` | Put away your weapon to gather herbs. | notice 73 |
| `world.notice.herb_bag_full` | Your bag is too full to gather that. | notice 74, and cancelled / `bag_full` |
| `world.notice.herb_in_use` | Someone is already gathering that. | notice 75 |
| `feed.herb_gathered` | You gathered {0} x{1}. | gathered ({0} the item's cached name, {1} the qty) |
| `feed.herb_ruined` | The {0} was ruined. | ruined |
| `feed.herb_interrupted` | You stop gathering. | cancelled / `interrupted` |
| `feed.herb_gone` | The plant is gone. | cancelled / `gone` |

Cancelled / `none` (the player's own click) shows nothing.

### D.1 The herb table

The roots' variants are a then b, in the art sheet's order. client-assets confirms the order against
`working/herbal/herbal_profession_gameobjects.png`.

| # | herb (internal_name) | item (item_name) | item id | item disp | gameobject id(s) | object disp(s) | group | rank (skill) |
|---|---|---|---|---|---|---|---|---|
| 1 | Monkshood (monkshood) | Monkshood Flower (monkshood_flower) | 196 | 424 | 1175 | 1589 | flower | 5 (250) |
| 2 | Starwort (starwort) | Starwort Blossom (starwort_blossom) | 197 | 425 | 1176 | 1590 | flower | 1 (1) |
| 3 | Bloodpoppy (bloodpoppy) | Bloodpoppy Petals (bloodpoppy_petals) | 198 | 426 | 1177 | 1591 | flower | 2 (50) |
| 4 | Cornflower (cornflower) | Cornflower Blossom (cornflower_blossom) | 199 | 427 | 1178 | 1592 | flower | 1 (1) |
| 5 | Lavender (lavender) | Lavender Sprig (lavender_sprig) | 200 | 428 | 1179 | 1593 | flower | 1 (1) |
| 6 | Tansy (tansy) | Tansy Flowers (tansy_flowers) | 201 | 429 | 1180 | 1594 | flower | 1 (1) |
| 7 | Nightshade (nightshade) | Nightshade Berries (nightshade_berries) | 202 | 430 | 1181 | 1595 | flower | 4 (175) |
| 8 | Fiddlehead Fern (fiddlehead_fern) | Fiddlehead (fiddlehead) | 203 | 431 | 1182 | 1596 | flower | 1 (1) |
| 9 | Bloodroot (bloodroot) | Bloodroot (bloodroot) | 204 | 432 | 1183, 1184 | 1597, 1598 | root | 4 (175) |
| 10 | Mandrake (mandrake) | Mandrake Root (mandrake_root) | 205 | 433 | 1185, 1186 | 1599, 1600 | root | 6 (325) |
| 11 | Ginseng (ginseng) | Ginseng Root (ginseng_root) | 206 | 434 | 1187, 1188 | 1601, 1602 | root | 6 (325) |
| 12 | Goldenseal (goldenseal) | Goldenseal Root (goldenseal_root) | 207 | 435 | 1189, 1190 | 1603, 1604 | root | 4 (175) |
| 13 | Wild Grapevine (wild_grapevine) | Wild Grapes (wild_grapes) | 208 | 436 | 1191 | 1605 | berry | 3 (100) |
| 14 | Blueberry Bush (blueberry_bush) | Blueberries (blueberries) | 209 | 437 | 1192 | 1606 | berry | 2 (50) |
| 15 | Redcurrant Bush (redcurrant_bush) | Redcurrants (redcurrants) | 210 | 438 | 1193 | 1607 | berry | 2 (50) |
| 16 | Sloe Bush (sloe_bush) | Sloe Berries (sloe_berries) | 211 | 439 | 1194 | 1608 | berry | 4 (175) |
| 17 | Elder Bush (elder_bush) | Elderberries (elderberries) | 212 | 440 | 1195 | 1609 | berry | 3 (100) |
| 18 | Sea Buckthorn (sea_buckthorn) | Buckthorn Berries (buckthorn_berries) | 213 | 441 | 1196 | 1610 | berry | 4 (175) |
| 19 | Snowberry Bush (snowberry_bush) | Snowberries (snowberries) | 214 | 442 | 1197 | 1611 | berry | 3 (100) |
| 20 | Porcini (porcini) | Porcini Cap (porcini_cap) | 215 | 443 | 1198 | 1612 | mushroom | 3 (100) |
| 21 | Fly Agaric (fly_agaric) | Fly Agaric Cap (fly_agaric_cap) | 216 | 444 | 1199 | 1613 | mushroom | 5 (250) |
| 22 | Chanterelle (chanterelle) | Chanterelle (chanterelle) | 217 | 445 | 1200 | 1614 | mushroom | 3 (100) |
| 23 | Morel (morel) | Morel (morel) | 218 | 446 | 1201 | 1615 | mushroom | 4 (175) |
| 24 | Amethyst Deceiver (amethyst_deceiver) | Deceiver Cap (deceiver_cap) | 219 | 447 | 1202 | 1616 | mushroom | 6 (325) |
| 25 | Oyster Mushroom (oyster_mushroom) | Oyster Cap (oyster_cap) | 220 | 448 | 1203 | 1617 | mushroom | 2 (50) |
| 26 | Glowcap (glowcap) | Glowcap (glowcap) | 221 | 449 | 1204 | 1618 | glowcap | 6 (325) |
| 27 | Puffball (puffball) | Puffball (puffball) | 222 | 450 | 1205 | 1619 | mushroom | 2 (50) |

Each item's frames are inventory and ground frame `437 + #`.

## E. Work split and order

| step | agent | builds | needs |
|---|---|---|---|
| 0 | PM | this doc agreed; the placement drawing (C) confirmed against the plan's sect. 3 picture; `export_grass.py` writes `herb_ground.json` and `deploy_assets.py` ships it | - |
| 1 | server | `shared/game/herbalism.h` (herb_group and bounds, `herb_yield_qty_max`); `profession.h` (B.4); `item.h` (sub_type 38, material 12); `gameobject.h` (`gather = 4`); `protocol.h` (A.2 messages, structs, notices 73-75), with their serialize and deserialize | 0 |
| 2 | sql | `models.h` `herb_density_max`; `world_model.cpp`: `maps.herb_density` after `rock_tier`, the `herbs` and `gameobject_herbs` tables; migration `0182_herbalism.sql` (B.5 + D.1); the wiki values (B.6) in its changelog bullets | 1 (the shared constants) |
| 3 | server | the catalog loads herbs (B.2, B.3), `interactions_blob` gather rows (A.6), the gather start / timer / gates / cancels / roll / gain (A.3-A.5), `herb_gather_motions` bundling, the `herb_spawner` (C) and its self-tests; names migration 0182 | 1, 2 |
| 3' | client-assets (parallel to 2-3) | 31 world frames into `objects/06` frames 52-82 with ground pivots; widen the ground layer; Glowcap emitter; 27 bag + 27 ground frames (frames 438-464) and items.json displays 424-450 (`make_item_art.py`: tight trim, centred pivot, Bicubic Sharper, alpha 128); the 7 lang.json keys (D) | 0 |
| 4 | client | the gather row gate on learned (A.6); walk-in reuse; `herb_gather_state` handling (motion, feed lines, notices 73-75); `herb_gather_motions` for remote players; `herb_gather_cancel_request` on a new world click; the 5-button check on Marta's dialog (plan sect. 2) | 1, 3' (keys and art), with server 3 to run |
| 5 | review, then test | the review gate; test after build + deploy: gather, ruin, each cancel trigger, weapon refusal, too-low refusal, full bag before and during, a second picker refused, respawn in area, Glowcap light | 3, 4 |

The server and client sides of A land in the same change set. The sql and server sides of B land together, and the
server states that it requires migration 0182.

## PM rulings (2026-10-31, binding over D and E where they differ)

- **F.10 decided:** herb plants are upright plants, NOT ground art. They draw in the normal object layer, depth-sorted
  with bodies and grass. Do NOT widen the `object_draw_layers.json` ground range; it stays `[1537, 1588]`. Grass does
  not grow over their edges: displays 1589-1619 get `object_intrusion` scale 0. `export_grass.py` writes them
  (`HERB_DISPLAY_IDS`) and the PM re-exports `grass_tiles.json` into `general.hba` after the art lands.
- F.1-F.9 and F.11 are accepted as written. The respawn stays uniform 15-30 min.

## F. Judgement calls for the PM

1. The start reuses `object_interact_request`, so only 3 new ids are needed. A dedicated `herb_gather_request` would
   take 0x0240.
2. Two dedicated tables (`herbs` + `gameobject_herbs`) were chosen over reusing `gameobject_resource_rules`. That
   table's tool, strike and drop-chance semantics would pull herbs into the strike path.
3. The success curve, the 2 s timer and the respawn window are code constants (wood's `tree_respawn_seconds`
   precedent), not columns. The respawn is uniform 15-30 min. The plan's sect. 4 wording could be read as wanting
   them as data.
4. Plants are not persisted, so a restart refills every map.
5. "Weapon" means item_type 1 or 8 equipped. Shields are allowed.
6. One picker per plant: a second player is refused with `herb_in_use`.
7. Underground = `rock_density > 0`. Glowcap is its own placement group (5), although the plan calls it a mushroom.
8. The tree-shade box (2 tiles beside, 3 behind), the forest edge (3-5 tiles out, 2+ trees within 6), the 32-tile
   areas, the 50% grass share, cap divisor 200 and cap 300 are first values. They need the sect. 3 drawing and a
   measurement.
9. The map list for `herb_density` 50 / 25 (B.5).
10. Herbs on the ground draw layer (plan sect. 5) may be covered by grass blades, which draw after objects.
    client-assets checks this in game and reports. The fix would be the normal object layer or an `object_intrusion`
    entry.
11. Marta gets a 5th button. Moving the professions to their own list view is the client's call (plan sect. 2).
12. The item values by rank, `material_type` 12 "plant", and the lang texts are provisional.
