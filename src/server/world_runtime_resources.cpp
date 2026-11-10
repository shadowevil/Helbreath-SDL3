#include "world_runtime.h"

#include "shared/db/cell_readers.h"
#include "shared/game/gameobject.h"
#include "shared/game/profession.h"
#include "shared/net/cache_catalog_columns.h"
#include "schema/models/models.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// The world runtime's resource nodes (HB-0645): spawn areas keep up to N nodes alive in a rectangle, a node is struck
// with attack_request by an equipped tool of its profession, and it vanishes after its hits and returns elsewhere in
// its area after the delay. Area nodes are never stored: a restart refills every area. The dungeon rock spawner
// (HB-0676, world_runtime_rocks.cpp) places its rocks through the same checks and depletion. Members in world_runtime.h.

namespace hb::server
{

	namespace units = hb::shared::units;

	void world_runtime::load_resource_areas(hb::shared::db::database& world)
	{
		namespace net = hb::shared::net;
		using area_columns = net::gameobject_spawn_area_columns;
		using member_columns = net::gameobject_spawn_area_member_columns;
		m_resource_areas.clear();
		const hb::shared::db::row_set areas =
			world.select_rows("gameobject_spawn_areas", net::column_list(area_columns::names), {});
		const bool areas_read = world.last_failure().kind == hb::shared::db::failure_kind::none;
		const hb::shared::db::row_set members =
			world.select_rows("gameobject_spawn_area_members", net::column_list(member_columns::names), {});
		if (!areas_read || world.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			log::warning("resources: the spawn areas could not be read (world migration 0112 required) - no nodes");
			return;
		}
		for (const hb::shared::db::row_set::row_view row : areas)
		{
			resource_area area;
			area.id = hb::shared::db::cell_int(row, area_columns::id);
			area.map_id = hb::shared::db::cell_int(row, area_columns::map_id);
			area.range_x = static_cast<int>(hb::shared::db::cell_int(row, area_columns::range_x));
			area.range_y = static_cast<int>(hb::shared::db::cell_int(row, area_columns::range_y));
			area.range_width = static_cast<int>(hb::shared::db::cell_int(row, area_columns::range_width));
			area.range_height = static_cast<int>(hb::shared::db::cell_int(row, area_columns::range_height));
			area.spawn_limit = static_cast<int>(hb::shared::db::cell_int(row, area_columns::spawn_limit));
			area.respawn_delay_seconds = static_cast<double>(hb::shared::db::cell_int(row, area_columns::respawn_delay_ms)) /
			                             units::milliseconds_per_second;
			if (hb::shared::db::cell_int(row, area_columns::active) == 0)
			{
				continue;
			}
			if (!m_maps.is_active(area.map_id) || area.range_width < 1 || area.range_height < 1 || area.spawn_limit < 1 ||
			    area.respawn_delay_seconds < 0.0)
			{
				log::error("resources: spawn area {} (map id {}, {}x{}, limit {}) is on no active map or outside the "
				           "table's ranges - left out",
				           area.id, area.map_id, area.range_width, area.range_height, area.spawn_limit);
				continue;
			}
			m_resource_areas.push_back(std::move(area));
		}
		for (const hb::shared::db::row_set::row_view row : members)
		{
			const std::int64_t area_id = hb::shared::db::cell_int(row, member_columns::area_id);
			const std::int64_t gameobject_id = hb::shared::db::cell_int(row, member_columns::gameobject_id);
			const int weight = static_cast<int>(hb::shared::db::cell_int(row, member_columns::weight));
			const auto area = std::ranges::find(m_resource_areas, area_id, &resource_area::id);
			const gameobject_definition* definition = m_maps.gameobject_of(gameobject_id);
			if (area == m_resource_areas.end())
			{
				continue; // an inactive or refused area
			}
			if (definition == nullptr || !definition->resource.has_value() || weight < 1)
			{
				log::error("resources: spawn area {} names gameobject id {} (weight {}), which is no resource type "
				           "with a rule - left out",
				           area_id, gameobject_id, weight);
				continue;
			}
			area->members.emplace_back(gameobject_id, weight);
		}
		std::erase_if(m_resource_areas, [](const resource_area& area)
		{
			if (area.members.empty())
			{
				log::warning("resources: spawn area {} has no resource member - left out", area.id);
			}
			return area.members.empty();
		});
		log::info("resources: {} spawn area(s) loaded", m_resource_areas.size());
	}

