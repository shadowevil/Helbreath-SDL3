#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "persistence_character.h"
#include "persistence_ledger.h"
#include "persistence_player.h"
#include "persistence_provenance.h"
#include "shop_service.h"

#include "shared/game/dialogue.h"
#include "shared/game/item.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// HB-0896: the warehouse - the seven wire messages, the stage table's validation, the world entry keeping storage
// rows out of the bag, the account's storage read, open, store (whole, part, merge, full), take (whole, stack, bag
// full), expand (charged, raised, stale), the Shared tab across two characters of one account, a refused store put
// back, and the ledger and provenance through it all. Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_warehouse_wire()
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;
		constexpr std::uint64_t row_id = 0x0896'0001;
		constexpr std::uint32_t quantity = 7;
		constexpr std::size_t id_bytes = net::message_id_size;
		constexpr std::size_t move_bytes = 8 + 4 + 1; // u64 row id, u32 quantity, u8 tab
		constexpr std::uint8_t bad_tab = 3;

		check(static_cast<int>(net::message_id::warehouse_open_request) == 0x0249 &&
		          static_cast<int>(net::message_id::warehouse_open) == 0x024A &&
		          static_cast<int>(net::message_id::warehouse_store_request) == 0x024B &&
		          static_cast<int>(net::message_id::warehouse_take_request) == 0x024C &&
		          static_cast<int>(net::message_id::warehouse_expand_request) == 0x024D &&
		          static_cast<int>(net::message_id::warehouse_tab_update) == 0x024E &&
		          static_cast<int>(net::message_id::warehouse_closed) == 0x024F,
		      "warehouse wire: ids 0x0249..0x024F as contracted");
		check(static_cast<int>(net::notice_code::warehouse_full) == 85 &&
		          static_cast<int>(net::notice_code::warehouse_no_stage) == 86 &&
		          static_cast<int>(net::notice_code::warehouse_cannot_afford) == 87 &&
		          static_cast<int>(net::notice_code::warehouse_bag_full) == 88 &&
		          static_cast<int>(net::notice_code::warehouse_not_open) == 89 &&
		          static_cast<int>(game::offering_kind::warehouse) == 10 &&
		          static_cast<int>(net::warehouse_tab::character) == 1 && static_cast<int>(net::warehouse_tab::shared) == 2,
		      "warehouse wire: notices 85..89, offering kind 10, tabs 1 and 2");

		const net::warehouse_open_request open_request{.offering_id = 4115};
		net::message open_request_trailing = open_request.serialize();
		open_request_trailing.payload.push_back(0);
		const std::optional<net::warehouse_open_request> open_request_back =
			net::warehouse_open_request::deserialize(open_request.serialize());
		check(open_request_back.has_value() && open_request_back->offering_id == 4115 &&
		          open_request.serialize().payload.size() == id_bytes + sizeof(std::uint32_t) &&
		          !net::warehouse_open_request::deserialize(open_request_trailing).has_value(),
		      "warehouse wire: the open request is a u32 offering id, trailing bytes refused");

		const net::warehouse_store_request store{.row_id = row_id, .quantity = quantity, .tab = net::warehouse_tab::shared};
		const net::warehouse_take_request take{.row_id = row_id, .quantity = 0, .tab = net::warehouse_tab::character};
		net::message store_bad_tab = store.serialize();
		store_bad_tab.payload.back() = bad_tab;
		net::message take_no_tab = take.serialize();
		take_no_tab.payload.back() = 0;
		net::message take_trailing = take.serialize();
		take_trailing.payload.push_back(0);
		const auto store_back = net::warehouse_store_request::deserialize(store.serialize());
		const auto take_back = net::warehouse_take_request::deserialize(take.serialize());
		check(store_back == store && take_back == take && store.serialize().payload.size() == id_bytes + move_bytes &&
		          !net::warehouse_store_request::deserialize(store_bad_tab).has_value() &&
		          !net::warehouse_take_request::deserialize(take_no_tab).has_value() &&
		          !net::warehouse_take_request::deserialize(take_trailing).has_value(),
		      "warehouse wire: store and take are u64 row + u32 quantity + u8 tab; tab 0 or 3 and trailing bytes refused");

		const net::warehouse_expand_request expand{.tab = net::warehouse_tab::shared, .next_stage = 2};
		net::message expand_bad_tab = expand.serialize();
		expand_bad_tab.payload[id_bytes] = bad_tab;
		check(net::warehouse_expand_request::deserialize(expand.serialize()) == expand &&
		          expand.serialize().payload.size() == id_bytes + 2 &&
		          !net::warehouse_expand_request::deserialize(expand_bad_tab).has_value(),
		      "warehouse wire: expand is u8 tab + u8 next_stage, an unknown tab refused");

		net::warehouse_tab_update update;
		update.state.tab = net::warehouse_tab::shared;
		update.state.bought_stage = 1;
		update.state.stages = {{.slots = 50}, {.slots = 25, .cost_item_id = 1, .cost_quantity = 5000}};
		net::inventory_item row;
		row.id = row_id;
		row.item_id = 77;
		row.quantity = quantity;
		row.location = static_cast<std::uint8_t>(game::item_location::storage);
		row.color_id = 9;
		update.state.rows = {row};
		update.stage_bought = 1;
		const net::message update_message = update.serialize();
		const std::optional<net::warehouse_tab_update> update_back = net::warehouse_tab_update::deserialize(update_message);
		constexpr std::size_t count_offset = id_bytes + 2; // past u8 tab and u8 bought_stage
		net::message update_over_stages = update_message;
		update_over_stages.payload[count_offset] = static_cast<std::uint8_t>(net::warehouse_stages_max + 2);
		net::message update_trailing = update_message;
		update_trailing.payload.push_back(0);
		check(update_back.has_value() && update_back->state.tab == net::warehouse_tab::shared &&
		          update_back->state.bought_stage == 1 && update_back->state.stages == update.state.stages &&
		          update_back->state.rows.size() == 1 && update_back->state.rows[0].id == row_id &&
		          update_back->state.rows[0].quantity == quantity && update_back->state.rows[0].color_id == 9 &&
		          update_back->stage_bought == 1 &&
		          update_message.payload.size() == id_bytes + net::warehouse_tab_header_size +
		                                               2 * net::warehouse_stage_wire_size + net::inventory_item_wire_size + 1,
		      "warehouse wire: warehouse_tab_update round-trips the tab state and stage_bought at its contracted size");
		check(!net::warehouse_tab_update::deserialize(update_over_stages).has_value() &&
		          !net::warehouse_tab_update::deserialize(update_trailing).has_value(),
		      "warehouse wire: 34 stages and trailing bytes are refused");

		net::warehouse_open open;
		open.offering_id = 4115;
		open.character.stages = {{.slots = 50}};
		open.shared = update.state;
		const std::optional<net::warehouse_open> open_back = net::warehouse_open::deserialize(open.serialize());
		check(open_back.has_value() && open_back->offering_id == 4115 &&
		          open_back->character.tab == net::warehouse_tab::character && open_back->character.rows.empty() &&
		          open_back->shared.tab == net::warehouse_tab::shared && open_back->shared.rows.size() == 1,
		      "warehouse wire: warehouse_open carries the character then the shared tab state");
		net::warehouse_closed closed;
		net::message closed_trailing = closed.serialize();
		closed_trailing.payload.push_back(0);
		check(closed.serialize().payload.size() == id_bytes && net::warehouse_closed::deserialize(closed.serialize()).has_value() &&
		          !net::warehouse_closed::deserialize(closed_trailing).has_value(),
		      "warehouse wire: warehouse_closed is the id alone");
		check(cause_of(ledger_move_kind::store) == 208 && cause_of(ledger_move_kind::take) == 209,
		      "warehouse wire: the ledger's store and take causes append past tax");

		// The stage table's rules (as the seed: base 50, six stages of +25).
		const std::vector<warehouse_stage> seeded = {{0, 50, 0, 0},      {1, 25, 1, 5000},  {2, 25, 1, 10000},
		                                             {3, 25, 1, 20000},  {4, 25, 1, 40000}, {5, 25, 1, 80000},
		                                             {6, 25, 1, 160000}};
		std::vector<warehouse_stage> gap = seeded;
		gap.erase(gap.begin() + 2);
		std::vector<warehouse_stage> costed_base = seeded;
		costed_base[0].cost_item_id = 1;
		costed_base[0].cost_quantity = 1;
		std::vector<warehouse_stage> free_stage = seeded;
		free_stage[3].cost_quantity = 0;
		const std::vector<warehouse_stage> past_rows = {{0, static_cast<int>(net::warehouse_rows_max), 0, 0},
		                                                {1, 1, 1, 1}};
		std::vector<warehouse_stage> too_many;
		for (std::size_t stage = 0; stage <= net::warehouse_stages_max + 1; ++stage)
		{
			too_many.push_back({static_cast<int>(stage), 1, stage == 0 ? 0 : 1, stage == 0 ? 0 : 1});
		}
		check(shop_service::warehouse_stages_fault(seeded).empty() && shop_service::warehouse_stages_fault({}).empty() &&
		          !shop_service::warehouse_stages_fault(gap).empty() &&
		          !shop_service::warehouse_stages_fault(costed_base).empty() &&
		          !shop_service::warehouse_stages_fault(free_stage).empty() &&
		          !shop_service::warehouse_stages_fault(past_rows).empty() &&
		          !shop_service::warehouse_stages_fault(too_many).empty(),
		      "warehouse stages: the seed and no stages pass; a gap, a costed base, a free stage, rows past the cap and "
		      "34 stages are refused");
		return check.ok();
	}

	bool world_runtime::self_test_warehouse(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;
		constexpr int field_half = 4;
		constexpr std::size_t sessions = 4;
		constexpr std::int64_t loaded_character = 98960;
		constexpr std::int64_t alice_character = 98961;
		constexpr std::int64_t alt_character = 98962;
		constexpr std::int64_t account = 8961;
		constexpr std::int64_t row_id_floor = 896000;
		constexpr std::int64_t opened_at = 1'000'000;
		constexpr std::uint32_t keeper_ucid = creature_ucid_base + 8961;
		constexpr int keeper_creature = 1; // self_test_creature's type
		constexpr int offering_id = self_test_ids::warehouse_offering_id;
		constexpr int sword_id = self_test_ids::warehouse_sword_id;
		constexpr int arrows_id = self_test_ids::warehouse_arrows_id;
		constexpr int arrows_stack = 100;
		constexpr std::uint64_t gold_row_id = 895001;
		constexpr std::uint64_t sword_row_id = 895002;
		constexpr std::uint64_t spare_sword_row_id = 895003;
		constexpr std::uint64_t arrows_row_id = 895004;
		constexpr std::uint64_t shared_arrows_row_id = 895005;
		constexpr std::int64_t gold_held = 1000;
		constexpr std::int64_t arrows_held = 60;
		constexpr std::int64_t shared_arrows = 10;
		constexpr int base_slots = 3;
		constexpr int stage_slots = 2;
		constexpr int stage_cost = 100;
		constexpr std::uint32_t whole = 0; // a request's 0 = the whole stack

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const item_definition* gold_def = rig.items.definition_of(rig.items.gold_item_id());
		check(rig.loaded && field.has_value() && gold_def != nullptr, "warehouse: the catalogs load, a map is clear, gold exists");
		if (!rig.loaded || !field.has_value() || gold_def == nullptr)
		{
			return check.ok();
		}
		const int gold_id = gold_def->id;
		item_definition sword;
		sword.id = sword_id;
		sword.item_name = "warehouse_test_sword";
		sword.item_type = static_cast<int>(game::item_type::weapon);
		sword.max_durability = 40;
		rig.items.self_test_define(sword);
		item_definition arrows;
		arrows.id = arrows_id;
		arrows.item_name = "warehouse_test_arrows";
		arrows.item_type = static_cast<int>(game::item_type::resource);
		arrows.max_stack = arrows_stack;
		rig.items.self_test_define(arrows);
		constexpr int ore_id = self_test_ids::warehouse_ore_id; // a stack only the round-3 tests touch
		item_definition ore = arrows;
		ore.id = ore_id;
		ore.item_name = "warehouse_test_ore";
		rig.items.self_test_define(ore);
		const std::vector<warehouse_stage> character_stages = {{0, base_slots, 0, 0}, {1, stage_slots, gold_id, stage_cost}};
		const std::vector<warehouse_stage> shared_stages = {{0, base_slots, 0, 0}};
		rig.shops.self_test_set_warehouse_stages(net::warehouse_tab::character, character_stages);
		rig.shops.self_test_set_warehouse_stages(net::warehouse_tab::shared, shared_stages);
		npc_offering offering;
		offering.id = offering_id;
		offering.creature_id = keeper_creature;
		offering.kind = static_cast<int>(game::offering_kind::warehouse);
		rig.dialogue.self_test_define_offering(offering);

		world_runtime& sim = *rig.sim;
		check(sim.m_item_ids.self_test_seed(row_id_floor), "warehouse: the row sequence seeded");
		sim.m_ledger_types[gold_id] = opened_at;
		sim.m_ledger_types[arrows_id] = opened_at;
		sim.m_ledger_types[ore_id] = opened_at;
		sim.m_ledger.mark_globals_loaded();
		sim.m_clients.reserve(sessions);

		// --- C.2: the world entry keeps storage rows out of the bag ---
		const auto stored_row = [](std::uint64_t row_id, int item_id, std::int64_t row_quantity, game::item_location where)
		{
			stored_item row;
			row.row_id = static_cast<std::int64_t>(row_id);
			row.item_id = item_id;
			row.quantity = row_quantity;
			row.location = static_cast<std::int64_t>(where);
			return row;
		};
		constexpr std::uint64_t entry_bag_row_id = 895101;
		constexpr std::uint64_t entry_storage_row_id = 895102;
		constexpr std::uint64_t entry_mail_row_id = 895103;
		const client_session* entered = sim.self_test_log_in(
			loaded_character, field->identity, {field->centre.x - 2, field->centre.y},
			{stored_row(entry_bag_row_id, arrows_id, 5, game::item_location::inventory),
			 stored_row(entry_storage_row_id, arrows_id, 6, game::item_location::storage),
			 stored_row(entry_mail_row_id, arrows_id, 7, game::item_location::mail)});
		const auto holds = [](const client_session& who, std::uint64_t row_id)
		{
			return std::ranges::any_of(who.inventory, [row_id](const net::inventory_item& held) { return held.id == row_id; });
		};
		check(entered != nullptr && holds(*entered, entry_bag_row_id) && !holds(*entered, entry_storage_row_id) &&
		          !holds(*entered, entry_mail_row_id) &&
		          std::ranges::none_of(entered->inventory, [](const net::inventory_item& held)
		                               { return held.location == static_cast<std::uint8_t>(game::item_location::storage); }),
		      "warehouse entry (C.2): a storage row and a letter's row stay out of the bag; the bag row loads");

		// --- the account's storage read: every location 2 row, a NULL character the Shared tab ---
		memory_row_store store;
		const auto put_row = [&store](std::uint64_t row_id, std::optional<std::int64_t> character, std::int64_t location)
		{
			store.apply(item_row_insert(static_cast<std::int64_t>(row_id), item_uiid::none,
			                            {{"account_id", account},
			                             {"character_id", character.has_value() ? hb::shared::db::value{*character}
			                                                                    : hb::shared::db::value{nullptr}},
			                             {"item_id", std::int64_t{arrows_id}},
			                             {"quantity", std::int64_t{3}},
			                             {"location", location},
			                             {"worn_slot", std::int64_t{0}},
			                             {"pos_x", std::int64_t{0}},
			                             {"pos_y", std::int64_t{0}},
			                             {"pos_z", std::int64_t{0}},
			                             {"usage_count", std::int64_t{0}},
			                             {"is_soulbound", std::int64_t{0}},
			                             {"color_id", std::int64_t{0}}}));
		};
		constexpr auto storage_location = static_cast<std::int64_t>(game::item_location::storage);
		put_row(895201, alice_character, storage_location);
		put_row(895202, alt_character, storage_location);
		put_row(895203, std::nullopt, storage_location);
		put_row(895204, alice_character, static_cast<std::int64_t>(game::item_location::inventory));
		store.apply(write_op{write_kind::insert, hb::shared::db::schema_kind::player, std::string(accounts_table),
		                     {{"id", account}, {std::string(warehouse_stage_column), std::int64_t{2}}}, {{"id", account}}});
		const stored_warehouse read = load_stored_warehouse(store, account);
		const auto shared_rows = std::ranges::count_if(read.rows, [](const stored_storage_row& stored)
		                                               { return !stored.character_id.has_value(); });
		check(read.loaded && read.rows.size() == 3 && shared_rows == 1 && read.shared_stage == 2,
		      "warehouse read: both characters' storage rows and the NULL-character row load, a bag row does not, the "
		      "Shared stage reads");

		// --- the rig: Howard, Alice and Alt of one account ---
		client_session& alice = sim.self_test_enter_player(static_cast<std::uint32_t>(alice_character), alice_character,
		                                                   field->identity, field->centre.x, field->centre.y);
		client_session& alt = sim.self_test_enter_player(static_cast<std::uint32_t>(alt_character), alt_character,
		                                                 field->identity, field->centre.x, field->centre.y + 1);
		for (client_session* who : {&alice, &alt})
		{
			who->account_id = account;
			who->entity.set_faction(game::faction::aresden);
			who->talk_npc_ucid = keeper_ucid;
			sim.m_ledger.mark_loaded(bag_of(who->character_id));
		}
		alice.name = "Alice";
		alt.name = "Alt";
		static_cast<void>(sim.add_npc(self_test_creature(keeper_ucid, field->identity.id, field->centre.x + 1, field->centre.y), 0.0));
		const auto hold = [&sim](client_session& who, std::uint64_t row_id, const item_definition& def,
		                         std::int64_t row_quantity)
		{
			net::inventory_item row;
			row.id = row_id;
			row.item_id = static_cast<std::uint32_t>(def.id);
			row.quantity = static_cast<std::uint32_t>(row_quantity);
			row.location = location_inventory;
			row.max_durability = static_cast<std::uint16_t>(def.max_durability);
			row.current_durability = row.max_durability;
			who.inventory.push_back(row);
			sim.self_test_link_whole(who);
		};
		hold(alice, gold_row_id, *gold_def, gold_held);
		hold(alice, sword_row_id, sword, 1);
		hold(alice, spare_sword_row_id, sword, 1);
		hold(alice, arrows_row_id, arrows, arrows_held);
		const ledger_account alice_bag = bag_of(alice_character);
		const ledger_account alt_bag = bag_of(alt_character);
		const ledger_account storage = storage_of(account);
		sim.m_ledger.set_balance({.account = alice_bag, .item_id = gold_id}, gold_held);
		sim.m_ledger.set_balance({.account = alice_bag, .item_id = arrows_id}, arrows_held);
		const auto balance = [&sim](ledger_account holder, int item_id)
		{ return sim.m_ledger.balance({.account = holder, .item_id = item_id}); };
		const auto mark_of = [](const client_session& who) { return who.conn.queued_bytes().size(); };
		const auto received = [](const client_session& who, std::size_t mark, net::message_id id)
		{
			std::vector<net::message> found;
			for (const net::message& sent : self_test_queued_messages(who, mark))
			{
				if (net::peek_message_id(sent) == id)
				{
					found.push_back(sent);
				}
			}
			return found;
		};
		const auto last_notice = [&received](const client_session& who, std::size_t mark) -> int
		{
			const std::vector<net::message> found = received(who, mark, net::message_id::action_notice);
			const std::optional<net::action_notice> notice =
				found.empty() ? std::nullopt : net::action_notice::deserialize(found.back());
			return notice.has_value() ? static_cast<int>(notice->code) : 0;
		};
		const auto last_tab = [&received](const client_session& who, std::size_t mark)
		{
			const std::vector<net::message> found = received(who, mark, net::message_id::warehouse_tab_update);
			return found.empty() ? std::nullopt : net::warehouse_tab_update::deserialize(found.back());
		};
		const auto units_of = [&rig](std::string_view label)
		{
			std::vector<write_unit> found;
			for (write_unit& unit : rig.writer.self_test_outgoing_units())
			{
				if (unit.label == label)
				{
					found.push_back(std::move(unit));
				}
			}
			return found;
		};
		const auto writes = [](const write_unit& unit, std::string_view table)
		{
			return std::ranges::count_if(unit.ops, [table](const write_op& op) { return unshaped(op).table == table; });
		};
		const auto bag_units = [](const client_session& who, int item_id)
		{
			std::int64_t units = 0;
			for (const net::inventory_item& held : who.inventory)
			{
				if (static_cast<int>(held.item_id) == item_id && held.location == location_inventory)
				{
					units += held.quantity;
				}
			}
			return units;
		};
		const auto tab_rows = [&sim, account](std::optional<std::int64_t> character) -> const std::vector<warehouse_row>*
		{
			const auto held = sim.m_warehouses.find(account);
			if (held == sim.m_warehouses.end())
			{
				return nullptr;
			}
			if (!character.has_value())
			{
				return &held->second.shared;
			}
			const auto rows = held->second.characters.find(*character);
			return rows != held->second.characters.end() ? &rows->second : nullptr;
		};
		const auto row_of = [&tab_rows](std::optional<std::int64_t> character, std::uint64_t row_id) -> const warehouse_row*
		{
			const std::vector<warehouse_row>* rows = tab_rows(character);
			if (rows == nullptr)
			{
				return nullptr;
			}
			const auto found = std::ranges::find_if(*rows, [row_id](const warehouse_row& row) { return row.item.id == row_id; });
			return found != rows->end() ? &*found : nullptr;
		};
		const auto stack_row_of = [&tab_rows](std::optional<std::int64_t> character, int item_id) -> const warehouse_row*
		{
			const std::vector<warehouse_row>* rows = tab_rows(character);
			if (rows == nullptr)
			{
				return nullptr;
			}
			const auto found = std::ranges::find_if(*rows, [item_id](const warehouse_row& row)
			                                        { return static_cast<int>(row.item.item_id) == item_id; });
			return found != rows->end() ? &*found : nullptr;
		};
		// -1 when the tab holds no such row, so a failed check reads as a mismatch, never a null dereference
		const auto stack_quantity = [&stack_row_of](std::int64_t character) -> std::int64_t
		{
			const warehouse_row* row = stack_row_of(character, arrows_id);
			return row != nullptr ? static_cast<std::int64_t>(row->item.quantity) : -1;
		};
		const auto stack_row_id = [&stack_row_of](std::int64_t character) -> std::uint64_t
		{
			const warehouse_row* row = stack_row_of(character, arrows_id);
			return row != nullptr ? row->item.id : 0;
		};
		// The workers never start here, so a unit "lands" when the test settles its held rows.
		const auto land = [&sim]()
		{
			std::vector<std::uint64_t> tokens;
			for (const auto& [token, row_ids] : sim.m_warehouse_in_flight)
			{
				tokens.push_back(token);
			}
			for (const std::uint64_t token : tokens)
			{
				sim.settle_warehouse_unit(token);
			}
		};
		const auto store_now = [&sim](client_session& who, std::uint64_t row_id, std::uint32_t amount, net::warehouse_tab tab)
		{ sim.handle_warehouse_store(who, net::warehouse_store_request{.row_id = row_id, .quantity = amount, .tab = tab}); };
		const auto take_now = [&sim](client_session& who, std::uint64_t row_id, std::uint32_t amount, net::warehouse_tab tab)
		{ sim.handle_warehouse_take(who, net::warehouse_take_request{.row_id = row_id, .quantity = amount, .tab = tab}); };
		// A move whose unit lands at once.
		const auto store_into = [&store_now, &land](client_session& who, std::uint64_t row_id, std::uint32_t amount,
		                                            net::warehouse_tab tab)
		{
			store_now(who, row_id, amount, tab);
			land();
		};
		const auto take_from = [&take_now, &land](client_session& who, std::uint64_t row_id, std::uint32_t amount,
		                                          net::warehouse_tab tab)
		{
			take_now(who, row_id, amount, tab);
			land();
		};
		// The database refusing the last store unit: the worker's ledger hook, then its on_refused, then the release.
		const auto refuse_last_store = [&sim, &units_of, &land]()
		{
			std::vector<write_unit> stores = units_of(unit_warehouse_store);
			if (!stores.empty() && stores.back().on_refused)
			{
				sim.undo_ledger_postings(stores.back().ledger);
				stores.back().on_refused();
			}
			land();
		};
		const auto refuse_last_take = [&sim, &units_of, &land]()
		{
			std::vector<write_unit> takes_queued = units_of(unit_warehouse_take);
			if (!takes_queued.empty() && takes_queued.back().on_refused)
			{
				sim.undo_ledger_postings(takes_queued.back().ledger);
				takes_queued.back().on_refused();
			}
			land();
		};
		const auto bag_row_id_of = [](const client_session& who, int item_id) -> std::uint64_t
		{
			const auto found = std::ranges::find_if(who.inventory, [item_id](const net::inventory_item& held)
			                                        { return static_cast<int>(held.item_id) == item_id; });
			return found != who.inventory.end() ? found->id : 0;
		};
		// Another bag operation on the same stack (a use, a pickup): memory and its ledger, as that path posts them.
		const auto adjust_bag_row = [&sim](client_session& who, std::uint64_t row_id, std::int64_t delta)
		{
			const auto row = std::ranges::find_if(who.inventory, [row_id](const net::inventory_item& held)
			                                      { return held.id == row_id; });
			if (row == who.inventory.end())
			{
				return;
			}
			row->quantity = static_cast<std::uint32_t>(static_cast<std::int64_t>(row->quantity) + delta);
			const ledger_key key{.account = bag_of(who.character_id), .item_id = static_cast<std::int64_t>(row->item_id)};
			sim.m_ledger.set_balance(key, sim.m_ledger.balance(key) + delta);
		};
		// The last revert unit writes this bag row's quantity as `quantity` (absolute, after the other path's write).
		const auto revert_writes = [&units_of](std::uint64_t row_id, std::int64_t quantity)
		{
			const std::vector<write_unit> reverts = units_of(unit_warehouse_revert);
			if (reverts.empty())
			{
				return false;
			}
			const hb::shared::db::value key{static_cast<std::int64_t>(row_id)};
			const hb::shared::db::value wanted{quantity};
			return std::ranges::any_of(reverts.back().ops, [&key, &wanted](const write_op& op)
			                           {
				                           const auto row_id = op.condition.find(std::string(player_items_key));
				                           const auto written = op.values.find("quantity");
				                           return op.table == player_items_table && row_id != op.condition.end() &&
				                                  row_id->second == key && written != op.values.end() &&
				                                  written->second == wanted;
			                           });
		};

		// --- open: the first open reads the account's storage, its answer opens the dialog ---
		std::size_t mark = mark_of(alice);
		sim.handle_warehouse_open(alice, net::warehouse_open_request{.offering_id = offering_id});
		check(alice.warehouse_offering_id == static_cast<std::uint32_t>(offering_id) &&
		          received(alice, mark, net::message_id::warehouse_open).empty() &&
		          rig.writer.self_test_outgoing_reads(job_warehouse_load).size() == 1,
		      "warehouse open: the account's storage is read first (one read job), nothing answered yet");
		stored_warehouse loaded;
		loaded.loaded = true;
		stored_storage_row shared_row;
		shared_row.item = stored_row(shared_arrows_row_id, arrows_id, shared_arrows, game::item_location::storage);
		loaded.rows.push_back(shared_row);
		loaded.ledger.push_back(stored_balance{.key = {.account = storage, .item_id = arrows_id}, .quantity = shared_arrows});
		sim.finish_warehouse_load(account, loaded);
		const std::vector<net::message> opened = received(alice, mark, net::message_id::warehouse_open);
		const std::optional<net::warehouse_open> open =
			opened.size() == 1 ? net::warehouse_open::deserialize(opened[0]) : std::nullopt;
		check(open.has_value() && open->offering_id == static_cast<std::uint32_t>(offering_id) &&
		          open->character.rows.empty() && open->character.stages.size() == character_stages.size() &&
		          open->shared.rows.size() == 1 && open->shared.rows[0].quantity == shared_arrows &&
		          open->shared.bought_stage == 0 && sim.m_ledger.is_loaded(storage) &&
		          balance(storage, arrows_id) == shared_arrows && sim.m_warehouse_loads.empty(),
		      "warehouse open: the load's answer opens it with both tabs and the stage tables; the storage ledger opened");

		// --- store (C.4) ---
		mark = mark_of(alice);
		store_into(alice, sword_row_id, whole, net::warehouse_tab::character);
		const std::vector<write_unit> sword_stores = units_of(unit_warehouse_store);
		const std::optional<net::warehouse_tab_update> after_sword = last_tab(alice, mark);
		check(!holds(alice, sword_row_id) && row_of(alice_character, sword_row_id) != nullptr && sword_stores.size() == 1 &&
		          writes(sword_stores[0], item_provenance_table) == 1 && after_sword.has_value() &&
		          after_sword->state.tab == net::warehouse_tab::character && after_sword->state.rows.size() == 1 &&
		          after_sword->state.rows[0].id == sword_row_id &&
		          !received(alice, mark, net::message_id::inventory_update).empty(),
		      "warehouse store: a whole item moves as its own row (same row), its provenance hand-off stamped; the tab "
		      "and the bag are sent");
		constexpr std::int64_t first_part = 25;
		store_into(alice, arrows_row_id, static_cast<std::uint32_t>(first_part), net::warehouse_tab::character);
		const warehouse_row* stored_arrows = stack_row_of(alice_character, arrows_id);
		check(bag_units(alice, arrows_id) == arrows_held - first_part && stored_arrows != nullptr &&
		          stored_arrows->item.quantity == first_part && stored_arrows->item.id != arrows_row_id &&
		          balance(alice_bag, arrows_id) == arrows_held - first_part &&
		          balance(storage, arrows_id) == shared_arrows + first_part,
		      "warehouse store: part of a stack takes a new row; the ledger moves the units bag -> storage");
		constexpr std::int64_t second_part = 15;
		store_into(alice, arrows_row_id, static_cast<std::uint32_t>(second_part), net::warehouse_tab::character);
		check(tab_rows(alice_character) != nullptr && tab_rows(alice_character)->size() == 2 &&
		          stack_quantity(alice_character) == first_part + second_part &&
		          bag_units(alice, arrows_id) == arrows_held - first_part - second_part,
		      "warehouse store: a stack merges into the tab's row of the same item, no new row");
		constexpr std::int64_t gold_stored = 100;
		store_into(alice, gold_row_id, static_cast<std::uint32_t>(gold_stored), net::warehouse_tab::character);
		mark = mark_of(alice);
		store_into(alice, spare_sword_row_id, whole, net::warehouse_tab::character);
		check(tab_rows(alice_character) != nullptr && tab_rows(alice_character)->size() == static_cast<std::size_t>(base_slots) && holds(alice, spare_sword_row_id) &&
		          last_notice(alice, mark) == static_cast<int>(net::notice_code::warehouse_full) &&
		          bag_units(alice, gold_id) == gold_held - gold_stored,
		      "warehouse store: gold takes a row; a store needing a fourth row of three is warehouse_full, the item kept");
		constexpr std::int64_t merged_when_full = 10;
		store_into(alice, arrows_row_id, static_cast<std::uint32_t>(merged_when_full), net::warehouse_tab::character);
		check(stack_quantity(alice_character) == first_part + second_part + merged_when_full &&
		          tab_rows(alice_character) != nullptr && tab_rows(alice_character)->size() == static_cast<std::size_t>(base_slots),
		      "warehouse store (C.7): a full tab still takes a merge");

		// --- a refused store is put back: the bag, the row and the ledger as they were ---
		constexpr std::int64_t refused_part = 5;
		const std::int64_t bag_before_refusal = bag_units(alice, arrows_id);
		const std::int64_t stored_before_refusal = stack_quantity(alice_character);
		store_now(alice, arrows_row_id, static_cast<std::uint32_t>(refused_part), net::warehouse_tab::character);
		refuse_last_store();
		check(bag_units(alice, arrows_id) == bag_before_refusal &&
		          stack_quantity(alice_character) == stored_before_refusal &&
		          balance(alice_bag, arrows_id) == bag_before_refusal &&
		          balance(storage, arrows_id) == shared_arrows + stored_before_refusal,
		      "warehouse store: a refused unit gives the bag its units back and the row its old count; the ledger too");

		// --- expand (C.6) ---
		mark = mark_of(alice);
		sim.handle_warehouse_expand(alice, net::warehouse_expand_request{.tab = net::warehouse_tab::character, .next_stage = 1});
		const std::vector<write_unit> expands = units_of(unit_warehouse_expand);
		const std::optional<net::warehouse_tab_update> after_expand = last_tab(alice, mark);
		const bool stage_written =
			expands.size() == 1 && std::ranges::any_of(expands[0].ops, [](const write_op& op)
			                                           {
				                                           return op.table == characters_table &&
				                                                  op.values.contains(std::string(warehouse_stage_column)) &&
				                                                  op.condition.contains(std::string(warehouse_stage_column)) &&
				                                                  op.must_match;
			                                           });
		check(alice.warehouse_stage == 1 && bag_units(alice, gold_id) == gold_held - gold_stored - stage_cost &&
		          balance(alice_bag, gold_id) == gold_held - gold_stored - stage_cost && stage_written &&
		          after_expand.has_value() && after_expand->stage_bought == 1 && after_expand->state.bought_stage == 1 &&
		          balance(sink_account(ledger_sink::shop_charge), gold_id) >= stage_cost,
		      "warehouse expand: the cost leaves the bag and burns to the sink, the stage is raised (guarded on the old "
		      "one) and the tab names the stage bought");
		store_into(alice, spare_sword_row_id, whole, net::warehouse_tab::character);
		check(!holds(alice, spare_sword_row_id) && row_of(alice_character, spare_sword_row_id) != nullptr,
		      "warehouse expand: the new stage's rows take the store refused before");
		mark = mark_of(alice);
		sim.handle_warehouse_expand(alice, net::warehouse_expand_request{.tab = net::warehouse_tab::character, .next_stage = 1});
		const int stale = last_notice(alice, mark);
		mark = mark_of(alice);
		sim.handle_warehouse_expand(alice, net::warehouse_expand_request{.tab = net::warehouse_tab::character, .next_stage = 2});
		check(stale == static_cast<int>(net::notice_code::warehouse_no_stage) &&
		          last_notice(alice, mark) == static_cast<int>(net::notice_code::warehouse_no_stage) &&
		          alice.warehouse_stage == 1 && units_of(unit_warehouse_expand).size() == 1 &&
		          bag_units(alice, gold_id) == gold_held - gold_stored - stage_cost,
		      "warehouse expand: a stale next_stage and one past the table are warehouse_no_stage, never charged");

		// --- take (C.5) ---
		const std::size_t takes_before = units_of(unit_warehouse_take).size();
		take_from(alice, sword_row_id, whole, net::warehouse_tab::character);
		const std::vector<write_unit> takes = units_of(unit_warehouse_take);
		check(holds(alice, sword_row_id) && row_of(alice_character, sword_row_id) == nullptr &&
		          takes.size() == takes_before + 1 && writes(takes.back(), item_provenance_table) == 1,
		      "warehouse take: a whole row comes back into the bag under its row, its hand-off stamped");
		constexpr std::int64_t taken_part = 30;
		const std::int64_t bag_arrows = bag_units(alice, arrows_id);
		const std::uint64_t stored_arrows_row_id = stack_row_id(alice_character);
		const std::int64_t stored_arrows_before = stack_quantity(alice_character);
		take_from(alice, stored_arrows_row_id, static_cast<std::uint32_t>(taken_part), net::warehouse_tab::character);
		check(bag_units(alice, arrows_id) == bag_arrows + taken_part &&
		          stack_quantity(alice_character) == stored_arrows_before - taken_part &&
		          balance(alice_bag, arrows_id) == bag_arrows + taken_part,
		      "warehouse take: stack units top up the bag's stack; the row keeps the rest");
		const int limit_before = sim.m_ground.inventory_max;
		sim.m_ground.inventory_max = sim.bag_slots_used(alice);
		mark = mark_of(alice);
		take_from(alice, spare_sword_row_id, whole, net::warehouse_tab::character);
		sim.m_ground.inventory_max = limit_before;
		check(!holds(alice, spare_sword_row_id) && row_of(alice_character, spare_sword_row_id) != nullptr &&
		          last_notice(alice, mark) == static_cast<int>(net::notice_code::warehouse_bag_full),
		      "warehouse take: a full bag is warehouse_bag_full and the row stays");

		// --- the Shared tab across two characters of one account (C.3) ---
		constexpr std::int64_t shared_part = 5;
		store_into(alice, arrows_row_id, static_cast<std::uint32_t>(shared_part), net::warehouse_tab::shared);
		check(row_of(std::nullopt, shared_arrows_row_id) != nullptr &&
		          row_of(std::nullopt, shared_arrows_row_id)->item.quantity == shared_arrows + shared_part &&
		          sim.m_warehouses.at(account).shared_holder == alice_character,
		      "warehouse shared: Alice's store merges into the account's row and holds the Shared tab");
		mark = mark_of(alt);
		sim.handle_warehouse_open(alt, net::warehouse_open_request{.offering_id = offering_id});
		const std::vector<net::message> alt_opened = received(alt, mark, net::message_id::warehouse_open);
		const std::optional<net::warehouse_open> alt_open =
			alt_opened.size() == 1 ? net::warehouse_open::deserialize(alt_opened[0]) : std::nullopt;
		mark = mark_of(alt);
		take_from(alt, shared_arrows_row_id, whole, net::warehouse_tab::shared);
		check(alt_open.has_value() && alt_open->character.rows.empty() && alt_open->shared.rows.size() == 1 &&
		          alt_open->shared.rows[0].quantity == shared_arrows + shared_part &&
		          last_notice(alt, mark) == static_cast<int>(net::notice_code::warehouse_not_open) &&
		          bag_units(alt, arrows_id) == 0,
		      "warehouse shared: Alt opens at once (the account is loaded) and sees the same row, but may not change "
		      "the tab while Alice holds it");
		sim.close_warehouse(alice, true);
		take_from(alt, shared_arrows_row_id, whole, net::warehouse_tab::shared);
		check(bag_units(alt, arrows_id) == shared_arrows + shared_part && row_of(std::nullopt, shared_arrows_row_id) == nullptr &&
		          sim.m_warehouses.at(account).shared_holder == alt_character &&
		          balance(alt_bag, arrows_id) == shared_arrows + shared_part,
		      "warehouse shared: once Alice closes, Alt takes what Alice stored; the ledger moves storage -> Alt's bag");
		mark = mark_of(alice);
		store_into(alice, arrows_row_id, whole, net::warehouse_tab::character);
		check(last_notice(alice, mark) == static_cast<int>(net::notice_code::warehouse_not_open),
		      "warehouse: a request with no warehouse open is warehouse_not_open");

		// --- review fix 1 (a): a row with a store in flight is not taken; the refused store then puts back exactly ---
		sim.handle_warehouse_open(alice, net::warehouse_open_request{.offering_id = offering_id});
		const std::uint64_t tab_stack = stack_row_id(alice_character);
		const std::int64_t tab_stack_before = stack_quantity(alice_character);
		const std::int64_t bag_stack_before = bag_units(alice, arrows_id);
		store_now(alice, arrows_row_id, whole, net::warehouse_tab::character); // merges the whole bag stack into the row
		const bool merged_in = !holds(alice, arrows_row_id) && stack_quantity(alice_character) == tab_stack_before + bag_stack_before &&
		                       sim.warehouse_row_id_in_flight(tab_stack) && sim.warehouse_row_id_in_flight(arrows_row_id);
		mark = mark_of(alice);
		const std::size_t takes_queued = units_of(unit_warehouse_take).size();
		take_now(alice, tab_stack, whole, net::warehouse_tab::character);
		check(merged_in && bag_units(alice, arrows_id) == 0 &&
		          stack_quantity(alice_character) == tab_stack_before + bag_stack_before &&
		          units_of(unit_warehouse_take).size() == takes_queued &&
		          !received(alice, mark, net::message_id::warehouse_tab_update).empty(),
		      "warehouse in flight: a take of a row whose store has not landed waits (no unit, the tab resent)");
		refuse_last_store();
		check(bag_units(alice, arrows_id) == bag_stack_before && stack_quantity(alice_character) == tab_stack_before &&
		          balance(alice_bag, arrows_id) == bag_stack_before && !sim.warehouse_row_id_in_flight(tab_stack) &&
		          sim.ledger_storage_actual(account, arrows_id) == balance(storage, arrows_id),
		      "warehouse in flight: the refused merge comes back as a delta - the bag stack and the row as before, the "
		      "ledger with them");
		constexpr std::int64_t retaken = 5;
		take_from(alice, tab_stack, static_cast<std::uint32_t>(retaken), net::warehouse_tab::character);
		check(bag_units(alice, arrows_id) == bag_stack_before + retaken &&
		          stack_quantity(alice_character) == tab_stack_before - retaken,
		      "warehouse in flight: once released, the row is taken as usual");

		// --- review fix 1 (b): a Shared row Alt's store has in flight is not Alice's to take; no ghost after ---
		const std::int64_t alt_stack = bag_units(alt, arrows_id);
		const std::uint64_t alt_row = bag_row_id_of(alt, arrows_id); // a stack taken comes as a fresh row of its own
		store_now(alt, alt_row, whole, net::warehouse_tab::shared); // the bag row itself moves into Shared
		const bool alt_stored = alt_row != 0 && alt_row != shared_arrows_row_id && !holds(alt, alt_row) &&
		                        row_of(std::nullopt, alt_row) != nullptr;
		sim.close_warehouse(alt, true);
		const std::int64_t alice_arrows = bag_units(alice, arrows_id);
		take_now(alice, alt_row, whole, net::warehouse_tab::shared);
		check(alt_stored && bag_units(alice, arrows_id) == alice_arrows && row_of(std::nullopt, alt_row) != nullptr &&
		          sim.m_warehouses.at(account).shared_holder == alice_character,
		      "warehouse in flight: Alice holds the Shared tab once Alt closes, but Alt's row in flight waits");
		refuse_last_store();
		mark = mark_of(alice);
		take_from(alice, alt_row, whole, net::warehouse_tab::shared);
		check(holds(alt, alt_row) && bag_units(alt, arrows_id) == alt_stack && row_of(std::nullopt, alt_row) == nullptr &&
		          bag_units(alice, arrows_id) == alice_arrows &&
		          last_notice(alice, mark) == static_cast<int>(net::notice_code::item_gone) &&
		          sim.ledger_storage_actual(account, arrows_id) == balance(storage, arrows_id),
		      "warehouse in flight: Alt's refused store goes back to Alt's bag, and the Shared tab keeps no ghost row");

		// --- round 2 (1): a take of gold in flight, then a stage bought with gold - the charge waits ---
		const std::vector<warehouse_stage> three_stages = {
			{0, base_slots, 0, 0}, {1, stage_slots, gold_id, stage_cost}, {2, stage_slots, gold_id, stage_cost}};
		rig.shops.self_test_set_warehouse_stages(net::warehouse_tab::character, three_stages);
		constexpr std::int64_t gold_taken = 50;
		const warehouse_row* tab_gold = stack_row_of(alice_character, gold_id);
		const std::uint64_t tab_gold_row_id = tab_gold != nullptr ? tab_gold->item.id : 0;
		const std::int64_t tab_gold_before = tab_gold != nullptr ? static_cast<std::int64_t>(tab_gold->item.quantity) : -1;
		const std::int64_t purse = bag_units(alice, gold_id);
		const std::size_t expands_before = units_of(unit_warehouse_expand).size();
		take_now(alice, tab_gold_row_id, static_cast<std::uint32_t>(gold_taken), net::warehouse_tab::character);
		const bool topped = bag_units(alice, gold_id) == purse + gold_taken;
		sim.handle_warehouse_expand(alice, net::warehouse_expand_request{.tab = net::warehouse_tab::character, .next_stage = 2});
		check(topped && alice.warehouse_stage == 1 && units_of(unit_warehouse_expand).size() == expands_before &&
		          bag_units(alice, gold_id) == purse + gold_taken,
		      "warehouse in flight: a stage charged in gold waits while a take of gold has not landed");
		refuse_last_take();
		const warehouse_row* tab_gold_after = stack_row_of(alice_character, gold_id);
		check(bag_units(alice, gold_id) == purse && tab_gold_after != nullptr &&
		          static_cast<std::int64_t>(tab_gold_after->item.quantity) == tab_gold_before &&
		          balance(alice_bag, gold_id) == purse && sim.ledger_storage_actual(account, gold_id) == balance(storage, gold_id),
		      "warehouse in flight: the refused gold take leaves the purse and the tab as they were");
		rig.shops.self_test_set_warehouse_stages(net::warehouse_tab::character, character_stages);

		// --- round 2 (2): store part of a stack, use one before the refusal - the undo is a delta over the use ---
		constexpr std::int64_t stored_part = 4;
		constexpr std::int64_t used_one = 1;
		const std::uint64_t quiver = bag_row_id_of(alice, arrows_id);
		const std::int64_t quiver_before = bag_units(alice, arrows_id);
		const std::int64_t tab_arrows_before = stack_quantity(alice_character);
		store_now(alice, quiver, static_cast<std::uint32_t>(stored_part), net::warehouse_tab::character);
		const bool stored_some = bag_units(alice, arrows_id) == quiver_before - stored_part;
		adjust_bag_row(alice, quiver, -used_one); // an arrow shot: its own absolute write lands after the refused unit
		refuse_last_store();
		check(stored_some && bag_units(alice, arrows_id) == quiver_before - used_one &&
		          stack_quantity(alice_character) == tab_arrows_before &&
		          revert_writes(quiver, quiver_before - used_one) && balance(alice_bag, arrows_id) == quiver_before - used_one,
		      "warehouse undo: a refused store gives back exactly what it stored, over an arrow used since (no unit minted)");

		// --- round 2 (3): take into a stack, pick one up before the refusal - the pickup survives the undo ---
		constexpr std::int64_t taken_units = 5;
		constexpr std::int64_t picked_one = 1;
		const std::int64_t before_take = bag_units(alice, arrows_id);
		take_now(alice, tab_stack, static_cast<std::uint32_t>(taken_units), net::warehouse_tab::character);
		const bool took_some = bag_units(alice, arrows_id) == before_take + taken_units;
		adjust_bag_row(alice, quiver, picked_one); // a pickup topping up the same stack
		refuse_last_take();
		check(took_some && bag_units(alice, arrows_id) == before_take + picked_one &&
		          stack_quantity(alice_character) == tab_arrows_before &&
		          revert_writes(quiver, before_take + picked_one) && balance(alice_bag, arrows_id) == before_take + picked_one &&
		          sim.ledger_storage_actual(account, arrows_id) == balance(storage, arrows_id),
		      "warehouse undo: a refused take withdraws exactly what it added; the pickup since is kept");

		// --- round 3 (1): take into an empty bag, sell it all, then the take is refused ---
		constexpr std::uint64_t ore_row_id = 895401;
		constexpr std::int64_t ore_units = 10;
		warehouse_row ore_row;
		ore_row.item.id = ore_row_id;
		ore_row.item.item_id = static_cast<std::uint32_t>(ore_id);
		ore_row.item.quantity = static_cast<std::uint32_t>(ore_units);
		ore_row.item.location = static_cast<std::uint8_t>(game::item_location::storage);
		sim.m_warehouses.at(account).characters[alice_character].push_back(ore_row);
		sim.m_ledger.set_balance({.account = storage, .item_id = ore_id}, balance(storage, ore_id) + ore_units);
		take_now(alice, ore_row_id, whole, net::warehouse_tab::character);
		const bool ore_taken = bag_units(alice, ore_id) == ore_units;
		std::erase_if(alice.inventory, [](const net::inventory_item& held) { return static_cast<int>(held.item_id) == ore_id; });
		sim.m_ledger.set_balance({.account = alice_bag, .item_id = ore_id}, 0); // the sale moved the units on
		refuse_last_take();
		check(ore_taken && bag_units(alice, ore_id) == 0 && balance(alice_bag, ore_id) == 0 &&
		          row_of(alice_character, ore_row_id) == nullptr &&
		          sim.ledger_storage_actual(account, ore_id) == balance(storage, ore_id),
		      "warehouse undo: a take spent before its refusal shortens the row; bag and storage balances read their "
		      "holders (nothing minted)");

		// --- round 3 (2): a refused store whose units no longer fit the bag stays stored, never lost ---
		const std::int64_t quiver_now = bag_units(alice, arrows_id);
		const std::size_t tab_rows_before = tab_rows(alice_character) != nullptr ? tab_rows(alice_character)->size() : 0;
		constexpr std::int64_t overflow_part = 4;
		store_now(alice, quiver, static_cast<std::uint32_t>(overflow_part), net::warehouse_tab::character);
		const std::int64_t to_cap = arrows_stack - (quiver_now - overflow_part);
		adjust_bag_row(alice, quiver, to_cap); // a pickup fills the stack before the refusal comes back
		refuse_last_store();
		const bool overflow_kept = bag_units(alice, arrows_id) == arrows_stack && tab_rows(alice_character) != nullptr &&
		                           tab_rows(alice_character)->size() == tab_rows_before + 1 &&
		                           tab_rows(alice_character)->back().item.quantity == overflow_part &&
		                           balance(alice_bag, arrows_id) == arrows_stack &&
		                           sim.ledger_storage_actual(account, arrows_id) == balance(storage, arrows_id);
		adjust_bag_row(alice, quiver, -to_cap); // dropped again, so the arrows' total below stays as seeded
		check(overflow_kept,
		      "warehouse undo: a refused store's units that do not fit the full stack stay as a tab row of their own");

		// --- round 3 (3): a whole item on its way holds its bag slot ---
		const int limit_kept = sim.m_ground.inventory_max;
		sim.m_ground.inventory_max = sim.bag_slots_used(alice) + 1;
		take_now(alice, spare_sword_row_id, whole, net::warehouse_tab::character);
		const bool slot_held = !holds(alice, spare_sword_row_id) &&
		                       sim.bag_slots_used(alice) == sim.m_ground.inventory_max &&
		                       sim.bag_intake_of(alice, sword, 1, false).accepted == 0;
		land();
		const bool arrived = holds(alice, spare_sword_row_id) && sim.bag_slots_used(alice) == sim.m_ground.inventory_max;
		sim.m_ground.inventory_max = limit_kept;
		check(slot_held && arrived,
		      "warehouse take: a whole item in flight counts in the bag, so a pickup into the last slot is refused");
		sim.close_warehouse(alice, true);

		// --- the ledger: every balance equals what its holder holds, and no unit was minted or lost ---
		const std::int64_t arrows_total = bag_units(alice, arrows_id) + bag_units(alt, arrows_id) +
		                                  sim.ledger_storage_actual(account, arrows_id).value_or(-1);
		check(sim.ledger_storage_actual(account, arrows_id) == balance(storage, arrows_id) &&
		          sim.ledger_storage_actual(account, gold_id) == balance(storage, gold_id) &&
		          balance(alice_bag, arrows_id) == bag_units(alice, arrows_id) &&
		          balance(alt_bag, arrows_id) == bag_units(alt, arrows_id) &&
		          balance(alice_bag, gold_id) == bag_units(alice, gold_id) && arrows_total == arrows_held + shared_arrows,
		      "warehouse ledger: storage and both bags read their balances; the arrows' total is unchanged");
		sim.settle_ledger();
		std::size_t corrections = 0;
		for (const write_unit& unit : units_of(unit_ledger_settle))
		{
			corrections += static_cast<std::size_t>(writes(unit, stack_corrections_table));
		}
		check(corrections == 0, "warehouse ledger: the settle finds nothing to correct after every move");

		// --- review fix 4: a character the login server may now delete takes its Character tab out of memory ---
		constexpr std::int64_t deleted_character = 98963;
		constexpr std::int64_t deleted_units = 7;
		warehouse_row deleted_row;
		deleted_row.item.id = 895301;
		deleted_row.item.item_id = static_cast<std::uint32_t>(arrows_id);
		deleted_row.item.quantity = static_cast<std::uint32_t>(deleted_units);
		deleted_row.item.location = static_cast<std::uint8_t>(game::item_location::storage);
		sim.m_warehouses.at(account).characters[deleted_character].push_back(deleted_row);
		const std::int64_t storage_arrows = balance(storage, arrows_id);
		sim.m_ledger.set_balance({.account = storage, .item_id = arrows_id}, storage_arrows + deleted_units);
		const std::size_t forgets_before = units_of(unit_warehouse_forget).size();
		sim.forget_warehouse_character(account, deleted_character);
		check(!sim.m_warehouses.at(account).characters.contains(deleted_character) &&
		          balance(storage, arrows_id) == storage_arrows &&
		          sim.ledger_storage_actual(account, arrows_id) == balance(storage, arrows_id) &&
		          units_of(unit_warehouse_forget).size() == forgets_before + 1,
		      "warehouse delete: an absent character's Character tab leaves memory and its units burn to holder_gone");

		// --- leaving: the last of the account takes the storage out of memory ---
		sim.leave_warehouse(alt);
		const bool kept_for_alice = sim.m_warehouses.contains(account) && sim.m_warehouses.at(account).shared_holder == 0;
		alt.entered = false;
		sim.leave_warehouse(alice);
		alice.entered = false;
		check(kept_for_alice && !sim.m_warehouses.contains(account),
		      "warehouse leave: one character leaving keeps the account's storage for the other; the last drops it");
		return check.ok();
	}

	bool world_runtime::self_test_warehouse_overflow(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;
		constexpr int field_half = 4;
		constexpr std::int64_t alice_character = 98971;
		constexpr std::int64_t alt_character = 98972;
		constexpr std::size_t sessions = 2;
		constexpr std::int64_t account = 8971;
		constexpr std::int64_t row_id_floor = 897000;
		constexpr std::int64_t letter_floor = 897500;
		constexpr std::int64_t opened_at = 1'000'000;
		constexpr std::uint32_t keeper_ucid = creature_ucid_base + 8971;
		constexpr int keeper_creature = 1; // self_test_creature's type
		constexpr int offering_id = self_test_ids::warehouse_offering_id_2;
		constexpr int sword_id = self_test_ids::warehouse_sword_id_2;
		constexpr int arrows_id = self_test_ids::warehouse_arrows_id_2;
		constexpr int arrows_stack = 100;
		constexpr int character_slots = 3;
		constexpr int shared_slots = 2;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const item_definition* gold_def = rig.items.definition_of(rig.items.gold_item_id());
		check(rig.loaded && field.has_value() && gold_def != nullptr,
		      "warehouse overflow: the catalogs load, a map is clear, gold exists");
		if (!rig.loaded || !field.has_value() || gold_def == nullptr)
		{
			return check.ok();
		}
		const int gold_id = gold_def->id;
		item_definition sword;
		sword.id = sword_id;
		sword.item_name = "warehouse_overflow_sword";
		sword.item_type = static_cast<int>(game::item_type::weapon);
		constexpr int sword_durability = 40; // any wear: a weapon has some, and the test never reads it
		sword.max_durability = sword_durability;
		rig.items.self_test_define(sword);
		item_definition arrows;
		arrows.id = arrows_id;
		arrows.item_name = "warehouse_overflow_arrows";
		arrows.item_type = static_cast<int>(game::item_type::resource);
		arrows.max_stack = arrows_stack;
		rig.items.self_test_define(arrows);
		const std::vector<warehouse_stage> character_stages = {{0, character_slots, 0, 0}};
		const std::vector<warehouse_stage> shared_stages = {{0, shared_slots, 0, 0}};
		rig.shops.self_test_set_warehouse_stages(net::warehouse_tab::character, character_stages);
		rig.shops.self_test_set_warehouse_stages(net::warehouse_tab::shared, shared_stages);
		npc_offering offering;
		offering.id = offering_id;
		offering.creature_id = keeper_creature;
		offering.kind = static_cast<int>(game::offering_kind::warehouse);
		rig.dialogue.self_test_define_offering(offering);

		world_runtime& sim = *rig.sim;
		check(sim.m_item_ids.self_test_seed(row_id_floor) && sim.m_mail_letter_ids.seed(letter_floor),
		      "warehouse overflow: the id sequences seeded");
		sim.m_ledger_types[gold_id] = opened_at;
		sim.m_ledger_types[arrows_id] = opened_at;
		sim.m_ledger.mark_globals_loaded();
		sim.m_clients.reserve(sessions); // the references below stay valid as Alt enters
		client_session& alice = sim.self_test_enter_player(static_cast<std::uint32_t>(alice_character), alice_character,
		                                                   field->identity, field->centre.x, field->centre.y);
		client_session& alt = sim.self_test_enter_player(static_cast<std::uint32_t>(alt_character), alt_character,
		                                                 field->identity, field->centre.x, field->centre.y + 1);
		for (client_session* who : {&alice, &alt})
		{
			who->account_id = account;
			who->talk_npc_ucid = keeper_ucid;
			who->mail_loaded = true;
			sim.m_ledger.mark_loaded(bag_of(who->character_id));
		}
		alice.name = "Alice";
		alt.name = "Alt";
		static_cast<void>(sim.add_npc(self_test_creature(keeper_ucid, field->identity.id, field->centre.x + 1, field->centre.y), 0.0));

		// The stored order: the Character tab holds 9 rows of 3, the Shared tab 5 of 2.
		struct seeded_row
		{
			std::uint64_t row_id = 0;
			int item_id = 0;
			std::int64_t quantity = 0;
			bool shared = false;
		};
		const std::vector<seeded_row> seeded = {
			{897101, arrows_id, 10, false}, {897102, sword_id, 1, false},  {897103, arrows_id, 11, false},
			{897104, arrows_id, 12, false}, {897105, gold_id, 300, false}, {897106, sword_id, 1, false},
			{897107, sword_id, 1, false},   {897108, arrows_id, 13, false}, {897109, arrows_id, 14, false},
			{897201, arrows_id, 5, true},   {897202, arrows_id, 6, true},   {897203, gold_id, 40, true},
			{897204, arrows_id, 7, true},   {897205, gold_id, 50, true}};
		stored_warehouse loaded;
		loaded.loaded = true;
		std::map<int, std::int64_t> stored_units;
		// stored a second apart in seeded order, long before any store this test makes (those stamp now)
		constexpr std::int64_t first_stored_at = 1000;
		std::int64_t next_stored_at = first_stored_at;
		for (const seeded_row& row : seeded)
		{
			stored_storage_row stored;
			stored.item.row_id = static_cast<std::int64_t>(row.row_id);
			stored.item.item_id = row.item_id;
			stored.item.quantity = row.quantity;
			stored.item.location = static_cast<std::int64_t>(game::item_location::storage);
			stored.character_id = row.shared ? std::nullopt : std::optional<std::int64_t>(alice_character);
			stored.stored_at = next_stored_at++;
			if (row.item_id == sword_id)
			{
				// HB-0898: a whole row is linked; its uiid stands apart from the row id
				stored.item.uiid = static_cast<item_uiid>(row.row_id + item_id_sequences::self_test_uiid_offset);
				loaded.presence.provenance[stored.item.uiid] = item_holder::player_items;
			}
			loaded.rows.push_back(stored);
			if (row.item_id != sword_id)
			{
				stored_units[row.item_id] += row.quantity;
			}
		}
		const ledger_account storage = storage_of(account);
		for (const auto& [item_id, quantity] : stored_units)
		{
			loaded.ledger.push_back(stored_balance{.key = {.account = storage, .item_id = item_id}, .quantity = quantity});
		}

		const auto row_ids_of = [](const std::vector<net::inventory_item>& rows)
		{
			std::vector<std::uint64_t> row_ids;
			for (const net::inventory_item& row : rows)
			{
				row_ids.push_back(row.id);
			}
			return row_ids;
		};
		const auto tab_row_ids = [&sim, account, alice_character](bool shared)
		{
			std::vector<std::uint64_t> row_ids;
			const auto held = sim.m_warehouses.find(account);
			if (held == sim.m_warehouses.end())
			{
				return row_ids;
			}
			const auto rows = held->second.characters.find(alice_character);
			const std::vector<warehouse_row>* list =
				shared ? &held->second.shared : (rows != held->second.characters.end() ? &rows->second : nullptr);
			for (const warehouse_row& row : list != nullptr ? *list : std::vector<warehouse_row>{})
			{
				row_ids.push_back(row.item.id);
			}
			return row_ids;
		};
		const auto units_of = [&rig](std::string_view label)
		{
			std::vector<write_unit> found;
			for (write_unit& unit : rig.writer.self_test_outgoing_units())
			{
				if (unit.label == label)
				{
					found.push_back(std::move(unit));
				}
			}
			return found;
		};
		const auto writes = [](const write_unit& unit, std::string_view table)
		{
			return std::ranges::count_if(unit.ops, [table](const write_op& op) { return unshaped(op).table == table; });
		};
		const auto balance = [&sim](ledger_account holder, int item_id)
		{ return sim.m_ledger.balance({.account = holder, .item_id = item_id}); };
		// Each returned letter in Alice's inbox, oldest id first.
		const auto returned_letters = [&alice]()
		{
			std::vector<const mail_letter_record*> found;
			for (const mail_letter_record& letter : alice.mail)
			{
				if (letter.subject == items_returned_subject && letter.sender_kind == net::mail_sender_kind::system)
				{
					found.push_back(&letter);
				}
			}
			std::ranges::sort(found, {}, &mail_letter_record::id);
			return found;
		};
		const auto attachment_row_ids = [](const mail_letter_record& letter)
		{
			std::vector<std::uint64_t> row_ids;
			for (const mail_attachment& attached : letter.attachments)
			{
				row_ids.push_back(attached.item.id);
			}
			return row_ids;
		};
		// Every storage and letter balance of both types equals what its holder holds.
		const auto ledger_reads_rows = [&sim, &balance, &storage, gold_id, account,
		                                arrows_id](const std::vector<std::int64_t>& letters)
		{
			bool equal = true;
			for (const int item_id : {gold_id, arrows_id})
			{
				equal = equal && sim.ledger_storage_actual(account, item_id) == balance(storage, item_id);
				for (const std::int64_t letter_id : letters)
				{
					equal = equal && sim.ledger_letter_actual(letter_id, item_id).value_or(0) ==
					                     balance(letter_of(letter_id), item_id);
				}
			}
			return equal;
		};
		const auto land = [&sim]()
		{
			std::vector<std::uint64_t> tokens;
			for (const auto& [token, flight] : sim.m_warehouse_in_flight)
			{
				tokens.push_back(token);
			}
			for (const std::uint64_t token : tokens)
			{
				sim.settle_warehouse_unit(token);
			}
		};

		// --- the load orders a tab by stored_at, then row id, never by row id alone ---
		{
			constexpr std::int64_t ordered_account = 8972;
			struct ordered_row
			{
				std::int64_t row_id = 0;
				std::optional<std::int64_t> stored_at;
			};
			// row ids rising, stored_at not: a row stored back or topped up later reads later; NULL (a row the backfill
			// missed) reads first, as MySQL orders it
			const std::vector<ordered_row> inserted = {
				{897401, 300}, {897402, 100}, {897403, 200}, {897404, 100}, {897405, std::nullopt}};
			memory_row_store ordered_store;
			for (const ordered_row& row : inserted)
			{
				const hb::shared::db::value stored_at =
					row.stored_at.has_value() ? hb::shared::db::value{*row.stored_at} : hb::shared::db::value{nullptr};
				ordered_store.apply(item_row_insert(
					row.row_id, item_uiid::none, {{"account_id", ordered_account},
					           {"character_id", nullptr},
					           {"item_id", std::int64_t{arrows_id}},
					           {"quantity", std::int64_t{1}},
					           {"location", static_cast<std::int64_t>(game::item_location::storage)},
					           {"worn_slot", std::int64_t{0}},
					           {"pos_x", std::int64_t{0}},
					           {"pos_y", std::int64_t{0}},
					           {"pos_z", std::int64_t{0}},
					           {"usage_count", std::int64_t{0}},
					           {"is_soulbound", std::int64_t{0}},
					           {"color_id", std::int64_t{0}},
					           {std::string(stored_at_column), stored_at}}));
			}
			const stored_warehouse read = load_stored_warehouse(ordered_store, ordered_account);
			std::vector<std::int64_t> read_order;
			for (const stored_storage_row& stored : read.rows)
			{
				read_order.push_back(stored.item.row_id);
			}
			check(read.loaded && read_order == std::vector<std::int64_t>{897405, 897402, 897404, 897403, 897401} &&
			          !read.rows.empty() && !read.rows.front().stored_at.has_value() &&
			          read.rows.back().stored_at == std::optional<std::int64_t>{300},
			      "warehouse order: the load reads stored_at ascending, NULL first, the row breaking a tie, and keeps "
			      "each row's stored_at");
		}

		// --- the open: both tabs over capacity, their newest rows mailed before the window is sent ---
		const std::size_t mark = alice.conn.queued_bytes().size();
		sim.handle_warehouse_open(alice, net::warehouse_open_request{.offering_id = offering_id});
		sim.finish_warehouse_load(account, loaded);
		std::optional<net::warehouse_open> open;
		std::size_t unread_sent = 0;
		for (const net::message& sent : self_test_queued_messages(alice, mark))
		{
			if (net::peek_message_id(sent) == net::message_id::warehouse_open)
			{
				open = net::warehouse_open::deserialize(sent);
			}
			unread_sent += net::peek_message_id(sent) == net::message_id::mail_unread ? 1 : 0;
		}
		const std::vector<std::uint64_t> character_kept = {897101, 897102, 897103};
		const std::vector<std::uint64_t> shared_kept = {897201, 897202};
		check(open.has_value() && row_ids_of(open->character.rows) == character_kept &&
		          row_ids_of(open->shared.rows) == shared_kept && tab_row_ids(false) == character_kept &&
		          tab_row_ids(true) == shared_kept,
		      "warehouse overflow: the open shows the oldest rows of each tab, up to its capacity; the newest left");

		const std::vector<write_unit> sent_units = units_of(unit_warehouse_overflow);
		const std::vector<const mail_letter_record*> letters = returned_letters();
		constexpr std::size_t letters_expected = 4; // Character: 5 rows + 1 row; Shared: two purses
		const bool split_right =
			letters.size() == letters_expected && sent_units.size() == letters_expected &&
			letters[0]->gold == 300 &&
			attachment_row_ids(*letters[0]) == std::vector<std::uint64_t>{897104, 897106, 897107, 897108} &&
			letters[1]->gold == 0 && attachment_row_ids(*letters[1]) == std::vector<std::uint64_t>{897109} &&
			letters[2]->gold == 40 && attachment_row_ids(*letters[2]) == std::vector<std::uint64_t>{897204} &&
			letters[3]->gold == 50 && letters[3]->attachments.empty() &&
			std::ranges::all_of(letters, [alice_character](const mail_letter_record* letter)
			                    { return letter->holder_character_id == alice_character && letter->pending; });
		check(split_right && unread_sent == 1,
		      "warehouse overflow: five rows a letter with the gold row one of them, one purse a letter, all to the "
		      "opener in stored order; ONE unread count for the four letters");
		const auto row_ops_guarded = [](const write_unit& unit)
		{
			return std::ranges::all_of(unit.ops, [](const write_op& op)
			                           { return unshaped(op).table != player_items_table || op.must_match; });
		};
		const auto moves_to_letter = [alice_character](const write_unit& unit, std::uint64_t row_id, std::int64_t letter_id)
		{
			const hb::shared::db::value key{static_cast<std::int64_t>(row_id)};
			return std::ranges::any_of(unit.ops, [&key, letter_id, alice_character](const write_op& op)
			                           {
				                           const auto row_id = op.condition.find(std::string(player_items_key));
				                           const auto letter = op.values.find(std::string(mail_letter_id_column));
				                           const auto holder = op.values.find("character_id");
				                           const auto stored_at = op.values.find(std::string(stored_at_column));
				                           return op.table == player_items_table && row_id != op.condition.end() &&
				                                  row_id->second == key && letter != op.values.end() &&
				                                  letter->second == hb::shared::db::value{letter_id} &&
				                                  holder != op.values.end() &&
				                                  holder->second == hb::shared::db::value{alice_character} &&
				                                  stored_at != op.values.end() &&
				                                  stored_at->second == hb::shared::db::value{nullptr}; // CHECK: NULL off 2
			                           });
		};
		check(split_right && std::ranges::all_of(sent_units, row_ops_guarded) &&
		          writes(sent_units[0], item_provenance_table) == 2 && writes(sent_units[1], item_provenance_table) == 0 &&
		          moves_to_letter(sent_units[0], 897106, letters[0]->id) &&
		          moves_to_letter(sent_units[2], 897204, letters[2]->id) && sim.warehouse_row_id_in_flight(897104) &&
		          sim.warehouse_row_id_in_flight(897205),
		      "warehouse overflow: each letter is one unit whose row moves are guarded and clear stored_at, the swords "
		      "handed off, a Shared row given to the opener; the rows held until it lands");
		std::vector<std::int64_t> letter_ids;
		for (const mail_letter_record* letter : letters)
		{
			letter_ids.push_back(letter->id);
		}
		check(ledger_reads_rows(letter_ids) && balance(storage, arrows_id) == 10 + 11 + 5 + 6 &&
		          balance(storage, gold_id) == 0 && balance(letter_of(letter_ids.empty() ? 0 : letter_ids[0]), arrows_id) == 12 + 13,
		      "warehouse overflow: the storage and every letter balance equal their rows");

		// --- while the letter is pending, a merge stores the oldest stack again: stored_at now, the row to the tail ---
		constexpr std::uint64_t quiver_row_id = 897301;
		constexpr std::int64_t quiver_units = 4;
		net::inventory_item quiver;
		quiver.id = quiver_row_id;
		quiver.item_id = static_cast<std::uint32_t>(arrows_id);
		quiver.quantity = static_cast<std::uint32_t>(quiver_units);
		quiver.location = location_inventory;
		alice.inventory.push_back(quiver);
		sim.m_ledger.set_balance({.account = bag_of(alice_character), .item_id = arrows_id}, quiver_units);
		sim.handle_warehouse_store(alice, net::warehouse_store_request{.row_id = quiver_row_id, .quantity = 0,
		                                                               .tab = net::warehouse_tab::character});
		const std::vector<write_unit> merges = units_of(unit_warehouse_store);
		const bool stamped = merges.size() == 1 && std::ranges::any_of(merges[0].ops, [](const write_op& op)
		                                                               {
			                                                               return op.values.contains(std::string(stored_at_column)) &&
			                                                                      op.values.contains("quantity");
		                                                               });
		const std::vector<std::uint64_t> after_merge = {897102, 897103, 897101};
		check(stamped && tab_row_ids(false) == after_merge,
		      "warehouse order: a merge into the oldest stack writes its stored_at and moves it to the tail");

		// --- the database refuses the first letter: its rows back in load order, before the row stored since ---
		const auto refuse = [&sim](const write_unit& unit)
		{
			write_unit refused = unit;
			sim.undo_ledger_postings(refused.ledger);
			if (refused.on_refused)
			{
				refused.on_refused();
			}
		};
		if (split_right)
		{
			refuse(sent_units[0]);
		}
		const std::vector<std::uint64_t> character_after = {897102, 897103, 897104, 897105, 897106, 897107, 897108, 897101};
		const std::int64_t refused_letter = letter_ids.empty() ? 0 : letter_ids[0];
		check(split_right && tab_row_ids(false) == character_after && returned_letters().size() == letters_expected - 1 &&
		          std::ranges::none_of(alice.mail, [refused_letter](const mail_letter_record& letter)
		                               { return letter.id == refused_letter; }) &&
		          balance(storage, arrows_id) == 10 + 11 + 5 + 6 + 12 + 13 + quiver_units &&
		          balance(storage, gold_id) == 300 && balance(letter_of(refused_letter), arrows_id) == 0 &&
		          balance(letter_of(refused_letter), gold_id) == 0,
		      "warehouse overflow: a refused letter leaves the inbox and its rows go back where the load reads them - "
		      "before the stack topped up while it was pending - and the ledger reads them in storage again");

		// --- a refused Shared letter refreshes the Shared tab's holder now (Alt), not the opener (Alice) ---
		sim.close_warehouse(alice, true);
		sim.handle_warehouse_open(alt, net::warehouse_open_request{.offering_id = offering_id});
		const std::size_t alice_mark = alice.conn.queued_bytes().size();
		const std::size_t alt_mark = alt.conn.queued_bytes().size();
		if (split_right)
		{
			refuse(sent_units[2]);
		}
		const auto shared_refreshes = [](const client_session& who, std::size_t from)
		{
			std::vector<net::warehouse_tab_update> found;
			for (const net::message& sent : self_test_queued_messages(who, from))
			{
				const std::optional<net::warehouse_tab_update> update =
					net::peek_message_id(sent) == net::message_id::warehouse_tab_update
						? net::warehouse_tab_update::deserialize(sent)
						: std::nullopt;
				if (update.has_value() && update->state.tab == net::warehouse_tab::shared)
				{
					found.push_back(*update);
				}
			}
			return found;
		};
		const std::vector<net::warehouse_tab_update> to_alt = shared_refreshes(alt, alt_mark);
		const std::vector<std::uint64_t> shared_after = {897201, 897202, 897203, 897204};
		check(split_right && sim.m_warehouses.at(account).shared_holder == alt_character && to_alt.size() == 1 &&
		          row_ids_of(to_alt[0].state.rows) == shared_after && shared_refreshes(alice, alice_mark).empty() &&
		          tab_row_ids(true) == shared_after,
		      "warehouse overflow: a refused Shared letter puts its rows back and refreshes the holder's window only");
		land();
		std::vector<std::int64_t> landed_letters;
		for (std::size_t index = 0; index < letter_ids.size(); ++index)
		{
			if (index != 0 && index != 2)
			{
				landed_letters.push_back(letter_ids[index]); // the second Character letter and the second purse
			}
		}
		check(ledger_reads_rows(landed_letters) &&
		          balance(storage, arrows_id) == 10 + 11 + 5 + 6 + 12 + 13 + 7 + quiver_units &&
		          balance(storage, gold_id) == 300 + 40 && !sim.warehouse_row_id_in_flight(897104) &&
		          !sim.warehouse_row_id_in_flight(897203),
		      "warehouse overflow: after both refusals the storage and the landed letters read their rows; nothing held");

		// --- Alice opens again: the tail now ends on the merged stack, so it is mailed and the next oldest stay ---
		const std::size_t reopen_mark = alice.conn.queued_bytes().size();
		sim.handle_warehouse_open(alice, net::warehouse_open_request{.offering_id = offering_id});
		std::size_t reopen_unread = 0;
		for (const net::message& sent : self_test_queued_messages(alice, reopen_mark))
		{
			reopen_unread += net::peek_message_id(sent) == net::message_id::mail_unread ? 1 : 0;
		}
		const std::vector<const mail_letter_record*> after_reopen = returned_letters();
		const bool merged_mailed = std::ranges::any_of(after_reopen, [](const mail_letter_record* letter)
		                                               {
			                                               return std::ranges::any_of(letter->attachments, [](const mail_attachment& attached)
			                                                                          { return attached.item.id == 897101; });
		                                               });
		const std::vector<std::uint64_t> reopen_kept = tab_row_ids(false);
		check(merged_mailed && reopen_unread == 1 && reopen_kept.size() >= static_cast<std::size_t>(character_slots) &&
		          std::vector<std::uint64_t>(reopen_kept.begin(), reopen_kept.begin() + character_slots) ==
		              std::vector<std::uint64_t>{897102, 897103, 897104} &&
		          std::ranges::find(reopen_kept, 897101) == reopen_kept.end() && ledger_reads_rows({}),
		      "warehouse overflow: the re-open mails the tail, the merged stack among it, with one unread count; the "
		      "three oldest stay and the storage reads its rows");
		land();

		// --- a whole take clears stored_at; refused, the row goes back where its unchanged stored_at reads ---
		constexpr std::uint64_t oldest_row_id = 897102;
		const std::size_t takes_before = units_of(unit_warehouse_take).size();
		sim.handle_warehouse_take(alice, net::warehouse_take_request{.row_id = oldest_row_id, .quantity = 0,
		                                                             .tab = net::warehouse_tab::character});
		const std::vector<write_unit> takes = units_of(unit_warehouse_take);
		// the memory store enforces no CHECK, so the value itself is read: NULL in the write that leaves location 2
		const auto moves_to_bag_unstored = [](const write_op& op)
		{
			const hb::shared::db::value bag_location{static_cast<std::int64_t>(location_inventory)};
			const auto stored_at = op.values.find(std::string(stored_at_column));
			const auto location = op.values.find("location");
			return stored_at != op.values.end() && location != op.values.end() &&
			       stored_at->second == hb::shared::db::value{nullptr} && location->second == bag_location;
		};
		const bool cleared =
			takes.size() == takes_before + 1 && std::ranges::any_of(takes.back().ops, moves_to_bag_unstored);
		const std::vector<std::uint64_t> taken_out = tab_row_ids(false);
		const bool left_tab = std::ranges::find(taken_out, oldest_row_id) == taken_out.end();
		if (takes.size() == takes_before + 1)
		{
			refuse(takes.back());
		}
		land();
		const std::vector<std::uint64_t> taken_back = tab_row_ids(false);
		check(cleared && left_tab && taken_back.size() >= static_cast<std::size_t>(character_slots) &&
		          std::vector<std::uint64_t>(taken_back.begin(), taken_back.begin() + character_slots) ==
		              std::vector<std::uint64_t>{897102, 897103, 897104},
		      "warehouse order: a whole take writes stored_at NULL with the move to the bag; refused, the row goes back "
		      "first, where the load reads it, not to the tail");
		for (client_session* who : {&alice, &alt})
		{
			sim.close_warehouse(*who, true);
			sim.leave_warehouse(*who);
			who->entered = false;
		}
		return check.ok();
	}

} // namespace hb::server

#endif
