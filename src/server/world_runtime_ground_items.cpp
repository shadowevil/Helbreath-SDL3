#include "world_runtime.h"

#include "shared/util/log.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

// The world runtime's ground items: spawn, load, stream, drop, pickup and despawn.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace unix_time = hb::shared::util;

	hb::shared::net::ground_item_appeared world_runtime::make_ground_item_appeared(const ground_item& item) const
	{
		hb::shared::net::ground_item_appeared message;
		message.ground_instance_id = item.instance_id;
		message.x = static_cast<std::int16_t>(item.x);
		message.y = static_cast<std::int16_t>(item.y);
		message.z = static_cast<std::uint16_t>(item.z);
		message.item_id = static_cast<std::uint32_t>(item.item_id);
		// The wire speaks object ids: the owning character's live id, or 0 while offline (protocol.h accepts it).
		if (item.owner_character_id.has_value())
		{
			if (const client_session* owner = find_session_by_character(*item.owner_character_id))
			{
				message.owner_id = owner->entity.id();
			}
		}
		if (item.owner_protect_until.has_value())
		{
			message.owner_protect_until = unix_time::to_wire_millis(*item.owner_protect_until);
		}
		message.quantity = static_cast<std::uint32_t>(item.quantity);
		message.color_id = item.color_id;
		// HB-0840: the label names the affix; the tint is the dye, else the affix's (0 = the type's own colour)
		const item_definition* def = m_items.definition_of(item.item_id);
		if (item.affix.has_value() && def != nullptr && admitted_affix_of(*def, item.affix->affix_id) != nullptr)
		{
			message.affix_id = static_cast<std::uint16_t>(item.affix->affix_id);
			message.color_id = static_cast<std::uint16_t>(copy_tint(*def, item.color_id, item.affix->affix_id, false));
		}
		// display_id + internal name are DEFINITIONAL - the client resolves them from the items cache by item_id
		return message;
	}

	world_runtime::ground_item_windows world_runtime::ground_windows_for(unix_time::unix_millis now,
	                                                                     std::chrono::milliseconds lifetime,
	                                                                     std::chrono::milliseconds owner_protect,
	                                                                     bool owned)
	{
		ground_item_windows windows;
		windows.dropped_at = std::chrono::floor<std::chrono::seconds>(now);
		windows.despawn_at = unix_time::deadline_after(now, lifetime);
		if (owned)
		{
			windows.owner_protect_until = unix_time::deadline_after(now, owner_protect);
		}
		return windows;
	}

	bool world_runtime::clamp_ground_windows(ground_item& item, unix_time::unix_millis now,
	                                         std::chrono::milliseconds lifetime,
	                                         std::chrono::milliseconds owner_protect)
	{
		bool clamped = false;
		const unix_time::unix_seconds latest_despawn = unix_time::deadline_after(now, lifetime);
		if (item.despawn_at > latest_despawn)
		{
			item.despawn_at = latest_despawn;
			clamped = true;
		}
		if (item.owner_protect_until.has_value())
		{
			const unix_time::unix_seconds latest_protect = unix_time::deadline_after(now, owner_protect);
			if (*item.owner_protect_until > latest_protect)
			{
				item.owner_protect_until = latest_protect;
				clamped = true;
			}
		}
		return clamped;
	}

	void world_runtime::load_ground_items(hb::shared::db::database& gamedata)
	{
		m_ground_items.clear();
		m_ground_item_uiids.clear();
		std::size_t resumed = 0;
		std::size_t removed = 0;
		std::size_t clamped = 0;
		const unix_time::unix_millis now = unix_time::now_unix_millis();
		const std::chrono::milliseconds lifetime{m_ground.lifetime_ms};
		const std::chrono::milliseconds owner_protect{m_ground.owner_protect_ms};
		const hb::shared::db::row_set ground_rows = gamedata.select_rows("ground_items", {}, {});
		const hb::shared::db::column_index ground_instance_id_at = ground_rows.column("ground_instance_id");
		const hb::shared::db::column_index item_id_at = ground_rows.column("item_id");
		const hb::shared::db::column_index map_id_at = ground_rows.column("map_id");
		const hb::shared::db::column_index x_at = ground_rows.column("x");
		const hb::shared::db::column_index y_at = ground_rows.column("y");
		const hb::shared::db::column_index z_at = ground_rows.column("z");
		const hb::shared::db::column_index quantity_at = ground_rows.column("quantity");
		const hb::shared::db::column_index current_durability_at = ground_rows.column("current_durability");
		const hb::shared::db::column_index owner_character_id_at = ground_rows.column("owner_character_id");
		const hb::shared::db::column_index dropped_at_at = ground_rows.column("dropped_at");
		const hb::shared::db::column_index despawn_at_at = ground_rows.column("despawn_at");
		const hb::shared::db::column_index owner_protect_until_at = ground_rows.column("owner_protect_until");
		const hb::shared::db::column_index color_id_at = ground_rows.column("color_id");
		const hb::shared::db::column_index link_at = ground_rows.column(item_provenance_link); // HB-0885 / HB-0898
		const std::optional<hb::shared::db::column_index> placed_by_at = ground_rows.find_column("placed_by_character_id");
		for (const hb::shared::db::row_set::row_view row : ground_rows)
		{
			ground_item item;
			item.instance_id = static_cast<std::uint32_t>(as_int64(row.cell(ground_instance_id_at)));
			item.item_id = static_cast<int>(as_int64(row.cell(item_id_at)));
			const std::int64_t map_id = as_int64(row.cell(map_id_at));
			if (m_maps.name_of(map_id) == nullptr)
			{
				// defence in depth like the unknown item below: the ground_items key to maps removes such rows first
				log::warning("ground item {}: unknown map id {} (removed)", item.instance_id, map_id);
				gamedata.remove("ground_items", {{"ground_instance_id", static_cast<std::int64_t>(item.instance_id)}});
				++removed;
				continue;
			}
			item.map_id = map_id;
			item.x = static_cast<int>(as_int64(row.cell(x_at)));
			item.y = static_cast<int>(as_int64(row.cell(y_at)));
			item.z = static_cast<int>(as_int64(row.cell(z_at)));
			item.quantity = static_cast<int>(as_int64(row.cell(quantity_at)));
			if (const std::optional<std::int64_t> durability = as_nullable_int64(row.cell(current_durability_at)))
			{
				item.current_durability = static_cast<int>(*durability);
			}
			item.owner_character_id = as_nullable_int64(row.cell(owner_character_id_at));
			item.color_id = static_cast<std::uint16_t>(as_int64(row.cell(color_id_at))); // HB-0603
			item.uiid = uiid_of_link(as_nullable_int64(row.cell(link_at)));              // HB-0885 / HB-0898
			if (placed_by_at.has_value())
			{
				item.placed_by_character_id = as_nullable_int64(row.cell(*placed_by_at)); // HB-0887
			}
			item.affix = read_affix_columns([&ground_rows, &row](std::string_view column) -> std::optional<std::int64_t>
			{
				const std::optional<hb::shared::db::column_index> at = ground_rows.find_column(column);
				return at.has_value() ? as_nullable_int64(row.cell(*at)) : std::nullopt;
			}); // HB-0840
			item.affix = live_affix(item.affix); // F.8: a deleted affix's copy is the base item
			item.dropped_at = unix_time::unix_seconds_from_db(as_int64(row.cell(dropped_at_at)));
			item.despawn_at = unix_time::unix_seconds_from_db(as_int64(row.cell(despawn_at_at)));
			if (const std::optional<std::int64_t> protect = as_nullable_int64(row.cell(owner_protect_until_at)))
			{
				item.owner_protect_until = unix_time::unix_seconds_from_db(*protect);
			}
			// An unknown id is removed: defence in depth, since the ground_items key to items removes such rows first.
			const item_definition* def = m_items.definition_of(item.item_id);
			if (def == nullptr)
			{
				log::warning("ground item {}: unknown item_id {} (removed)", item.instance_id, item.item_id);
				gamedata.remove("ground_items", {{"ground_instance_id", static_cast<std::int64_t>(item.instance_id)}});
				++removed;
				continue;
			}
			item.display_id = def->display_id;
			item.item_name = def->item_name;
			if (clamp_ground_windows(item, now, lifetime, owner_protect))
			{
				// persisted too, so the clamp is made once rather than re-made (and re-logged) at every boot
				std::optional<std::int64_t> protect;
				if (item.owner_protect_until.has_value())
				{
					protect = unix_time::to_db(*item.owner_protect_until);
				}
				gamedata.update("ground_items",
				                {{"despawn_at", unix_time::to_db(item.despawn_at)},
				                 {"owner_protect_until", nullable_cell(protect)}},
				                {{"ground_instance_id", static_cast<std::int64_t>(item.instance_id)}});
				++clamped;
			}
			if (item.instance_id >= m_next_ground_item_id)
			{
				m_next_ground_item_id = item.instance_id + 1; // keep the allocator past every persisted id
			}
			if (item.uiid != item_uiid::none)
			{
				m_ground_item_uiids[item.uiid] = item.instance_id;
			}
			m_ground_items.push_back(std::move(item));
			++resumed;
		}
		log::info("ground items: resumed {} item(s), removed {} with unknown definitions, clamped {} deadline(s) "
		          "past the configured window",
		          resumed, removed, clamped);
	}

	void world_runtime::stream_ground_items(client_session& observer, std::uint32_t fresh_instance_id)
	{
		namespace game = hb::shared::game;
		const int ox = observer.entity.tile_x();
		const int oy = observer.entity.tile_y();

		// appeared: every item in range, not just tile tops, so the next is revealed the instant a top is taken.
		std::unordered_set<std::uint32_t> in_range_ids;
		in_range_ids.reserve(m_ground_items.size());
		for (const ground_item& item : m_ground_items)
		{
			if (item.map_id != observer.map_id)
			{
				continue;
			}
			if (game::chebyshev_distance(ox, oy, item.x, item.y) > object_aoi_radius_tiles)
			{
				continue;
			}
			in_range_ids.insert(item.instance_id);
			if (known_contains(observer.known_ground_item_ids, item.instance_id))
			{
				continue;
			}
			hb::shared::net::ground_item_appeared appeared = make_ground_item_appeared(item);
			if (fresh_instance_id != 0 && item.instance_id == fresh_instance_id)
			{
				appeared.fresh = hb::shared::net::ground_item_appeared::fresh_landed;
			}
			observer.conn.queue_message(appeared.serialize());
			observer.known_ground_item_ids.push_back(item.instance_id);
		}

		// vanished: known but no longer in range (swap-erase; order does not matter)
		for (std::size_t i = 0; i < observer.known_ground_item_ids.size();)
		{
			const std::uint32_t id = observer.known_ground_item_ids[i];
			if (in_range_ids.contains(id))
			{
				++i;
				continue;
			}
			hb::shared::net::ground_item_vanished message;
			message.ground_instance_id = id;
			observer.conn.queue_message(message.serialize());
			observer.known_ground_item_ids[i] = observer.known_ground_item_ids.back();
			observer.known_ground_item_ids.pop_back();
		}
	}

	void world_runtime::broadcast_ground_item_vanished(std::uint32_t instance_id)
	{
		hb::shared::net::ground_item_vanished message;
		message.ground_instance_id = instance_id;
		for (client_session& observer : m_clients)
		{
			if (observer.entered && known_contains(observer.known_ground_item_ids, instance_id))
			{
				observer.conn.queue_message(message.serialize());
				std::erase(observer.known_ground_item_ids, instance_id);
			}
		}
	}

	void world_runtime::keep_or_remove_owned_stack(client_session& session,
	                                               std::vector<hb::shared::net::inventory_item>::iterator found,
	                                               int remaining, unix_time::unix_seconds now, write_unit& unit,
	                                               item_departure cause)
	{
		const std::uint64_t row_id = found->id;
		if (remaining <= 0)
		{
			unit.ops.push_back(item_row_remove(row_id));
			session.item_usage_counts.erase(row_id);
			session.worn_item_row_ids.erase(row_id);
			erase_inventory_item(session, row_id, cause);
		}
		else
		{
			found->quantity = static_cast<std::uint32_t>(remaining);
			unit.ops.push_back(item_row_update(
				row_id, {{"quantity", static_cast<std::int64_t>(remaining)}, {"last_updated", unix_time::to_db(now)}}));
		}
	}

	hb::shared::db::fields world_runtime::ground_row_fields(const ground_item& item)
	{
		std::optional<std::int64_t> stored_durability;
		if (item.current_durability.has_value())
		{
			stored_durability = static_cast<std::int64_t>(*item.current_durability);
		}
		std::optional<std::int64_t> stored_protect;
		if (item.owner_protect_until.has_value())
		{
			stored_protect = unix_time::to_db(*item.owner_protect_until);
		}
		hb::shared::db::fields values = {{"item_id", static_cast<std::int64_t>(item.item_id)},
		                                 {"map_id", item.map_id},
		                                 {"x", static_cast<std::int64_t>(item.x)},
		                                 {"y", static_cast<std::int64_t>(item.y)},
		                                 {"z", static_cast<std::int64_t>(item.z)},
		                                 {"quantity", static_cast<std::int64_t>(item.quantity)},
		                                 {"current_durability", nullable_cell(stored_durability)},
		                                 {"owner_character_id", nullable_cell(item.owner_character_id)},
		                                 {"color_id", static_cast<std::int64_t>(item.color_id)},
		                                 {"dropped_at", unix_time::to_db(item.dropped_at)},
		                                 {"despawn_at", unix_time::to_db(item.despawn_at)},
		                                 {"owner_protect_until", nullable_cell(stored_protect)},
		                                 {"placed_by_character_id", nullable_cell(item.placed_by_character_id)}, // HB-0887
		                                 {std::string(item_provenance_link), link_cell(item.uiid)}};              // HB-0898
		add_affix_fields(values, item.affix); // HB-0840: affix_id, NULL for a plain copy
		return values;
	}

	std::uint32_t world_runtime::spawn_ground_item(std::int64_t map_id, int x, int y,
	                                               const item_definition& def, int quantity,
	                                               std::optional<int> durability,
	                                               std::optional<std::int64_t> owner_character_id, write_unit& unit,
	                                               std::uint16_t color_id,
	                                               const std::optional<hb::shared::game::item_affix_roll>& affix,
	                                               const item_identity& identity)
	{
		// The one way an item reaches the ground (drops and Create Food). Returns the placed id, or 0 when the
		// tile's stack is at its cap.
		// HB-0885: a fresh whole item is one row per unit, each with its own uiid (a handed-off copy is always one unit).
		const bool whole = is_whole(def, affix.has_value());
		if (whole && quantity > 1 && identity.uiid == item_uiid::none)
		{
			// All or nothing: a tile without room for every unit takes none (0), so the caller tries the next tile and
			// no unit is lost on the way.
			const auto on_tile = std::ranges::count_if(m_ground_items, [map_id, x, y](const ground_item& existing)
			                                           { return existing.map_id == map_id && existing.x == x && existing.y == y; });
			if (on_tile + quantity > m_ground.per_tile_max || m_maps.name_of(map_id) == nullptr)
			{
				return 0;
			}
			std::uint32_t last_placed = 0;
			for (int copy = 0; copy < quantity; ++copy)
			{
				const std::uint32_t placed =
					spawn_ground_item(map_id, x, y, def, 1, durability, owner_character_id, unit, color_id, affix, identity);
				last_placed = placed != 0 ? placed : last_placed;
			}
			return last_placed;
		}
		int on_tile = 0;
		int top_z = -1;
		for (const ground_item& existing : m_ground_items)
		{
			if (existing.map_id == map_id && existing.x == x && existing.y == y)
			{
				++on_tile;
				top_z = std::max(top_z, existing.z);
			}
		}
		if (on_tile >= m_ground.per_tile_max)
		{
			return 0;
		}
		if (m_maps.name_of(map_id) == nullptr)
		{
			log::error("ground item not placed: map id {} is not in hb_world", map_id);
			return 0;
		}

		// Whole-second windows that ceil, so neither is ever shorter than configured.
		const ground_item_windows windows =
			ground_windows_for(unix_time::now_unix_millis(), std::chrono::milliseconds{m_ground.lifetime_ms},
			                   std::chrono::milliseconds{m_ground.owner_protect_ms}, owner_character_id.has_value());
		ground_item item;
		item.instance_id = m_next_ground_item_id++;
		item.item_id = def.id;
		item.display_id = def.display_id;
		item.item_name = def.item_name;
		item.map_id = map_id;
		item.x = x;
		item.y = y;
		item.z = top_z + 1; // the new top of the tile's stack
		item.quantity = quantity;
		item.current_durability = durability;
		item.owner_character_id = owner_character_id; // the owning CHARACTER; nullopt = free for all
		item.placed_by_character_id = identity.placed_by; // HB-0887: who put it down; nullopt = the game
		item.color_id = color_id;                     // HB-0603: the dye travels with the copy
		item.affix = affix;                           // HB-0840: and so does the affix
		item.dropped_at = windows.dropped_at;
		item.despawn_at = windows.despawn_at;
		item.owner_protect_until = windows.owner_protect_until; // set exactly when there is an owner

		item.affix = live_affix(item.affix); // F.8: never a deleted affix's id
		if (whole)
		{
			// HB-0885: the copy's own uiid, or a fresh one whose provenance row lands first (the ground row's key needs it)
			item.uiid = identity.uiid;
			if (item.uiid == item_uiid::none)
			{
				item_creation creation = identity.creation;
				if (creation.kind.has_value() && !creation.map_id.has_value())
				{
					creation.map_id = map_id;
				}
				const std::optional<item_uiid> minted = mint_whole_identity(unit, def.id, creation,
				                                                            item_holder::ground_items,
				                                                            unix_time::to_db(item.dropped_at));
				if (!minted.has_value())
				{
					return 0; // no uiid left: nothing reaches the ground
				}
				item.uiid = *minted;
			}
			m_ground_item_uiids[item.uiid] = item.instance_id;
		}
		unit.ops.push_back(ground_row_insert(static_cast<std::int64_t>(item.instance_id), ground_row_fields(item)));
		const std::uint32_t placed_id = item.instance_id;
		m_ground_items.push_back(std::move(item));

		// stream it to every observer in range on that map (the placer included) by reconciling their sets
		for (client_session& observer : m_clients)
		{
			if (observer.entered && observer.map_id == map_id)
			{
				stream_ground_items(observer, placed_id); // the one send that is a fresh landing
			}
		}
		return placed_id;
	}

	void world_runtime::handle_drop(client_session& session, const hb::shared::net::drop_item_request& request)
	{
		if (session.dead)
		{
			return; // a dead player cannot drop items onto the world - only revive
		}
		if (!items_may_leave(session, "drop"))
		{
			send_inventory_snapshot(session); // the client puts the item back
			return;
		}
		if (economy_paused(session, "drop")) // HB-0845
		{
			send_action_notice(session, hb::shared::net::notice_code::try_again_later);
			send_inventory_snapshot(session); // the client puts the item back
			return;
		}
		// Any owned item may be dropped, equipped ones included (the slot is freed implicitly).
		const auto found = find_inventory_item(session, request.row_id);
		if (found == session.inventory.end())
		{
			log::warning("drop from character {} for unowned item row {} (ignored)", session.character_id,
			             request.row_id);
			return;
		}
		const bool was_equipped = (found->location == location_equipped);

		const int dx = session.entity.tile_x();
		const int dy = session.entity.tile_y();

		// the definition, needed for the display id and the internal name the ground item carries
		const int item_id_local = static_cast<int>(found->item_id);
		const int quantity_local = static_cast<int>(found->quantity);
		const item_definition* def = m_items.definition_of(item_id_local);
		if (def == nullptr)
		{
			log::warning("drop from character {} for item {} with no definition (ignored)", session.character_id,
			             item_id_local);
			return;
		}
		// A bound item never leaves the character (HB-0502), GM mode included (HB-0511).
		if (!item_may_leave(*def, *found))
		{
			send_action_notice(session, hb::shared::net::notice_code::item_bound);
			send_inventory_snapshot(session); // the client puts the dragged item back (HB-0511)
			return;
		}

		// The picked amount, clamped to the stack; 0 or over drops it all, less splits it.
		int drop_qty = static_cast<int>(request.quantity);
		if (drop_qty <= 0 || drop_qty > quantity_local)
		{
			drop_qty = quantity_local;
		}
		// HB-0885: a whole item keeps its uiid on the ground; a frozen one goes nowhere (the client puts it back).
		const bool whole = is_whole_held(session, *found);
		const item_uiid uiid = uiid_of(*found);
		if (whole && (item_frozen(uiid) || uiid == item_uiid::none))
		{
			send_inventory_snapshot(session);
			return;
		}
		if (whole)
		{
			// a whole row moves whole, never split into two holders of one uiid
			drop_qty = quantity_local;
		}
		if (def->id == m_items.gold_item_id())
		{
			// HB-0885: a sale's credit in escrow never leaves the bag
			drop_qty = static_cast<int>(std::min<std::int64_t>(drop_qty, spendable_gold(session)));
			if (drop_qty <= 0)
			{
				send_inventory_snapshot(session);
				return;
			}
		}
		// HB-0887: never more than the ledger says the bag holds
		if (!whole && !ledger_covers(bag_of(session.character_id), def->id, drop_qty, cause_of(ledger_move_kind::drop)))
		{
			send_inventory_snapshot(session);
			return;
		}
		const bool drop_all = drop_qty >= quantity_local;

		// Place first, then take it from the bag, so a full tile never destroys it. Wear travels with the
		// instance, so the ground cannot launder a broken item. The ground row and the bag change are one unit.
		write_unit unit = atomic_unit(unit_drop);
		item_identity identity;
		if (whole)
		{
			identity.uiid = uiid;
		}
		identity.placed_by = session.character_id; // HB-0887
		const std::uint32_t placed = spawn_ground_item(session.map_id, dx, dy, *def, drop_qty,
		                                               static_cast<int>(found->current_durability),
		                                               session.character_id, unit, found->color_id,
		                                               item_affix_of(session, found->id), identity);
		if (placed == 0)
		{
			send_action_notice(session, hb::shared::net::notice_code::ground_tile_full);
			send_inventory_snapshot(session); // the client puts the dragged item back (HB-0511)
			return;
		}
		// HB-0885: a refused drop never left the bag and never reached the ground; memory is put back to say so
		unit.on_refused = drop_undo(session.character_id, placed, bag_copy_of(session, *found));
		if (whole)
		{
			unit.ops.push_back(provenance_handoff(uiid, item_holder::player_items, item_holder::ground_items,
			                                      session.character_id, unix_time::to_db(unix_time::now_unix_seconds())));
			watch_handoff(unit, uiid); // after the undo: it runs first, then the verdict reads
		}
		// split the source: a full drop removes the row + inventory entry; a partial drop keeps the remainder
		keep_or_remove_owned_stack(session, found, drop_all ? 0 : quantity_local - drop_qty,
		                           unix_time::now_unix_seconds(), unit, item_departure::dropped);
		if (!whole)
		{
			ledger_move(unit, bag_of(session.character_id), ground_of(placed), def->id, drop_qty, ledger_move_kind::drop);
		}
		enqueue_player_unit(session.character_id, std::move(unit));
		send_inventory_snapshot(session); // the bag (and, if it was worn, the equipped set) lost the item
		if (was_equipped)
		{
			broadcast_equipment_change(session); // it left the worn set: observers drop the on-character overlay
		}
		log::info("ground items: character {} dropped {}x item row {} at {} ({},{}) instance {} (kept {})",
		          session.character_id, drop_qty, request.row_id, m_maps.label_of(session.map_id), dx, dy, placed,
		          drop_all ? 0 : quantity_local - drop_qty);
	}

	void world_runtime::handle_pickup(client_session& session, const hb::shared::net::pickup_request& request)
	{
		if (session.dead)
		{
			return; // a dead player cannot pick up items - only revive
		}
		interrupt_gathering(session); // a ground-item click ends a herb pick (HB-0815)
		// A status that blocks picking up answers with status_forbids (nothing seeded sets it yet).
		if (gates_of(session.statuses).blocks_pickup)
		{
			log::debug("pickup refused: player {} is gated by a status", session.entity.id());
			send_action_notice(session, hb::shared::net::notice_code::status_forbids);
			return;
		}
		static_cast<void>(request.ground_instance_id); // the server re-resolves the authoritative top, ignoring it

		// Shared with Possession (#26, a remote pickup) so the two can never disagree; only the own-tile
		// position and the blocks_pickup gate are hand-pickup specific.
		std::string detail;
		static_cast<void>(take_top_ground_item(session, session.map_id, session.entity.tile_x(),
		                                       session.entity.tile_y(), true, detail));
	}

	bool world_runtime::take_top_ground_item(client_session& session, std::int64_t map_id, int x,
	                                         int y, bool enforce_owner_window, std::string& detail)
	{
		namespace game = hb::shared::game;
		const int px = x;
		const int py = y;
		// HB-0845: the hand pickup and Possession alike wait while the database is out of reach
		if (economy_paused(session, "pickup"))
		{
			detail = "the database is out of reach";
			send_action_notice(session, hb::shared::net::notice_code::try_again_later);
			return false;
		}

		// re-resolve the TOP (highest z) item on the named tile
		ground_item* top = nullptr;
		for (ground_item& item : m_ground_items)
		{
			if (item.map_id == map_id && item.x == px && item.y == py &&
			    (top == nullptr || item.z > top->z))
			{
				top = &item;
			}
		}
		if (top == nullptr)
		{
			detail = "nothing on the tile";
			send_action_notice(session, hb::shared::net::notice_code::item_gone);
			return false;
		}
		if (item_frozen(top->uiid))
		{
			detail = "the item is held for a verdict"; // HB-0885: refused silently, as if nothing changed
			return false;
		}

		const unix_time::unix_millis now_ms = unix_time::now_unix_millis();
		// Owner window, by character id so a relogged owner keeps the claim. Possession respects it too
		// (enforce_owner_window is the one switch if theft should ever be total).
		if (enforce_owner_window && top->owner_character_id.has_value() &&
		    *top->owner_character_id != session.character_id && top->owner_protect_until.has_value() &&
		    now_ms < *top->owner_protect_until)
		{
			detail = "still inside the owner's protection window";
			send_action_notice(session, hb::shared::net::notice_code::not_owner_yet);
			return false;
		}
		const item_definition* def = m_items.definition_of(top->item_id);
		if (def == nullptr)
		{
			detail = "the ground instance names an item that is not in the catalog";
			send_action_notice(session, hb::shared::net::notice_code::item_gone);
			return false;
		}
		// GM mode skips the faction gate, as equipping does (HB-0492, HB-0496).
		if (!session.gm_mode && !item_serves_faction(session, *def))
		{
			detail = "the item is locked to another faction";
			send_action_notice(session, hb::shared::net::notice_code::item_wrong_faction);
			return false;
		}
		// HB-0843: a pile is one copy of a grouped type (a grouped type never stacks)
		if (refuse_owned_limit(session, *def, top->affix.has_value() ? top->affix->affix_id : 0))
		{
			detail = "past a unique group's limit";
			return false;
		}
		// The bag limit, in slots: what fits is taken and the rest stays on the ground (user, 2026-10-01).
		const int ground_quantity = top->quantity;
		const bag_intake intake = bag_intake_of(session, *def, ground_quantity, top->affix.has_value());
		if (intake.accepted <= 0)
		{
			detail = "the taker's bag is full";
			send_action_notice(session, hb::shared::net::notice_code::inventory_full);
			return false;
		}

		// NULL durability enters full; anything else is restored as dropped (broken stays broken). HB-0840: an
		// affixed copy comes back with its roll, bounded by its own maximum.
		const std::optional<item_affix_copy> picked_affix =
			top->affix.has_value() ? std::optional<item_affix_copy>(affix_copy_of(*def, *top->affix)) : std::nullopt;
		const int copy_max = picked_affix.has_value() ? picked_affix->max_durability : def->max_durability;
		const int pickup_durability = top->current_durability.has_value()
		                                  ? std::clamp(*top->current_durability, 0, copy_max)
		                                  : copy_max;

		// The bag's rows and the ground row's removal (or its smaller quantity) are one unit: a crash either
		// moved the units into the bag or left them on the ground.
		write_unit unit = atomic_unit(unit_pickup);
		// HB-0885: a whole item comes back under its own uiid (HB-0898: in a fresh row, the same link), its provenance
		// moved only while it still reads "ground".
		const item_uiid picked_uiid = top->uiid;
		const bool picked_whole = picked_uiid != item_uiid::none;
		item_identity identity;
		identity.uiid = picked_uiid;
		const ground_item original = *top; // the refusal's undo
		const std::unordered_map<std::uint64_t, std::int64_t> bag_before = row_quantities(session.inventory, def->id);
		// Gold is gained through the one gold path; anything else arrives as a picked-up row.
		const int taken =
			def->id == m_items.gold_item_id()
				? static_cast<int>(grant_gold(session, intake.accepted, gold_source::pickup, unit))
				: grant_item(session, *def, intake.accepted, pickup_durability, m_item_ids,
				             std::chrono::floor<std::chrono::seconds>(now_ms), unit, item_origin::picked_up,
				             false, top->color_id, picked_affix, identity);
		if (picked_whole && taken > 0)
		{
			unit.ops.push_back(provenance_handoff(picked_uiid, item_holder::ground_items, item_holder::player_items,
			                                      session.character_id,
			                                      unix_time::to_db(std::chrono::floor<std::chrono::seconds>(now_ms))));
		}
		// HB-0887: gold the taker put down itself was never gained; a pile the game or another placed is
		const bool own_pile = original.placed_by_character_id == session.character_id;
		if (def->id == m_items.gold_item_id() && taken > 0 && !own_pile)
		{
			// HB-0794: ground gold is gold gained and its own count.
			const std::uint64_t gold = static_cast<std::uint64_t>(taken);
			m_statistics.add(session.character_id, statistic::gold_gained, gold);
			m_statistics.add(session.character_id, statistic::gold_picked_up, gold);
		}
		const int left = ground_quantity - taken;
		const std::uint32_t ground_id = top->instance_id;
		if (left > 0)
		{
			top->quantity = left;
			hb::shared::db::fields smaller{{"quantity", static_cast<std::int64_t>(left)}};
			if (picked_whole)
			{
				// HB-0885: the uiid went into the bag; the units left behind take a fresh one, its provenance first
				const std::optional<item_uiid> fresh =
					mint_whole_identity(unit, def->id, {}, item_holder::ground_items,
					                    unix_time::to_db(std::chrono::floor<std::chrono::seconds>(now_ms)));
				const auto indexed = m_ground_item_uiids.find(picked_uiid);
				if (indexed != m_ground_item_uiids.end() && indexed->second == ground_id)
				{
					m_ground_item_uiids.erase(indexed);
				}
				// no uiid left: the remainder stays a pile with no link, which the next boot adopts or quarantines
				top->uiid = fresh.value_or(item_uiid::none);
				smaller[std::string(item_provenance_link)] = link_cell(top->uiid);
				if (top->uiid != item_uiid::none)
				{
					m_ground_item_uiids[top->uiid] = ground_id;
				}
			}
			unit.ops.push_back(ground_row_update(static_cast<std::int64_t>(ground_id), std::move(smaller)));
		}
		else
		{
			write_op removal = ground_row_remove(static_cast<std::int64_t>(ground_id));
			removal.must_match = picked_whole; // HB-0885: a whole copy must still be on the ground
			unit.ops.push_back(std::move(removal));
			forget_ground_item(ground_id);
		}
		if (!picked_affix.has_value())
		{
			ledger_move(unit, ground_of(ground_id), bag_of(session.character_id), def->id, taken, ledger_move_kind::pickup);
		}
		// HB-0885: a refused pickup never left the ground and never reached the bag; memory is put back to say so
		world_runtime* const runtime = this;
		const std::int64_t taker = session.character_id;
		unit.on_refused = [runtime, taker, original, bag_before]()
		{
			const bag_mark corrected_from = runtime->mark_bag_of(taker);
			write_unit fix = atomic_unit(unit_pickup);
			runtime->withdraw_granted_rows(taker, original.item_id, bag_before, fix);
			runtime->restore_ground_copy(original);
			runtime->guard_correction(fix, corrected_from); // HB-0845
			runtime->enqueue_player_unit(taker, std::move(fix));
		};
		unit.holds_items = true; // HB-0845: nothing picked up leaves the bag before the pickup lands
		if (picked_whole && taken > 0)
		{
			watch_handoff(unit, picked_uiid); // after the undo: it runs first, then the verdict reads
		}
		enqueue_player_unit(session.character_id, std::move(unit));
		broadcast_ground_item_vanished(ground_id);
		if (left > 0)
		{
			// The smaller stack is shown again under its own id: the appear carries the quantity.
			for (client_session& observer : m_clients)
			{
				if (observer.entered && observer.map_id == map_id)
				{
					stream_ground_items(observer);
				}
			}
			send_action_notice(session, hb::shared::net::notice_code::inventory_full);
		}

		send_inventory_snapshot(session);
		detail = std::format("took {}x '{}' (instance {}, {} merged, {} in {} new stack(s), {} left on the ground)",
		                     taken, def->item_name, ground_id, intake.topped_up, taken - intake.topped_up,
		                     intake.slots, left);
		log::info("ground items: character {} picked up {}x ground item {} at {} ({},{}) ({} merged, {} in {} "
		          "new stack(s), {} left on the ground)",
		          session.character_id, taken, ground_id, m_maps.label_of(map_id), px, py, intake.topped_up,
		          taken - intake.topped_up, intake.slots, left);
		return true;
	}

	void world_runtime::despawn_ground_items()
	{
		if (m_ground_items.empty())
		{
			return;
		}
		const unix_time::unix_millis now = unix_time::now_unix_millis();
		for (std::size_t i = 0; i < m_ground_items.size();)
		{
			if (now < m_ground_items[i].despawn_at || item_frozen(m_ground_items[i].uiid))
			{
				++i; // HB-0885: a frozen copy waits for its verdict
				continue;
			}
			const std::uint32_t id = m_ground_items[i].instance_id;
			// Its insert went through the same queue (db_off_tick P3), so FIFO order lands the insert first.
			write_unit unit = single_statement_unit(unit_ground_despawn, ground_row_remove(static_cast<std::int64_t>(id)));
			const item_uiid uiid = m_ground_items[i].uiid;
			const item_definition* def = m_items.definition_of(m_ground_items[i].item_id);
			if (uiid != item_uiid::none && def != nullptr)
			{
				// HB-0885: a whole item gone for good, the row first (its key points at provenance); one unit
				unit.atomic = true;
				queue_whole_item_destroyed(unit, uiid, *def, m_ground_items[i].affix.has_value(), item_holder::ground_items);
				m_ground_item_uiids.erase(uiid);
			}
			else if (!m_ground_items[i].affix.has_value())
			{
				// HB-0887: a stack gone for good; the posting makes the unit atomic with the row's removal
				ledger_burn(unit, ground_of(id), m_ground_items[i].item_id, m_ground_items[i].quantity, ledger_sink::despawn);
			}
			m_persistence.enqueue(std::move(unit));
			broadcast_ground_item_vanished(id); // observers drop it; does not touch m_ground_items
			m_ground_items[i] = std::move(m_ground_items.back());
			m_ground_items.pop_back();
			// do not advance i: the swapped-in element still needs checking
		}
	}

	void world_runtime::forget_ground_item(std::uint32_t instance_id)
	{
		const auto found = std::ranges::find_if(m_ground_items, [instance_id](const ground_item& item)
		                                        { return item.instance_id == instance_id; });
		if (found == m_ground_items.end())
		{
			return;
		}
		if (found->uiid != item_uiid::none)
		{
			// only this copy's entry: a second copy of the uiid (a dupe the verdict keeps one of) keeps its own
			const auto indexed = m_ground_item_uiids.find(found->uiid);
			if (indexed != m_ground_item_uiids.end() && indexed->second == instance_id)
			{
				m_ground_item_uiids.erase(indexed);
			}
		}
		m_ground_items.erase(found);
	}
} // namespace hb::server