	void world_runtime::tick_resource_areas(double now)
	{
		for (std::size_t index = 0; index < m_resource_areas.size(); ++index)
		{
			resource_area& area = m_resource_areas[index];
			std::erase_if(area.respawn_due, [now](double due) { return due <= now; });
			const int open_slots = area.spawn_limit - static_cast<int>(area.alive.size()) -
			                       static_cast<int>(area.respawn_due.size());
			for (int slot = 0; slot < open_slots; ++slot)
			{
				if (!place_area_node(index))
				{
					break; // no free tile drawn this tick: try again on the next one
				}
			}
		}
	}

	bool world_runtime::place_area_node(std::size_t area_index)
	{
		resource_area& area = m_resource_areas[area_index];
		int total_weight = 0;
		for (const auto& [gameobject_id, weight] : area.members)
		{
			total_weight += weight;
		}
		for (int attempt = 0; attempt < resource_place_attempts_per_tick; ++attempt)
		{
			int pick = m_roll.range(1, total_weight);
			std::int64_t gameobject_id = area.members.front().first;
			for (const auto& [member_id, weight] : area.members)
			{
				if (pick <= weight)
				{
					gameobject_id = member_id;
					break;
				}
				pick -= weight;
			}
			const int x = area.range_x + m_roll.range(0, area.range_width - 1);
			const int y = area.range_y + m_roll.range(0, area.range_height - 1);
			const resource_placement placement = place_checked_resource_node(area.map_id, gameobject_id, x, y);
			if (placement.refusal == resource_place_refusal::dead_spot)
			{
				if (area.dead_spots_rejected == 0)
				{
					log::info("resources: area {} refused a dead_spot at ({},{}); later ones are only counted", area.id,
					          x, y);
				}
				++area.dead_spots_rejected;
				continue;
			}
			if (!placement.object_id.has_value())
			{
				continue;
			}
			const std::optional<std::uint32_t> placed = placement.object_id;
			const gameobject_definition* definition = m_maps.gameobject_of(gameobject_id);
			area.alive.push_back(*placed);
			m_resource_nodes.insert_or_assign(
				*placed, resource_node_state{.area_index = area_index,
			                                 .hits_left = roll_resource_charges(*definition->resource)});
			restream_objects_on(area.map_id);
			return true;
		}
		return false;
	}

	world_runtime::resource_placement world_runtime::place_checked_resource_node(std::int64_t map_id,
	                                                                          std::int64_t gameobject_id, int x, int y,
	                                                                          dead_spot_flood flood)
	{
		const gameobject_definition* definition = m_maps.gameobject_of(gameobject_id);
		if (definition == nullptr || !m_maps.resource_tile_free(map_id, gameobject_id, x, y))
		{
			return resource_placement{.object_id = std::nullopt, .refusal = resource_place_refusal::tile};
		}
		if (body_on_footprint(map_id, *definition, x, y))
		{
			return resource_placement{.object_id = std::nullopt, .refusal = resource_place_refusal::body};
		}
		const hb::shared::game::map_data* map = m_maps.map_of(map_id);
		if (map == nullptr || is_dead_spot(*map, x, y, definition->footprint, flood))
		{
			return resource_placement{.object_id = std::nullopt, .refusal = resource_place_refusal::dead_spot};
		}
		const std::optional<std::uint32_t> placed = m_maps.place_resource_node(map_id, gameobject_id, x, y);
		return resource_placement{.object_id = placed,
		                          .refusal = placed.has_value() ? resource_place_refusal::none : resource_place_refusal::tile};
	}

	bool world_runtime::body_on_footprint(std::int64_t map_id, const gameobject_definition& definition, int x, int y)
	{
		// nobody may be walled in: no entity on the anchor or any footprint tile, a corpse included (the tile index lists
		// living bodies only, and a node over a corpse would hide it and trap the revived player)
		const auto body_on = [this, map_id](int tile_x, int tile_y)
		{
			return tile_occupied(map_id, tile_x, tile_y, 0) ||
			       std::ranges::any_of(m_clients, [map_id, tile_x, tile_y](const client_session& client)
			                           { return client.entered && client.dead && client.map_id == map_id &&
			                                    client.entity.tile_x() == tile_x && client.entity.tile_y() == tile_y; });
		};
		return body_on(x, y) ||
		       std::ranges::any_of(definition.footprint, [&body_on, x, y](const hb::shared::game::footprint_offset& tile)
		                           { return body_on(x + tile.dx, y + tile.dy); });
	}

