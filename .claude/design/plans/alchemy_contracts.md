# Alchemy (HB-0834) - the contracts

The contracts the sql, server and client agents build alchemy against. The user decisions are in `alchemy.md` (the
plan), and this file does not reopen them. Ids and free slots were measured on 2026-11-02 against DEV `hb_world` (last
migration applied: `0183_creature_parts`), `stage/server/db` and the staged `items.hba`. Re-check them before writing
if another branch lands first.

Contents: A packet contract - B schema contract - C rules - D id allocation - E work split - F judgement calls

## A. Packet contract (client <-> server)

### A.1 Messages

The ids after `herb_gather_motions = 0x023F` are free: no `0x0240`-`0x025F` anywhere in `src/` (measured, grep of
`src/**/*.h|*.cpp`). The last `notice_code` is 75 (`herb_in_use`, measured). The bowl and the recipe notes REUSE
`use_item_request` (0x00AA), so the bag's existing "use" path carries both unchanged.

| id | name | direction | purpose |
|---|---|---|---|
| 0x00AA | `use_item_request` (existing, unchanged) | client -> server | use the bowl (open) or a recipe note (read) |
| 0x0240 | `alchemy_open` | server -> the OWNER ONLY | the bowl use passed its gates: open the dialog |
| 0x0241 | `known_recipes` | server -> the OWNER ONLY | the complete private recipe book of one profession, and what was just learned |
| 0x0242 | `brew_probe_request` | client -> server | which recipe, if any, do these ingredient TYPES make? |
| 0x0243 | `brew_probe_result` | server -> the CALLER ONLY | known / maybe / nothing |
| 0x0244 | `brew_request` | client -> server | brew these slot contents `count` times |
| 0x0245 | `brew_cancel_request` | client -> server | stop the brew in hand |
| 0x0246 | `brew_progress` | server -> the CALLER ONLY | started / brewed / ruined / finished / cancelled |
| 0x0222 | `profession_skills` (existing) | server -> owner | the skill after a gain |
| 0x00A9 | `action_notice` (existing) | server -> caller | a refusal (A.4) |

Declare them in `message_id` outside the `DEF_CLAUDE_TESTING` block, with the comment
`// HB-0834 alchemy (layouts at the structs). Ids MEASURED free on 2026-11-02.`

Bundling (`coding_standards/wire-data-logging.md` sect. 11): every message is owner-only, and none goes to viewers, so
nothing scales with the crowd. `known_recipes` is ONE snapshot per change, never one message per recipe, and it carries
the "learned" notice itself, so the book and the feed line arrive together. `brew_progress` and `brew_probe_result` are
immediate. The probe is rate-limited at the server (C.3). No new high-rate message, so no stress test is owed.

### A.2 Structs (protocol.h style: snake_case fields, `serialize` / `deserialize`, little-endian)

```cpp
// The most ingredient types one brew holds: the cauldron's six star points (plan sect. 2).
inline constexpr std::size_t brew_slot_count_max = 6;

// Server -> the OWNER ONLY, immediate: the bowl use passed (C.1); open the alchemy dialog on this bowl. Layout:
// u64 bowl_guid. Trailing bytes refused. The client keeps bowl_guid and sends it back on every probe and brew.
struct alchemy_open
{
	static constexpr message_id id = message_id::alchemy_open;
	std::uint64_t bowl_guid = 0; // hb_player player_items.guid of the bowl in the bag
	...
};

// known_recipes.learned_how. Wire enum: stable values.
enum class recipe_learned_how : std::uint8_t
{
	sync = 0,       // a plain snapshot: world entry, an unlearn, a GM change. No feed line
	starter = 1,    // the starter set was granted (the profession was just learned). No feed line
	discovered = 2, // learned_recipe_id was found by brewing it (C.2)
	note = 3,       // learned_recipe_id was read from a recipe note (C.5)
};

struct known_recipe_entry
{
	std::uint32_t recipe_id = 0;
	std::uint16_t required_skill = 0;
	std::uint16_t brew_ms = 0;                   // recipes.cook_ms
	std::vector<recipe_item_cache_row> inputs;   // 1..brew_slot_count_max, sorted by item_id
	recipe_item_cache_row output;                // exactly one (B.2 loader rule)
	[[nodiscard]] bool operator==(const known_recipe_entry&) const = default;
};

// Server -> the OWNER ONLY. The COMPLETE private book of one profession (only Alchemy, 6, today); a newer snapshot
// replaces the older whole. Sent at world entry after profession_skills (only when the profession is learned), and
// after every learn, discovery, note read and unlearn (C.6). Layout:
//   u16 profession_id, u8 learned_how, u32 learned_recipe_id (0 for sync / starter),
//   u8 known_count, known_count x {u32 recipe_id, u16 required_skill, u16 brew_ms,
//                                  u8 input_count, input_count x {u32 item_id, u16 qty}, u32 output_item_id,
//                                  u16 output_qty},
//   u8 unknown_count, unknown_count x {u16 required_skill}  (ascending; no id, no ingredients, no output),
//   u16 reagent_count, reagent_count x {u32 item_id}         (ascending; every item any recipe of the profession uses).
// Sorted by recipe_id. Trailing bytes refused; an input_count of 0 or above brew_slot_count_max refuses the message.
// Size: 51 bytes per 6-input recipe; the 19 recipes of this build stay under 1.2 KB.
struct known_recipes
{
	static constexpr message_id id = message_id::known_recipes;
	std::uint16_t profession_id = 0;
	recipe_learned_how learned_how = recipe_learned_how::sync;
	std::uint32_t learned_recipe_id = 0;
	std::vector<known_recipe_entry> known;
	std::vector<std::uint16_t> unknown_required_skills;
	std::vector<std::uint32_t> reagent_item_ids;
	...
};

// Client -> server: ask what the slots' ingredient TYPES make (counts are never sent: the hint ignores them). Layout:
// u8 seq, u64 bowl_guid, u8 count (0..brew_slot_count_max), count x u32 item_id (distinct). Trailing bytes, a count
// above the cap and a repeated item_id are refused (dropped). Answered by brew_probe_result with the same seq.
struct brew_probe_request
{
	static constexpr message_id id = message_id::brew_probe_request;
	std::uint8_t seq = 0;
	std::uint64_t bowl_guid = 0;
	std::vector<std::uint32_t> item_ids;
	...
};

// brew_probe_result.answer. Wire enum: stable values.
enum class brew_probe_answer : std::uint8_t
{
	nothing = 0, // no recipe the player could find has exactly these types (C.3)
	maybe = 1,   // an UNKNOWN discoverable recipe has exactly these types: "Something stirs in the brew"
	known = 2,   // a KNOWN recipe has exactly these types; recipe_id names it
};

// Server -> the CALLER ONLY. Layout: u8 seq (echoed), u8 answer, u32 recipe_id (known only, else 0) = 6 bytes.
// Trailing bytes refused; the enum passes unchecked. The client drops an answer whose seq is not its latest probe.
struct brew_probe_result
{
	static constexpr message_id id = message_id::brew_probe_result;
	std::uint8_t seq = 0;
	brew_probe_answer answer = brew_probe_answer::nothing;
	std::uint32_t recipe_id = 0;
	...
};

struct brew_slot
{
	std::uint32_t item_id = 0;
	std::uint16_t qty = 0; // 1..recipe_item_qty_max per brew
	[[nodiscard]] bool operator==(const brew_slot&) const = default;
};

// Client -> server: brew the slot contents `count` times. Layout: u64 bowl_guid, u16 count (1..cook_count_max),
// u8 slot_count (1..brew_slot_count_max), slot_count x {u32 item_id, u16 qty}. Deserialize refuses trailing bytes, a
// count or slot_count out of range, a qty of 0 or above recipe_item_qty_max, and a repeated item_id (the client merges
// two drags of one type into one slot). The slot order is not meaningful.
struct brew_request
{
	static constexpr message_id id = message_id::brew_request;
	std::uint64_t bowl_guid = 0;
	std::uint16_t count = 1;
	std::vector<brew_slot> slots;
	...
};

// Client -> server: stop the brew in hand. No payload; trailing bytes refused. Answered brew_progress cancelled /
// reason none; dropped silently when no brew runs. The client sends it when the dialog closes during a brew.
struct brew_cancel_request
{
	static constexpr message_id id = message_id::brew_cancel_request;
	...
};

// brew_progress.state. Wire enum: stable values.
enum class brew_state : std::uint8_t
{
	started = 0,   // a brew began; the bar runs brew_ms. remaining counts it
	brewed = 1,    // one brew succeeded: output_item_id x output_qty went into the bag (inventory_update follows)
	ruined = 2,    // one brew failed: its ingredients are gone, nothing granted
	finished = 3,  // the batch is done
	cancelled = 4, // the batch ended early; reason says why; the brew in hand consumed nothing
};

// brew_progress.reason. Wire enum: stable values.
enum class brew_end_reason : std::uint8_t
{
	none = 0,        // every non-cancel state, and a cancel the player asked for (brew_cancel_request)
	interrupted = 1, // moved, attacked, cast, was hit, died, warped, equipped, started another action (C.4)
	refused = 2,     // a gate failed before the next brew (the action_notice sent with it says which)
};

// Server -> the CALLER ONLY, immediate. Layout: u8 state, u8 reason, u32 recipe_id, u32 output_item_id, u16
// output_qty, u16 remaining, u16 brew_ms = 16 bytes. recipe_id is 0 while the recipe is UNKNOWN to the player (a
// discovery attempt: started, ruined, cancelled) and real from `brewed` on. output_item_id / output_qty are set on
// `brewed` only. Sent at the start, after each brew (ahead of the inventory_update it causes) and at the end.
// Trailing bytes refused; the enums pass unchecked.
struct brew_progress
{
	static constexpr message_id id = message_id::brew_progress;
	brew_state state = brew_state::started;
	brew_end_reason reason = brew_end_reason::none;
	std::uint32_t recipe_id = 0;
	std::uint32_t output_item_id = 0;
	std::uint16_t output_qty = 0;
	std::uint16_t remaining = 0;
	std::uint16_t brew_ms = 0;
	...
};
```

