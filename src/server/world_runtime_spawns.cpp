#include "world_runtime.h"

#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// The world runtime's creature spawning: boot spawns, templates, regeneration, respawn and the roster.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace units = hb::shared::units;

	bool world_runtime::keeps_the_peace(const creature_template& tmpl)
	{
		return tmpl.is_aggressive && !tmpl.invulnerable &&
		       tmpl.faction == static_cast<int>(hb::shared::game::faction::neutral);
	}

	void world_runtime::reap_dead_creatures(double now)
	{
		// A timed cleanup on its own clock, whoever is awake: finished corpses, and summons past their lifetime or
		// abandoned by their summoner, who are laid dead (dismiss_summon: the death look, none of a kill's pay) and
		// reaped as corpses once the linger runs out.
		m_reap_ids.clear();
		for (const std::uint32_t id : m_activity.corpses())
		{
			const npc* corpse = find_npc(id);
			// HB-0875 4.5a: a corpse holds its last frame until its secondary drops have landed
			if (corpse != nullptr && now - corpse->dead_since >= m_combat.corpse_linger_seconds &&
			    !corpse_awaits_drops(id))
			{
				m_reap_ids.push_back(id);
			}
		}
		// The abandonment sweep is on its own once-a-second clock; the lifetime check is a compare per summon.
		const bool check_abandoned = now - m_last_summon_abandon_seconds >= summon_abandon_check_interval_seconds;
		if (check_abandoned)
		{
			m_last_summon_abandon_seconds = now;
		}
		m_dismiss_ids.clear();
		for (const std::uint32_t id : m_activity.summons())
		{
			const npc* summon = find_npc(id);
			if (summon != nullptr && !summon->dead && summon_dismissal(*summon, now, check_abandoned).has_value())
			{
				m_dismiss_ids.push_back(id); // after the walk: laying one dead edits the rosters it reads
			}
		}
		for (const std::uint32_t id : m_dismiss_ids)
		{
			npc* summon = find_npc(id);
			if (summon != nullptr)
			{
				dismiss_summon(*summon, summon_dismissal(*summon, now, check_abandoned).value(), now);
			}
		}
		for (const std::uint32_t id : m_reap_ids)
		{
			const npc* retiring = find_npc(id);
			if (retiring != nullptr)
			{
				retire_creature(id, retiring->dismissed_as.value_or(scripts::despawn_reason::corpse_reaped));
			}
		}
	}

	void world_runtime::retire_creature(std::uint32_t id, scripts::despawn_reason reason)
	{
		const npc* retiring = find_npc(id);
		if (retiring == nullptr)
		{
			return;
		}
		// A living one still fills its spawn (a death frees the slot as it lays the body down): free it here, or its
		// spawn would count it forever and never respawn (HB-0582).
		if (!retiring->dead)
		{
			count_alive(*retiring, -1);
		}
		// Retire it: vanish for every observer, drop the persisted row, erase; the spawn slot frees.
		hb::shared::net::entity_vanished message;
		message.object_id = id;
		message.reason = static_cast<std::uint8_t>(hb::shared::game::entity_vanish_reason::removed);
		const hb::shared::net::message serialized = message.serialize();
		for (client_session& observer : m_clients)
		{
			if (observer.entered && known_contains(observer.known_ids, id))
			{
				observer.conn.queue_message(serialized);
				std::erase(observer.known_ids, id);
			}
		}
		// A summon or a random spawn was never persisted, so there is no row to remove.
		if (retiring->is_persisted())
		{
			m_persistence.enqueue(single_statement_unit(
				unit_creature_reap, write_op{write_kind::remove, hb::shared::db::schema_kind::gamedata,
				                             std::string(spawned_creatures_table), {}, {{"guid", static_cast<std::int64_t>(id)}}}));
		}
		remove_npc(id, reason);
	}

	bool world_runtime::summon_abandoned(const npc& summon, const client_session* summoner)
	{
		if (summoner == nullptr || !summoner->entered)
		{
			return false;
		}
		return summoner->map_id != summon.map_id ||
		       hb::shared::game::chebyshev_distance(summoner->entity.tile_x(), summoner->entity.tile_y(),
		                                            summon.entity.tile_x(), summon.entity.tile_y()) >
		           summon_abandon_radius_tiles;
	}

	std::optional<scripts::despawn_reason> world_runtime::summon_dismissal(const npc& summon, double now,
	                                                                       bool check_abandoned) const
	{
		if (summon.expires_at_seconds > 0.0 && now >= summon.expires_at_seconds)
		{
			return scripts::despawn_reason::summon_expired;
		}
		if (check_abandoned && summon_abandoned(summon, find_session_by_character(summon.summoner_character_id)))
		{
			return scripts::despawn_reason::summon_abandoned;
		}
		return std::nullopt;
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
		const hb::shared::db::column_index dodge_at = creature_rows.column("dodge");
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
			if (map_room(spawn.map_id) <= 0)
			{
				// The map's creature_limit (HB-0416) is already met: left out like a creature with no tile, row kept.
				log::warning("world: creature {} of spawn {} left out of this boot - '{}' holds its creature limit of {}, "
				             "its row kept",
				             guid, spawn_id, m_maps.label_of(spawn.map_id), m_creatures.creature_limit_of(spawn.map_id));
				continue;
			}
			saved_creature saved;
			saved.guid = guid;
			saved.max_hp = static_cast<int>(as_int64(row.cell(max_hp_at)));
			saved.current_hp = static_cast<int>(as_int64(row.cell(current_hp_at)));
			saved.max_mp = static_cast<int>(as_int64(row.cell(max_mp_at)));
			saved.current_mp = static_cast<int>(as_int64(row.cell(current_mp_at)));
			saved.dodge = static_cast<int>(as_int64(row.cell(dodge_at)));
			saved.tile = {static_cast<int>(as_int64(row.cell(x_at))), static_cast<int>(as_int64(row.cell(y_at)))};
			saved.direction = static_cast<int>(as_int64(row.cell(direction_at)));
			// A fake spawn (user, 2026-10-01): the saved tile places nothing, a fresh roll does.
			const double pick_started = monotonic_seconds();
			const boot_tile placed = pick_boot_tile(spawn, m_maps.map_of(spawn.map_id), saved.tile);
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
			const game::map_data* map = m_maps.map_of(spawn.map_id);
			if (map != nullptr)
			{
				fresh += top_up_spawn(spawn, *map, fresh_rows, now);
			}
		}
		if (!fresh_rows.ops.empty())
		{
			m_persistence.enqueue(std::move(fresh_rows));
		}

		// Random spawns have no rows (HB-0391): every boot fills each map's rule to its cap afresh.
		std::size_t random_fresh = 0;
		for (const random_spawn_rule& rule : m_creatures.random_spawns())
		{
			const game::map_data* map = m_maps.map_of(rule.map_id);
			while (map != nullptr && random_alive_on(rule.map_id) < rule.spawn_limit)
			{
				const std::size_t placed = spawn_random_group(rule, *map, now).size();
				if (placed == 0)
				{
					break; // no tile fitted: the boot window's respawns try again
				}
				random_fresh += placed;
			}
		}

		log::info("world: creature population = {} ({} resumed, {} freshly spawned, their rows queued, {} random "
		          "spawn(s), never stored) in {:.1f} ms",
		          m_npcs.size(), resumed, fresh, random_fresh,
		          (monotonic_seconds() - now) * units::milliseconds_per_second);
	}

	std::size_t world_runtime::top_up_spawn(const creature_spawn_def& spawn, const hb::shared::game::map_data& map,
	                                        write_unit& rows, double now)
	{
		std::size_t fresh = 0;
		int alive = m_alive_per_spawn[spawn.id];
		while (alive < spawn.spawn_limit)
		{
			const creature_template* tmpl = m_creatures.template_of(spawn.creature_id);
			if (tmpl == nullptr)
			{
				break; // no usable creature (load validates ids, so this is a safety net)
			}
			if (map_room(spawn.map_id) <= 0)
			{
				log::warning("world: spawn {} on '{}' is held back by the map's creature limit of {} - {} of its {} "
				             "creature(s) wait for the respawn timer",
				             spawn.id, m_maps.label_of(spawn.map_id), m_creatures.creature_limit_of(spawn.map_id),
				             spawn.spawn_limit - alive, spawn.spawn_limit);
				break;
			}
			// The pick searches the whole rectangle, the anchor and its rings before it gives up, so a miss
			// means no usable tile is left anywhere and every further try would miss the same way (HB-0279).
			const auto tile = pick_spawn_tile(spawn, map);
			if (!tile)
			{
				log::warning("world: spawn {} on '{}' has no usable tile left in its rectangle, at its anchor or "
				             "around it - {} of its {} creature(s) wait for the respawn timer",
				             spawn.id, m_maps.label_of(spawn.map_id), spawn.spawn_limit - alive, spawn.spawn_limit);
				break;
			}
			npc instance = roll_creature(spawn, *tmpl, tile->x, tile->y, spawn_kind::boot_fresh);
			if (instance.is_persisted())
			{
				rows.ops.push_back(take_creature_insert(instance, now));
			}
			add_npc(std::move(instance), now, spawn_kind::boot_fresh);
			++alive;
			++fresh;
		}
		return fresh;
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
		if (map->is_passable(saved.x, saved.y) && !tile_occupied(spawn.map_id, saved.x, saved.y, 0))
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
		instance.map_id = spawn.map_id;
		init_npc_from_template(instance, tmpl, spawn, m_combat.creature_min_sight_range_tiles);
		// the persisted instance state: guid, rolled-once stats and pools
		instance.max_hp = row.max_hp;
		instance.current_hp = row.current_hp;
		instance.max_mp = row.max_mp;
		instance.current_mp = row.current_mp;
		instance.dodge = row.dodge;
		instance.action_jitter_ms = roll_action_jitter();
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
		npc& placed = add_npc(std::move(instance), now, spawn_kind::resumed);
		if (save_image_of(placed) != placed.saved)
		{
			m_activity.list_changed(placed);
		}
		return placed;
	}

	const random_spawn_member& world_runtime::pick_random_member(const random_spawn_rule& rule)
	{
		int total = 0;
		for (const random_spawn_member& member : rule.members)
		{
			total += member.weight;
		}
		int roll = m_roll.range(1, total);
		for (const random_spawn_member& member : rule.members)
		{
			roll -= member.weight;
			if (roll <= 0)
			{
				return member;
			}
		}
		return rule.members.back();
	}

	void world_runtime::init_npc_from_template(npc& instance, const creature_template& tmpl,
	                                           const creature_spawn_def& spawn, int min_sight_range_tiles)
	{
		instance.spawn_id = spawn.id;
		instance.test_spawn = spawn.from_test_file;
		instance.wander_override = spawn.wander_radius;
		apply_creature_template(instance, tmpl, min_sight_range_tiles);
	}

	void world_runtime::apply_creature_template(npc& instance, const creature_template& tmpl,
	                                            int min_sight_range_tiles)
	{
		namespace game = hb::shared::game;
		instance.internal_name = tmpl.internal_name;
		instance.creature_id = tmpl.id;
		instance.wander_radius = instance.wander_override.value_or(tmpl.wander_distance);
		// The sight floor (user, 2026-10-01): only a creature that hunts on sight is lifted to it.
		instance.aggro_radius =
			tmpl.is_aggressive ? std::max(min_sight_range_tiles, tmpl.sight_range) : tmpl.sight_range;
		instance.attack_radius = tmpl.attack_range;
		instance.leash_radius = tmpl.chase_distance;
		instance.is_aggressive = tmpl.is_aggressive;
		instance.damage_min = tmpl.damage_min;
		instance.damage_max = tmpl.damage_max;
		instance.hit_ratio = tmpl.hit_ratio;
		instance.flat_defense = tmpl.flat_defense;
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
		instance.entity.set_player_proof(!instance.is_summon() && keeps_the_peace(tmpl));
		// The template's walk (walk_ms; 0 = the shared default, so a reload back to 0 reverts it).
		instance.move_delay_ms = tmpl.move_delay_ms;
		const double default_walk_seconds = game::action_duration_seconds(game::timing_of(game::creature_action::walk));
		instance.entity.set_walk_seconds(tmpl.walk_ms > 0
		                                     ? static_cast<double>(tmpl.walk_ms) / units::milliseconds_per_second
		                                     : default_walk_seconds);
		// Per-tile cadence is 1999's ATime (move_delay_ms): slide for the walk animation, rest the remainder.
		// pace_step re-cuts the two from a fresh beat at every step.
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
		subject.regenerating = false;
	}

	void world_runtime::step_creature_regen(npc& subject, double now)
	{
		step_creature_mana_regen(subject, now);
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
		subject.regenerating = true;
		// The heal line (HB-0395): a script may change the amount (0 heals nothing this tick; the clock still runs).
		const int base_amount = regen_tick_amount(subject.max_hp, subject.regen_percent);
		int amount = base_amount;
		static_cast<void>(fire_hook<scripts::hook_creature_on_regen>(
			subject, now,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_creature_on_regen{
					.context = context, .pool = scripts::pool_kind::hp, .base_amount = base_amount, .amount = amount};
			}));
		subject.current_hp = std::min(subject.max_hp, subject.current_hp + std::max(0, amount));
		subject.regen_ready_time = now + static_cast<double>(subject.regen_tick_ms) / units::milliseconds_per_second;
		if (subject.current_hp >= subject.max_hp)
		{
			subject.regenerating = false;
			subject.regen_pending = false;
		}
	}

	void world_runtime::start_mana_regen_clock(npc& subject, double now)
	{
		subject.mana_regen_interval_seconds = m_mana_roll.range_real(m_creature_tuning.mana_regen_min_seconds,
		                                                             m_creature_tuning.mana_regen_max_seconds);
		subject.next_mana_regen_seconds = now + subject.mana_regen_interval_seconds;
		subject.mana_regen_stepped_seconds = now;
	}

	void world_runtime::step_creature_mana_regen(npc& subject, double now)
	{
		if (subject.dead || subject.max_mp <= 0)
		{
			return;
		}
		const double gap = now - subject.mana_regen_stepped_seconds;
		subject.mana_regen_stepped_seconds = now;
		if (gap > mana_regen_asleep_gap_seconds)
		{
			subject.next_mana_regen_seconds += gap; // it slept: the timer resumes where it stopped
		}
		if (now < subject.next_mana_regen_seconds)
		{
			return;
		}
		// From now, not from the due time, so a late step never brings a burst.
		subject.next_mana_regen_seconds = now + subject.mana_regen_interval_seconds;
		if (subject.current_mp >= subject.max_mp)
		{
			return;
		}
		const int percent =
			m_mana_roll.range(m_creature_tuning.mana_regen_min_percent, m_creature_tuning.mana_regen_max_percent);
		const int base_amount = mana_regen_amount(subject.max_mp, percent);
		int amount = base_amount;
		static_cast<void>(fire_hook<scripts::hook_creature_on_regen>(
			subject, now,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_creature_on_regen{
					.context = context, .pool = scripts::pool_kind::mp, .base_amount = base_amount, .amount = amount};
			}));
		subject.current_mp = std::min(subject.max_mp, subject.current_mp + std::max(0, amount));
	}

	int world_runtime::mana_regen_amount(int max_mp, int percent)
	{
		if (percent <= 0 || max_mp <= 0)
		{
			return 0;
		}
		return std::max(1, max_mp * percent / percent_of_whole);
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
	                                 int y, spawn_kind kind)
	{
		namespace game = hb::shared::game;

		npc instance;
		instance.map_id = spawn.map_id;
		init_npc_from_template(instance, tmpl, spawn, m_combat.creature_min_sight_range_tiles);

		// rolled-once instance stats (the shared strong rng, replacing the original's iDice)
		// creatures.health_factor scales the roll for this spawn; a creature already alive keeps the HP it rolled
		instance.max_hp = scaled_creature_health(m_roll.range(tmpl.hp_min, tmpl.hp_max), m_creature_tuning.health_factor);
		instance.current_hp = instance.max_hp;
		instance.max_mp = m_roll.range(tmpl.mp_min, tmpl.mp_max);
		instance.current_mp = instance.max_mp;
		instance.dodge = m_roll.range(tmpl.dodge_min, tmpl.dodge_max);
		instance.action_jitter_ms = roll_action_jitter();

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
		// The one point every new creature passes before it is saved, listed or seen.
		on_creature_rolled(instance, kind);
		return instance;
	}

	npc* world_runtime::spawn_one(const creature_spawn_def& spawn, const hb::shared::game::map_data& map)
	{
		const creature_template* tmpl = m_creatures.template_of(spawn.creature_id);
		if (tmpl == nullptr || map_room(spawn.map_id) <= 0)
		{
			return nullptr; // no usable creature, or the map holds its creature limit (HB-0416)
		}
		const auto tile = pick_spawn_tile(spawn, map);
		if (!tile)
		{
			return nullptr; // nowhere passable in the spawn's rectangle/ring
		}
		npc instance = roll_creature(spawn, *tmpl, tile->x, tile->y, spawn_kind::respawn);
		if (instance.is_persisted())
		{
			m_persistence.enqueue(
				single_statement_unit(unit_creature_respawn, take_creature_insert(instance, m_now_seconds)));
		}
		return &add_npc(std::move(instance), m_now_seconds, spawn_kind::respawn);
	}

	std::unordered_set<std::int64_t> world_runtime::player_maps() const
	{
		std::unordered_set<std::int64_t> maps;
		for (const client_session& session : m_clients)
		{
			if (session.entered)
			{
				maps.insert(session.map_id);
			}
		}
		return maps;
	}

	bool world_runtime::map_respawns(std::int64_t map_id, bool map_has_player, double now) const
	{
		if (map_has_player)
		{
			return true;
		}
		// Inside its boot round's window only: a map whose round has not started stays asleep.
		const auto found = m_boot_map_start_seconds.find(map_id);
		return found != m_boot_map_start_seconds.end() && now >= found->second &&
		       now < found->second + m_creature_tuning.boot_spawn_window_seconds;
	}

	double world_runtime::boot_window_end_of(std::int64_t map_id, double now) const
	{
		// 0 until the map's round has started, so an unstarted map is never granted a future window. Only
		// respawn_spawn reaches activate_fresh_spawn: GM and world-control spawns get no boot-window activation.
		const auto found = m_boot_map_start_seconds.find(map_id);
		return found != m_boot_map_start_seconds.end() && now >= found->second
		           ? found->second + m_creature_tuning.boot_spawn_window_seconds
		           : 0.0;
	}

	void world_runtime::respawn_creatures(double now)
	{
		// A timed cleanup on its own clock, whoever is awake. The head counts are kept as creatures spawn and die
		// (a corpse awaiting its reaping does not count toward the cap).
		const std::unordered_set<std::int64_t> occupied = player_maps();
		for (const creature_spawn_def& spawn : m_creatures.spawns())
		{
			const bool map_has_player = occupied.contains(spawn.map_id);
			// An empty map is skipped whole: a countdown already running keeps its time for the next arrival.
			if (map_respawns(spawn.map_id, map_has_player, now))
			{
				respawn_spawn(spawn, now, map_has_player);
			}
		}
		for (const random_spawn_rule& rule : m_creatures.random_spawns())
		{
			const bool map_has_player = occupied.contains(rule.map_id);
			if (map_respawns(rule.map_id, map_has_player, now))
			{
				respawn_random(rule, now, map_has_player);
			}
		}
	}

	template <typename key_type>
	bool world_runtime::countdown_ran_out(std::unordered_map<key_type, double>& timers, key_type key, bool under_cap,
	                                      int delay_ms, double now)
	{
		if (!under_cap)
		{
			timers.erase(key); // at cap: no countdown
			return false;
		}
		const auto timer = timers.find(key);
		if (timer == timers.end())
		{
			// just noticed it is under its cap: start the (jittered) respawn countdown
			// the jitter and the rate factor are read here, as the countdown starts: a running one keeps its time
			timers[key] = now + respawn_delay_seconds(m_roll.range(delay_ms, delay_ms + m_creature_tuning.respawn_jitter_ms),
			                                          m_creature_tuning.respawn_rate_factor);
			return false;
		}
		if (now < timer->second)
		{
			return false; // still counting down
		}
		// if still under cap after this roll, the next pass starts a fresh countdown (staggered respawns)
		timers.erase(timer);
		return true;
	}

	void world_runtime::show_fresh_creature(npc& fresh, double now, bool map_has_player)
	{
		activate_fresh_spawn(fresh, now, map_has_player);
		for (client_session& observer : m_clients)
		{
			if (observer.entered)
			{
				stream_to(observer, fresh.entity.id(), fresh.map_id, fresh.entity, fresh.internal_name,
				          hb::shared::net::entity_kind::creature, fresh.attack_delay_ms);
			}
		}
	}

	void world_runtime::respawn_random(const random_spawn_rule& rule, double now, bool map_has_player)
	{
		const hb::shared::game::map_data* map = m_maps.map_of(rule.map_id);
		const bool under_cap = random_alive_on(rule.map_id) < rule.spawn_limit && map_room(rule.map_id) > 0;
		if (map == nullptr ||
		    !countdown_ran_out(m_random_respawn_time, rule.map_id, under_cap, rule.respawn_delay_ms, now))
		{
			return;
		}
		// A round no tile fits is skipped; the next countdown tries again.
		for (const std::uint32_t id : spawn_random_group(rule, *map, now))
		{
			if (npc* fresh = find_npc(id))
			{
				show_fresh_creature(*fresh, now, map_has_player);
			}
		}
	}

	int world_runtime::random_alive_on(std::int64_t map_id) const
	{
		const auto found = m_random_alive_per_map.find(map_id);
		return found != m_random_alive_per_map.end() ? found->second : 0;
	}

	int world_runtime::creatures_on(std::int64_t map_id) const
	{
		const auto found = m_creatures_per_map.find(map_id);
		return found != m_creatures_per_map.end() ? found->second : 0;
	}

	int world_runtime::map_room(std::int64_t map_id) const
	{
		return std::max(0, m_creatures.creature_limit_of(map_id) - creatures_on(map_id));
	}

	void world_runtime::count_alive(const npc& subject, int change)
	{
		m_creatures_per_map[subject.map_id] += change; // every kind, a summon too: all count against the map's limit
		if (subject.is_summon())
		{
			return; // a summon fills no spawn
		}
		if (subject.random_spawn)
		{
			m_random_alive_per_map[subject.map_id] += change;
			return;
		}
		m_alive_per_spawn[subject.spawn_id] += change;
	}

	std::vector<std::uint32_t> world_runtime::spawn_random_group(const random_spawn_rule& rule,
	                                                             const hb::shared::game::map_data& map, double now)
	{
		std::vector<std::uint32_t> group;
		// The random cap and the map's creature limit both bound the group, followers included (HB-0416).
		const int room = std::min(rule.spawn_limit - random_alive_on(rule.map_id), map_room(rule.map_id));
		if (room <= 0)
		{
			return group;
		}
		const random_spawn_member& member = pick_random_member(rule);
		const creature_template* tmpl = m_creatures.template_of(member.creature_id);
		const std::optional<hb::shared::game::tile_coord> lead = pick_random_spawn_tile(rule, map);
		if (tmpl == nullptr || !lead.has_value())
		{
			return group;
		}
		// Followers count against both caps: a group that would overrun either brings fewer.
		const int followers = std::min(m_roll.range(member.followers_min, member.followers_max), room - 1);
		group.push_back(add_random_creature(rule, *tmpl, *lead, now));
		for (const hb::shared::game::tile_coord& tile : pick_follower_tiles(rule, map, *lead, followers))
		{
			group.push_back(add_random_creature(rule, *tmpl, tile, now));
		}
		return group;
	}

	std::uint32_t world_runtime::add_random_creature(const random_spawn_rule& rule, const creature_template& tmpl,
	                                                 hb::shared::game::tile_coord tile, double now)
	{
		creature_spawn_def no_spawner; // spawn_id 0 and a random facing: no creature_spawns row owns it
		no_spawner.map_id = rule.map_id;
		no_spawner.creature_id = tmpl.id;
		npc instance = roll_creature(no_spawner, tmpl, tile.x, tile.y, spawn_kind::random);
		instance.random_spawn = true;
		return add_npc(std::move(instance), now, spawn_kind::random).entity.id();
	}

	bool world_runtime::random_spawn_tile_usable(const random_spawn_rule& rule, const hb::shared::game::map_data& map,
	                                             int x, int y) const
	{
		// Walkable, free, no teleport underfoot, and no living player nearer than the rule allows (1999: 7 tiles).
		return map.is_passable(x, y) && !tile_occupied(rule.map_id, x, y, 0) &&
		       !m_maps.teleport_at(rule.map_id, x, y).has_value() &&
		       !m_tiles.any_within(rule.map_id, x, y, rule.min_player_distance_tiles - 1,
		                           tile_index::occupant_kind::player);
	}

	std::optional<hb::shared::game::tile_coord> world_runtime::pick_random_spawn_tile(
		const random_spawn_rule& rule, const hb::shared::game::map_data& map)
	{
		for (int attempt = 0; attempt < random_spawn_tile_attempts && map.width > 0 && map.height > 0; ++attempt)
		{
			const int x = m_roll.range(0, map.width - 1);
			const int y = m_roll.range(0, map.height - 1);
			if (random_spawn_tile_usable(rule, map, x, y))
			{
				return hb::shared::game::tile_coord{x, y};
			}
		}
		return std::nullopt;
	}

	std::vector<hb::shared::game::tile_coord> world_runtime::pick_follower_tiles(
		const random_spawn_rule& rule, const hb::shared::game::map_data& map, hb::shared::game::tile_coord lead,
		int count)
	{
		std::vector<hb::shared::game::tile_coord> picked;
		for (int ring = 1; ring <= random_follower_reach_tiles && static_cast<int>(picked.size()) < count; ++ring)
		{
			std::vector<hb::shared::game::tile_coord> usable;
			for (int dy = -ring; dy <= ring; ++dy)
			{
				for (int dx = -ring; dx <= ring; ++dx)
				{
					const bool on_ring = std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy) == ring;
					if (on_ring && random_spawn_tile_usable(rule, map, lead.x + dx, lead.y + dy))
					{
						usable.push_back({lead.x + dx, lead.y + dy});
					}
				}
			}
			// A random pick from the ring each time, so a group never lines up the same way.
			while (!usable.empty() && static_cast<int>(picked.size()) < count)
			{
				const auto index = static_cast<std::size_t>(m_roll.range(0, static_cast<int>(usable.size()) - 1));
				picked.push_back(usable[index]);
				usable.erase(usable.begin() + static_cast<std::ptrdiff_t>(index));
			}
		}
		return picked;
	}

	void world_runtime::respawn_spawn(const creature_spawn_def& spawn, double now, bool map_has_player)
	{
		const auto found = m_alive_per_spawn.find(spawn.id);
		// A map at its creature limit (HB-0416) counts as at cap: no countdown runs until a place frees.
		const bool under_cap = (found != m_alive_per_spawn.end() ? found->second : 0) < spawn.spawn_limit &&
		                       map_room(spawn.map_id) > 0;
		if (!countdown_ran_out(m_spawn_respawn_time, spawn.id, under_cap, spawn.respawn_delay_ms, now))
		{
			return;
		}
		// the countdown elapsed: roll one fresh instance and stream it to nearby observers so it appears
		const hb::shared::game::map_data* map = m_maps.map_of(spawn.map_id);
		npc* fresh = map != nullptr ? spawn_one(spawn, *map) : nullptr;
		if (fresh != nullptr)
		{
			show_fresh_creature(*fresh, now, map_has_player);
		}
	}

	void world_runtime::activate_fresh_spawn(npc& fresh, double now, bool map_has_player)
	{
		// It walks off its spawn tile out of sight; a player who comes near keeps it going past the window.
		const double fresh_spawn_window_end = now + m_creature_tuning.spawn_active_seconds;
		// Without a player in its map's boot window, stay active until that window closes.
		const double until =
			map_has_player ? fresh_spawn_window_end : std::max(fresh_spawn_window_end, boot_window_end_of(fresh.map_id, now));
		activate_creature(fresh, now, until);
	}

	void world_runtime::activate_creature(npc& subject, double now, double until)
	{
		if (m_activity.activate(subject, until))
		{
			start_awake(subject, now, scripts::wake_cause::fresh_spawn);
		}
	}

	void world_runtime::open_boot_window(double now)
	{
		m_boot_window_cost = boot_window_cost{};
		plan_boot_rounds(now);
		m_boot_spawn_window_end_seconds =
			(m_boot_rounds.empty() ? now : m_boot_rounds.back().start_seconds) + m_creature_tuning.boot_spawn_window_seconds;
		wake_boot_rounds(now);
	}

	// A map added after boot (none is today: the maps load once, in the constructor) belongs to no round, so it
	// behaves as after the window closes: asleep and not respawning until a player is in it.
	void world_runtime::plan_boot_rounds(double now)
	{
		m_boot_rounds.clear();
		m_boot_next_round = 0;
		m_boot_map_start_seconds.clear();
		// Ordered by map id, the later rounds' order: stable across boots, whatever the creature counts drift to.
		std::map<std::int64_t, std::size_t> live_per_map;
		for (const map_identity& loaded : m_maps.loaded_maps())
		{
			live_per_map[loaded.id] = 0; // a map with no creature yet still opens for respawn
		}
		for (const npc& subject : m_npcs)
		{
			if (!subject.dead)
			{
				++live_per_map[subject.map_id];
			}
		}
		boot_round homes;
		boot_round towns;
		std::vector<boot_round> rest;
		for (const auto& [map_id, count] : live_per_map)
		{
			boot_round* round = nullptr;
			if (map_id == m_starting_map_id || map_id == m_aresden_home_map_id || map_id == m_elvine_home_map_id)
			{
				round = &homes;
			}
			else if (town_of_map(map_id).has_value())
			{
				round = &towns;
			}
			else
			{
				if (rest.empty() || (rest.back().creatures != 0 && rest.back().creatures + count > boot_round_creature_budget))
				{
					rest.emplace_back();
				}
				round = &rest.back();
			}
			round->map_ids.push_back(map_id);
			round->creatures += count;
		}
		const auto append = [this, now](boot_round&& round)
		{
			if (round.map_ids.empty())
			{
				return; // no gap left for a round with nothing to open
			}
			round.start_seconds = now + static_cast<double>(m_boot_rounds.size()) * boot_round_interval_seconds();
			for (const std::int64_t map_id : round.map_ids)
			{
				m_boot_map_start_seconds[map_id] = round.start_seconds;
			}
			m_boot_rounds.push_back(std::move(round));
		};
		append(std::move(homes));
		append(std::move(towns));
		for (boot_round& round : rest)
		{
			append(std::move(round));
		}
	}

	void world_runtime::wake_boot_rounds(double now)
	{
		while (m_boot_next_round < m_boot_rounds.size() && m_boot_rounds[m_boot_next_round].start_seconds <= now)
		{
			boot_round& round = m_boot_rounds[m_boot_next_round];
			++m_boot_next_round;
			const std::unordered_set<std::int64_t> maps(round.map_ids.begin(), round.map_ids.end());
			// From max(now, start): a stalled tick that wakes several rounds still gives each its full window.
			const double until = std::max(now, round.start_seconds) + m_creature_tuning.boot_spawn_window_seconds;
			for (npc& subject : m_npcs)
			{
				if (!subject.dead && maps.contains(subject.map_id))
				{
					activate_creature(subject, now, until);
					++round.woken;
				}
			}
			m_boot_window_cost.activated += round.woken;
		}
	}

	void world_runtime::note_boot_window_tick(double now, double sim_seconds)
	{
		if (m_boot_window_cost.reported)
		{
			return;
		}
		const bool inside = now < m_boot_spawn_window_end_seconds;
		sim_tick_cost& part = inside ? m_boot_window_cost.inside : m_boot_window_cost.after;
		++part.ticks;
		part.total_seconds += sim_seconds;
		part.max_seconds = std::max(part.max_seconds, sim_seconds);
		if (now < m_boot_spawn_window_end_seconds + boot_window_report_after_seconds)
		{
			return;
		}
		// Once a boot: what the window cost the sim tick, against the seconds after it, and what is still awake.
		const auto mean_ms = [](const sim_tick_cost& cost)
		{
			return cost.ticks != 0 ? cost.total_seconds / static_cast<double>(cost.ticks) * units::milliseconds_per_second
			                       : 0.0;
		};
		const boot_window_cost& cost = m_boot_window_cost;
		log::info("world: boot window - {} creature(s) woken in {} round(s) {:.0f} s apart, each active for {:.0f} s "
		          "({:.0f} s in all): sim tick mean {:.3f} ms, max {:.3f} ms over {} tick(s); the {:.0f} s after it: mean "
		          "{:.3f} ms, max {:.3f} ms over {} tick(s); {} creature(s) still awake",
		          cost.activated, m_boot_rounds.size(), boot_round_interval_seconds(),
		          m_creature_tuning.boot_spawn_window_seconds,
		          m_boot_rounds.empty() ? 0.0 : m_boot_spawn_window_end_seconds - m_boot_rounds.front().start_seconds,
		          mean_ms(cost.inside),
		          cost.inside.max_seconds * units::milliseconds_per_second, cost.inside.ticks,
		          boot_window_report_after_seconds, mean_ms(cost.after),
		          cost.after.max_seconds * units::milliseconds_per_second, cost.after.ticks, m_activity.awake().size());
		m_boot_window_cost.reported = true;
	}

	std::optional<hb::shared::game::tile_coord> world_runtime::pick_spawn_tile(
		const creature_spawn_def& spawn, const hb::shared::game::map_data& map)
	{
		// The spawn rectangle, (range_x, range_y) plus extent; an empty one is the anchor tile.
		const int origin_x = spawn.range_width > 0 ? spawn.range_x : spawn.point_x;
		const int origin_y = spawn.range_height > 0 ? spawn.range_y : spawn.point_y;
		const int width = spawn.range_width > 0 ? spawn.range_width : 1;
		const int height = spawn.range_height > 0 ? spawn.range_height : 1;

		const std::int64_t map_id = spawn.map_id;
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

	npc& world_runtime::add_npc(npc instance, double now, spawn_kind kind)
	{
		if (!instance.dead)
		{
			count_alive(instance, 1);
		}
		m_npc_slots[instance.entity.id()] = m_npcs.size();
		m_npcs.push_back(std::move(instance));
		npc& placed = m_npcs.back();
		m_activity.enlist(placed, now);
		sync_tile(placed);
		start_mana_regen_clock(placed, now);
		on_creature_spawned(placed, kind, now);
		return placed;
	}

	void world_runtime::remove_npc(std::uint32_t object_id, scripts::despawn_reason reason)
	{
		const auto found = m_npc_slots.find(object_id);
		if (found == m_npc_slots.end())
		{
			return;
		}
		const std::size_t slot = found->second;
		// Its scripts hear it go before their instances are torn down.
		static_cast<void>(fire_hook<scripts::hook_creature_before_despawn>(
			m_npcs[slot], m_now_seconds, [reason](const scripts::hook_context& context)
			{ return scripts::hook_creature_before_despawn{.context = context, .reason = reason}; }));
		m_scripts.destroy_creature(m_npcs[slot]); // its script instances go with it (HB-0395)
		m_pending_swings.erase(object_id); // HB-0637: a despawned creature lands no blow; its vanish says why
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
