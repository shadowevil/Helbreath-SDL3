#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "persistence_character.h"
#include "persistence_player.h"

#include "shared/util/self_test.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// HB-0597: dyes - use_item_on_item_request and handle_use_item_on_item. Debug builds only. Members declared in
// world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;

		// What one handler call sent a session: its notices, whether a bag snapshot and an equipment update went.
		struct dye_reply
		{
			std::vector<std::uint16_t> notices;
			bool inventory_sent = false;
			std::optional<net::entity_equipment_updated> equipment;
		};

		bool only_notice(const dye_reply& reply, net::notice_code code)
		{
			return reply.notices.size() == 1 && reply.notices.front() == static_cast<std::uint16_t>(code);
		}

		// The color_id a unit set on `row id`, if it set one.
		std::optional<std::int64_t> colour_written(const std::vector<write_unit>& units, std::uint64_t row_id)
		{
			std::optional<std::int64_t> written;
			for (const write_unit& unit : units)
			{
				for (const write_op& op : unit.ops)
				{
					const auto key = op.condition.find(std::string(player_items_key));
					const auto colour = op.values.find("color_id");
					const bool on_row_id = key != op.condition.end() &&
					                     std::holds_alternative<std::int64_t>(key->second) &&
					                     std::get<std::int64_t>(key->second) == static_cast<std::int64_t>(row_id);
					if (on_row_id && colour != op.values.end() && std::holds_alternative<std::int64_t>(colour->second))
					{
						written = std::get<std::int64_t>(colour->second);
					}
				}
			}
			return written;
		}

		void check_wire(hb::shared::util::self_test_checks& check)
		{
			constexpr std::uint64_t tool = 0x0102030405060708;
			constexpr std::uint64_t target = 0x1112131415161718;
			constexpr std::size_t request_size = sizeof(std::uint16_t) + 2 * sizeof(std::uint64_t); // id, two row ids
			net::use_item_on_item_request request;
			request.tool_row_id = tool;
			request.target_row_id = target;
			const net::message wire = request.serialize();
			const std::optional<net::use_item_on_item_request> back = net::use_item_on_item_request::deserialize(wire);
			check(static_cast<int>(net::message_id::use_item_on_item_request) == 0x0209 &&
			          wire.payload.size() == request_size && back.has_value() && back->tool_row_id == tool &&
			          back->target_row_id == target,
			      "dye wire: use_item_on_item_request 0x0209 round-trips both row ids in 18 bytes");
			net::message trailing = wire;
			trailing.payload.push_back(0);
			net::message short_wire = wire;
			short_wire.payload.pop_back();
			check(!net::use_item_on_item_request::deserialize(trailing).has_value() &&
			          !net::use_item_on_item_request::deserialize(short_wire).has_value(),
			      "dye wire: a trailing or a missing byte is refused");

			constexpr std::uint16_t dyed_colour = 9;
			net::inventory_update update;
			net::inventory_item row;
			row.id = target;
			row.color_id = dyed_colour;
			update.items.push_back(row);
			const net::message update_wire = update.serialize();
			const std::optional<net::inventory_update> update_back = net::inventory_update::deserialize(update_wire);
			// HB-0597: 29 + the u16 color_id; HB-0840 then appends the u16 affix_id (F.4) and the i32 unit_value
			constexpr std::size_t color_at = 29;
			constexpr std::size_t row_bytes = 41; // HB-0898: + the u32 uiid
			const std::size_t color_byte = net::inventory_update_header_size + color_at;
			check(net::inventory_item_wire_size == row_bytes &&
			          update_wire.payload.size() == net::inventory_update_header_size + net::inventory_item_wire_size &&
			          update_wire.payload[color_byte] == dyed_colour && update_wire.payload[color_byte + 1] == 0 &&
			          update_back.has_value() && update_back->items.size() == 1 &&
			          update_back->items.front().color_id == dyed_colour,
			      "dye wire: inventory_item carries color_id at byte 29, before the affix block, 41 bytes a row");
		}

		// A characters row with every column the load reads, so load_stored_character reaches the items.
		write_op character_row(std::int64_t character_id, std::int64_t account_id)
		{
			hb::shared::db::fields values;
			for (const char* column :
			     {"sex", "skin", "hair_style", "hair_color", "underwear_color", "strength", "vitality", "dexterity",
			      "intelligence", "magic", "spirit", "agility", "unspent_stat_points", "level", "hunger", "faction",
			      "engagement", "criminal_count", "critical_strikes", "experience", "level_visibility", "map_visibility"})
			{
				values[column] = std::int64_t{0};
			}
			values["id"] = character_id;
			values["account_id"] = account_id;
			values["starter_items_granted"] = std::int64_t{1}; // HB-0629: an existing character
			values["name"] = std::string("Dyer");
			return write_op{write_kind::insert, hb::shared::db::schema_kind::player, std::string(characters_table),
			                std::move(values), {{"id", character_id}}};
		}
	} // namespace

	bool world_runtime::self_test_dyes(hb::shared::db::database& world, map_service& maps)
	{
		hb::shared::util::self_test_checks check;
		check_wire(check);

		constexpr int field_half = 4;
		constexpr std::uint32_t dyer_object = 0x7F000131;
		constexpr std::uint32_t watcher_object = 0x7F000132;
		constexpr std::int64_t dyer_character = 9131;
		constexpr std::int64_t watcher_character = 9132;
		constexpr std::int64_t dyer_account = 9131;
		constexpr std::size_t sessions = 2;
		// ids above any seeded row
		constexpr int dye_effect_id = self_test_ids::dyes_dye_effect_id;
		constexpr int clear_effect_id = self_test_ids::dyes_clear_effect_id;
		constexpr int dye_item_id = self_test_ids::dyes_dye_effect_id;
		constexpr int clear_item_id = self_test_ids::dyes_clear_effect_id;
		constexpr int cape_item_id = self_test_ids::dyes_cape_item_id;
		constexpr int ring_item_id = self_test_ids::dyes_ring_item_id;
		constexpr int dye_colour = 9; // an item colour (usage 6) the dye sets
		constexpr int cape_own_colour = 3;
		constexpr std::uint64_t dye_a = 0x5001;
		constexpr std::uint64_t dye_b = 0x5002;
		constexpr std::uint64_t clear_dye = 0x5004;
		constexpr std::uint64_t bag_cape = 0x5010;
		constexpr std::uint64_t worn_cape = 0x5011;
		constexpr std::uint64_t ring = 0x5012;
		constexpr std::uint64_t unheld = 0x5099;
		constexpr double at = 100.0;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "dyes: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		const auto dye_effect = [&rig](int id, int colour)
		{
			effect_definition effect;
			effect.id = id;
			effect.effect_name = std::format("self_test_dye_{}", id);
			effect.kind = static_cast<int>(game::item_effect::dye_item);
			effect.trigger = static_cast<int>(game::effect_trigger::on_item_use);
			effect.color_id = colour;
			rig.items.self_test_define_effect(effect); // no cooldown, so each call below is judged on its own
		};
		dye_effect(dye_effect_id, dye_colour);
		dye_effect(clear_effect_id, 0);
		const auto define = [&rig](int id, int effect_id, bool dyable, game::equip_position position)
		{
			item_definition def;
			def.id = id;
			def.item_name = std::format("self_test_item_{}", id);
			def.effect_ids[0] = effect_id;
			def.max_usage = 1;
			def.is_dyable = dyable;
			def.color_id = id == cape_item_id ? cape_own_colour : 0;
			def.equip_position = static_cast<int>(position);
			def.is_equippable = position != game::equip_position::none;
			def.item_type = static_cast<int>(dyable || def.is_equippable ? game::item_type::armor
			                                                               : game::item_type::consumable);
			rig.items.self_test_define(def);
		};
		define(dye_item_id, dye_effect_id, false, game::equip_position::none);
		define(clear_item_id, clear_effect_id, false, game::equip_position::none);
		define(cape_item_id, 0, true, game::equip_position::back);
		define(ring_item_id, 0, false, game::equip_position::finger);

		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(sessions);
		client_session& dyer =
			sim.self_test_enter_player(dyer_object, dyer_character, field->identity, field->centre.x, field->centre.y);
		client_session& watcher = sim.self_test_enter_player(watcher_object, watcher_character, field->identity,
		                                                     field->centre.x + 1, field->centre.y);
		watcher.known_ids.push_back(dyer_object); // the watcher sees the dyer, so a worn dye reaches it
		const auto hold = [&sim, &dyer](std::uint64_t row_id, int item_id, std::uint8_t location, std::uint8_t worn_slot)
		{
			net::inventory_item row;
			row.id = row_id;
			row.item_id = static_cast<std::uint32_t>(item_id);
			row.location = location;
			row.worn_slot = worn_slot;
			dyer.inventory.push_back(row);
			sim.self_test_link_whole(dyer);
		};
		const auto back_slot = static_cast<std::uint8_t>(game::equip_position::back);
		hold(dye_a, dye_item_id, location_inventory, 0);
		hold(dye_b, dye_item_id, location_inventory, 0);
		hold(clear_dye, clear_item_id, location_inventory, 0);
		hold(bag_cape, cape_item_id, location_inventory, 0);
		hold(worn_cape, cape_item_id, location_equipped, back_slot);
		hold(ring, ring_item_id, location_inventory, 0);
		const auto held = [&sim, &dyer](std::uint64_t row_id)
		{ return sim.find_inventory_item(dyer, row_id) != dyer.inventory.end(); };
		const auto colour_of = [&sim, &dyer](std::uint64_t row_id) -> int
		{
			const auto found = sim.find_inventory_item(dyer, row_id);
			return found != dyer.inventory.end() ? static_cast<int>(found->color_id) : -1;
		};
		struct call_result
		{
			dye_reply dyer;
			dye_reply watcher;
			std::vector<write_unit> units;
		};
		const auto read_reply = [](const client_session& session, std::size_t mark)
		{
			dye_reply reply;
			for (const net::message& sent : self_test_queued_messages(session, mark))
			{
				const std::optional<net::message_id> id = net::peek_message_id(sent);
				if (id == net::message_id::action_notice)
				{
					if (const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent))
					{
						reply.notices.push_back(notice->code);
					}
				}
				else if (id == net::message_id::inventory_update)
				{
					reply.inventory_sent = true;
				}
				else if (id == net::message_id::entity_equipment_updated)
				{
					reply.equipment = net::entity_equipment_updated::deserialize(sent);
				}
			}
			return reply;
		};
		const auto use_on = [&sim, &dyer, &watcher, &read_reply](std::uint64_t tool, std::uint64_t target)
		{
			const std::size_t dyer_mark = dyer.conn.queued_bytes().size();
			const std::size_t watcher_mark = watcher.conn.queued_bytes().size();
			const std::size_t units_before = sim.m_persistence.self_test_outgoing_units().size();
			net::use_item_on_item_request request;
			request.tool_row_id = tool;
			request.target_row_id = target;
			sim.handle_use_item_on_item(dyer, request, at);
			call_result result{read_reply(dyer, dyer_mark), read_reply(watcher, watcher_mark), {}};
			std::vector<write_unit> units = sim.m_persistence.self_test_outgoing_units();
			result.units.assign(units.begin() + static_cast<std::ptrdiff_t>(units_before), units.end());
			return result;
		};

		// refusals spend nothing and write nothing
		const call_result not_dyable = use_on(dye_a, ring);
		const call_result missing = use_on(dye_a, unheld);
		const call_result itself = use_on(dye_a, dye_a);
		const call_result not_a_dye = use_on(bag_cape, ring);
		check(only_notice(not_dyable.dyer, net::notice_code::item_not_dyable) &&
		          only_notice(missing.dyer, net::notice_code::dye_target_missing) &&
		          only_notice(itself.dyer, net::notice_code::dye_target_missing) &&
		          only_notice(not_a_dye.dyer, net::notice_code::item_not_dyable) && not_dyable.units.empty() &&
		          missing.units.empty() && itself.units.empty() && not_a_dye.units.empty() && held(dye_a) &&
		          colour_of(ring) == 0,
		      "dyes: a non-dyeable target, an unheld one, the dye itself and a non-dye tool are refused, nothing spent");

		// a plain use of a dye is ignored: no notice, no write, the dye kept
		const std::size_t plain_mark = dyer.conn.queued_bytes().size();
		const std::size_t plain_units = sim.m_persistence.self_test_outgoing_units().size();
		sim.handle_use_item(dyer, net::use_item_request{.row_id = dye_a}, at);
		check(self_test_queued_messages(dyer, plain_mark).empty() &&
		          sim.m_persistence.self_test_outgoing_units().size() == plain_units && held(dye_a),
		      "dyes: a plain use_item_request on a dye is ignored and spends nothing");

		// a bag item: coloured, persisted with the spent dye in one unit, no broadcast
		// the colour, the spent dye's row, and (HB-0885) the whole dye's provenance going with it
		constexpr std::size_t bag_dye_ops = 3;
		const call_result bag = use_on(dye_a, bag_cape);
		check(only_notice(bag.dyer, net::notice_code::item_dyed) && bag.dyer.inventory_sent &&
		          colour_of(bag_cape) == dye_colour && !held(dye_a) && bag.units.size() == 1 &&
		          bag.units.front().atomic && colour_written(bag.units, bag_cape) == dye_colour &&
		          bag.units.front().ops.size() == bag_dye_ops && !bag.watcher.equipment.has_value(),
		      "dyes: a bag item takes the colour, the dye is spent, both in one atomic unit, no broadcast");

		// a worn item: the owner's snapshot and the observers' equipment both carry the dye over the type's colour
		const call_result worn = use_on(dye_b, worn_cape);
		const auto worn_colour = [](const std::optional<net::entity_equipment_updated>& update) -> int
		{
			if (!update.has_value() || update->worn.empty())
			{
				return -1;
			}
			return static_cast<int>(update->worn.front().color_id);
		};
		check(only_notice(worn.dyer, net::notice_code::item_dyed) && worn.dyer.inventory_sent &&
		          colour_of(worn_cape) == dye_colour && colour_written(worn.units, worn_cape) == dye_colour &&
		          !held(dye_b) && worn_colour(worn.watcher.equipment) == dye_colour,
		      "dyes: a worn item is dyed, the owner gets the snapshot and observers the new colour");

		// Clear: back to 0, and the worn piece shows the type's own colour again
		const call_result cleared = use_on(clear_dye, worn_cape);
		check(only_notice(cleared.dyer, net::notice_code::item_dyed) && colour_of(worn_cape) == 0 &&
		          colour_written(cleared.units, worn_cape) == 0 && !held(clear_dye) &&
		          worn_colour(cleared.watcher.equipment) == cape_own_colour,
		      "dyes: Clear resets color_id to 0 and the worn piece falls back to the item's own colour");

		// a dye that changes nothing is refused free: the same colour again, and Clear on an undyed item
		constexpr std::uint64_t dye_c = 0x5003;
		constexpr std::uint64_t clear_dye_b = 0x5005;
		hold(dye_c, dye_item_id, location_inventory, 0);
		hold(clear_dye_b, clear_item_id, location_inventory, 0);
		const call_result same = use_on(dye_c, bag_cape);
		const call_result clear_undyed = use_on(clear_dye_b, worn_cape);
		check(only_notice(same.dyer, net::notice_code::item_already_that_colour) &&
		          only_notice(clear_undyed.dyer, net::notice_code::item_already_that_colour) && same.units.empty() &&
		          clear_undyed.units.empty() && held(dye_c) && held(clear_dye_b) && colour_of(bag_cape) == dye_colour &&
		          colour_of(worn_cape) == 0,
		      "dyes: the target's own colour again, or Clear on an undyed item, is refused and spends nothing");

		// relog: the written colour is what the character load hands the next enter
		memory_row_store store;
		store.apply(character_row(dyer_character, dyer_account));
		store.apply(item_row_insert(static_cast<std::int64_t>(bag_cape),
		                            static_cast<item_uiid>(bag_cape + item_id_sequences::self_test_uiid_offset),
		                            {{"character_id", dyer_character},
		                             {"item_id", std::int64_t{cape_item_id}},
		                             {"quantity", std::int64_t{1}},
		                             {"location", std::int64_t{location_inventory}},
		                             {"worn_slot", std::int64_t{0}},
		                             {"pos_x", std::int64_t{0}},
		                             {"pos_y", std::int64_t{0}},
		                             {"pos_z", std::int64_t{1}},
		                             {"usage_count", std::int64_t{0}},
		                             {"is_soulbound", std::int64_t{0}},
		                             {"color_id", std::int64_t{0}}}));
		for (const write_unit& unit : bag.units)
		{
			for (const write_op& op : unit.ops)
			{
				store.apply(unshaped(op));
			}
		}
		const stored_character loaded = load_stored_character(store, dyer_character, dyer_account);
		check(loaded.status == stored_character_status::loaded && loaded.items.size() == 1 &&
		          loaded.items.front().color_id == dye_colour,
		      "dyes: the colour survives a relog - the character load reads player_items.color_id back");

		const bool round_trips = self_test_dye_round_trips(sim, dyer, world, bag_cape, cape_item_id, dye_colour);
		return check.ok() && round_trips;
	}

	bool world_runtime::self_test_dye_round_trips(world_runtime& sim, client_session& dyer,
	                                              hb::shared::db::database& world, std::uint64_t dyed_row_id,
	                                              int dyed_item_id, int dye_colour)
	{
		hb::shared::util::self_test_checks check;
		// HB-0603: a dyed copy keeps its colour when its row leaves player_items and is minted again.
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		constexpr std::int64_t minted_row_id_floor = self_test_ids::dyes_minted_row_id_floor;
		constexpr std::int64_t buyback_id_floor = self_test_ids::dyes_minted_row_id_floor;
		constexpr std::uint32_t keeper_ucid = creature_ucid_base + 9131;
		constexpr std::uint32_t whole_stack = 0; // a drop or sale of quantity 0 takes the whole stack
		constexpr int sellable_cape_id = self_test_ids::dyes_sellable_cape_id;
		constexpr int sellable_durability = 10;
		constexpr std::int64_t buyback_purse = 100'000;
		constexpr std::uint64_t sellable_row_id = 0x5020;
		constexpr double at = 100.0;
		static_cast<void>(sim.m_item_ids.self_test_seed(minted_row_id_floor));
		static_cast<void>(sim.m_buyback_ids.seed(buyback_id_floor));

		// the bag copy of `item_id` other than `except`; nullptr when none
		const auto bag_copy_of = [&dyer](int item_id, std::uint64_t except) -> const net::inventory_item*
		{
			for (const net::inventory_item& item : dyer.inventory)
			{
				if (static_cast<int>(item.item_id) == item_id && item.location == location_inventory && item.id != except)
				{
					return &item;
				}
			}
			return nullptr;
		};
		const auto written_on = [](const std::vector<write_unit>& units, std::string_view table) -> std::optional<std::int64_t>
		{
			std::optional<std::int64_t> written;
			for (const write_unit& unit : units)
			{
				for (const write_op& op : unit.ops)
				{
					const auto colour = op.values.find("color_id");
					if (op.kind == write_kind::insert && op.table == table && colour != op.values.end() &&
					    std::holds_alternative<std::int64_t>(colour->second))
					{
						written = std::get<std::int64_t>(colour->second);
					}
				}
			}
			return written;
		};
		const auto units_since = [&sim](std::size_t before)
		{
			std::vector<write_unit> units = sim.m_persistence.self_test_outgoing_units();
			return std::vector<write_unit>(units.begin() + static_cast<std::ptrdiff_t>(before), units.end());
		};

		// drop + pickup
		const int tile_x = dyer.entity.tile_x();
		const int tile_y = dyer.entity.tile_y();
		std::size_t before = sim.m_persistence.self_test_outgoing_units().size();
		const auto dyed_held = sim.find_inventory_item(dyer, dyed_row_id);
		const std::uint32_t dyed_uiid = dyed_held != dyer.inventory.end() ? dyed_held->uiid : 0;
		sim.handle_drop(dyer, net::drop_item_request{.row_id = dyed_row_id, .quantity = whole_stack});
		const std::vector<write_unit> dropped = units_since(before);
		const auto on_ground = std::find_if(sim.m_ground_items.begin(), sim.m_ground_items.end(),
		                                    [&](const ground_item& item)
		                                    {
			                                    return item.map_id == dyer.map_id && item.x == tile_x && item.y == tile_y &&
			                                           item.item_id == dyed_item_id;
		                                    });
		check(sim.find_inventory_item(dyer, dyed_row_id) == dyer.inventory.end() && on_ground != sim.m_ground_items.end() &&
		          on_ground->color_id == dye_colour && written_on(dropped, ground_items_table) == dye_colour,
		      "dyes: a dropped dyed item lies on the ground with its colour, and the ground_items row carries it");
		before = sim.m_persistence.self_test_outgoing_units().size();
		sim.handle_pickup(dyer, net::pickup_request{});
		const std::vector<write_unit> picked = units_since(before);
		// HB-0898: a whole item comes back as a fresh row linking the uiid it was dropped with.
		const auto picked_copy = std::ranges::find(dyer.inventory, dyed_uiid, &net::inventory_item::uiid);
		check(dyed_uiid != 0 && picked_copy != dyer.inventory.end() && picked_copy->id != dyed_row_id &&
		          picked_copy->color_id == dye_colour &&
		          written_on(picked, player_items_table) == dye_colour,
		      "dyes: picking the dyed item up mints a row with its colour under the same uiid, in the bag and in "
		      "player_items");

		// sell + buy-back, at a shop that buys and sells
		const shop_definition* shop = nullptr;
		for (const hb::shared::db::row_set::row_view row : world.select_rows("shops", {"id"}, {}))
		{
			const shop_definition* candidate = sim.m_shops.shop_of(static_cast<int>(row.int64(0)));
			if (candidate != nullptr && candidate->can_buy && candidate->can_sell)
			{
				shop = candidate;
				break;
			}
		}
		check(shop != nullptr, "dyes: the world has a shop that buys and sells");
		if (shop == nullptr)
		{
			return check.ok();
		}
		item_definition sellable;
		sellable.id = sellable_cape_id;
		sellable.item_name = std::format("self_test_item_{}", sellable_cape_id);
		sellable.is_dyable = true;
		sellable.max_durability = sellable_durability;
		sellable.equip_position = static_cast<int>(game::equip_position::back);
		sellable.is_equippable = true;
		sellable.item_type = static_cast<int>(game::item_type::armor);
		sim.m_items.self_test_define(sellable);
		net::inventory_item held;
		held.id = sellable_row_id;
		held.item_id = static_cast<std::uint32_t>(sellable_cape_id);
		held.location = location_inventory;
		held.current_durability = static_cast<std::uint16_t>(sellable_durability);
		held.max_durability = static_cast<std::uint16_t>(sellable_durability);
		held.color_id = static_cast<std::uint16_t>(dye_colour);
		dyer.inventory.push_back(held);
		sim.self_test_link_whole(dyer);
		write_unit purse = atomic_unit(unit_shop_sell);
		static_cast<void>(sim.grant_gold(dyer, buyback_purse, gold_source::sale, purse));
		npc keeper = self_test_creature(keeper_ucid, dyer.map_id, tile_x - 1, tile_y);
		static_cast<void>(sim.add_npc(std::move(keeper), at));
		dyer.talk_npc_ucid = keeper_ucid;
		dyer.shop_id = static_cast<std::uint32_t>(shop->id);

		before = sim.m_persistence.self_test_outgoing_units().size();
		sim.handle_shop_sell(dyer, net::shop_sell_request{.npc_ucid = keeper_ucid, .row_id = sellable_row_id,
		                                                  .quantity = whole_stack});
		const std::vector<write_unit> sold = units_since(before);
		const bool pooled = !dyer.buyback_pool.empty() && dyer.buyback_pool.back().item_id == sellable_cape_id;
		check(sim.find_inventory_item(dyer, sellable_row_id) == dyer.inventory.end() && pooled &&
		          dyer.buyback_pool.back().color_id == dye_colour &&
		          written_on(sold, buyback_history_table) == dye_colour,
		      "dyes: a sold dyed item's buy-back row keeps its colour, in the pool and in buyback_history");
		if (!pooled)
		{
			return check.ok();
		}

		// the buy-back row read back at the next enter keeps the colour
		memory_row_store store;
		store.apply(character_row(dyer.character_id, dyer.account_id));
		for (const write_unit& unit : sold)
		{
			for (const write_op& op : unit.ops)
			{
				if (op.table == buyback_history_table && op.kind == write_kind::insert)
				{
					store.apply(unshaped(op));
				}
			}
		}
		const stored_character loaded = load_stored_character(store, dyer.character_id, dyer.account_id);
		check(loaded.status == stored_character_status::loaded && loaded.buyback.size() == 1 &&
		          loaded.buyback.front().color_id == dye_colour,
		      "dyes: the buy-back pool read at enter carries buyback_history.color_id back");

		before = sim.m_persistence.self_test_outgoing_units().size();
		sim.handle_shop_buyback(dyer, net::shop_buyback_request{
		                                  .npc_ucid = keeper_ucid,
		                                  .buyback_id = static_cast<std::uint64_t>(dyer.buyback_pool.back().id)});
		const std::vector<write_unit> bought = units_since(before);
		const net::inventory_item* returned = bag_copy_of(sellable_cape_id, 0);
		check(returned != nullptr && returned->color_id == dye_colour &&
		          written_on(bought, player_items_table) == dye_colour,
		      "dyes: buying the dyed item back mints a row with its colour, in the bag and in player_items");
		return check.ok();
	}

} // namespace hb::server

#endif