New `notice_code` values (the last used is 75, measured):

| value | name | when |
|---|---|---|
| 76 | `brew_no_reaction` | brew refused: the slots match no recipe the player could find (C.2). Nothing spent |
| 77 | `brew_beyond_skill` | brew refused: the matched recipe needs more skill. Names no recipe, known or not |
| 78 | `recipe_already_known` | note read refused: its recipe is already in the book. The note is kept |
| 79 | `brew_interrupted` | the brew in hand ended (A.1 `interrupted`): nothing consumed |

These existing codes are reused: `placement_requires_profession` (55, "You need to learn {0} to use that.";
subject_item_id = the PROFESSION id, here 6) for a bowl or note used without Alchemy, `cook_missing_ingredients` (52,
"You do not have the ingredients."), `cook_bag_full` (53, "Your bag is full."), `already_protected` (19) for a ward
potion refused by a live ward (C.7), `on_cooldown`, `item_broken`, `status_forbids` and `magic_forbidden` as the use
and item-cast paths already send them.

### A.3 Flow

```text
bag "use" on the bowl -> use_item_request(guid)
  server (C.1) -- not learned --> action_notice(55, subject 6)        [no alchemy_open, nothing spent]
               -- pass --------> alchemy_open(bowl_guid)              [not consumed, no cooldown armed]
world entry / learn / unlearn ... known_recipes(6, ...)               [the book; at entry only when learned]

slots change (debounced by the client) -> brew_probe_request(seq, bowl_guid, types)
  server, at most one answer per 250 ms, latest wins -> brew_probe_result(seq, nothing | maybe | known, id)

Brew -> brew_request(bowl_guid, count, slots)
  server gates (A.4) -- fail --> action_notice(code)                 [no brew_progress, nothing spent]
                     -- pass --> brew_progress(started, id or 0, remaining, brew_ms)
  ... brew_ms server timer ...   any interrupt (C.4) --> brew_progress(cancelled, interrupted) + notice 79
  completion: re-check gates 1, 2, 4-6 (fail -> cancelled / refused + its notice, nothing consumed)
     roll (C.2) success -> consume, grant -> brew_progress(brewed, id, item, qty)
                           [unknown recipe: record it -> known_recipes(discovered, id)] -> inventory_update
                else    -> consume -> brew_progress(ruined) -> inventory_update
     either way: raise_profession -> profession_skills when it changed
     remaining 0 -> brew_progress(finished); else the next brew re-runs the gates and sends started

bag "use" on a recipe note -> use_item_request(guid)
  server (C.5) -- not learned --> 55 (subject 6) | already known --> 78   [nothing spent]
               -- pass --> record -> known_recipes(note, id) -> the note is consumed -> inventory_update
```

### A.4 Brew gates, in order (at the request; 1-3, 5 and 6 again at each completion and before each next brew)

| # | gate | refusal |
|---|---|---|
| 1 | alive; `bowl_guid` is a bag item (`location_inventory`) whose on_item_use effect is `opens_alchemy`; not broken | dropped silently (forged or stale) |
| 2 | Alchemy learned (`learned_profession(session, 6)`) | 55, subject 6 |
| 3 | the bag holds every slot item x qty, summed per item id (the shared `bag_units_of`); BEFORE the match (G) | 52 `cook_missing_ingredients` |
| 4 | the slots match a recipe the player could find (C.2): an alchemy recipe whose input lines equal the slots exactly (types AND counts), and that is known or `discover` | 76 `brew_no_reaction` |
| 5 | skill >= the recipe's `required_skill` | 77 `brew_beyond_skill` |
| 6 | the output fits (the shared `recipe_outputs_fit`) | 53 `cook_bag_full` |

A start that passes ends an NPC conversation and object dialog, interrupts fishing, a herb gather, a station use and
an armed cast (the "a new action replaces the old" rule). A brew request while a brew runs is ignored. An unknown
recipe brews ONCE whatever `count` says (C.2).

## B. Schema contract (server <-> sql)

