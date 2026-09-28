#pragma once

#include "shared/db/database.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace hb::server
{

	// A creature gameplay TEMPLATE (world.db creatures), addressed by its own id. display_id is the
	// entity_registry art handle (never the PK), so several templates may reuse one art. Stat ranges are
	// rolled per spawned INSTANCE (hp/mp/defense), per ATTACK (damage/crit) or at death (experience); the
	// world server reads these at boot and the live population (world_runtime) is built from them.
	struct creature_template
	{
		int id = 0;
		std::uint16_t display_id = 0;
		std::string internal_name; // lowercase snake_case (slime, stone_golem); localization key creature.<name>.name
		int hp_min = 0, hp_max = 0;
		int mp_min = 0, mp_max = 0;
		int damage_min = 0, damage_max = 0;
		int defense_min = 0, defense_max = 0;
		double base_crit_chance = 0.0;
		double base_crit_damage = 1.0;
		int experience_min = 0, experience_max = 0;
		int gold_min = 0, gold_max = 0;
		int sight_range = 6;
		int attack_range = 1; // tiles within which it can hit a target (1 = melee/adjacent, more = reach/ranged)
		int chase_distance = 12;
		int wander_distance = 5;
		bool is_aggressive = false;
		int faction = 1;            // 1 neutral, 2 enemy, 3 Aresden, 4 Elvine (town guards)
		bool invulnerable = false;  // shop/quest keepers: targetable for interaction, never damaged
		bool interactable = false;  // clickable NPC: a click opens the dialogue interaction, never a swing
		int move_delay_ms = 500;
		int attack_delay_ms = 1000;
		int regen_time = 5000;
		double regen_percent = 0.01;
		int regen_tick = 1000;
	};

	// Where a creature spawns (world.db creature_spawns): a home anchor (point_x/y, for leashing) plus a
	// spawn/roam rectangle, a population cap and a respawn delay. map_id is resolved to the map's
	// internal_name at load (live instances reference the map by name, since SQLite cannot FK across files).
	struct creature_spawn_def
	{
		int id = 0;
		int creature_id = 0;         // the creature for a SIMPLE spawn (and the fallback for a multi spawn)
		bool multi_creature = false; // true -> each instance's creature is rolled from the weighted members
		std::string map_name;
		int point_x = 0, point_y = 0;
		int range_x = 0, range_y = 0;
		int range_width = 0, range_height = 0;
		int spawn_limit = 1;
		int respawn_delay_ms = 5000;
		int facing = -1; // fixed spawn facing 0-7 (4 = south); -1 = random per instance (monster default)
	};

	// One weighted candidate in a multi spawner's pool (world.db creature_spawn_members).
	struct spawn_member
	{
		int creature_id = 0;
		int weight = 1;
	};

	// Loads the creature templates and their map spawns from world.db (the static authoring layer) and
	// answers template lookups. The live, rolled population lives in world_runtime; this is the read-only
	// definition layer - the creature analog of map_service. (Live-instance persistence to gamedata.db is
	// driven by world_runtime, which owns the population.)
	class creature_service
	{
	public:
		// Loads all creatures and active creature_spawns from world.db. Spawns whose creature_id has no
		// template, or whose map_id is unknown, are skipped (logged). Returns false only on a hard failure.
		[[nodiscard]] bool load(hb::shared::db::database& world);

		[[nodiscard]] const creature_template* template_of(int creature_id) const;
		[[nodiscard]] const std::vector<creature_spawn_def>& spawns() const { return m_spawns; }

		// The weighted creature pool for a multi spawner (empty for a simple spawner or an unknown id).
		[[nodiscard]] const std::vector<spawn_member>& members(int spawn_id) const;

		[[nodiscard]] std::size_t template_count() const { return m_templates.size(); }

	private:
		std::unordered_map<int, creature_template> m_templates; // by creatures.id
		std::vector<creature_spawn_def> m_spawns;               // active spawns, map resolved to a name
		std::unordered_map<int, std::vector<spawn_member>> m_members; // multi-spawn pools, by spawn id
	};

} // namespace hb::server