	bool world_runtime::is_dead_spot(const hb::shared::game::map_data& map, int x, int y,
	                                 std::span<const hb::shared::game::footprint_offset> footprint, dead_spot_flood flood)
	{
		constexpr int side = dead_spot_search_radius_tiles * 2 + 1;
		constexpr int neighbour_reach = 1; // the ring is always the 8 tiles around a covered one
		const bool corner_cuts = flood == dead_spot_flood::eight_way;
		const auto in_box = [x, y](int tile_x, int tile_y)
		{
			return std::abs(tile_x - x) <= dead_spot_search_radius_tiles &&
			       std::abs(tile_y - y) <= dead_spot_search_radius_tiles;
		};
		const auto cell = [x, y](int tile_x, int tile_y)
		{
			return static_cast<std::size_t>(tile_y - y + dead_spot_search_radius_tiles) * side +
			       static_cast<std::size_t>(tile_x - x + dead_spot_search_radius_tiles);
		};
		// The box's open tiles with the node's tiles blocked: the anchor and every footprint tile.
		std::array<bool, side * side> open{};
		for (int tile_y = y - dead_spot_search_radius_tiles; tile_y <= y + dead_spot_search_radius_tiles; ++tile_y)
		{
			for (int tile_x = x - dead_spot_search_radius_tiles; tile_x <= x + dead_spot_search_radius_tiles; ++tile_x)
			{
				open[cell(tile_x, tile_y)] = map.is_passable(tile_x, tile_y);
			}
		}
		std::vector<std::pair<int, int>> covered = {{x, y}};
		for (const hb::shared::game::footprint_offset& tile : footprint)
		{
			covered.emplace_back(x + tile.dx, y + tile.dy);
		}
		for (const auto& [tile_x, tile_y] : covered)
		{
			if (in_box(tile_x, tile_y))
			{
				open[cell(tile_x, tile_y)] = false;
			}
		}
		// The ring: open tiles touching the covered ones. They must all still reach each other.
		std::vector<std::pair<int, int>> ring;
		for (const auto& [tile_x, tile_y] : covered)
		{
			for (int dy = -neighbour_reach; dy <= neighbour_reach; ++dy)
			{
				for (int dx = -neighbour_reach; dx <= neighbour_reach; ++dx)
				{
					const int near_x = tile_x + dx;
					const int near_y = tile_y + dy;
					if (in_box(near_x, near_y) && open[cell(near_x, near_y)])
					{
						ring.emplace_back(near_x, near_y);
					}
				}
			}
		}
		if (ring.size() < 2)
		{
			return false; // nothing on two sides to cut apart (a dead end is not a route)
		}
		std::array<bool, side * side> reached{};
		std::vector<std::pair<int, int>> frontier = {ring.front()};
		reached[cell(ring.front().first, ring.front().second)] = true;
		while (!frontier.empty())
		{
			const auto [at_x, at_y] = frontier.back();
			frontier.pop_back();
			for (int dy = -neighbour_reach; dy <= neighbour_reach; ++dy)
			{
				for (int dx = -neighbour_reach; dx <= neighbour_reach; ++dx)
				{
					if (!corner_cuts && dx != 0 && dy != 0)
					{
						continue;
					}
					const int next_x = at_x + dx;
					const int next_y = at_y + dy;
					if (in_box(next_x, next_y) && open[cell(next_x, next_y)] && !reached[cell(next_x, next_y)])
					{
						reached[cell(next_x, next_y)] = true;
						frontier.emplace_back(next_x, next_y);
					}
				}
			}
		}
		return !std::ranges::all_of(ring, [&reached, &cell](const std::pair<int, int>& tile)
		                            { return reached[cell(tile.first, tile.second)]; });
	}

	void world_runtime::restream_objects_on(std::int64_t map_id)
	{
		for (client_session& observer : m_clients)
		{
			if (observer.entered && observer.map_id == map_id)
			{
				stream_objects(observer);
			}
		}
	}

