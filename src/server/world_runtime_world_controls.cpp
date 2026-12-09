#include "world_runtime.h"

#include "persistence_player.h"

#include "shared/util/ascii.h"
#include "shared/util/log.h"
#include "shared/util/unix_time.h"
#include "shared/util/units.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// The world runtime's world controls (HB-0568): the offline demo's commands over the game's own paths.
// Members declared in world_runtime.h. World thread only.

namespace hb::server
{

	std::optional<std::int64_t> world_runtime::map_of_character(std::int64_t character_id) const
	{
		const client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return std::nullopt;
		}
		return session->map_id;
	}

	bool world_runtime::set_weather(std::int64_t map_id, sky_service::weather_kind kind, double intensity)
	{
		return m_sky.force_weather(map_id, kind, intensity, m_sky.config().dwell_max_seconds, m_now_seconds);
	}

	bool world_runtime::set_weather_level(std::int64_t map_id, double level)
	{
		return m_sky.force_weather_level(map_id, level, m_sky.config().dwell_max_seconds, m_now_seconds);
	}

	std::optional<double> world_runtime::weather_level_of(std::int64_t map_id) const
	{
		return m_sky.weather_level_of(map_id);
	}

	std::optional<double> world_runtime::snow_depth_of(std::int64_t map_id) const
	{
		return m_sky.snow().depth_of(m_sky.resolve_reference(map_id));
	}

	bool world_runtime::set_snow_depth(std::int64_t map_id, double depth)
	{
		const std::int64_t shown = m_sky.resolve_reference(map_id);
		if (!m_sky.snow().set_depth(shown, depth))
		{
			return false;
		}
		enqueue_snow_save(false); // the GM's depth survives a crash right away, past the per-map throttle
		return true;
	}

	void world_runtime::set_season_date(std::optional<std::chrono::year_month_day> date)
	{
		// a snow/rain flip marks every map, and the next sky push carries it
		m_sky.snow().set_date_override(date);
	}

	void world_runtime::set_time_of_day(double hour)
	{
		m_sky.set_time01(hour / hours_per_day);
		push_world_clock();
	}

	bool world_runtime::set_day_length(double minutes)
	{
		if (!(minutes > 0.0))
		{
			return false;
		}
		sky_config config = m_sky.config();
		config.day_cycle_seconds = minutes * hb::shared::units::seconds_per_minute;
		static_cast<void>(m_sky.reconfigure(config));
		push_world_clock();
		return true;
	}

	void world_runtime::set_clock_paused(bool paused)
	{
		m_sky.set_clock_paused(paused);
		push_world_clock(); // paused, the push carries no pace and the client holds
	}

	int world_runtime::respawn_all()
	{
		const std::unordered_set<std::int64_t> occupied = player_maps();
		int placed = 0;
		for (const creature_spawn_def& spawn : m_creatures.spawns())
		{
			const hb::shared::game::map_data* map = m_maps.map_of(spawn.map_id);
			if (map == nullptr)
			{
				continue;
			}
			m_spawn_respawn_time.erase(spawn.id);
			const bool map_has_player = occupied.contains(spawn.map_id);
			while (m_alive_per_spawn[spawn.id] < spawn.spawn_limit)
			{
				npc* fresh = spawn_one(spawn, *map);
				if (fresh == nullptr)
				{
					break; // no tile, or the map holds its creature limit
				}
				show_fresh_creature(*fresh, m_now_seconds, map_has_player);
				++placed;
			}
		}
		for (const random_spawn_rule& rule : m_creatures.random_spawns())
		{
			const hb::shared::game::map_data* map = m_maps.map_of(rule.map_id);
			if (map == nullptr)
			{
				continue;
			}
			m_random_respawn_time.erase(rule.map_id);
			const bool map_has_player = occupied.contains(rule.map_id);
			while (random_alive_on(rule.map_id) < rule.spawn_limit)
			{
				const std::vector<std::uint32_t> group = spawn_random_group(rule, *map, m_now_seconds);
				if (group.empty())
				{
					break;
				}
				for (const std::uint32_t id : group)
				{
					if (npc* fresh = find_npc(id))
					{
						show_fresh_creature(*fresh, m_now_seconds, map_has_player);
						++placed;
					}
				}
			}
		}
		log::info("world control: respawn placed {} creature(s)", placed);
		return placed;
	}

	int world_runtime::spawn_creature(std::int64_t character_id, int creature_id, int count, bool with_modifiers)
	{
		const client_session* session = find_session_by_character(character_id);
		const creature_template* tmpl = m_creatures.template_of(creature_id);
		const hb::shared::game::map_data* map = session != nullptr ? m_maps.map_of(session->map_id) : nullptr;
		if (map == nullptr || tmpl == nullptr)
		{
			return 0;
		}
		const std::int64_t map_id = session->map_id;
		const int origin_x = session->entity.tile_x();
		const int origin_y = session->entity.tile_y();
		const int reserve =
			m_creatures.creature_limit_of(map_id) * world_control_spawn_reserve_percent / world_control_percent_whole;
		int placed = 0;
		while (placed < count && map_room(map_id) > reserve)
		{
			int x = 0;
			int y = 0;
			if (!find_free_tile_near(origin_x, origin_y, world_control_spawn_radius_tiles,
			                         [this, map, map_id](int tile_x, int tile_y)
			                         { return map->is_passable(tile_x, tile_y) &&
			                                  !tile_occupied(map_id, tile_x, tile_y, 0); },
			                         x, y))
			{
				break;
			}
			// A random spawn's body: no spawner owns it and it is never saved.
			creature_spawn_def no_spawner;
			no_spawner.map_id = map_id;
			no_spawner.creature_id = tmpl->id;
			npc instance = roll_creature(no_spawner, *tmpl, x, y, spawn_kind::random);
			instance.random_spawn = true;
			if (!with_modifiers)
			{
				instance.modifier = {}; // plain: drop what on_creature_rolled picked, before add_npc builds it
			}
			npc& fresh = add_npc(std::move(instance), m_now_seconds, spawn_kind::random);
			show_fresh_creature(fresh, m_now_seconds, true);
			++placed;
		}
		log::info("world control: spawned {} of {} '{}' near character {}", placed, count, tmpl->internal_name,
		          character_id);
		return placed;
	}

	const creature_template* world_runtime::creature_by_ref(std::string_view text) const
	{
		int id = 0;
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), id);
		if (error == std::errc{} && end == text.data() + text.size())
		{
			return m_creatures.template_of(id);
		}
		for (const auto& [template_id, tmpl] : m_creatures.templates())
		{
			if (tmpl.internal_name == text)
			{
				return &tmpl;
			}
		}
		return nullptr;
	}

	int world_runtime::clear_creatures()
	{
		std::vector<std::uint32_t> ids;
		for (const npc& subject : m_npcs)
		{
			if (!subject.is_summon())
			{
				ids.push_back(subject.entity.id());
			}
		}
		// After the walk: retiring edits the list it reads.
		for (const std::uint32_t id : ids)
		{
			retire_creature(id, scripts::despawn_reason::cleared);
		}
		log::info("world control: cleared {} creature(s)", ids.size());
		return static_cast<int>(ids.size());
	}

	int world_runtime::kill_creatures_near(std::int64_t character_id, int radius_tiles)
	{
		client_session* killer = find_session_by_character(character_id);
		if (killer == nullptr || radius_tiles < 1)
		{
			return 0;
		}
		struct in_reach
		{
			std::uint32_t id = 0;
			int distance = 0;
		};
		std::vector<in_reach> found;
		for (const npc& subject : m_npcs)
		{
			if (subject.dead || subject.is_summon() || subject.map_id != killer->map_id || refuses_harm(subject))
			{
				continue;
			}
			const int distance = std::max(std::abs(subject.entity.tile_x() - killer->entity.tile_x()),
			                              std::abs(subject.entity.tile_y() - killer->entity.tile_y()));
			if (distance <= radius_tiles)
			{
				found.push_back({subject.entity.id(), distance});
			}
		}
		// After the walk: a kill's hooks can grow the list it reads. Each is looked up again by id.
		int killed = 0;
		for (const in_reach& entry : found)
		{
			npc* victim = find_npc(entry.id);
			if (victim == nullptr || victim->dead)
			{
				continue;
			}
			const int remaining = victim->current_hp;
			const health_outcome outcome =
				apply_health_delta(*victim, -remaining, struck_by(*killer), nullptr, m_now_seconds, damage_delivery::other);
			killed += outcome.killed ? 1 : 0;
		}
		log::info("world control: character {} killed {} creature(s) within {} tile(s)", character_id, killed, radius_tiles);
		return killed;
	}

	bool world_runtime::set_spawn_rate(double percent)
	{
		if (!(percent > 0.0))
		{
			return false;
		}
		m_creature_tuning.respawn_rate_factor = percent / spawn_rate_percent_normal;
		// A running countdown keeps the rate it started with; dropped, each starts again at this one.
		m_spawn_respawn_time.clear();
		m_random_respawn_time.clear();
		return true;
	}

	bool world_runtime::heal(std::int64_t character_id)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr || session->dead)
		{
			return false;
		}
		if (session->current_hp < session->max_hp)
		{
			static_cast<void>(apply_health_delta(*session, session->max_hp - session->current_hp, health_source{},
			                                     nullptr, m_now_seconds));
		}
		static_cast<void>(apply_pool_delta(*session, hb::shared::game::stat_pool::mp,
		                                   session->max_mp - session->current_mp));
		static_cast<void>(apply_pool_delta(*session, hb::shared::game::stat_pool::sp,
		                                   session->max_sp - session->current_sp));
		return true;
	}

	std::int64_t world_runtime::give_gold(std::int64_t character_id, std::int64_t amount)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr || amount <= 0 || !gold_fits(*session, amount))
		{
			return 0;
		}
		write_unit unit = atomic_unit(unit_world_control_grant);
		const bag_mark before = mark_bag(*session); // HB-0845: a refused grant leaves the bag
		const std::int64_t granted = grant_gold(*session, amount, gold_source::granted, unit);
		ledger_mint(unit, bag_of(character_id), m_items.gold_item_id(), granted, ledger_source::gm_command); // HB-0887
		undo_bag_on_refusal(unit, *session, before);
		enqueue_player_unit(session->character_id, std::move(unit));
		send_inventory_snapshot(*session);
		return granted;
	}

	int world_runtime::give_item(std::int64_t character_id, int item_id, int quantity)
	{
		std::vector<item_row_change> rows;
		return give_item(character_id, item_id, quantity, false, rows);
	}

	std::unordered_map<std::uint64_t, std::int64_t> world_runtime::row_quantities(
		const std::vector<hb::shared::net::inventory_item>& inventory, int item_id)
	{
		std::unordered_map<std::uint64_t, std::int64_t> quantities;
		for (const hb::shared::net::inventory_item& owned : inventory)
		{
			if (static_cast<int>(owned.item_id) == item_id)
			{
				quantities[owned.id] = owned.quantity;
			}
		}
		return quantities;
	}

	namespace
	{
		// The uiid of each held row of `item_id` (0 for a stack), read before a change so a row it removes keeps one.
		std::unordered_map<std::uint64_t, std::uint32_t> row_uiids(
			const std::vector<hb::shared::net::inventory_item>& inventory, int item_id)
		{
			std::unordered_map<std::uint64_t, std::uint32_t> uiids;
			for (const hb::shared::net::inventory_item& owned : inventory)
			{
				if (static_cast<int>(owned.item_id) == item_id)
				{
					uiids[owned.id] = owned.uiid;
				}
			}
			return uiids;
		}

		// Each row whose quantity moved between `before` and now, with the size of the move (a vanished row moved
		// its whole quantity, under the uiid `before_uiids` read), lowest row id first.
		void collect_row_changes(const std::unordered_map<std::uint64_t, std::int64_t>& before,
		                         const std::unordered_map<std::uint64_t, std::uint32_t>& before_uiids,
		                         const std::vector<hb::shared::net::inventory_item>& inventory, int item_id,
		                         std::vector<world_runtime::item_row_change>& rows)
		{
			const std::unordered_map<std::uint64_t, std::int64_t> after = world_runtime::row_quantities(inventory, item_id);
			for (const auto& [row_id, quantity] : after)
			{
				const auto was = before.find(row_id);
				const std::int64_t moved = quantity - (was != before.end() ? was->second : 0);
				if (moved != 0)
				{
					const auto held = std::ranges::find(inventory, row_id, &hb::shared::net::inventory_item::id);
					rows.push_back({.row_id = static_cast<std::int64_t>(row_id),
					                .quantity = moved > 0 ? moved : -moved,
					                .uiid = held != inventory.end() ? held->uiid : 0});
				}
			}
			for (const auto& [row_id, quantity] : before)
			{
				if (!after.contains(row_id))
				{
					const auto was = before_uiids.find(row_id);
					rows.push_back({.row_id = static_cast<std::int64_t>(row_id),
					                .quantity = quantity,
					                .uiid = was != before_uiids.end() ? was->second : 0});
				}
			}
			std::ranges::sort(rows, {}, &world_runtime::item_row_change::row_id);
		}
	} // namespace

	world_runtime::command_intake world_runtime::command_intake_of(const client_session& session,
	                                                               const item_definition& def, int quantity,
	                                                               bool overfill, int affix_id) const
	{
		using hb::shared::game::item_type;
		command_intake intake;
		if (quantity <= 0)
		{
			return intake;
		}
		if (static_cast<item_type>(def.item_type) == item_type::currency)
		{
			// a currency takes no slot: its one stack, as every other way in
			const bag_intake bag = bag_intake_of(session, def, quantity);
			intake.topped_up = bag.topped_up;
			intake.minted = bag.accepted - bag.topped_up;
			intake.new_rows = intake.minted > 0 ? 1 : 0;
			return intake;
		}
		const int cap = stack_cap(def);
		if (cap > 1)
		{
			if (const hb::shared::net::inventory_item* held = bag_stack_of(session, def.id))
			{
				intake.topped_up = std::clamp(cap - static_cast<int>(held->quantity), 0, quantity);
			}
		}
		constexpr int wire_bound = static_cast<int>(hb::shared::net::max_inventory_items);
		const int limit = m_ground.inventory_max;
		const int slot_ceiling =
			overfill ? std::min(limit * gm_force_bag_ceiling_numerator / gm_force_bag_ceiling_denominator, wire_bound)
			         : limit;
		const int free_slots = std::max(0, std::min(slot_ceiling - bag_slots_used(session), rows_free(session)));
		const int rest = quantity - intake.topped_up;
		const int rows_wanted = cap > 1 ? (rest + cap - 1) / cap : rest;
		intake.new_rows = std::min(rows_wanted, free_slots);
		intake.minted = std::min(rest, intake.new_rows * std::max(cap, 1));
		// HB-0843: an owned uniqueness group caps the grant, --force included (it lifts the bag limit only). A grouped
		// type never stacks, so one row is one copy.
		const int unique_room = owned_unique_room(session, def, affix_id);
		if (unique_room < intake.minted)
		{
			log::info("world: a grant of {}x '{}' to character {} is capped at {} by a unique group", quantity,
			          def.item_name, session.character_id, unique_room);
			intake.minted = unique_room;
			intake.new_rows = std::min(intake.new_rows, unique_room);
		}
		return intake;
	}

	int world_runtime::give_item(std::int64_t character_id, int item_id, int quantity, bool overfill,
	                             std::vector<item_row_change>& rows, const gm_issue& issuer)
	{
		item_identity identity; // HB-0885: made by a GM command, its audit row the origin
		identity.creation = {.kind = item_origin_kind::gm_command, .ref = issuer.log_id, .maker = issuer.character_id};
		client_session* session = find_session_by_character(character_id);
		const item_definition* def = m_items.definition_of(item_id);
		if (session == nullptr || def == nullptr || quantity <= 0)
		{
			return 0;
		}
		const std::unordered_map<std::uint64_t, std::int64_t> before = row_quantities(session->inventory, item_id);
		const std::unordered_map<std::uint64_t, std::uint32_t> before_uiids = row_uiids(session->inventory, item_id);
		int granted = 0;
		if (item_id == m_items.gold_item_id())
		{
			granted = static_cast<int>(give_gold(character_id, quantity));
		}
		else
		{
			const command_intake intake = command_intake_of(*session, *def, quantity, overfill, hb::shared::game::no_affix);
			if (intake.topped_up + intake.minted <= 0)
			{
				return 0;
			}
			write_unit unit = atomic_unit(unit_world_control_grant);
			const hb::shared::util::unix_seconds now = hb::shared::util::now_unix_seconds();
			const bag_mark marked = mark_bag(*session); // HB-0845: a refused grant leaves the bag
			if (intake.topped_up > 0)
			{
				granted = grant_item(*session, *def, intake.topped_up, def->max_durability, m_item_ids, now, unit,
				                     item_origin::granted, false, 0, std::nullopt, identity);
			}
			// minted directly, so a held (now full) stack never stops the new rows intake approved
			granted += mint_item_rows(*session, *def, intake.minted, intake.new_rows, def->max_durability, m_item_ids,
			                          now, unit, item_origin::granted, false, 0, std::nullopt, identity);
			ledger_mint(unit, bag_of(character_id), item_id, granted, ledger_source::gm_command); // HB-0887
			undo_bag_on_refusal(unit, *session, marked);
			enqueue_player_unit(session->character_id, std::move(unit));
			send_inventory_snapshot(*session);
		}
		collect_row_changes(before, before_uiids, session->inventory, item_id, rows);
		return granted;
	}

	int world_runtime::give_affixed_item(std::int64_t character_id, int item_id, int quantity, bool overfill,
	                                     const affix_grant& grant, std::vector<item_row_change>& rows,
	                                     const gm_issue& issuer)
	{
		item_identity identity; // HB-0885: made by a GM command, its audit row the origin
		identity.creation = {.kind = item_origin_kind::gm_command, .ref = issuer.log_id, .maker = issuer.character_id};
		client_session* session = find_session_by_character(character_id);
		const item_definition* def = m_items.definition_of(item_id);
		if (session == nullptr || def == nullptr || quantity <= 0 || stack_cap(*def) > 1)
		{
			return 0;
		}
		const std::unordered_map<std::uint64_t, std::int64_t> before = row_quantities(session->inventory, item_id);
		const std::unordered_map<std::uint64_t, std::uint32_t> before_uiids = row_uiids(session->inventory, item_id);
		const command_intake intake =
			command_intake_of(*session, *def, quantity, overfill, grant.affix != nullptr ? grant.affix->id : hb::shared::game::no_affix);
		if (intake.minted <= 0)
		{
			return 0;
		}
		write_unit unit = atomic_unit(unit_world_control_grant);
		const hb::shared::util::unix_seconds now = hb::shared::util::now_unix_seconds();
		const bag_mark marked = mark_bag(*session); // HB-0845: a refused grant leaves the bag
		constexpr int one_copy = 1;
		int granted = 0;
		for (int copy = 0; copy < intake.minted; ++copy)
		{
			// each copy rolled on its own (E.14), or the placed affix (F.5; the caller checked that it admits the item)
			const std::optional<hb::shared::game::item_affix_roll> roll =
				grant.store != nullptr ? roll_affix_from(*grant.store, *def)
				: grant.affix != nullptr ? std::optional(hb::shared::game::item_affix_roll{.affix_id = grant.affix->id})
				                         : std::nullopt;
			// HB-0843: each copy against the groups its own affix reaches (a rolled one is known only now); the copies
			// already minted are held, so they count
			if (const std::optional<int> group =
			        owned_limit_breach(*session, *def, roll.has_value() ? roll->affix_id : 0, one_copy))
			{
				log::info("world: an affixed grant of '{}' to character {} stops at {} - past unique group {}",
				          def->item_name, character_id, granted, *group);
				break;
			}
			const std::optional<item_affix_copy> affix =
				roll.has_value() ? std::optional<item_affix_copy>(affix_copy_of(*def, *roll)) : std::nullopt;
			const int minted = mint_item_rows(*session, *def, one_copy, one_copy, fresh_durability(*def, roll), m_item_ids,
			                                  now, unit, item_origin::granted, false, 0, affix, identity);
			if (minted <= 0)
			{
				break; // the snapshot's row bound
			}
			granted += minted;
		}
		undo_bag_on_refusal(unit, *session, marked);
		enqueue_player_unit(session->character_id, std::move(unit));
		send_inventory_snapshot(*session);
		collect_row_changes(before, before_uiids, session->inventory, item_id, rows);
		for (item_row_change& row : rows)
		{
			const std::optional<hb::shared::game::item_affix_roll> held =
				item_affix_of(*session, static_cast<std::uint64_t>(row.row_id));
			row.affix_id = static_cast<std::uint16_t>(held.has_value() ? held->affix_id : hb::shared::game::no_affix);
		}
		return granted;
	}

	int world_runtime::take_item(std::int64_t character_id, int item_id, int quantity,
	                             std::vector<item_row_change>& rows)
	{
		using hb::shared::game::item_type;
		client_session* session = find_session_by_character(character_id);
		const item_definition* def = m_items.definition_of(item_id);
		if (session == nullptr || def == nullptr || quantity <= 0)
		{
			return 0;
		}
		const std::unordered_map<std::uint64_t, std::int64_t> before = row_quantities(session->inventory, item_id);
		const std::unordered_map<std::uint64_t, std::uint32_t> before_uiids = row_uiids(session->inventory, item_id);
		write_unit unit = atomic_unit(unit_item_remove);
		const bag_mark marked = mark_bag(*session); // HB-0845: a refused removal gives the rows back
		std::int64_t removed = 0;
		bool worn_left = false;
		if (static_cast<item_type>(def->item_type) == item_type::currency)
		{
			removed = std::min<std::int64_t>(quantity, spendable_currency(*session, item_id)); // HB-0885: never the escrow
			if (removed > 0 && !spend_currency(*session, item_id, removed, unit, ledger_sink::gm_command))
			{
				removed = 0;
			}
		}
		else
		{
			std::vector<std::uint64_t> row_ids;
			for (const hb::shared::net::inventory_item& owned : session->inventory)
			{
				// HB-0885: a whole copy the verdict holds is not taken; the verdict settles it
				if (static_cast<int>(owned.item_id) == item_id &&
				    (owned.location == location_inventory || owned.location == location_equipped) &&
				    !item_frozen(uiid_of(owned)))
				{
					row_ids.push_back(owned.id);
				}
			}
			std::ranges::sort(row_ids);
			const hb::shared::util::unix_seconds now = hb::shared::util::now_unix_seconds();
			for (const std::uint64_t row_id : row_ids)
			{
				if (removed >= quantity)
				{
					break;
				}
				const auto found = find_inventory_item(*session, row_id);
				const std::int64_t held = found->quantity;
				const std::int64_t take = std::min<std::int64_t>(held, quantity - removed);
				worn_left = worn_left || (take >= held && found->location == location_equipped);
				const bool affixed = session->item_affixes.contains(row_id);
				const item_uiid uiid = uiid_of(*found); // the removal below may erase the row
				keep_or_remove_owned_stack(*session, found, static_cast<int>(held - take), now, unit,
				                           item_departure::removed);
				if (!affixed)
				{
					ledger_burn(unit, bag_of(character_id), item_id, take, ledger_sink::gm_command); // HB-0887
				}
				if (take >= held)
				{
					queue_whole_item_destroyed(unit, uiid, *def, affixed, item_holder::player_items); // HB-0885
				}
				removed += take;
			}
		}
		if (removed <= 0)
		{
			return 0;
		}
		undo_bag_on_refusal(unit, *session, marked);
		enqueue_player_unit(session->character_id, std::move(unit));
		send_inventory_snapshot(*session);
		if (worn_left)
		{
			broadcast_equipment_change(*session); // observers drop the on-character overlay
		}
		collect_row_changes(before, before_uiids, session->inventory, item_id, rows);
		log::info("world control: took {} of item {} ('{}') from character {}", removed, item_id, def->item_name,
		          character_id);
		return static_cast<int>(removed);
	}

	std::optional<std::int64_t> world_runtime::character_by_name(std::string_view name) const
	{
		const client_session* session = find_session_by_name(name);
		if (session == nullptr)
		{
			return std::nullopt;
		}
		return session->character_id;
	}

	world_runtime::client_session* world_runtime::find_session_by_name(std::string_view name)
	{
		for (client_session& client : m_clients)
		{
			if (client.entered && hb::shared::ascii::iequals(client.name, name))
			{
				return &client;
			}
		}
		return nullptr;
	}

	const world_runtime::client_session* world_runtime::find_session_by_name(std::string_view name) const
	{
		for (const client_session& client : m_clients)
		{
			if (client.entered && hb::shared::ascii::iequals(client.name, name))
			{
				return &client;
			}
		}
		return nullptr;
	}

	const item_definition* world_runtime::item_by_ref(std::string_view text, bool& ambiguous) const
	{
		ambiguous = false;
		int id = 0;
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), id);
		if (error == std::errc{} && end == text.data() + text.size())
		{
			return m_items.definition_of(id);
		}
		const item_definition* match = nullptr;
		for (const auto& [item_id, def] : m_items.definitions())
		{
			if (def.item_name != text)
			{
				continue;
			}
			if (match != nullptr)
			{
				ambiguous = true;
				return nullptr;
			}
			match = &def;
		}
		return match;
	}

	const item_definition* world_runtime::held_item_by_ref(std::int64_t character_id, std::string_view text,
	                                                       bool& ambiguous) const
	{
		const item_definition* def = item_by_ref(text, ambiguous);
		const client_session* session = find_session_by_character(character_id);
		if (!ambiguous || session == nullptr)
		{
			return def;
		}
		ambiguous = false;
		const item_definition* match = nullptr;
		for (const hb::shared::net::inventory_item& owned : session->inventory)
		{
			const item_definition* held = m_items.definition_of(static_cast<int>(owned.item_id));
			const bool takeable =
				held != nullptr && (owned.location == location_inventory || owned.location == location_equipped ||
			                        static_cast<hb::shared::game::item_type>(held->item_type) ==
			                            hb::shared::game::item_type::currency);
			if (!takeable || held == match || held->item_name != text)
			{
				continue;
			}
			if (match != nullptr)
			{
				ambiguous = true;
				return nullptr;
			}
			match = held;
		}
		return match;
	}

	bool world_runtime::award_experience(std::int64_t character_id, std::uint64_t amount)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return false;
		}
		grant_experience(*session, amount, experience_source::other);
		return true;
	}

	bool world_runtime::reset_character(std::int64_t character_id)
	{
		namespace net = hb::shared::net;
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return false;
		}
		// No reset path exists in the game; this is the fresh character check_entry_stats measures against.
		session->stats.level = 1;
		session->experience = 0;
		const std::array<int*, net::character_stat_count> stats = {
			&session->stats.strength, &session->stats.vitality, &session->stats.dexterity,
			&session->stats.intelligence, &session->stats.magic, &session->stats.spirit, &session->stats.agility};
		for (int* stat : stats)
		{
			*stat = net::character_stat_base;
		}
		session->unspent_stat_points = net::character_creation_points;
		recompute_max_pools(*session);
		if (!session->dead)
		{
			session->current_hp = session->max_hp;
			session->current_mp = session->max_mp;
			session->current_sp = session->max_sp;
		}
		static_cast<void>(save_player(*session));
		send_experience(*session);
		send_stats_updated(*session);
		log::info("world control: character {} ('{}') reset to level 1", character_id, session->name);
		return true;
	}

	bool world_runtime::set_invulnerable(std::int64_t character_id, bool on)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return false;
		}
		session->invulnerable = on;
		return true;
	}

	std::optional<bool> world_runtime::invulnerable_of(std::int64_t character_id) const
	{
		const client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return std::nullopt;
		}
		return session->invulnerable;
	}

} // namespace hb::server
