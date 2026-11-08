#pragma once

#include "drop_lists.h"
#include "service_util.h"

#include "shared/db/database.h"
#include "shared/util/claude_testing.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace hb::server
{

	// The ceiling on every non-player creature living on a map that has no map_creature_limits row (HB-0416): the
	// user's "about 1k max" per map.
	inline constexpr int default_map_creature_limit = 1000;

	class map_service;

	// HB-0582: where the DEV-only test spawns file lives, or nullopt for none. Only app.cpp sets it, and only on a DEV
	// build; TEST, PROD and the demo (which never passes one) load no test spawns.
	using test_spawns_file = std::optional<std::filesystem::path>;
	// Its place under the server's assets_dir (deployed from stage/server/dev).
	inline constexpr std::string_view test_spawns_directory = "dev";
	inline constexpr std::string_view test_spawns_file_name = "test_spawns.json";

	// A creature gameplay template (hb_world creatures). display_id is the entity_registry art handle
	// (never the PK), so several templates may reuse one art; stats are rolled per spawned instance.
	struct creature_template
	{
		int id = 0;
		std::uint16_t display_id = 0;
		std::string internal_name; // lowercase snake_case (slime, stone_golem); localization key creature.<name>.name
		int hp_min = 0;
		int hp_max = 0;
		int mp_min = 0;
		int mp_max = 0;
		int damage_min = 0;
		int damage_max = 0;
		int hit_ratio = 0;    // HB-0770: against the target's dodge
		int dodge_min = 0;    // HB-0770: the per-instance dodge range (once defense_min / defense_max)
		int dodge_max = 0;
		int flat_defense = 0; // HB-0770: creatures.defense, the flat cut of every blow it takes
		int experience_min = 0;
		int experience_max = 0;
		// HB-0875 drops: the lists a kill rolls (0 = NULL, none), passes uniform in drop_passes_min..max, and per
		// pass a gold roll at gold_drop_chance (ten-thousandths) for gold_drop_min..max. drops_nothing = never drops.
		std::int64_t primary_drop_list_id = 0;
		std::int64_t secondary_drop_list_id = 0;
		int drop_passes_min = 1;
		int drop_passes_max = 1;
		int gold_drop_chance = 0;
		int gold_drop_min = 0;
		int gold_drop_max = 0;
		bool drops_nothing = false;
		int sight_range = 6;
		int attack_range = 1; // tiles within which it can hit a target (1 = melee/adjacent, more = reach/ranged)
		// chase_distance is the leash in tiles: how far it follows from the point of contact, the tile it stood on
		// as it took its target (user, 2026-10-01, HB-0272). -1 is no leash: once aggroed it follows anywhere on
		// its map (HB-0271). Anything below -1 is a data fault (creature_service::load).
		static constexpr int chase_unlimited = -1;
		static constexpr int default_chase_distance = 12; // the column's default, and what a faulty value falls back to
		int chase_distance = default_chase_distance;
		int wander_distance = 5;
		bool is_aggressive = false;
		int faction = 1;            // 1 neutral, 2 enemy, 3 Aresden, 4 Elvine (town guards)
		bool invulnerable = false;  // shop/quest keepers: targetable for interaction, never damaged
		bool interactable = false;  // clickable NPC: a click opens the dialogue interaction, never a swing
		int move_delay_ms = 500;
		int attack_delay_ms = 1000;
		// HB-0394: one walk step (one tile), 1999's MOVE frame time x 8 frames; 0 = the shared default walk.
		int walk_ms = 0;
		int regen_time = 5000;
		double regen_percent = 0.01;
		int regen_tick = 1000;
		// HB-0395: the chance (0-100) a fresh spawn of this type rolls for an entity modifier; 0 = never modified.
		int modifier_chance_percent = 0;
	};

	// Where a creature spawns (hb_world creature_spawns): a home anchor, a spawn/roam rectangle, a
	// population cap and a respawn delay. map_id is checked against hb_world's maps at load.
	struct creature_spawn_def
	{
		int id = 0;
		int creature_id = 0;     // the one creature this spawn rolls
		std::int64_t map_id = 0; // hb_world maps.id
		int point_x = 0;
		int point_y = 0;
		int range_x = 0;
		int range_y = 0;
		int range_width = 0;
		int range_height = 0;
		int spawn_limit = 1;
		int respawn_delay_ms = 5000;
		static constexpr int spawn_facing_random = -1; // facing: a random facing per instance
		int facing = spawn_facing_random; // fixed spawn facing 0-7 (4 = south), or random (monster default)
		// HB-0582: a DEV test spawn from the test spawns file (a negative id, its entry order); never persisted.
		bool from_test_file = false;
		// HB-0582: the test file's wander radius in place of the template's wander_distance; nullopt = the template's.
		std::optional<int> wander_radius;
	};

	// One creature a map's random spawn rolls by weight, leading followers_min..followers_max of its own kind
	// (hb_world map_random_spawn_members, HB-0391).
	struct random_spawn_member
	{
		int creature_id = 0;
		int weight = 1;
		int followers_min = 0;
		int followers_max = 0;
	};

	// A map's random spawns (hb_world map_random_spawn_rules, HB-0391): its members appear anywhere walkable on the
	// map, at most spawn_limit living at once (followers included), never nearer a player than
	// min_player_distance_tiles. Not persisted: a boot refills them.
	struct random_spawn_rule
	{
		std::int64_t map_id = 0;
		int spawn_limit = 1;
		int respawn_delay_ms = 2000;
		int min_player_distance_tiles = 7;
		std::vector<random_spawn_member> members; // never empty once loaded
	};

	// Loads creature templates and their map spawns from hb_world and answers template lookups; the read-only
	// definition layer, the creature analog of map_service. The live population lives in world_runtime.
	class creature_service
	{
	public:
		// Loads all creatures and active creature_spawns from hb_world. Spawns whose creature_id has no
		// template, or whose map_id is unknown, are skipped (logged). Returns false only on a hard failure.
		// HB-0582: with a test spawns file (DEV only), its entries are added after the rows; a bad entry is warned
		// about once and skipped, never a fault, so it can neither stop a boot nor refuse a reload.
		[[nodiscard]] bool load(hb::shared::db::database& world, const test_spawns_file& test_spawns = {});
		// Drops each test spawn whose anchor is off its map or blocked, one warning each; the maps are the booted ones.
		void screen_test_spawns(const map_service& maps);
		// The test spawns file's text, or nullopt: no file given, not a DEV build, or unreadable. Hashed by the reload.
		[[nodiscard]] static std::optional<std::string> test_spawns_text(const test_spawns_file& test_spawns);

		[[nodiscard]] const creature_template* template_of(int creature_id) const;
		[[nodiscard]] const std::vector<creature_spawn_def>& spawns() const { return m_spawns; }

		// Every map's random spawn rule, each with at least one member.
		[[nodiscard]] const std::vector<random_spawn_rule>& random_spawns() const { return m_random_spawns; }
#ifdef DEF_CLAUDE_TESTING
		// Test seam: puts a rule in place of the map's own, or adds it.
		void self_test_define_random_spawn(random_spawn_rule rule);
#endif

		// A map's hard ceiling over every non-player creature on it (hb_world map_creature_limits, HB-0416): its row,
		// or default_map_creature_limit when it has none.
		[[nodiscard]] int creature_limit_of(std::int64_t map_id) const;
#ifdef DEF_CLAUDE_TESTING
		// Test seam: puts a ceiling in place of the map's own, or adds it.
		void self_test_define_map_limit(std::int64_t map_id, int limit);
#endif

		// HB-0862: whether the creature template belongs to the category (hb_world creature_category_members); a player
		// is never in one.
		[[nodiscard]] bool in_category(int creature_id, int category_id) const;
		[[nodiscard]] bool category_exists(int category_id) const { return m_category_ids.contains(category_id); }
#ifdef DEF_CLAUDE_TESTING
		// Test seam: adds the category and makes the template a member.
		void self_test_define_category_member(int category_id, int creature_id);
#endif

		// HB-0875: the drop lists the templates name (hb_world drop_lists), reloaded with the creatures group.
		[[nodiscard]] const drop_list_catalog& drop_lists() const { return m_drop_lists; }
#ifdef DEF_CLAUDE_TESTING
		// Test seams: puts a template, or a drop list, in place of the catalog's own, or adds it.
		void self_test_define_template(creature_template tmpl);
		void self_test_define_drop_list(std::int64_t drop_list_id, std::vector<drop_list_entry> entries);
#endif

		[[nodiscard]] std::size_t template_count() const { return m_templates.size(); }
		// Every template by id, in no order: the script filter steps walk it (HB-0395).
		[[nodiscard]] const std::unordered_map<int, creature_template>& templates() const { return m_templates; }

		// What the last load dropped or repaired, and whether a read failed (HB-0253: a live reload is judged by it).
		[[nodiscard]] const load_report& report() const { return m_report; }

	private:
		// The map_random_spawn_rules and their members; a rule with no usable member is dropped (a fault).
		void load_random_spawns(hb::shared::db::database& world, const std::unordered_set<std::int64_t>& known_map_ids);
		// The map_creature_limits rows; a row on an unknown map or below 1 is dropped (a fault).
		void load_map_limits(hb::shared::db::database& world, const std::unordered_set<std::int64_t>& known_map_ids);
		// HB-0862: creature_categories and creature_category_members; a member of an unknown template is a fault.
		void load_categories(hb::shared::db::database& world);
		// A (category, creature) pair as one key for the membership set.
		[[nodiscard]] static std::uint64_t category_member_key(int category_id, int creature_id);
#ifdef DEF_CLAUDE_TESTING
		// The test spawns file's entries, each named by creature and map internal_name.
		void load_test_spawns(const std::filesystem::path& file, const std::string& text,
		                      const std::unordered_map<std::string, std::int64_t>& map_ids_by_name);
#endif

		std::unordered_map<int, creature_template> m_templates; // by creatures.id
		std::vector<creature_spawn_def> m_spawns;               // active spawns, map resolved to a name
		std::vector<random_spawn_rule> m_random_spawns;
		std::unordered_map<std::int64_t, int> m_map_limits; // maps.id -> creature_limit; absent = the default
		std::unordered_set<int> m_category_ids;             // creature_categories.id (HB-0862)
		std::unordered_set<std::uint64_t> m_category_members; // category_member_key(category, creature)
		drop_list_catalog m_drop_lists;                       // HB-0875
		load_report m_report;
	};

} // namespace hb::server