	hb::shared::net::inventory_item* world_runtime::resource_tool_of(client_session& session,
	                                                                 const gameobject_resource_rule& rule)
	{
		for (hb::shared::net::inventory_item& worn : session.inventory)
		{
			// a broken tool strikes nothing
			if (worn.location != location_equipped || (worn.max_durability > 0 && worn.current_durability == 0))
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(worn.item_id));
			if (def != nullptr && def->item_type == rule.required_item_type &&
			    def->item_sub_type == rule.required_item_sub_type && def->profession_id == rule.profession_id)
			{
				return &worn;
			}
		}
		return nullptr;
	}

	std::optional<world_runtime::resource_strike_gates> world_runtime::pass_resource_strike_gates(client_session& session,
	                                                                                           std::uint32_t node_id,
	                                                                                           bool notify)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		const map_object_instance* node = m_maps.object_on(session.map_id, node_id);
		const gameobject_definition* definition = node != nullptr ? m_maps.gameobject_of(node->gameobject_id) : nullptr;
		if (node == nullptr || !m_resource_nodes.contains(node_id) || definition == nullptr ||
		    !definition->resource.has_value())
		{
			log::debug("strike dropped: player {} named node {}, not on their map", session.entity.id(), node_id);
			return std::nullopt;
		}
		const int reach =
			game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(), node->x, node->y);
		if (reach < 1 || reach > game::resource_strike_range_tiles)
		{
			return std::nullopt; // the client walks in first; a strike from afar is not an honest client's
		}
		const auto refuse = [this, &session, notify](net::notice_code code)
		{
			if (notify)
			{
				send_action_notice(session, code);
			}
			return std::nullopt;
		};
		const gameobject_resource_rule& rule = *definition->resource;
		net::inventory_item* tool = resource_tool_of(session, rule);
		if (tool == nullptr)
		{
			return refuse(net::notice_code::profession_tool_required);
		}
		const net::profession_skill_entry* learned = learned_profession(session, rule.profession_id);
		if (learned == nullptr)
		{
			return refuse(net::notice_code::profession_not_learned);
		}
		if (learned->skill < rule.required_skill)
		{
			return refuse(net::notice_code::profession_skill_too_low);
		}
		return resource_strike_gates{.node = node, .rule = &rule, .tool = tool, .skill = learned->skill};
	}

	void world_runtime::handle_resource_strike(client_session& session, const hb::shared::net::attack_request& request,
	                                           double now, double impact_delay_seconds)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		// Peace is always peace (HB-0654): a peace-stance strike lands nothing and says nothing, and costs no cooldown.
		if (request.stance == stance_peace)
		{
			return;
		}
		// Stamped before the gates, so a refused strike's notice is rate-limited at the swing floor too.
		session.last_attack_seconds = now;
		const std::optional<resource_strike_gates> gates = pass_resource_strike_gates(session, request.target_id, true);
		if (!gates.has_value())
		{
			return;
		}

		// Accepted: a basic swing at the node, whatever the stance (gathering is not combat). As melee (HB-0637), the
		// swing plays now and the strike lands at the impact, where a flinch, a step or a warp may have cancelled it.
		// HB-0775: a full swing, never the slowed one (handle_attack timed the floor and the impact the same way)
		hold_movement_after(session, now + player_swing_seconds(no_swing_slow_pct));
		session.entity.set_direction(static_cast<std::uint8_t>(game::direction_from_delta(
			gates->node->x - session.entity.tile_x(), gates->node->y - session.entity.tile_y())));
		net::attack_event event;
		event.attacker_id = session.entity.id();
		event.target_id = request.target_id;
		event.attack_type = attack_type_basic;
		event.stance = request.stance;
		event.hit = net::attack_hit_pending;
		event.delivery = static_cast<std::uint8_t>(net::attack_delivery::melee);
		event.swing_slow_pct = static_cast<std::uint8_t>(no_swing_slow_pct); // HB-0775: gathering plays at full speed
		broadcast_attack(event);
		pending_swing swing;
		swing.target_id = request.target_id;
		swing.attack_type = attack_type_basic;
		swing.rolled_type = attack_type_basic;
		swing.reach_tiles = game::resource_strike_range_tiles;
		swing.weapon_row_id = gates->tool->id;
		swing.resource_strike = true;
		swing.resolve_at_seconds = now + impact_delay_seconds;
		m_pending_swings.insert_or_assign(session.entity.id(), swing);
	}

	void world_runtime::land_resource_strike(client_session& session, const pending_swing& swing, double now)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		const std::uint32_t attacker_id = session.entity.id();
		if (!session.entered || session.dead)
		{
			broadcast_swing_without_harm(attacker_id, swing, net::swing_outcome::cancelled);
			return;
		}
		// Every gate again: the node may be gone, the player moved off, the tool swapped or broken.
		const std::optional<resource_strike_gates> gates = pass_resource_strike_gates(session, swing.target_id, true);
		const auto state = m_resource_nodes.find(swing.target_id);
		if (!gates.has_value() || gates->tool->id != swing.weapon_row_id || state == m_resource_nodes.end())
		{
			broadcast_swing_without_harm(attacker_id, swing, net::swing_outcome::missed);
			return;
		}
		resource_node_state& node_state = state->second;
		if (node_state.tree_map_id != no_map_id)
		{
			land_tree_strike(session, swing, *gates, node_state, now); // HB-0750: logs, not a harvest chance
			return;
		}
		const gameobject_resource_rule& rule = *gates->rule;
		const int skill = gates->skill;
		const std::int64_t gameobject_id = gates->node->gameobject_id;
		// The harvest roll; on a success the rule's drop chance (HB-0662), then its drop table (HB-0659).
		const int chance = game::profession_harvest_chance_percent(skill, rule.required_skill);
		const int roll = m_roll.range(1, game::profession_harvest_chance_full);
		std::optional<resource_drop> drop;
		if (roll <= chance)
		{
			drop = roll_resource_drop(rule, skill);
		}
		// A charge is spent only by a drop (user 2026-10-23); a swing that finds nothing shows no damage.
		using damage_type = decltype(net::swing_resolution::damage);
		damage_type charge_spent = 0;
		if (drop.has_value())
		{
			charge_spent = static_cast<damage_type>(game::resource_strike_charges);
		}
		node_state.hits_left -= charge_spent;
		const bool depleted = node_state.hits_left <= 0;
		broadcast_swing_resolution(net::swing_resolution{.attacker_id = attacker_id,
		                                                 .target_id = swing.target_id,
		                                                 .outcome = net::swing_outcome::landed,
		                                                 .attack_type = swing.attack_type,
		                                                 .damage = charge_spent,
		                                                 .killed = static_cast<std::uint8_t>(depleted)});
		// The item reaches the ground after the resolution, so clients see the hit before the drop.
		if (drop.has_value())
		{
			place_resource_drop(session, *drop, gameobject_id);
		}

		train_and_wear(session, *gates);
		if (depleted)
		{
			deplete_resource_node(swing.target_id, now); // object_vanished after the resolution
		}
	}

	void world_runtime::train_and_wear(client_session& session, const resource_strike_gates& gates)
	{
		namespace game = hb::shared::game;
		// The skill, by the gap (shared/game/profession.h), then the tool: one durability every second strike.
		const gameobject_resource_rule& rule = *gates.rule;
		static_cast<void>(raise_profession(session, rule.profession_id,
		                                   game::profession_gain_hundredths(gates.skill, rule.required_skill)));
		++session.profession_strikes;
		if (session.profession_strikes % game::profession_strikes_per_wear == 0)
		{
			wear_item(session, *gates.tool, game::profession_tool_wear); // a break unequips it; not read after
		}
	}

	int world_runtime::roll_resource_charges(const gameobject_resource_rule& rule, int floor)
	{
		const int ceiling = std::max(1, rule.hits_to_deplete);
		const int lowest = std::min(floor, ceiling);
		return lowest == ceiling ? ceiling : m_roll.range(lowest, ceiling);
	}

	std::optional<world_runtime::resource_drop> world_runtime::roll_resource_drop(const gameobject_resource_rule& rule,
	                                                                              int skill)
	{
		namespace game = hb::shared::game;
		// Rarest first: the first tier to hit drops and ends the strike; a miss falls through to the next tier.
		for (const resource_yield& tier : rule.yields)
		{
			const int permille = game::profession_drop_chance_permille(
				skill, rule.required_skill, tier.chance_at_requirement_permille, tier.chance_at_max_permille);
			if (permille > 0 &&
			    m_roll.range(1, hb::shared::schema::models::drop_chance_permille_max) <= permille)
			{
				resource_drop rolled_drop{.permille = permille,
				                          .grants = m_maps.gameobjects().drop_tables().roll(tier.drop_table_id, m_roll)};
				if (rolled_drop.grants.empty())
				{
					return std::nullopt; // an empty grant spends no charge
				}
				return rolled_drop;
			}
		}
		return std::nullopt;
	}

	void world_runtime::place_resource_drop(client_session& session, const resource_drop& rolled_drop,
	                                        std::int64_t gameobject_id)
	{
		// The roll's items land on the miner's own tile, as a dropped item does (owner window included). A full tile
		// loses the item, silently (user 2026-10-19).
		const std::vector<drop_grant>& drops = rolled_drop.grants;
		std::string rolled;
		write_unit unit = atomic_unit(unit_drop);
		const std::uint32_t first_pile = m_next_ground_item_id; // HB-0845: a refused gather leaves the ground
		for (const drop_grant& drop : drops)
		{
			rolled += std::format(" item {} x{}", drop.item_id, drop.qty);
			const item_definition* def = m_items.definition_of(static_cast<int>(drop.item_id));
			if (def == nullptr)
			{
				log::warning("resource drop: item {} of gameobject {} has no definition (skipped)", drop.item_id,
				             gameobject_id);
				continue;
			}
			item_identity identity; // HB-0885: gathered by this character from this object
			identity.creation = {.kind = item_origin_kind::resource_gather, .ref = gameobject_id,
			                     .maker = session.character_id};
			const std::uint32_t placed =
				spawn_ground_item(session.map_id, session.entity.tile_x(), session.entity.tile_y(), *def, drop.qty,
				                  def->max_durability, session.character_id, unit, 0, std::nullopt, identity);
			rolled += placed != 0 ? " (placed)" : " (NOT placed: tile full)";
			if (placed != 0)
			{
				ledger_mint(unit, ground_of(placed), def->id, drop.qty, ledger_source::resource_gather); // HB-0887
				// HB-0794: mined or chopped, as it lands at the gatherer's feet (a lost one gathered nothing).
				m_statistics.add(session.character_id, statistic_table::gathered, drop.item_id,
				             static_cast<std::uint64_t>(std::max(0, drop.qty)));
			}
		}
		if (!unit.ops.empty())
		{
			undo_piles_on_refusal(unit, first_pile);
			enqueue_player_unit(session.character_id, std::move(unit));
		}
		// Console only (user 2026-10-19): the player's chat and status feed stay end-user gameplay.
		log::debug("resource drop: '{}' gameobject {}: chance {} permille, drops:{}", session.name, gameobject_id,
		           rolled_drop.permille, rolled);
	}

	void world_runtime::deplete_resource_node(std::uint32_t object_id, double now)
	{
		const auto state = m_resource_nodes.find(object_id);
		if (state == m_resource_nodes.end())
		{
			return;
		}
		if (const std::int64_t tree_map_id = state->second.tree_map_id; tree_map_id != no_map_id)
		{
			static_cast<void>(fell_tree(object_id, tree_map_id, now)); // HB-0750: a static tree returns at its own spot
			m_resource_nodes.erase(object_id); // even when it could not fell: the node is spent
			return;
		}
		const std::int64_t rock_map_id = state->second.rock_map_id;
		if (rock_map_id != no_map_id)
		{
			// HB-0676: a spawner's rock; its tile cools and its slot waits for the respawn (wall clock: both persist)
			m_resource_nodes.erase(state);
			if (m_maps.remove_runtime_object(object_id))
			{
				restream_objects_on(rock_map_id);
			}
			rock_mined(rock_map_id, object_id, hb::shared::util::now_unix_seconds());
			return;
		}
		resource_area& area = m_resource_areas[state->second.area_index];
		m_resource_nodes.erase(state);
		std::erase(area.alive, object_id);
		area.respawn_due.push_back(now + area.respawn_delay_seconds);
		if (m_maps.remove_runtime_object(object_id))
		{
			restream_objects_on(area.map_id); // object_vanished to everyone who knew it
		}
	}

} // namespace hb::server
