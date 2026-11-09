#include "world_runtime.h"

#include "persistence_player.h"

#include "shared/game/gameobject.h"
#include "shared/game/item.h"
#include "shared/game/pathfinding.h"
#include "shared/util/log.h"
#include "shared/util/unix_time.h"
#include "shared/util/units.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <utility>
#include <vector>

// The world runtime's placed objects (HB-0660): a campfire from a cooking kit, one per owner per placeable, seen by
// everyone, kept in hb_player placed_gameobjects and reloaded at boot. Members declared in world_runtime.h.

namespace hb::server
{

	namespace units = hb::shared::units;

	std::optional<hb::shared::net::notice_code> world_runtime::placement_refusal(const client_session& session,
	                                                                           std::int64_t gameobject_id, int x,
	                                                                           int y) const
	{
		namespace game = hb::shared::game;
		using hb::shared::net::notice_code;
		const gameobject_definition* type = m_maps.gameobject_of(gameobject_id);
		const game::map_data* map = m_maps.map_of(session.map_id);
		if (type == nullptr || map == nullptr)
		{
			return notice_code::placement_blocked;
		}
		// Exactly one of the 8 neighbours of the server's own tile: a client-supplied tile is only a request.
		if (game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(), x, y) != 1)
		{
			return notice_code::placement_not_adjacent;
		}
		if (!m_maps.placed_object_tile_free(session.map_id, gameobject_id, x, y))
		{
			return notice_code::placement_blocked; // out of bounds, unwalkable, blocked, a teleport or spawn tile
		}
		if (is_dead_spot(*map, x, y, type->footprint))
		{
			return notice_code::placement_blocked; // the fire would cut the only route through
		}
		// Nobody may be walled in or buried: no body, corpse, ground item or object on the anchor or a footprint tile.
		const auto covered = [this, &session](int tile_x, int tile_y)
		{
			if (tile_occupied(session.map_id, tile_x, tile_y, 0))
			{
				return true;
			}
			const bool corpse_here =
				std::ranges::any_of(m_clients,
			                        [&session, tile_x, tile_y](const client_session& client)
			                        { return client.entered && client.dead && client.map_id == session.map_id &&
			                                 client.entity.tile_x() == tile_x && client.entity.tile_y() == tile_y; }) ||
				std::ranges::any_of(m_npcs, [&session, tile_x, tile_y](const npc& creature)
			                        { return creature.dead && creature.map_id == session.map_id &&
			                                 creature.entity.tile_x() == tile_x && creature.entity.tile_y() == tile_y; });
			if (corpse_here)
			{
				return true;
			}
			return std::ranges::any_of(m_ground_items, [&session, tile_x, tile_y](const ground_item& item)
			                           { return item.map_id == session.map_id && item.x == tile_x && item.y == tile_y; });
		};
		const bool buried =
			covered(x, y) ||
			std::ranges::any_of(type->footprint, [&covered, x, y](const game::footprint_offset& tile)
		                        { return covered(x + tile.dx, y + tile.dy); });
		if (buried)
		{
			return notice_code::placement_blocked;
		}
		return std::nullopt;
	}

	std::optional<std::uint32_t> world_runtime::spawn_placed_object(const placed_object_state& state,
	                                                                std::int64_t gameobject_id, int x, int y)
	{
		const std::optional<std::uint32_t> placed = m_maps.place_placed_object(state.map_id, gameobject_id, x, y);
		if (!placed.has_value())
		{
			return std::nullopt;
		}
		m_placed_objects.insert_or_assign(*placed, state);
		restream_objects_on(state.map_id); // object_appeared, then the lifetimes bundle (stream_objects)
		return placed;
	}

	bool world_runtime::refuse_unlearned_placement(client_session& session, const item_definition& def)
	{
		// Knowing the skill is not a learning restriction, so the GM bypass of HB-0661 does not apply here.
		if (def.profession_id == 0 || learned_profession(session, def.profession_id) != nullptr)
		{
			return false;
		}
		send_action_notice(session, hb::shared::net::notice_code::placement_requires_profession,
		                   static_cast<std::uint32_t>(def.profession_id));
		return true;
	}

	void world_runtime::handle_place_gameobject(client_session& session,
	                                            const hb::shared::net::place_gameobject_request& request, double now)
	{
		namespace game = hb::shared::game;
		using hb::shared::net::notice_code;
		if (session.dead || session.station_locked)
		{
			return; // a corpse places nothing, and nobody places while at a station (HB-0661)
		}
		// The item must be held in the bag and fire a placing effect: anything else is a forged request.
		const auto held = find_inventory_item(session, request.item_row_id);
		if (held == session.inventory.end() || held->location != location_inventory)
		{
			log::warning("place: character {} named item row {}, which is not in their bag (dropped)",
			             session.character_id, request.item_row_id);
			return;
		}
		const item_definition* def = m_items.definition_of(static_cast<int>(held->item_id));
		const effect_definition* effect =
			def != nullptr ? m_items.effect_fired_on(*def, game::effect_trigger::on_item_use) : nullptr;
		if (effect == nullptr || static_cast<game::item_effect>(effect->kind) != game::item_effect::places_gameobject)
		{
			log::warning("place: character {} named item row {}, which places nothing (dropped)", session.character_id,
			             request.item_row_id);
			return;
		}
		if (refuse_unlearned_placement(session, *def))
		{
			return;
		}
		if (held->max_durability > 0 && held->current_durability == 0)
		{
			send_action_notice(session, notice_code::item_broken);
			return;
		}
		// The kind cooldown, the same gate a plain use takes (wall-clock ms, in memory).
		const hb::shared::util::unix_millis now_ms = hb::shared::util::now_unix_millis();
		hb::shared::util::unix_millis& ready_at = session.effect_cooldown_until_ms[effect->kind];
		if (now_ms < ready_at)
		{
			send_action_notice(session, notice_code::on_cooldown);
			return;
		}
		const std::int64_t gameobject_id = effect->gameobject_id;
		const std::int64_t lifetime_seconds = effect->lifetime_seconds;
		const gameobject_definition* type = m_maps.gameobject_of(gameobject_id);
		if (type == nullptr || type->category != game::gameobject_category::station)
		{
			log::error("place: item '{}' places gameobject id {}, which is no station type (content fault)",
			           def->item_name, gameobject_id);
			return;
		}
		if (const std::optional<notice_code> refusal = placement_refusal(session, gameobject_id, request.x, request.y))
		{
			send_action_notice(session, *refusal);
			return;
		}
		if (session.last_place_accepted_seconds.has_value() &&
		    now - *session.last_place_accepted_seconds < place_min_interval_seconds)
		{
			return; // throttled: dropped silently
		}

		// One per owner per placeable: an earlier live object from the same item goes to its tail below.
		const std::int64_t source_item_id = held->item_id;
		std::uint32_t replaced_id = 0;
		for (const auto& [object_id, existing] : m_placed_objects)
		{
			if (existing.owner_character_id == session.character_id && existing.source_item_id == source_item_id &&
			    !existing.in_tail)
			{
				replaced_id = object_id;
				break;
			}
		}
		placed_object_state state;
		state.owner_character_id = session.character_id;
		state.source_item_id = source_item_id;
		state.map_id = session.map_id;
		state.row_id = m_placed_object_ids.take();
		state.expires_at_seconds = now + static_cast<double>(lifetime_seconds);
		if (!spawn_placed_object(state, gameobject_id, request.x, request.y).has_value())
		{
			send_action_notice(session, notice_code::placement_blocked);
			return;
		}
		// The old row goes and the new one lands as one unit; the old object's tail is memory only.
		write_unit unit = atomic_unit(unit_place_object);
		unit.ops.push_back(placed_object_rows_remove_for(session.character_id, source_item_id));
		unit.ops.push_back(placed_object_row_insert(
			state.row_id, session.character_id, gameobject_id, session.map_id, request.x, request.y, source_item_id,
			hb::shared::util::to_db(hb::shared::util::now_unix_seconds()) + lifetime_seconds));
		enqueue_player_unit(session.character_id, std::move(unit));
		if (replaced_id != 0)
		{
			m_placed_objects[replaced_id].row_id = 0;
			cut_placed_object_to_tail(replaced_id, now);
		}
		ready_at = now_ms + std::chrono::milliseconds(effect->cooldown_ms);
		session.last_place_accepted_seconds = now;
		log::info("place: character {} placed gameobject {} at ({},{}) for {} s{}", session.character_id, gameobject_id,
		          request.x, request.y, lifetime_seconds, replaced_id != 0 ? " (replacing their earlier one)" : "");
	}

	void world_runtime::cut_placed_object_to_tail(std::uint32_t object_id, double now)
	{
		const auto found = m_placed_objects.find(object_id);
		if (found == m_placed_objects.end())
		{
			return;
		}
		found->second.in_tail = true;
		found->second.expires_at_seconds = std::min(found->second.expires_at_seconds, now + placed_object_tail_seconds);
		broadcast_placed_lifetimes({object_id});
	}

	void world_runtime::handle_despawn_placed_object(client_session& session,
	                                                 const hb::shared::net::despawn_placed_object_request& request,
	                                                 double now)
	{
		const auto found = m_placed_objects.find(request.object_id);
		if (session.dead || found == m_placed_objects.end() || found->second.in_tail ||
		    found->second.owner_character_id != session.character_id)
		{
			log::debug("despawn: character {} named object {}, not theirs or already in its tail (dropped)",
			           session.character_id, request.object_id);
			return;
		}
		if (found->second.row_id != 0)
		{
			write_unit unit = atomic_unit(unit_placed_object_remove); // the tail is memory only, as a replace's
			unit.ops.push_back(placed_object_row_remove(found->second.row_id));
			enqueue_player_unit(session.character_id, std::move(unit));
			found->second.row_id = 0;
		}
		cut_placed_object_to_tail(request.object_id, now);
	}

	void world_runtime::remove_placed_object(std::uint32_t object_id)
	{
		const auto found = m_placed_objects.find(object_id);
		if (found == m_placed_objects.end())
		{
			return;
		}
		const placed_object_state state = found->second;
		m_placed_objects.erase(found);
		for (client_session& client : m_clients)
		{
			if (client.entered && client.dialog_object_id == object_id)
			{
				end_object_dialog(client, hb::shared::net::object_dialog_end_reason::object_gone, true);
			}
		}
		if (m_maps.remove_runtime_object(object_id))
		{
			restream_objects_on(state.map_id); // object_vanished to everyone who knew it
		}
		if (state.row_id != 0)
		{
			write_unit unit = atomic_unit(unit_placed_object_remove);
			unit.ops.push_back(placed_object_row_remove(state.row_id));
			enqueue_player_unit(state.owner_character_id, std::move(unit));
		}
	}

	void world_runtime::tick_placed_objects(double now)
	{
		if (now - m_last_placed_tick_seconds < placed_object_tick_seconds)
		{
			return;
		}
		m_last_placed_tick_seconds = now;
		std::vector<std::uint32_t> due;
		for (const auto& [object_id, state] : m_placed_objects)
		{
			if (state.expires_at_seconds <= now)
			{
				due.push_back(object_id);
			}
		}
		for (const std::uint32_t object_id : due)
		{
			remove_placed_object(object_id);
		}
	}

	void world_runtime::audit_placeable_items() const
	{
		namespace game = hb::shared::game;
		for (const auto& [item_id, item] : m_items.definitions())
		{
			const effect_definition* effect = m_items.effect_fired_on(item, game::effect_trigger::on_item_use);
			if (effect == nullptr || static_cast<game::item_effect>(effect->kind) != game::item_effect::places_gameobject)
			{
				continue;
			}
			const gameobject_definition* type = m_maps.gameobject_of(effect->gameobject_id);
			if (type == nullptr || type->category != game::gameobject_category::station || effect->lifetime_seconds < 1 ||
			    effect->lifetime_seconds > game::placed_gameobject_lifetime_max_s)
			{
				log::error("placeable items: '{}' (id {}) places gameobject {} for {} s, which is no station type or "
				           "lifetime the server applies - it cannot be placed",
				           item.item_name, item_id, effect->gameobject_id, effect->lifetime_seconds);
			}
		}
	}

	void world_runtime::load_placed_objects(hb::shared::db::database& player)
	{
		m_placed_objects.clear();
		const hb::shared::db::row_set rows = player.select_rows(
			std::string(placed_gameobjects_table),
			{"id", "owner_character_id", "gameobject_id", "map_id", "x_pos", "y_pos", "source_item_id", "expires_at"}, {});
		if (player.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			log::warning("placed objects: placed_gameobjects could not be read - none restored");
			return;
		}
		const hb::shared::db::column_index id_at = rows.column("id");
		const hb::shared::db::column_index owner_at = rows.column("owner_character_id");
		const hb::shared::db::column_index gameobject_at = rows.column("gameobject_id");
		const hb::shared::db::column_index map_at = rows.column("map_id");
		const hb::shared::db::column_index x_at = rows.column("x_pos");
		const hb::shared::db::column_index y_at = rows.column("y_pos");
		const hb::shared::db::column_index source_at = rows.column("source_item_id");
		const hb::shared::db::column_index expires_at = rows.column("expires_at");
		const std::int64_t now_unix = hb::shared::util::to_db(hb::shared::util::now_unix_seconds());
		const double now_monotonic = monotonic_seconds();
		std::size_t restored = 0;
		std::size_t dropped = 0;
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			const std::int64_t row_id = row.int64(id_at);
			const std::int64_t remaining = row.int64(expires_at) - now_unix;
			placed_object_state state;
			state.owner_character_id = row.int64(owner_at);
			state.source_item_id = row.int64(source_at);
			state.map_id = row.int64(map_at);
			state.row_id = row_id;
			state.expires_at_seconds = now_monotonic + static_cast<double>(remaining);
			// Expired while the server was down, or its tile no longer takes it: the row goes (logged).
			if (remaining <= 0 ||
			    !spawn_placed_object(state, row.int64(gameobject_at), static_cast<int>(row.int64(x_at)),
			                         static_cast<int>(row.int64(y_at)))
			         .has_value())
			{
				static_cast<void>(player.remove(std::string(placed_gameobjects_table), {{"id", row_id}}));
				++dropped;
				continue;
			}
			++restored;
		}
		log::info("placed objects: {} restored, {} dropped (expired or blocked)", restored, dropped);
	}

	void world_runtime::send_placed_lifetimes(client_session& viewer, const std::vector<std::uint32_t>& object_ids)
	{
		hb::shared::net::placed_object_lifetimes bundle;
		const double now = m_now_seconds;
		const auto flush = [&viewer, &bundle]()
		{
			if (!bundle.entries.empty())
			{
				viewer.conn.queue_message(bundle.serialize());
				bundle.entries.clear();
			}
		};
		for (const std::uint32_t object_id : object_ids)
		{
			const auto found = m_placed_objects.find(object_id);
			if (found == m_placed_objects.end())
			{
				continue;
			}
			hb::shared::net::placed_object_lifetime_entry entry;
			entry.object_id = object_id;
			entry.remaining_ms = static_cast<std::uint32_t>(
				std::max(0.0, found->second.expires_at_seconds - now) * units::milliseconds_per_second);
			entry.flags = found->second.owner_character_id == viewer.character_id
			                  ? hb::shared::net::placed_object_flag_yours
			                  : std::uint8_t{0};
			bundle.entries.push_back(entry);
			if (bundle.entries.size() >= hb::shared::net::max_placed_object_lifetimes)
			{
				flush();
			}
		}
		flush();
	}

	void world_runtime::broadcast_placed_lifetimes(const std::vector<std::uint32_t>& object_ids)
	{
		for (client_session& viewer : m_clients)
		{
			if (!viewer.entered)
			{
				continue;
			}
			std::vector<std::uint32_t> known;
			for (const std::uint32_t object_id : object_ids)
			{
				if (known_contains(viewer.known_object_ids, object_id))
				{
					known.push_back(object_id);
				}
			}
			if (!known.empty())
			{
				send_placed_lifetimes(viewer, known);
			}
		}
	}

} // namespace hb::server
