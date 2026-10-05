#include "world_runtime.h"

#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// The world runtime's creature spawning: boot spawns, templates, regeneration, respawn and the roster.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace units = hb::shared::units;

	void world_runtime::reap_dead_creatures(double now)
	{
		// A timed cleanup on its own clock, whoever is awake: finished corpses, and summons past their lifetime
		// (an expiry is not a kill - no experience, no loot - so it shares only the retirement).
		m_reap_ids.clear();
		for (const std::uint32_t id : m_activity.corpses())
		{
			const npc* corpse = find_npc(id);
			if (corpse != nullptr && now - corpse->dead_since >= m_combat.corpse_linger_seconds)
			{
				m_reap_ids.push_back(id);
			}
		}
		for (const std::uint32_t id : m_activity.summons())
		{
			const npc* summon = find_npc(id);
			if (summon != nullptr && !summon->dead && summon->expires_at_seconds > 0.0 &&
			    now >= summon->expires_at_seconds)
			{
				log::debug("summon: creature {} ('{}') conjured by character {} expired and vanished", id,
				           summon->internal_name, summon->summoner_character_id);
				m_reap_ids.push_back(id);
			}
		}
		for (const std::uint32_t id : m_reap_ids)
		{
			const npc* retiring = find_npc(id);
			if (retiring == nullptr)
			{
				continue;
			}
			// Retire it: vanish for every observer, drop the persisted row, erase; the spawn slot frees.
			hb::shared::net::entity_vanished message;
			message.object_id = id;
			const hb::shared::net::message serialized = message.serialize();
			for (client_session& observer : m_clients)
			{
				if (observer.entered && known_contains(observer.known_ids, id))
				{
					observer.conn.queue_message(serialized);
					std::erase(observer.known_ids, id);
				}
			}
			// A summon was never persisted, so there is no row to remove.
			if (!retiring->is_summon())
			{
				m_persistence.enqueue(single_statement_unit(
					unit_creature_reap, write_op{write_kind::remove, hb::shared::db::schema_kind::gamedata,
					                             std::string(spawned_creatures_table), {}, {{"guid", static_cast<std::int64_t>(id)}}}));
			}
			remove_npc(id);
		}
	}

	void world_runtime::spawn_npcs(hb::shared::db::database& gamedata)
	{
		namespace game = hb::shared::game;

		// Spawn definitions by id: resume needs each instance's home anchor and ranges; the top-up walks them.
		std::unordered_map<int, const creature_spawn_def*> spawn_by_id;
		for (const creature_spawn_def& spawn : m_creatures.spawns())
		{
			spawn_by_id.emplace(spawn.id, &spawn);
		}

		// Resume the persisted population (gamedata.spawned_creatures): unlike 1999 creatures survive a reboot,
		// a corpse is reaped with its row, and the guid allocator is bumped past every stored id.
		const double now = monotonic_seconds();
		std::size_t resumed = 0;
		boot_placement_report placement;
		const hb::shared::db::row_set creature_rows = gamedata.select_rows(std::string(spawned_creatures_table), {}, {});
		const hb::shared::db::column_index guid_at = creature_rows.column("guid");
		const hb::shared::db::column_index spawn_id_at = creature_rows.column("spawn_id");
		const hb::shared::db::column_index creature_id_at = creature_rows.column("creature_id");
		const hb::shared::db::column_index max_hp_at = creature_rows.column("max_hp");
		const hb::shared::db::column_index current_hp_at = creature_rows.column("current_hp");
		const hb::shared::db::column_index max_mp_at = creature_rows.column("max_mp");
		const hb::shared::db::column_index current_mp_at = creature_rows.column("current_mp");
		const hb::shared::db::column_index defense_at = creature_rows.column("defense");
		const hb::shared::db::column_index x_at = creature_rows.column("x");
		const hb::shared::db::column_index y_at = creature_rows.column("y");
		const hb::shared::db::column_index direction_at = creature_rows.column("direction");
		for (const hb::shared::db::row_set::row_view row : creature_rows)
		{
			const auto guid = static_cast<std::uint32_t>(as_int64(row.cell(guid_at)));
			if (guid >= m_next_creature_guid)
			{
				m_next_creature_guid = guid + 1;
			}
			const int spawn_id = static_cast<int>(as_int64(row.cell(spawn_id_at)));
			const int creature_id = static_cast<int>(as_int64(row.cell(creature_id_at)));
			const creature_template* tmpl = m_creatures.template_of(creature_id);
			const auto spawn_found = spawn_by_id.find(spawn_id);
			if (tmpl == nullptr || spawn_found == spawn_by_id.end())
			{
				// A deactivated spawn or refused template: skipped but kept, so reactivation resumes it; the rows of
				// a removed spawn or creature go with it (spawned_creatures keys cascade).
				continue;
			}

			const creature_spawn_def& spawn = *spawn_found->second;
			saved_creature saved;
			saved.guid = guid;
			saved.max_hp = static_cast<int>(as_int64(row.cell(max_hp_at)));
			saved.current_hp = static_cast<int>(as_int64(row.cell(current_hp_at)));
			saved.max_mp = static_cast<int>(as_int64(row.cell(max_mp_at)));
			saved.current_mp = static_cast<int>(as_int64(row.cell(current_mp_at)));
			saved.defense = static_cast<int>(as_int64(row.cell(defense_at)));
			saved.tile = {static_cast<int>(as_int64(row.cell(x_at))), static_cast<int>(as_int64(row.cell(y_at)))};
			saved.direction = static_cast<int>(as_int64(row.cell(direction_at)));
			// A fake spawn (user, 2026-10-01): the saved tile places nothing, a fresh roll does.
			const double pick_started = monotonic_seconds();
			const boot_tile placed = pick_boot_tile(spawn, m_maps.map_of(spawn.map_name), saved.tile);
			placement.pick_seconds += monotonic_seconds() - pick_started;
			count_boot_tile(placement, placed.source);
			if (placed.source == boot_tile_source::left_out)
			{
				log::warning("world: creature {} of spawn {} has no free tile in its spawn area or on its saved tile "
				             "{},{} - left out of this boot, its row kept",
				             guid, spawn_id, saved.tile.x, saved.tile.y);
				continue;
			}
			const npc& instance = resume_creature(saved, spawn, *tmpl, placed.tile, now);
			placement.rows_stale += instance.save_listed ? 1 : 0;
			++resumed;
		}
		log::info("world: boot placement - {} saved creature(s) rolled onto a fresh tile of their spawn area, {} kept "
		          "their saved tile, {} left out; the rolls took {:.2f} ms; {} row(s) now stale, written by the "
		          "creature save cycle",
		          placement.rolled, placement.kept_saved_tile, placement.left_out,
		          placement.pick_seconds * units::milliseconds_per_second, placement.rows_stale);

		// --- top each active spawn up to its limit with fresh rolls, persisted as ONE unit on the worker ---
		// The rows land after the world serves (db_off_tick 4.8); a crash first only means fresh rolls next boot.
		write_unit fresh_rows;
		fresh_rows.label = std::string(unit_boot_population);
		fresh_rows.report = true;
		std::size_t fresh = 0;
		for (const creature_spawn_def& spawn : m_creatures.spawns())
		{
			const game::map_data* map = m_maps.map_of(spawn.map_name);
			if (map == nullptr)
			{
				continue;
			}
			int alive = m_alive_per_spawn[spawn.id];
			while (alive < spawn.spawn_limit)
			{
				// the creature is chosen per instance: a multi spawner weight-rolls a fresh pick each time
				const creature_template* tmpl = m_creatures.template_of(pick_spawn_creature(spawn));
				if (tmpl == nullptr)
				{
					break; // no usable creature (load validates ids, so this is a safety net)
				}
				// The pick searches the whole rectangle, the anchor and its rings before it gives up, so a miss
				// means no usable tile is left anywhere and every further try would miss the same way (HB-0279).
				const auto tile = pick_spawn_tile(spawn, *map);
				if (!tile)
				{
					log::warning("world: spawn {} on '{}' has no usable tile left in its rectangle, at its anchor or "
					             "around it - {} of its {} creature(s) wait for the respawn timer",
					             spawn.id, spawn.map_name, spawn.spawn_limit - alive, spawn.spawn_limit);
					break;
				}
				npc instance = roll_creature(spawn, *tmpl, tile->x, tile->y);
				fresh_rows.ops.push_back(take_creature_insert(instance, now));
				add_npc(std::move(instance), now);
				++alive;
				++fresh;
			}
		}
		if (!fresh_rows.ops.empty())
		{
			m_persistence.enqueue(std::move(fresh_rows));
		}

		log::info("world: creature population = {} ({} resumed, {} freshly spawned, their rows queued) in {:.1f} ms",
		          m_npcs.size(), resumed, fresh, (monotonic_seconds() - now) * units::milliseconds_per_second);
	}

	world_runtime::boot_tile world_runtime::pick_boot_tile(const creature_spawn_def& spawn,
	                                                       const hb::shared::game::map_data* map,
	                                                       hb::shared::game::tile_coord saved)
	{
		if (map == nullptr)
		{
			return {boot_tile_source::saved, saved}; // its map is not loaded: nothing to roll on, as before
		}
		if (const std::optional<hb::shared::game::tile_coord> rolled = pick_spawn_tile(spawn, *map))
		{
			return {boot_tile_source::rolled, *rolled};
		}
		// A fresh spawn would not be made; a saved creature exists, so it keeps the one tile it is known to fit.
		if (map->is_passable(saved.x, saved.y) && !tile_occupied(spawn.map_name, saved.x, saved.y, 0))
		{
			return {boot_tile_source::saved, saved};
		}
		return {boot_tile_source::left_out, saved};
	}

	void world_runtime::count_boot_tile(boot_placement_report& report, boot_tile_source source)
	{
		switch (source)
		{
		case boot_tile_source::rolled:
			++report.rolled;
			break;
		case boot_tile_source::saved:
			++report.kept_saved_tile;
			break;
		case boot_tile_source::left_out:
			++report.left_out;
			break;
		}
	}

	npc& world_runtime::resume_creature(const saved_creature& row, const creature_spawn_def& spawn,
	                                    const creature_template& tmpl, hb::shared::game::tile_coord tile, double now)
	{
		namespace game = hb::shared::game;

		npc instance;
		instance.map_name = spawn.map_name;
		instance.map_id = map_id_of(instance.map_name);
		init_npc_from_template(instance, tmpl, spawn, m_combat.creature_min_sight_range_tiles);
		// the persisted instance state: guid, rolled-once stats and pools
		instance.max_hp = row.max_hp;
		instance.current_hp = row.current_hp;
		instance.max_mp = row.max_mp;
		instance.current_mp = row.current_mp;
		instance.defense = row.defense;
		instance.entity.set_id(row.guid);
		// Its row as read, first: that is what `saved` must say the row holds.
		instance.entity.set_tile(static_cast<std::int16_t>(row.tile.x), static_cast<std::int16_t>(row.tile.y));
		instance.entity.set_direction(static_cast<std::uint8_t>(row.direction));
		instance.saved = save_image_of(instance);
		instance.last_synced_seconds = now;
		// Then the boot placement: the tile it stands on is its spawn point, as for a fresh spawn.
		instance.spawn_x = tile.x;
		instance.spawn_y = tile.y;
		instance.entity.set_tile(static_cast<std::int16_t>(tile.x), static_cast<std::int16_t>(tile.y));
		if (spawn.facing >= 0)
		{
			instance.entity.set_direction(static_cast<std::uint8_t>(spawn.facing));
		}
		instance.entity.start_action(game::creature_action::stand);
		npc& placed = add_npc(std::move(instance), now);
		if (save_image_of(placed) != placed.saved)
		{
			m_activity.list_for_save(placed);
		}
		return placed;
	}

	int world_runtime::pick_spawn_creature(const creature_spawn_def& spawn)
	{
		if (!spawn.multi_creature)
		{
			return spawn.creature_id;
		}
		const std::vector<spawn_member>& members = m_creatures.members(spawn.id);
		if (members.empty())
		{
			return spawn.creature_id; // a multi spawner with no usable members falls back to its creature_id
		}
		int total = 0;
		for (const spawn_member& member : members)
		{
			total += member.weight;
		}
		int roll = m_roll.range(1, total);
		for (const spawn_member& member : members)
		{
			roll -= member.weight;
			if (roll <= 0)
			{
				return member.creature_id;
			}
		}
		return members.back().creature_id;
	}

	void world_runtime::init_npc_from_template(npc& instance, const creature_template& tmpl,
	                                           const creature_spawn_def& spawn, int min_sight_range_tiles)
	{
		instance.spawn_id = spawn.id;
		apply_creature_template(instance, tmpl, min_sight_range_tiles);
	}

	void world_runtime::apply_creature_template(npc& instance, const creature_template& tmpl,
	                                            int min_sight_range_tiles)
	{
		namespace game = hb::shared::game;
		instance.internal_name = tmpl.internal_name;
		instance.creature_id = tmpl.id;
		instance.wander_radius = tmpl.wander_distance;
		// The sight floor (user, 2026-10-01): only a creature that hunts on sight is lifted to it.
		instance.aggro_radius =
			tmpl.is_aggressive ? std::max(min_sight_range_tiles, tmpl.sight_range) : tmpl.sight_range;
		instance.attack_radius = tmpl.attack_range;
		instance.leash_radius = tmpl.chase_distance;
		instance.is_aggressive = tmpl.is_aggressive;
		instance.damage_min = tmpl.damage_min;
		instance.damage_max = tmpl.damage_max;
		instance.attack_delay_ms = tmpl.attack_delay_ms;
		instance.regen_delay_ms = tmpl.regen_time;
		instance.regen_percent = tmpl.regen_percent;
		instance.regen_tick_ms = tmpl.regen_tick;
		// The team and keeper flag live on the shared entity; set here, in the path spawn and resume share,
		// since a missed mirror in resume once streamed every creature as a traveler.
		instance.entity.set_display_id(tmpl.display_id);
		if (!instance.is_summon())
		{
			instance.entity.set_faction(static_cast<game::faction>(tmpl.faction)); // a summon fights for its summoner
		}
		instance.entity.set_invulnerable(tmpl.invulnerable);
		// Per-tile cadence is 1999's ATime (move_delay_ms): slide for the walk animation, rest the remainder.
		instance.step_interval =
			instance.entity.action_duration(static_cast<std::uint8_t>(game::creature_action::walk));
		instance.step_pause = std::max(
			min_step_pause_seconds,
			static_cast<double>(tmpl.move_delay_ms) / units::milliseconds_per_second - instance.step_interval);
	}

	bool world_runtime::regen_clock_restarts(bool harmed, bool holds_target)
	{
		// User rule: out of combat means neither hurt nor hunting.
		return harmed || holds_target;
	}

	double world_runtime::regen_share_of_max_hp(double regen_percent)
	{
		// User rule: a fraction, so 0.01 is 1% of max HP a tick.
		return regen_percent;
	}

	int world_runtime::regen_tick_amount(int max_hp, double regen_percent)
	{
		const double share = std::max(0.0, regen_share_of_max_hp(regen_percent));
		const double amount = std::floor(static_cast<double>(max_hp) * share);
		// at least 1, so a small creature still heals; at most the pool, so a huge share cannot overflow
		return static_cast<int>(std::clamp(amount, 1.0, static_cast<double>(std::max(1, max_hp))));
	}

	bool world_runtime::regen_authored(const npc& subject)
	{
		return subject.regen_percent > 0.0 && subject.regen_tick_ms > 0;
	}

	void world_runtime::restart_regen_clock(npc& subject, double now)
	{
		subject.regen_ready_time =
			now + static_cast<double>(std::max(0, subject.regen_delay_ms)) / units::milliseconds_per_second;
		if (subject.regenerating)
		{
			subject.regenerating = false;
			log::debug("regen: creature {} '{}' interrupted at hp {}/{} after {:.1f} s", subject.entity.id(),
			           subject.internal_name, subject.current_hp, subject.max_hp, now - subject.regen_started_time);
		}
	}

	void world_runtime::step_creature_regen(npc& subject, double now)
	{
		const bool owed = m_creature_tuning.regen_enabled && !subject.dead && !subject.is_summon() &&
		                  regen_authored(subject) && subject.current_hp < subject.max_hp;
		subject.regen_pending = owed;
		if (!owed)
		{
			// healed some other way, or switched off mid-run
			subject.regenerating = false;
			return;
		}
		if (regen_clock_restarts(false, subject.target_id != 0))
		{
			restart_regen_clock(subject, now);
			return;
		}
		if (now < subject.regen_ready_time)
		{
			return;
		}
		if (!subject.regenerating)
		{
			subject.regenerating = true;
			subject.regen_started_time = now;
			log::debug("regen: creature {} '{}' starts regenerating at hp {}/{} ({} a tick, every {} ms)",
			           subject.entity.id(), subject.internal_name, subject.current_hp, subject.max_hp,
			           regen_tick_amount(subject.max_hp, subject.regen_percent), subject.regen_tick_ms);
		}
		subject.current_hp =
			std::min(subject.max_hp, subject.current_hp + regen_tick_amount(subject.max_hp, subject.regen_percent));
		subject.regen_ready_time = now + static_cast<double>(subject.regen_tick_ms) / units::milliseconds_per_second;
		if (subject.current_hp >= subject.max_hp)
		{
			subject.regenerating = false;
			subject.regen_pending = false;
			log::debug("regen: creature {} '{}' is at full hp {} after {:.1f} s", subject.entity.id(),
			           subject.internal_name, subject.max_hp, now - subject.regen_started_time);
		}
	}

	int world_runtime::scaled_creature_health(int rolled, double health_factor)
	{
		return std::max(1, static_cast<int>(std::lround(static_cast<double>(rolled) * health_factor)));
	}

	double world_runtime::respawn_delay_seconds(int delay_ms, double respawn_rate_factor)
	{
		// a rate, so it divides: 2.0 refills a spawn in half the time
		return static_cast<double>(delay_ms) / units::milliseconds_per_second / respawn_rate_factor;
	}

	npc world_runtime::roll_creature(const creature_spawn_def& spawn, const creature_template& tmpl, int x,
	                                 int y)
	{
		namespace game = hb::shared::game;

		npc instance;
		instance.map_name = spawn.map_name;
		instance.map_id = map_id_of(instance.map_name);
		init_npc_from_template(instance, tmpl, spawn, m_combat.creature_min_sight_range_tiles);

		// rolled-once instance stats (the shared strong rng, replacing the original's iDice)
		// creatures.health_factor scales the roll for this spawn; a creature already alive keeps the HP it rolled
		instance.max_hp = scaled_creature_health(m_roll.range(tmpl.hp_min, tmpl.hp_max), m_creature_tuning.health_factor);
		instance.current_hp = instance.max_hp;
		instance.max_mp = m_roll.range(tmpl.mp_min, tmpl.mp_max);
		instance.current_mp = instance.max_mp;
		instance.defense = m_roll.range(tmpl.defense_min, tmpl.defense_max);

		// Home on the creature's OWN spawn tile, not the shared anchor, which collapsed a spawn into a jam.
		instance.spawn_x = x;
		instance.spawn_y = y;
		instance.entity.set_id(m_next_creature_guid++);
		instance.entity.set_tile(static_cast<std::int16_t>(x), static_cast<std::int16_t>(y));
		// a fixed facing pins the look (an NPC at its post); otherwise a random one
		if (spawn.facing >= 0)
		{
			instance.entity.set_direction(static_cast<std::uint8_t>(spawn.facing));
		}
		else
		{
			instance.entity.set_direction(
				static_cast<std::uint8_t>(m_roll.range(0, static_cast<int>(game::direction_count) - 1)));
		}
		instance.entity.start_action(game::creature_action::stand);
		return instance;
	}

	npc* world_runtime::spawn_one(const creature_spawn_def& spawn, const hb::shared::game::map_data& map)
	{
		const creature_template* tmpl = m_creatures.template_of(pick_spawn_creature(spawn));
		if (tmpl == nullptr)
		{
			return nullptr;
		}
		const auto tile = pick_spawn_tile(spawn, map);
		if (!tile)
		{
			return nullptr; // nowhere passable in the spawn's rectangle/ring
		}
		npc instance = roll_creature(spawn, *tmpl, tile->x, tile->y);
		m_persistence.enqueue(
			single_statement_unit(unit_creature_respawn, take_creature_insert(instance, m_now_seconds)));
		return &add_npc(std::move(instance), m_now_seconds);
	}

	void world_runtime::respawn_creatures(double now)
	{
		// A timed cleanup on its own clock, whoever is awake. The head counts are kept as creatures spawn and die
		// (a corpse awaiting its reaping does not count toward the cap).
		for (const creature_spawn_def& spawn : m_creatures.spawns())
		{
			const auto found = m_alive_per_spawn.find(spawn.id);
			const int count = found != m_alive_per_spawn.end() ? found->second : 0;
			if (count >= spawn.spawn_limit)
			{
				m_spawn_respawn_time.erase(spawn.id); // at cap: no countdown
				continue;
			}
			const auto timer = m_spawn_respawn_time.find(spawn.id);
			if (timer == m_spawn_respawn_time.end())
			{
				// just noticed it is under its cap: start the (jittered) respawn countdown
				// the jitter and the rate factor are read here, as the countdown starts: a running one keeps its time
				const double delay = respawn_delay_seconds(
					m_roll.range(spawn.respawn_delay_ms, spawn.respawn_delay_ms + m_creature_tuning.respawn_jitter_ms),
					m_creature_tuning.respawn_rate_factor);
				m_spawn_respawn_time[spawn.id] = now + delay;
				continue;
			}
			if (now < timer->second)
			{
				continue; // still counting down
			}
			// the countdown elapsed: roll one fresh instance and stream it to nearby observers so it appears
			const hb::shared::game::map_data* map = m_maps.map_of(spawn.map_name);
			if (map != nullptr)
			{
				if (npc* fresh = spawn_one(spawn, *map))
				{
					// born inside a standing player's range: awake from the start
					if (m_tiles.any_within(fresh->map_id, fresh->entity.tile_x(), fresh->entity.tile_y(),
					                       m_npc_activation_radius_tiles, tile_index::occupant_kind::player))
					{
						wake_creature(*fresh, now);
					}
					for (client_session& observer : m_clients)
					{
						if (observer.entered)
						{
							stream_to(observer, fresh->entity.id(), fresh->map_name, fresh->entity,
							          fresh->internal_name, hb::shared::net::entity_kind::creature,
							          fresh->attack_delay_ms);
						}
					}
				}
			}
			// clear the timer; if still under cap, the next pass starts a fresh countdown (staggered respawns)
			m_spawn_respawn_time.erase(spawn.id);
		}
	}

	std::optional<hb::shared::game::tile_coord> world_runtime::pick_spawn_tile(
		const creature_spawn_def& spawn, const hb::shared::game::map_data& map)
	{
		// The spawn rectangle, (range_x, range_y) plus extent; an empty one is the anchor tile.
		const int origin_x = spawn.range_width > 0 ? spawn.range_x : spawn.point_x;
		const int origin_y = spawn.range_height > 0 ? spawn.range_y : spawn.point_y;
		const int width = spawn.range_width > 0 ? spawn.range_width : 1;
		const int height = spawn.range_height > 0 ? spawn.range_height : 1;

		const std::int64_t map_id = map_id_of(spawn.map_name);
		for (int attempt = 0; attempt < creature_spawn_tile_attempts; ++attempt)
		{
			const int x = origin_x + m_roll.range(0, width - 1);
			const int y = origin_y + m_roll.range(0, height - 1);
			if (map.is_passable(x, y) && !tile_occupied(map_id, x, y, 0))
			{
				return hb::shared::game::tile_coord{x, y};
			}
		}
		// The quick rolls missed - in a walled dungeon rectangle they often do - so roll among the usable tiles only.
		if (const std::optional<hb::shared::game::tile_coord> usable =
		        pick_usable_tile_in(map, map_id, origin_x, origin_y, width, height))
		{
			return usable;
		}
		// fall back to the anchor tile if it is usable
		if (map.is_passable(spawn.point_x, spawn.point_y) && !tile_occupied(map_id, spawn.point_x, spawn.point_y, 0))
		{
			return hb::shared::game::tile_coord{spawn.point_x, spawn.point_y};
		}
		// Rectangle and anchor blocked: search outward ring by ring (the wizard pinned to his desk stands in front).
		for (int radius = 1; radius <= npc_spawn_search_radius; ++radius)
		{
			for (int dy = -radius; dy <= radius; ++dy)
			{
				for (int dx = -radius; dx <= radius; ++dx)
				{
					const int ring = std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy);
					if (ring != radius)
					{
						continue; // only the outer ring at this radius (inner tiles were tried already)
					}
					const int x = spawn.point_x + dx;
					const int y = spawn.point_y + dy;
					if (map.is_passable(x, y) && !tile_occupied(map_id, x, y, 0))
					{
						return hb::shared::game::tile_coord{x, y};
					}
				}
			}
		}
		return std::nullopt;
	}

	std::optional<hb::shared::game::tile_coord> world_runtime::pick_usable_tile_in(
		const hb::shared::game::map_data& map, std::int64_t map_id, int origin_x, int origin_y, int width, int height)
	{
		const int left = std::max(0, origin_x);
		const int top = std::max(0, origin_y);
		const int right = std::min(map.width, origin_x + width);
		const int bottom = std::min(map.height, origin_y + height);
		const auto usable = [&map, map_id, this](int x, int y)
		{ return map.is_passable(x, y) && !tile_occupied(map_id, x, y, 0); };
		int count = 0;
		for (int y = top; y < bottom; ++y)
		{
			for (int x = left; x < right; ++x)
			{
				count += usable(x, y) ? 1 : 0;
			}
		}
		if (count == 0)
		{
			return std::nullopt;
		}
		int remaining = m_roll.range(0, count - 1);
		for (int y = top; y < bottom; ++y)
		{
			for (int x = left; x < right; ++x)
			{
				if (!usable(x, y))
				{
					continue;
				}
				if (remaining == 0)
				{
					return hb::shared::game::tile_coord{x, y};
				}
				--remaining;
			}
		}
		return std::nullopt; // unreachable: the tick changes nothing between the two passes
	}

	std::int64_t world_runtime::map_id_of(std::string_view map_name) const
	{
		return m_maps.id_of(map_name).value_or(0);
	}

	npc& world_runtime::add_npc(npc instance, double now)
	{
		if (!instance.dead && !instance.is_summon())
		{
			++m_alive_per_spawn[instance.spawn_id];
		}
		m_npc_slots[instance.entity.id()] = m_npcs.size();
		m_npcs.push_back(std::move(instance));
		npc& placed = m_npcs.back();
		m_activity.enlist(placed, now);
		sync_tile(placed);
		return placed;
	}

	void world_runtime::remove_npc(std::uint32_t object_id)
	{
		const auto found = m_npc_slots.find(object_id);
		if (found == m_npc_slots.end())
		{
			return;
		}
		const std::size_t slot = found->second;
		m_tiles.sync(m_npcs[slot].tile_slot, false, tile_index::occupant{.id = object_id}, m_npcs[slot].map_id);
		m_activity.retire(m_npcs[slot]);
		m_npc_slots.erase(found);
		// The last creature takes the freed slot, so no other index moves.
		if (slot + 1 != m_npcs.size())
		{
			m_npcs[slot] = std::move(m_npcs.back());
			m_npc_slots[m_npcs[slot].entity.id()] = slot;
		}
		m_npcs.pop_back();
	}
} // namespace hb::server