Against the cooking tables of HB-0661 as they stand (read from `world_model.cpp` and DEV, 2026-11-02): `recipes(id,
internal_name, profession_id, required_skill, station_type, cook_ms, skill_gain_percent)`, `recipe_inputs(recipe_id,
item_id, qty)` and `recipe_outputs(recipe_id, item_id, qty)`, keyed `(recipe_id, item_id)` and so already
multi-input; `professions(id, internal_name, kind, skill_max, top_step_cost, learn_cost_gold)`.

### B.1 New shared constants (server writes them first, E step 0)

| file | constant | value | meaning |
|---|---|---|---|
| `shared/game/profession.h` | `profession_alchemy_id` | 6 | joins mining 1 - herbalism 5 |
| `shared/game/profession.h` | `enum class recipe_learn_mode`, `_first` / `_last` | 1-4 | B.2 |
| `shared/game/profession.h` | `brew_probe_interval_ms` | 250 | C.3 |
| `shared/game/gameobject.h` | `station_type::alchemy` | 2 | brewed in an alchemy bowl (an ITEM, never a gameobject); `station_type_last` moves to it |
| `shared/game/item.h` | `item_effect::rejuvenate` | 23 | B.4 |
| `shared/game/item.h` | `item_effect::remove_status` | 24 | B.4 |
| `shared/game/item.h` | `item_effect::learn_recipe` | 25 | B.4 |
| `shared/game/item.h` | `item_effect::opens_alchemy` | 26 | B.4; `item_effect_last` moves to it; `item_effect_key` gets the four keys |
| `shared/game/item.h` | `item_sub_type::recipe_note` | 40 | a consumable note read from the bag; its effect teaches a recipe |
| `shared/game/item.h` | `effect_named_values` | + `status_effect_id`, `recipe_id` | folded by `effect_wire_values`: kind 24 -> {status_effect_id, status_effect_id}, kind 25 -> {recipe_id, recipe_id} |
| `shared/game/map_difficulty.h` (new) | `enum class map_difficulty_tier` | 0 unrated, 1 easy, 2 medium, 3 hard, 4 very_hard | B.6 |
| `shared/game/map_difficulty.h` | `map_difficulty_tier_max` | 4 | the CHECK bound |
| `schema/models/models.h` (sql) | `herb_regrow_players_max` | 50 | the CHECK bound of B.6 |

### B.2 `recipes.learn_mode` (new column), and the loader rules

The column goes in "The gate" group, directly after `station_type`:
`t.integer("learn_mode").defaults("1").check("learn_mode BETWEEN {recipe_learn_mode_first} AND {_last}")`, comment
`// HB-0834: how a player comes to know the recipe (game::recipe_learn_mode).`

| value | name | meaning |
|---|---|---|
| 1 | `with_profession` | known to everyone with the profession; PUBLIC: carried by the `recipes` cache; never recorded (every cooking row, the default) |
| 2 | `starter` | granted into `character_recipes` when the profession is learned (C.6); PRIVATE |
| 3 | `discover` | found by brewing it (C.2) or read from a note; PRIVATE |
| 4 | `note` | read from a note only; an experiment never finds it (C.2); PRIVATE |

PRIVATE means it never reaches a client that does not know it: the `recipes` cache resource
(`cache_service.cpp load_recipes`) selects `learn_mode = 1` only, and private rows reach their owner only in
`known_recipes`. The world loader drops and logs (as built; only a bad `learn_recipe` note refuses the boot) an alchemy recipe (`station_type` 2) that has `learn_mode` 1,
0 or more than `brew_slot_count_max` inputs, anything but exactly one output line, or an input TYPE SET equal to
another alchemy recipe's (so a type set names at most one recipe, which C.2 and C.3 rely on), and a
`gameobject_stations` row of station_type 2 (no gameobject is a bowl). It refuses a `learn_recipe` effect naming a
`learn_mode` 1 recipe.

### B.3 `character_recipes` (new, hb_player): one row per private recipe a character knows

Modelled on `character_professions`:

| column | type / rule |
|---|---|
| `character_id` | int key, FK `characters(id)` CASCADE |
| `recipe_id` | int key, `references_in("recipe_id", "world", "recipes", "id", CASCADE)`; `idx_character_recipes_recipe_id` (second in the key) |
| `learned_at` | int, Unix seconds (bookkeeping) |

Written and deleted only through `hb::shared::db::database` field maps in the world server's player write units; never
raw SQL. hb_player is built from its model, so this needs no hb_player migration file, but it changes the `hb_schema`
hash, so both servers are rebuilt together (the `0x0105` / `0x0106` check).

### B.4 `item_effects`: four new kinds and two named columns

| kind | name | trigger | parameter | rule |
|---|---|---|---|---|
| 23 | `rejuvenate` | on_item_use (1) | `value_min = value_max` = percent, 1..100 | restores that percent of max HP AND of max MP at once (C.7) |
| 24 | `remove_status` | on_item_use | `status_effect_id` (new column) | removes that status from the user (C.7) |
| 25 | `learn_recipe` | on_item_use | `recipe_id` (new column) | records the recipe (C.5) |
| 26 | `opens_alchemy` | on_item_use | none (value 0, 0) | opens the alchemy dialog; never consumed, arms no cooldown (C.1) |

- New named columns in the "Named parameters" group, after `lifetime_seconds`: `status_effect_id` (int NULL, `>= 1`,
  FK `status_effects(id)` NO ACTION, `idx_item_effects_status_effect_id`) and `recipe_id` (int NULL, `>= 1`, FK
  `recipes(id)` NO ACTION, `idx_item_effects_recipe_id`).
- Checks: `(status_effect_id IS NOT NULL) = (kind = 24)`, `(recipe_id IS NOT NULL) = (kind = 25)`,
  `kind <> 23 OR (value_min = value_max AND value_min BETWEEN 1 AND 100)`. The kind range widens to 26 with the old
  range (to 22) retired, and `ck_item_effects_value_range_by_parameter` is re-stated naming the two new columns (sql
  picks the retire-and-replace mechanics).
- **Wards and invisibility need NO new kind.** Kind 10 `cast_on_self` (verified in `cast_from_item`,
  `world_runtime_casting.cpp:915`) casts `spell_id` on the user through `resolve_spell_cast`, at the spell's own
  outcomes (strength and duration, so a retune follows), free of mana and wind-up. It skips the stat gate (AMP's 56 INT
  does not apply to the potion), and it keeps the `blocks_cast` status refusal and the zone `magic_forbidden` refusal.
  It does NOT run the one-ward gate today (C.7 fixes that).
- **Freeze is the `chilled` status** (status_effects id 1, `speed_scale_pct` 2/3, exclusive group 0), applied for
  2000 ms by the outcomes of blizzard, chill_wind, ice_strike, mass_chill_wind, mass_ice_strike and outcome set 45
  (measured on DEV). There is no separate frozen status. Unfreeze is `remove_status` with `status_effect_id` 1.

### B.5 Rows in migration `0184_alchemy.sql` (world data, `-- release: 0.4.5-alpha` unless the PM says otherwise)

| what | row |
|---|---|
| profession | `(6, 'alchemy', kind 1, skill_max 400, top_step_cost 2500, learn_cost_gold 1000)`, herbalism's numbers |
| trainer | `npc_offerings (4114, creature 54 'gandalf', kind 9, profession_id 6, sort_order 3)`. Gandalf runs the Wizard Tower (talk, spell shop, goods) |
| shop | `shop_items (373, shop 3 gandalf_wizard_goods, item 267 alchemy_bowl, sort_order 6)` |
| items 267-286 | D.1 |
| item_effects 79-98 | D.2 |
| recipes 18-36, recipe_inputs, recipe_outputs | D.3; all `profession_id 6`, `station_type 2`, `cook_ms 3000`, `skill_gain_percent 100` |
| herbs re-rank (plan sect. 5) | `required_skill`: bloodpoppy (3) 50 -> 100, redcurrant_bush (15) 50 -> 100, blueberry_bush (14) 50 -> 100, nightshade (7) 175 -> 250. Their items' `value` follows the herbalism rank price (5/10/20/40/80/160): 198, 209, 210: 10 -> 20; 202: 40 -> 80 |
| `herbs.min_map_tier` | B.6, every herb |
| `maps.difficulty_tier`, `maps.herb_regrow_players` | B.6 |
| localization | `profession.alchemy.name` "Alchemy", `profession.alchemy.description` "Brew potions from herbs and creature parts in an alchemy bowl."; `item.<item_name>.name` / `.description` x20 (D.1). Server content, through the cache, never lang.json |

### B.6 Map tiers, herb tiers and regrowth

`maps`: two new columns.
- `difficulty_tier`: int default 0, `BETWEEN 0 AND map_difficulty_tier_max`, in a new "Difficulty" place directly after
  `max_level` (before the rock spawner group). Comment `// HB-0834: the map's difficulty (game::map_difficulty_tier);
  0 = unrated. Computed by a script from threat and density, then hand-edited (alchemy.md sect. 6).`
- `herb_regrow_players`: int default 0, `BETWEEN 0 AND herb_regrow_players_max`, directly after `herb_density` in the
  herb spawner group. Comment `// HB-0834: 0 = herbs regrow on the clock; N = regrowth runs at min(players, N) / N of
  the clock, and stops on an empty map (alchemy_contracts.md C.9).`

`herbs`: one new column, `min_map_tier`: int default 1, `BETWEEN 1 AND map_difficulty_tier_max`, in the "Population"
group after `spawn_weight`. Comment `// HB-0834: the easiest map tier this herb grows on (C.8).`

**Map tiers** (plan sect. 6 with the settled overrides; every map not listed is 0, unrated: interiors, barracks, jails,
arenas, shops, warehouses, revival zones, heldeniantemple):

| tier | maps (id) |
|---|---|
| 1 easy | travelerzone (1), afarm (8), aresdencity (10), adungeonlv1 (11), dungeonlv2 (26), efarm (34), elvinecity (35), edungeonlv1 (36), heldenianrampart (56, pinned), rockyhighland (57), eternalfield (58), amiddlewestroad (82), amiddleeastroad (83), emiddlewestroad (84), emiddleeastroad (85) |
| 2 medium | promiseland (2), agardens (12), egardens (38), deathvalley (59), silentwood (60), middledungeon (65), middlemine (66), middleland (67, override: scores easy, grows medium's set) |
| 3 hard | bloodyisle (14, override: no creatures, grows hard's set), dungeonlv3 (27), dungeonlv4 (28), druncniancity (29), icebound (61), labyrinth (64), tohlv1 (71) |
| 4 very hard | landofcollapse (3), battlefield (19), infernia1 (62), infernia2 (63), procella (68), tohlv2 (72), tohlv3 (73) |

`herb_regrow_players`: bloodyisle (14) = 6; every other map 0.

**Herb tiers** (rank from `required_skill` AFTER the re-rank): rank 1-2 (skill 1, 50) -> 1; rank 3-4 (100, 175) -> 2;
rank 5 (250) -> 3; rank 6 (325) -> 4. So: 1 for starwort, cornflower, lavender, tansy, fiddlehead_fern, oyster_mushroom,
puffball; 2 for bloodpoppy, redcurrant_bush, blueberry_bush, wild_grapevine, elder_bush, snowberry_bush, porcini,
chanterelle, bloodroot, goldenseal, sloe_bush, sea_buckthorn, morel; 3 for monkshood, fly_agaric, nightshade; 4 for
mandrake, ginseng, amethyst_deceiver, glowcap.

The loader warns once and grows nothing on a map with `herb_density > 0` and `difficulty_tier` 0 (no such map after
0184). A row check `herb_density = 0 OR difficulty_tier >= 1` is sql's call: only if Schemata applies it after 0184
fills the tiers, since the 19 + 10 herb maps start at 0.

### B.7 New magic values (to the wiki, `hba-documentation`)

| table.column / wire | value -> meaning | defining file |
|---|---|---|
| `professions.id` | 6 -> alchemy | `shared/game/profession.h` |
| `recipes.station_type` | 2 -> alchemy (the bowl item; never on a gameobject) | `shared/game/gameobject.h` |
| `recipes.learn_mode` | 1 with_profession, 2 starter, 3 discover, 4 note (B.2) | `shared/game/profession.h` |
| `item_effects.kind` | 23 rejuvenate, 24 remove_status, 25 learn_recipe, 26 opens_alchemy | `shared/game/item.h` |
| `items.item_sub_type` | 40 -> recipe note | `shared/game/item.h` |
| `maps.difficulty_tier` | 0 unrated, 1 easy, 2 medium, 3 hard, 4 very hard | `shared/game/map_difficulty.h` |
| `maps.herb_regrow_players` | 0 = clock regrowth; N = full speed at N players, none at 0 (C.9) | `schema/models/models.h` |
| `herbs.min_map_tier` | 1-4, the easiest tier it grows on | `shared/game/map_difficulty.h` |
| wire `recipe_learned_how`, `brew_probe_answer`, `brew_state`, `brew_end_reason` | A.2 | `shared/net/protocol.h` |
| wire `notice_code` | 76-79 (A.2) | `shared/net/protocol.h` |

## C. Rules (server)

### C.1 Opening

`handle_use_item` treats `opens_alchemy` like `places_gameobject`: before the generic path. Gates: alive; Alchemy
learned (else notice 55, subject 6). Pass: `alchemy_open(guid)`. Never consumed, no cooldown armed, no statistic. The
server holds NO "dialog open" state: every probe and brew names the bowl and is gated on it (A.4 gate 1), so dropping,
selling or trading the bowl ends the next request. The client closes the dialog when the bowl leaves the bag.

### C.2 The brew match, the roll and the discovery

- **Match:** the slots, sorted by `item_id`, are compared with each alchemy recipe's `recipe_inputs` sorted the same
  way: equal when the item ids AND the qtys are equal. Order never matters. The type-set uniqueness (B.2) means at most
  one recipe can match.
- **Findable:** a matched recipe counts only when the player knows it, or it is `discover` (or `starter`, a state the
  grant never leaves). An unknown `note` recipe is invisible to experiment: its mix answers `brew_no_reaction` and its
  probe answers nothing.
- **An unmatched mix costs nothing:** refused at gate 3 with notice 76; no timer, no consume, no skill.
- **Above skill:** gate 4, notice 77, for a known and an unknown recipe alike, so the refusal names nothing.
- **Count:** a known recipe brews `count` times. An unknown recipe brews once (count forced to 1); after a success it
  is known, and the next Brew may batch.
- **Roll:** the cooking curve, `profession_harvest_chance_percent(skill, required_skill)`: 10% at the requirement,
  100% fifty points above it (100% at once for a 400 recipe at skill 400).
- **Consume on success AND failure:** each brew consumes its inputs x1 in one write unit; a success grants the output
  in the same unit; a failure grants nothing. The brew in hand consumes nothing when it is cancelled.
- **Discovery:** an unknown recipe that succeeds is recorded in the SAME write unit (a `character_recipes` insert), then
  `brew_progress(brewed, id)`, then `known_recipes(discovered, id)`, then the inventory_update. A failure records
  nothing and the recipe stays unknown.
- **Gain:** on brewed AND ruined, `raise_profession(session, 6, profession_gain_hundredths(skill, required_skill) *
  skill_gain_percent / 100)`, as cooking. Statistics: `crafted` per output item on success, `crafts_succeeded` /
  `crafts_failed`, as cooking.
- **Timer:** `recipes.cook_ms` (3000 for every alchemy row, so `brew_ms` on the wire tells nothing about an unknown
  recipe).

### C.3 The hint probe

- The answer looks at TYPES only: the recipe whose input type set equals the probe's set. Then `known` (with its id)
  when the player knows it, `maybe` when it is unknown and `discover`, otherwise `nothing`. An empty set, an unmatched
  set or an unknown `note` recipe answer `nothing`. Skill is not looked at (an above-skill recipe still answers
  `maybe`; its brew then refuses 77).
- Gates: alive, gate 1 (bowl) and gate 2 (learned); failing either drops the probe. Every probed item id must be held in
  the bag (at least one unit), else the answer is `nothing`. This keeps the oracle to what the player owns.
- Rate: at most one answer per `brew_probe_interval_ms` (250) per session. A probe that arrives early replaces any
  waiting one and is answered when the interval ends (latest wins). The answer echoes the probe's `seq`.
- The client probes when the slot contents change (and may probe the would-be set while dragging), debounced; it shows
  "Matches: <recipe>" itself when the slots equal a known recipe's lines exactly, the hint on `maybe`, and nothing on
  `nothing`.

### C.4 Interrupts

There is no movement lock: a step ends the brew. Every site that calls `interrupt_gathering` (herbalism contract A.5:
move, attack, cast, being hit, death, warp, disconnect, map change, equip and unequip, an object / NPC / ground-item
click) also calls one `interrupt_brewing(session)`, which answers `brew_progress(cancelled, interrupted)` with notice
79. `brew_cancel_request` answers `cancelled / none` with no notice. A brew start interrupts the other jobs (A.4).

### C.5 Recipe notes

A note is an item whose on_item_use effect is `learn_recipe`. Reading goes through `handle_use_item` and
`apply_item_effect`; returning false spends nothing (the HB-0524 rule). Gates, in order: the recipe's profession learned
(else 55, subject = that profession id); the recipe not known (else 78, the note kept). Skill is NOT required: a note
can teach a recipe above the reader's skill, and the brew then refuses 77 until the skill arrives. Pass: the
`character_recipes` insert and the note's consume in one write unit, then `known_recipes(note, id)`.

### C.6 Starter recipes, unlearning, world entry

- **Learn:** when `handle_profession_learn` succeeds, every `starter` recipe of that profession is inserted into
  `character_recipes` in the same write unit as the learn; then `profession_learn_result`, then
  `known_recipes(starter)`.
- **World entry:** for each learned profession that has private recipes, any missing `starter` rows are inserted (so a
  starter added later reaches existing alchemists), then `known_recipes(sync)` follows `profession_skills`.
- **Unlearn (amended by G, F.10):** the book is KEPT; nothing is deleted and no `known_recipes` is sent. A running
  brew is interrupted. The client hides the book while `profession_skills` lacks Alchemy.
- `known_recipes` carries `unknown_required_skills` (every private recipe of the profession not known, notes included)
  and `reagent_item_ids` (the union of the profession's recipe inputs, the dialog's drag-glow set).

### C.7 Potion effects

- **rejuvenate:** `hp = max_hp * value_min / 100`, `mp = max_mp * value_min / 100` (integer, floor), through the one
  health path (`apply_health_delta`) and the restore path; a drink at full still spends the potion, as the heal does.
- **remove_status:** `m_script_bridge.clear_status_effect(id, <that status's internal_name>)`, the cure-poison path. A
  drink with the status absent still spends the potion, as cure poison does. `cure_poison` (9) stays as it is.
- **Wards (kind 10):** `cast_from_item` gains the one-ward gate (`exclusive_ward_blocked`) before it resolves, answering
  `already_protected` (19) and spending nothing. Today it skips the gate, so a ward potion drunk under another ward
  (defense shield, greater defense shield, magic protection, arrow protection and AMP share exclusive group 1) would be
  spent for nothing. The same status again refreshes it (reapply_policy 1, as a cast does).
- The per-KIND cooldown slot is shared: every kind-10 item (recall scroll, cooldown 1000 ms, and the ward potions)
  gates on the same slot. Each new potion row's `cooldown_ms` is 100, as the potions today.

### C.8 The herb spawner's tier filter

When a map's spawner is built, its `kinds` keep only the herbs with `min_map_tier <= maps.difficulty_tier`. The group
pools, caps and the terrain rules (herbalism contract C) are unchanged; a group whose herbs are all filtered out places
nothing.

### C.9 Player-scaled regrowth

- Each waiting slot holds `remaining_seconds` (the same uniform 900-1800 draw, and the area retry's 60 s) in place of an
  absolute due time. Each spawner tick subtracts `dt * rate`, where `dt` is the time since the last tick and
  `rate = N == 0 ? 1 : min(P, N) / N`, with `N = maps.herb_regrow_players` and `P` the entered sessions on the map at
  the tick. A slot is due at `remaining_seconds <= 0`.
- P counts every entered session on the map: alive or dead, invisible, GM and testing agents alike ("they are on the
  map").
- An empty Bloody Isle (N 6) regrows nothing; 3 players regrow at half speed; 6 or more at the normal 15-30 min.
- The boot fill and the top-up of a group left short at fill are NOT regrowth and stay unscaled.

## D. Id allocation (measured free 2026-11-02)

- **Items:** 267-286 (DEV max 266; 0183 is the last staged world data migration). **Item effects:** 79-98 (max 78).
  **Recipes:** 18-36 (max 17). **Profession:** 6 (max 5). **npc_offerings:** 4114 (max 4113). **shop_items:** 373
  (max 372). **Migration:** `stage/server/db/world/data/0184_alchemy.sql` (last 0183).
- **Item displays:** 457 for the bowl (items.json ends at 456; the gaps 297 and 377-379 are left alone). **Atlas
  frames:** inventory and ground frame 472 (both sheets hold 472 frames, 0-471; `item_atlases_ground.json` read back).
  The bowl's bag frame is 42x45 and its ground frame 21x23 (plan sect. 1), from `working/alchemy_cauldron.png`.
- **Placeholders take no new display** (F.6): the new potions reuse the bottle displays 371 (small) and 372 (big) with
  an item tint, and the notes reuse 31 (the recall scroll's look).
- **Client lang.json keys** (new). The dialog's own strings (title, Brew, Clear, the count, "Matches: {0}", "Something
  stirs in the brew", "Brewed {0}", the book's "?") are the client's to name in the same change (`alchemy.*`):

| key | text | shown on |
|---|---|---|
| `world.notice.brew_no_reaction` | Nothing comes of this mix. | notice 76 |
| `world.notice.brew_beyond_skill` | This brew is beyond your skill. | notice 77 |
| `world.notice.recipe_already_known` | You already know this recipe. | notice 78 |
| `world.notice.brew_interrupted` | You stopped brewing. | notice 79 |
| `feed.brew_ruined` | The brew was ruined. | `ruined` |
| `feed.recipe_discovered` | You discovered the recipe for {0}. | `known_recipes` discovered ({0} the output's cached item name) |
| `feed.recipe_learned` | You learned the recipe for {0}. | `known_recipes` note |
| the four item-effect tooltip lines for kinds 23-26 | the client's wording, keyed by `item_effect_key` | item tooltip |

### D.1 Items (`profession_id` NULL unless stated; every other column as the item named in "like")

| id | item_name | like | type / sub / material | stack | effect_id1 | display, color_id | value |
|---|---|---|---|---|---|---|---|
| 267 | alchemy_bowl | cooking_kit (156) | 8 / 0 / 1 | 1 | 91 | 457, 0; `profession_id` 6 | 100 |
| 268 | greater_health_potion | big_health_potion (42) | 3 / 3 / 3 | 50 | 81 | 372, 3 | 150 |
| 269 | greater_mana_potion | 42 | 3 / 3 / 3 | 50 | 82 | 372, 1 | 150 |
| 270 | greater_stamina_potion | 42 | 3 / 3 / 3 | 50 | 83 | 372, 2 | 150 |
| 271 | small_rejuvenation_potion | small_health_potion (41) | 3 / 3 / 3 | 50 | 79 | 371, 30 | 400 |
| 272 | big_rejuvenation_potion | 42 | 3 / 3 / 3 | 50 | 80 | 372, 30 | 1000 |
| 273 | defense_potion | 41 | 3 / 3 / 3 | 50 | 84 | 371, 27 | 60 |
| 274 | magic_protection_potion | 41 | 3 / 3 / 3 | 50 | 85 | 371, 22 | 120 |
| 275 | greater_defense_potion | 42 | 3 / 3 / 3 | 50 | 86 | 372, 23 | 250 |
| 276 | berserk_potion | 41 | 3 / 3 / 3 | 50 | 87 | 371, 35 | 250 |
| 277 | invisibility_potion | 41 | 3 / 3 / 3 | 50 | 88 | 371, 36 | 250 |
| 278 | unfreeze_potion | 41 | 3 / 3 / 3 | 50 | 90 | 371, 28 | 200 |
| 279 | absolute_magic_protection_potion | 42 | 3 / 3 / 3 | 50 | 89 | 372, 24 | 600 |
| 280 | recipe_note_small_rejuvenation_potion | recall_scroll (70) | 3 / 40 / 9 | 10 | 92 | 31, 0 | 300 |
| 281 | recipe_note_big_rejuvenation_potion | 70 | 3 / 40 / 9 | 10 | 93 | 31, 0 | 500 |
| 282 | recipe_note_greater_defense_potion | 70 | 3 / 40 / 9 | 10 | 94 | 31, 0 | 200 |
| 283 | recipe_note_berserk_potion | 70 | 3 / 40 / 9 | 10 | 95 | 31, 0 | 200 |
| 284 | recipe_note_invisibility_potion | 70 | 3 / 40 / 9 | 10 | 96 | 31, 0 | 200 |
| 285 | recipe_note_unfreeze_potion | 70 | 3 / 40 / 9 | 10 | 97 | 31, 0 | 200 |
| 286 | recipe_note_absolute_magic_protection_potion | 70 | 3 / 40 / 9 | 10 | 98 | 31, 0 | 500 |

The tints are existing `appearance_colors` usage-6 rows (blend 1): 1 / 2 / 3 the mana / stamina / health colours, 22
indigo, 23 brown, 24 gold, 27 grey, 28 aqua, 30 violet, 35 dark red, 36 near black. Note names read "Recipe: <potion>".

### D.2 Item effects (`trigger_type` 1 on_item_use, `cooldown_ms` 100 unless stated)

| id | effect_name | kind | parameter |
|---|---|---|---|
| 79 | rejuvenate_15 | 23 | value 15 / 15 |
| 80 | rejuvenate_30 | 23 | value 30 / 30 |
| 81 | greater_heal | 1 | value 100 / 200 |
| 82 | greater_restore_mana | 7 | value 100 / 200 |
| 83 | greater_restore_stamina | 8 | value 100 / 200 |
| 84 | cast_defense_shield | 10 | spell_id 9 |
| 85 | cast_magic_protection | 10 | spell_id 11 |
| 86 | cast_greater_defense_shield | 10 | spell_id 10 |
| 87 | cast_berserk | 10 | spell_id 46 |
| 88 | cast_invisibility | 10 | spell_id 50 |
| 89 | cast_absolute_magic_protection | 10 | spell_id 43 |
| 90 | remove_chilled | 24 | status_effect_id 1 |
| 91 | opens_alchemy | 26 | none; `cooldown_ms` 0 |
| 92-98 | learn_recipe_<potion> (the note order of D.1: 28, 29, 32, 33, 34, 35, 36) | 25 | recipe_id |

### D.3 Recipes (plan sect. 4; output qty 1; `brew_<output item_name>`)

| id | output (item) | skill | learn_mode | inputs (item id x qty) |
|---|---|---|---|---|
| 18 | small_health_potion (41) | 1 | 2 starter | 197 starwort x2, 255 slime jelly x1, 226 snake tongue x1 |
| 19 | small_mana_potion (43) | 1 | 2 starter | 199 cornflower x2, 200 lavender x1, 255 x1, 228 ant feeler x1 |
| 20 | small_stamina_potion (45) | 1 | 2 starter | 203 fiddlehead x2, 201 tansy x1, 255 x1 |
| 21 | cure_poison_potion (47) | 50 | 3 discover | 220 oyster cap x1, 222 puffball x1, 252 scorpion sting x1, 255 x1 |
| 22 | big_health_potion (42) | 100 | 3 | 198 bloodpoppy x2, 210 redcurrants x2, 217 chanterelle x1, 255 x2, 258 troll meat x1 |
| 23 | big_mana_potion (44) | 100 | 3 | 209 blueberries x2, 212 elderberries x1, 200 x2, 255 x2, 232 cyclops meat x1 |
| 24 | big_stamina_potion (46) | 100 | 3 | 208 wild grapes x2, 215 porcini x1, 214 snowberries x1, 255 x2, 224 snake skin x1 |
| 25 | greater_health_potion (268) | 175 | 3 | 204 bloodroot x2, 207 goldenseal x1, 198 x2, 257 troll heart x1, 255 x1 |
| 26 | greater_mana_potion (269) | 175 | 3 | 211 sloe x2, 218 morel x1, 212 x2, 231 cyclops heart x1, 255 x1 |
| 27 | greater_stamina_potion (270) | 175 | 3 | 213 buckthorn x2, 208 x2, 234 helbound heart x1, 255 x1 |
| 28 | small_rejuvenation_potion (271) | 325 | 4 note | 206 ginseng x1, 219 deceiver cap x1, 221 glowcap x1, 205 mandrake x1, 231 x1, 255 x1 |
| 29 | big_rejuvenation_potion (272) | 400 | 4 | 206 x2, 219 x2, 205 x1, 221 x1, 257 x1, 245 ogre heart x1 |
| 30 | defense_potion (273) | 100 | 3 | 217 x1, 240 lump of clay x2, 256 stone golem piece x1, 255 x1 |
| 31 | magic_protection_potion (274) | 175 | 3 | 218 x1, 200 x2, 229 cyclops eye x1, 239 helbound tongue x1, 255 x1 |
| 32 | greater_defense_potion (275) | 250 | 4 | 196 monkshood x1, 207 x1, 256 x2, 247 ogre leather x1, 260 troll claw x1 |
| 33 | berserk_potion (276) | 250 | 4 | 216 fly agaric x1, 204 x1, 238 helbound claw x1, 243 orc teeth x2, 257 x1 |
| 34 | invisibility_potion (277) | 250 | 4 | 202 nightshade x1, 216 x1, 254 skeleton bones x1, 243 x1, 255 x1 |
| 35 | unfreeze_potion (278) | 250 | 4 | 196 x1, 214 x2, 252 x1, 242 orc leather x1, 233 cyclops leather x1 |
| 36 | absolute_magic_protection_potion (279) | 400 | 4 | 221 x2, 196 x1, 205 x1, 229 x2, 255 x1 |

Every input type set is distinct (checked by hand; the loader re-checks, B.2), and every herb's first use matches the
re-rank of plan sect. 5.

## E. Work split and order

| step | agent | builds | needs | reports |
|---|---|---|---|---|
| 0 | server (short) | B.1 shared constants and enums; `protocol.h` A.2 messages, structs and notices 76-79 with serialize / deserialize and their round-trip self-tests; `effect_wire_values` for kinds 24 / 25 | this doc agreed | the header diff; that it compiles |
| P2a | sql | `models.h` `herb_regrow_players_max`; `world_model.cpp`: `recipes.learn_mode`, the `item_effects` kinds, columns and checks, `maps.difficulty_tier` + `herb_regrow_players`, `herbs.min_map_tier`; `player_model.cpp`: `character_recipes`; migration `0184_alchemy.sql` (B.5, B.6, D.1-D.3) | 0 | applied on DEV (the PM boots); row counts per table; the B.7 values in its changelog bullets |
| P2b | client-assets (parallel to P2a) | the bowl's bag (42x45) and ground (21x23) frames 472 and items.json display 457 (sharp downscale, alpha 128, `make_item_art.py` conventions); the cauldron dialog art into the UI archive; the 7 lang.json keys (D) | 0 | read back from disk: frame sizes, display 457, the keys |
| P3 | server | the catalog: `learn_mode`, the B.2 loader rules, the new effect kinds; `cache_service` filters the recipes cache to `learn_mode` 1; C.1-C.9: bowl open, probe with its rate gate, brew job (gates, timer, roll, consume, grant, record, gain), interrupts, note read, starter grant / world-entry top-up / unlearn wipe, `known_recipes`, rejuvenate, remove_status, the ward gate in `cast_from_item`, the herb tier filter and scaled regrowth; self-tests for each; states it requires migration 0184 and the new hb_player model | 0, P2a | self-test counts; the boot log line of the alchemy catalog (recipes, starters, reagents); review |
| P4 | client | `alchemy_open` opens the dialog (plan sect. 2: slots, the 32 px floor, drag glow on `reagent_item_ids`, the recipe book from `known_recipes` with "?" rows, held / needed, hint from `brew_probe_result`, Brew spiral and pot-only shake, the progress bar on `brew_progress`); the probe debounce and seq; `brew_cancel_request` on close; feed lines and notices 76-79; tooltips for kinds 23-26 and "Known" on a note whose recipe is in the book; the dialog's `alchemy.*` lang keys | 0, P2b, with P3 to run | review; screenshots of idle, hint, brew |
| P5 | review, then test | after build + deploy: learn at Gandalf (starters appear), brew each starter, a batch, unmatched (nothing spent), above-skill (77, no name), discover one (hint, ruin, success, book), a note read and a second read refused (78), a ward potion and one refused by a live ward (19), rejuvenation's percent, unfreeze under chill, the herb tier filter on an easy map, Bloody Isle regrowth with 0 and with 1+ players | P3, P4 | evidence per check |

The server and client sides of A land in the same change set. The sql and server sides of B land together, and the
server states that it requires migration 0184.

## F. Judgement calls for the PM

1. **The book travels per player, not in the content cache.** The cache is one blob for every client, so a private
   recipe in it would reach everyone. `known_recipes` therefore carries the known recipes' DEFINITIONS (ids, inputs,
   output, skill), not ids alone; the cache keeps only `learn_mode` 1 (cooking). This departs from the brief's
   "ids only, definitions from the cache". *Needs the PM's OK.*
2. **`known_recipes` is generic** (it has a `profession_id`) and folds the "recipe learned" notice into the snapshot
   (`learned_how`), so 7 ids are used where 8 were possible.
3. **The book's "?" rows carry their skill level** (`unknown_required_skills`), so the book can sort, and nothing
   more. It does reveal that, for example, two 400 recipes exist. *User's call; the alternative is a bare count.*
4. **The drag glow needs a reagent set**, sent in the snapshot. It reveals WHICH items are ingredients, never the
   combinations. The meats (sub_type 7) are ingredients, so a sub_type rule (herb 38 + creature part 39) would miss
   them.
5. **Note-only recipes cannot be discovered**: their mix answers nothing and costs nothing. Without this rule, "note"
   and "discover" would be the same thing. *Needs the user's OK.*
6. **Placeholder art takes no new display.** The new potions reuse displays 371 / 372 with a tint and the notes reuse
   31, because items.json holds one entry per distinct look. This narrows plan sect. 7 P2b ("placeholder displays for
   new potions") to the bowl alone. A real display is added when real art lands.
7. **Trainer and shop:** Gandalf teaches Alchemy (the 4th button in the Wizard Tower) and sells the bowl at 100 gold.
   Marta already has 5 buttons. *Needs the user's OK.*
8. **An unknown recipe brews once per Brew**, so a failed discovery cannot burn a whole batch.
9. **A note needs the profession, not the skill**, and the brew refuses with 77 until the skill arrives.
10. **Unlearning Alchemy forgets every recipe**, starters and discoveries alike, matching "its skill is lost".
    Relearning grants the starters again. *Needs the user's OK: it is harsh on discoveries.*
11. **The roll is the cooking curve** (10% at the requirement, 100% fifty points above), so a fresh discovery ruins its
    ingredients 9 times in 10. *Balance knob for the user; a higher floor is a one-constant change.*
12. **One brew time (3000 ms) for every alchemy recipe**, so `brew_ms` cannot tell recipes apart.
13. **Station type 2 `alchemy`** marks alchemy recipes in place of a nullable `station_type`; no gameobject may carry it.
14. **New kinds:** `rejuvenate` (23); `remove_status` (24) over a single-purpose "cure chill" (it gains a named
    `status_effect_id` column, and cure_poison stays as it is); `learn_recipe` (25); `opens_alchemy` (26). Kind 10
    covers every ward and invisibility. The note's `recipe_id` is on the wire (it reveals nothing without the
    definition, and lets the tooltip say "Known").
15. **The ward potion fix:** `cast_from_item` gains the one-ward gate, so a potion is refused, not wasted, under a live
    ward. This also covers any future kind-10 ward item.
16. **Map tiers live in ONE `difficulty_tier` column with the overrides written in** (middleland 2, bloodyisle 3,
    heldenianrampart 1). There is no separate "herb tier" column. 0 = unrated for every map with no herbs and no tier
    in the plan.
17. **Regrowth counts every entered session** (dead, invisible, GM and agents), and the boot fill is unscaled, so a
    server restart refills Bloody Isle.
18. **The probe oracle is bounded by held items and 4 answers a second.** A scripted client could still enumerate
    small type sets of what it holds; there is no further guard in this build.
19. **Re-rank prices:** the four re-ranked herbs take their new rank's price (10 -> 20, 40 -> 80).
20. **Prices, tints and note values in D.1 are provisional**; so are the greater potions' 100-200 (plan sect. 4 asks
    for a stat-curve check before authoring).

### Discrepancies found while measuring (for the PM)

- **Invisibility does not last 60 s.** Its outcome's `duration_ms` is 0, which means indefinite (user, 2026-09-08:
  "doesn't expire"); it ends when the player takes damage, casts or attacks. Plan sect. 4 says "each of these spells
  lasts 60 s". Under the settled "existing magic duration" rule, the potion is indefinite too.
- **The plan names the button twice:** sect. 2 lists "Mix (primary) and Clear", and the brew bullet says "the button is
  named Brew" (the user's quote). This contract uses Brew.
- **The wards are one exclusive group** (defense shield, greater defense shield, magic protection, arrow protection,
  AMP: group 1, the arrival loses). A Defense potion therefore cannot join a live Magic Protection. Plan sect. 4
  ("neither stacks with nor replaces a stronger cast of the same family") reads as if physical and magic wards were
  separate families.
- **Unfreeze counters a 2-second status.** Chilled lasts 2000 ms from every source measured, so a 250-skill potion
  removes at most 2 s of slow.
- **A vial would break the 6-type cap.** Small and big rejuvenation already use all six types, so a later "every
  recipe needs a vial" rule (plan sect. 3, open) does not fit them.

## G. Rulings on section F (2026-11-02, binding)

- F.1, F.2, F.3, F.4, F.5, F.8, F.9, F.12-F.20: accepted by the PM as written.
- **F.6 overridden (user):** every new potion and the recipe note get their OWN display on the general placeholder frame 465 ("Checkered placeholder for now"), so real art later only repoints a display. The user wants a list of the art needed, checked against art already in items.hba: working/analysis/alchemy/unused_item_art.png.
- **F.7 overridden (user):** Marta teaches Alchemy and sells the bowl, like herbalism. Her dialog gains a 6th button; the client fits it with the kit's button rows (no hand-drawn layout).
- **F.10 overridden (user):** unlearning Alchemy KEEPS the recipe book. Relearning restores it (starters already known are not duplicated).
- **F.11 overridden (user, "Easier at the start"):** brew success is 50% at the recipe's required skill, rising linearly to 95% at required + 100, capped at 95%. Named constants.
- **Wards:** potions follow the spells exactly (user: "Existing magic duration"), so the one exclusive ward group and invisibility's no-expiry both apply to the potions as they do to the casts.
- **Unfreeze** stays as written (removes chilled); its value against a 2 s status is reported to the user, not changed here.
- **Display allocation under the F.6 override (replaces D.1's display column for these rows):** items 268-279 take displays 458-469 in item order (268 -> 458 ... 279 -> 469), color_id 0; the seven notes 280-286 share ONE display 470 (one look), color_id 0. Every one of 458-470 points ground and inventory at placeholder frame 465, both sexes, named after its item (notes: `recipe_note`). The bowl stays 457 on its own new frame (472).
- **Super potion (user, 2026-11-02, supersedes the display allocation line above):** display 269 (the unused 1999 super red orb) is recoloured pink with a tint mask, following 371/372, and named `super_potion`; displays 270 and 271 are removed. Items 268-270 (greater health / mana / stamina) use display 269 with D.1's color_id (3 / 1 / 2). The rest renumber without gaps: 271 small_rejuvenation 458, 272 big_rejuvenation 459, 273 defense 460, 274 magic_protection 461, 275 greater_defense 462, 276 berserk 463, 277 invisibility 464, 278 unfreeze 465, 279 absolute_magic_protection 466; notes 280-286 share 467; all on placeholder frame 465, color_id 0. Bowl 457.
- **Potion art (user, 2026-11-02, supersedes BOTH display lines above except the bowl and 269):** only display 457 (bowl) is new; 458-467 are NOT created. Small / big rejuvenation reuse 371 / 372 with a violet colour id. Berserk, invisibility, defense, greater defense, magic protection, AMP and unfreeze reuse display 231 (red bottle) with a new tint mask, each with its own colour id (D.1's ids). Recipe notes reuse display 31. Greater potions use 269 (recoloured pink + mask) with 3 / 1 / 2; 270 / 271 removed.
- **231 base (user):** recoloured to the pink base like 269 / 371 / 372 before its mask is made. Ward / berserk / invisibility / unfreeze colours: D.1's colour ids as proposed (user).
- **Berserk potion colour (user):** orange, matching the Berserk spell's colouring (not D.1's red 35); the art agent reports the matching colour id.
- **Berserk orange (PM, from the user's rule):** no palette row is orange, so 0184 adds a new `appearance_colors` row (usage as the potion tints, RGB 255,132,38 = the Berserk overlay) and the berserk potion uses it. P2b art is done: bowl frame 472 / display 457; 269 = super_potion (frame 188 pink + mask); 231 (frame 184) pink + mask; 270 / 271 removed (frames 189 / 190 now unreferenced); cauldron art `sprites/ui_widgets/03` frame 0 (`alchemy_cauldron`); 7 lang keys. Preview: working/analysis/alchemy/super_potion_tints_4x.png.
- **Brew gate order (PM, from the P3a review):** the held check (52) runs BEFORE the recipe match, so a client naming items it does not hold learns nothing about recipes (keeps F.18's bound).
